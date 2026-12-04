#!/usr/bin/env python3
"""Add the phase-1 MeterMqtt adapter to a vzlogger checkout.

The new protocol is named "mqtt" in vzlogger.conf, but currently calls the
configured PHP polling script using MeterExec's existing command/format logic.
No native MQTT networking is added in this phase.
"""
from pathlib import Path
import re
import sys

ROOT = Path.cwd()

def read(rel):
    p = ROOT / rel
    if not p.is_file():
        raise SystemExit(f"Missing expected file: {rel}")
    return p.read_text()

def regex_once(text, pattern, replacement, rel):
    result, count = re.subn(pattern, replacement, text, count=1, flags=re.MULTILINE)
    if count != 1:
        raise SystemExit(f"{rel}: expected one matching code location, found {count}. No existing files changed.")
    return result

required = [
    "include/meter_protocol.hpp", "src/Meter.cpp", "src/Reading.cpp",
    "src/protocols/MeterExec.cpp", "include/protocols/MeterExec.hpp",
    "src/protocols/CMakeLists.txt",
]
for rel in required:
    if not (ROOT / rel).is_file():
        raise SystemExit(f"Run from the vzlogger repository root; missing: {rel}")

# Stage all existing-file edits in memory first, so pattern mismatches abort safely.
staged = {}

rel = "include/meter_protocol.hpp"
s = read(rel)
s = regex_once(s, r"(?m)^([ \t]*meter_protocol_oms,[ \t]*\n[ \t]*\})",
               r"\1", rel) if False else s
# Insert after the final current protocol enum item, preserving its value order.
s = regex_once(s, r"(?m)^([ \t]*meter_protocol_oms,[ \t]*)$",
               r"\1\n\tmeter_protocol_mqtt,", rel)
staged[rel] = s

rel = "src/Meter.cpp"
s = read(rel)
s = regex_once(s, r'(?m)^([ \t]*#include [<"]protocols/MeterExec\.hpp[>"][ \t]*)$',
               r'\1\n#include <protocols/MeterMqtt.hpp>', rel)
s = regex_once(s, r'(?m)^([ \t]*METER_DETAIL\(exec, Exec, "Parse program output", 32\),[ \t]*)$',
               r'\1\n\tMETER_DETAIL(mqtt, Mqtt, "External MQTT polling script adapter (prototype)", 32),', rel)
s = regex_once(s,
    r'(?m)^([ \t]*case meter_protocol_exec:[ \t]*\n[ \t]*_protocol = vz::protocol::Protocol::Ptr\(new MeterExec\(pOptions\)\);[ \t]*\n[ \t]*_identifier = ReadingIdentifier::Ptr\(new StringIdentifier\(\)\);[ \t]*\n[ \t]*break;)',
    r'\1\n\tcase meter_protocol_mqtt:\n\t\t_protocol = vz::protocol::Protocol::Ptr(new MeterMqtt(pOptions));\n\t\t_identifier = ReadingIdentifier::Ptr(new StringIdentifier());\n\t\tbreak;', rel)
staged[rel] = s

rel = "src/Reading.cpp"
s = read(rel)
s = regex_once(s, r'(?m)^([ \t]*case meter_protocol_exec:[ \t]*\n[ \t]*case meter_protocol_s0:)',
               r'\1', rel) if False else s
s = regex_once(s, r'(?m)^([ \t]*case meter_protocol_exec:[ \t]*)$',
               r'\1\n\tcase meter_protocol_mqtt:', rel)
staged[rel] = s

rel = "src/protocols/CMakeLists.txt"
s = read(rel)
s = regex_once(s, r'(?m)^([ \t]*MeterExec\.cpp[ \t]*)$',
               r'\1\n  MeterMqtt.cpp ../../include/protocols/MeterMqtt.hpp', rel)
staged[rel] = s

# Create renamed copies from the actual local MeterExec sources.
cpp = read("src/protocols/MeterExec.cpp")
hpp = read("include/protocols/MeterExec.hpp")
cpp = cpp.replace("MeterExec", "MeterMqtt").replace('Protocol("exec")', 'Protocol("mqtt")')
hpp = hpp.replace("MeterExec", "MeterMqtt").replace("_EXEC_H_", "_MQTT_H_")

# Only now commit the staged changes and new files.
for rel, content in staged.items():
    (ROOT / rel).write_text(content)
(ROOT / "src/protocols/MeterMqtt.cpp").write_text(cpp)
(ROOT / "include/protocols/MeterMqtt.hpp").write_text(hpp)

print("MeterMqtt phase-1 adapter added.")
print("protocol=mqtt currently runs the meter's 'command' through the copied Exec logic.")
print("Native MQTT client/subscription code is intentionally not part of this phase.")
print("Review with: git diff --check && git diff")
