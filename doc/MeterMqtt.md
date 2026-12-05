# MeterMqtt – Native MQTT input protocol

## Overview

`protocol: "mqtt"` provides native MQTT input support for vzlogger.

MeterMqtt connects to an MQTT broker, subscribes to a configured topic filter and converts received MQTT messages into normal vzlogger readings.

Each MQTT meter creates its own MQTT client connection. Multiple MQTT meters can therefore use different brokers, subscriptions or credentials.

The MQTT connection runs asynchronously. MeterMqtt waits for incoming messages and converts them into readings when data is available.

## Configuration parameters

The following parameters are supported by MeterMqtt:

| Parameter | Required | Default | Description |
|---|---|---|---|
| `host` | Yes | – | MQTT broker hostname or IP address |
| `subscription` | Yes | – | MQTT topic or topic filter |
| `port` | No | `1883` | MQTT broker TCP port |
| `user` | No | – | MQTT username |
| `pass` | No | – | MQTT password |
| `client_id` | No | Broker library default | MQTT client ID |
| `keepalive` | No | `60` | MQTT keepalive interval in seconds |

The broker host and subscription must not be empty.

The port must be between 1 and 65535. Keepalive must be greater than zero.

Authentication is configured with `user` and `pass`.

## MQTT subscriptions

Standard MQTT topic filters are supported, including the wildcards `+` and `#`.

Examples:

```json
"subscription": "ems-esp/boiler_data"
```

Receives messages on the exact topic.

```json
"subscription": "ems-esp/boiler_data/+"
```

Receives messages on one additional topic level.

```json
"subscription": "ems-esp/boiler_data/#"
```

Receives messages on the base topic and all subordinate topic levels.

## Supported payload formats

### 1. Direct numeric payload

A message containing a numeric value is converted into one reading.

Example:

```text
Topic:   ems-esp/boiler_data/boiltemp
Payload: 54.6
```

The resulting identifier is:

```text
ems-esp/boiler_data/boiltemp
```

Leading and trailing whitespace is accepted. Invalid, non-numeric and non-finite values are ignored.

### 2. JSON payload

JSON objects, nested objects and arrays are supported.

MeterMqtt recursively extracts all numeric JSON values.

Example:

```json
{
  "boiltemp": 54.6,
  "dhw": {
    "curtemp": 48.2,
    "active": 1
  },
  "temperatures": [
    22.5,
    23.1
  ]
}
```

For a message received on:

```text
ems-esp/boiler_data
```

the resulting identifiers are:

```text
ems-esp/boiler_data:boiltemp
ems-esp/boiler_data:dhw.curtemp
ems-esp/boiler_data:dhw.active
ems-esp/boiler_data:temperatures.0
ems-esp/boiler_data:temperatures.1
```

The identifier consists of the MQTT topic, followed by a colon and the JSON field path.

Nested objects use dots as separators. Array elements use their zero-based index.

Strings, Boolean values and null values are ignored.

## Timestamps

Every received MQTT message is assigned a timestamp at the time it is received by MeterMqtt.

All numeric readings extracted from the same JSON message receive the same timestamp.

A timestamp contained in the JSON payload is currently not evaluated.

## Message handling

MeterMqtt stores the newest received payload for each topic until it is processed.

Consequently, multiple messages arriving on the same topic before processing may be coalesced. Intermediate values are not guaranteed to be preserved.

All numeric values extracted from one JSON message are queued. If more readings are available than vzlogger requests in one read operation, the remaining readings are retained for subsequent reads.

## Example configuration

```json
{
  "enabled": true,
  "protocol": "mqtt",

  "host": "192.168.176.9",
  "port": 1883,

  "user": "mqtt-user",
  "pass": "mqtt-password",

  "subscription": "ems-esp/boiler_data/#",

  "keepalive": 60,

  "channels": [
    {
      "uuid": "YOUR-UUID-1",
      "identifier": "ems-esp/boiler_data:boiltemp"
    },
    {
      "uuid": "YOUR-UUID-2",
      "identifier": "ems-esp/boiler_data:dhw.curtemp"
    }
  ]
}
```

The channel identifiers must match the identifiers generated from the MQTT topic and payload.

## Notes

- MQTT support must be enabled at build time (`ENABLE_MQTT`).
- The MQTT input protocol is independent of vzlogger's existing MQTT output functionality.
- Each MQTT meter has its own broker connection.
- MQTT messages are received asynchronously.
- The current implementation uses the MQTT receive time, not a timestamp from the payload.
