
/**
 * Native MQTT input protocol
 *
 * @package vzlogger
 * @copyright Copyright (c) 2011 - 2026 The volkszaehler.org project
 * @license http://www.gnu.org/licenses/gpl.txt GNU Public License
 */
#include "mqtt.hpp"

#include <cerrno>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <threads.h>
#include <json-c/json.h>
#include <functional>
#include <deque>
#include <mosquitto.h>

#include "Options.hpp"
#include "protocols/MeterMqtt.hpp"
#include <VZException.hpp>
#include <common.h>


MeterMqtt::MeterMqtt(std::list<Option> options)
        : vz::protocol::Protocol("mqtt"),
          _libAcquired(false),
          _port(1883),
          _keepalive(60),
          _client(NULL),
          _loopStarted(false)
{

	OptionList optlist;

	// Broker host (required)
	try {
		_host = optlist.lookup_string(options, "host");
		if (_host.empty())
			throw vz::VZException("MQTT host must not be empty");
	} catch (vz::VZException &e) {
		print(log_alert, "Missing or invalid host: %s", "mqtt", name().c_str());
	}
		// MQTT subscription (required)mqtt", 
	try {
		_subscription = optlist.lookup_string(options, "subscription");
		if (_subscription.empty())
			throw vz::VZException("MQTT subscription must not be empty");
	} catch (vz::VZException &e) {
		print(log_alert, "Missing or invalid subscription: %s", "mqtt", name().c_str());
		throw;
	}

	// Optional broker port
	try {
		_port = optlist.lookup_int(options, "port");
	} catch (vz::OptionNotFoundException &e) {
		_port = 1883;
	}

	if (_port < 1 || _port > 65535)
		throw vz::VZException("MQTT port must be between 1 and 65535");

	// Optional username
	try {
		_user = optlist.lookup_string(options, "user");
	} catch (vz::OptionNotFoundException &e) {
		_user.clear();
	}

	// Optional password
	try {
		_pass = optlist.lookup_string(options, "pass");
	} catch (vz::OptionNotFoundException &e) {
		_pass.clear();
	}

	// Optional client ID
	try {
		_clientId = optlist.lookup_string(options, "client_id");
	} catch (vz::OptionNotFoundException &e) {
		_clientId.clear();
	}

	// Optional keepalive
	try {
		_keepalive = optlist.lookup_int(options, "keepalive");
	} catch (vz::OptionNotFoundException &e) {
		_keepalive = 60;
	}

	if (_keepalive < 1)
		throw vz::VZException("MQTT keepalive must be greater than zero");

	print(log_info, "MQTT broker: %s:%d", "mqtt", _host.c_str(), _port);
	print(log_info, "MQTT subscription: %s", "mqtt", _subscription.c_str());
}


MeterMqtt::~MeterMqtt() {
	close();
}


/*
 * Establish MQTT connection and start asynchronous network loop.
 */
int MeterMqtt::open() {

	if (_client != NULL)
		return SUCCESS;

	print(log_info, "MeterMqtt::open: Initializing MQTT client", "mqtt");

	if (!_libAcquired) {
		if (!mosquitto_lib_acquire()) {
			print(log_alert, "MQTT library initialization failed", "mqtt");
			return 1;
		}
		_libAcquired = true;
	}
	
	_client = mosquitto_new(
		_clientId.empty() ? NULL : _clientId.c_str(),
		true,
		this
	);

	if (!_client) {
		print(log_alert, "MQTT client creation failed", "mqtt");
		close();
		return 1;
	}


	// Optional authentication
	if (!_user.empty() || !_pass.empty()) {
		int rc = mosquitto_username_pw_set(
			_client,
			_user.empty() ? NULL : _user.c_str(),
			_pass.empty() ? NULL : _pass.c_str()
		);

		if (rc != MOSQ_ERR_SUCCESS) {
			print(log_alert, "MeterMqtt::open: Authentication setup failed: %s",
				  "mqtt", mosquitto_strerror(rc));
			close();
			return ERR;
		}
	}

	// Register callbacks
	mosquitto_connect_callback_set(_client, connect_callback);
	mosquitto_disconnect_callback_set(_client, disconnect_callback);
	mosquitto_message_callback_set(_client, message_callback);

	// Reconnect automatically with increasing delay
	mosquitto_reconnect_delay_set(_client, 1, 30, true);

	// Start asynchronous connection
	int rc = mosquitto_connect_async(
		_client,
		_host.c_str(),
		_port,
		_keepalive
	);

	if (rc != MOSQ_ERR_SUCCESS) {
		print(log_alert, "MeterMqtt::open: Connection setup failed: %s",
			  "mqtt", mosquitto_strerror(rc));

		close();
		return ERR;
	}

	// Start background network thread
	rc = mosquitto_loop_start(_client);

	if (rc != MOSQ_ERR_SUCCESS) {
		print(log_alert,
			  "MeterMqtt::open: Cannot start MQTT loop: rc=%d, error=%s",
			  "mqtt", rc, mosquitto_strerror(rc));

		close();
		return ERR;
	}

	_loopStarted = true;

	print(log_info, "MeterMqtt::open: MQTT network loop started","mqtt");

	return SUCCESS;
}


/*
 * Stop MQTT network loop and release client.
 */
int MeterMqtt::close() {

    if (_client != NULL) {
        print(log_info, "MeterMqtt::close: Stopping MQTT client","mqtt");

        mosquitto_disconnect(_client);

        if (_loopStarted) {
            mosquitto_loop_stop(_client, true);
            _loopStarted = false;
        }

        mosquitto_destroy(_client);
        _client = NULL;
    }

    if (_libAcquired) {
        mosquitto_lib_release();
        _libAcquired = false;
    }

    {
        std::lock_guard<std::mutex> lock(_mutex);
        _pending.clear();
    }

    return SUCCESS;
}


/*
 * MQTT connect callback.
 * Subscribe again after every successful connection/reconnection.
 */
void MeterMqtt::connect_callback(
	struct mosquitto *mosq,
	void *userdata,
	int result) {

	MeterMqtt *meter = static_cast<MeterMqtt *>(userdata);

	if (result != 0) {
		print(log_warning, "MQTT connection failed: %d", "mqtt", result);
		return;
	}

	print(log_info, "MQTT connected, subscribing to %s",
		 "mqtt", meter->_subscription.c_str());

	int rc = mosquitto_subscribe(
		mosq,
		NULL,
		meter->_subscription.c_str(),
		0
	);

	if (rc != MOSQ_ERR_SUCCESS) {
		print(log_warning, "MQTT subscription failed: %s",
			  "mqtt", mosquitto_strerror(rc));
	}
}


/*
 * MQTT disconnect callback.
 * The mosquitto network loop handles reconnect attempts.
 */
void MeterMqtt::disconnect_callback(
	struct mosquitto *mosq,
	void *userdata,
	int result) {

	if (result != 0) {
		print(log_warning, "MQTT disconnected: %s",
			  "mqtt", mosquitto_strerror(result));
	} else {
		print(log_info, "MQTT disconnected", "mqtt");
	}
}


/*
 * Convert a complete numeric MQTT payload into a double.
 * Invalid values such as unknown, unavailable or JSON are ignored.
 */
bool MeterMqtt::parse_numeric_payload(
	const void *payload,
	int length,
	double &value) const {

	if (payload == NULL || length <= 0)
		return false;

	std::string text(
		static_cast<const char *>(payload),
		static_cast<size_t>(length)
	);

	const char *begin = text.c_str();

	while (*begin && std::isspace(static_cast<unsigned char>(*begin)))
		++begin;

	if (*begin == '\0')
		return false;

	errno = 0;
	char *end = NULL;

	double parsed = std::strtod(begin, &end);

	if (begin == end || errno == ERANGE || !std::isfinite(parsed))
		return false;

	while (*end && std::isspace(static_cast<unsigned char>(*end)))
		++end;

	// Reject trailing non-numeric characters
	if (*end != '\0')
		return false;

	value = parsed;
	return true;
}


/*
 * MQTT message callback.
 * Store the newest valid numeric value for each topic.
 */
/*
 * MQTT message callback.
 * Store the complete payload and receive timestamp.
 */
void MeterMqtt::message_callback(
    struct mosquitto *mosq,
    void *userdata,
    const struct mosquitto_message *msg) {

    MeterMqtt *meter = static_cast<MeterMqtt *>(userdata);

    if (msg == NULL || msg->topic == NULL || msg->payload == NULL)
        return;

    MqttReading reading;

    reading.payload.assign(
        static_cast<const char *>(msg->payload),
        msg->payloadlen
    );

    // Timestamp is the actual MQTT receive time
    gettimeofday(&reading.timestamp, NULL);

    {
        std::lock_guard<std::mutex> lock(meter->_mutex);

        // Keep the newest payload for each topic
        meter->_pending[msg->topic] = reading;
    }

    meter->_cv.notify_one();

	print(log_finest,
		  "MQTT received %s",
		  "mqtt",
		  msg->topic);
}

/*
 * Return pending MQTT values as normal vzlogger readings.
 *
 * Supports:
 * - Direct numeric MQTT payloads
 * - JSON objects
 * - Nested JSON objects
 * - JSON arrays
 *
 * Wait until at least one new reading is available.
 */
ssize_t MeterMqtt::read(std::vector<Reading> &rds, size_t n) {

    size_t count = 0;

    std::unique_lock<std::mutex> lock(_mutex);

    // Wait until at least one ready reading is available.
    while (_ready.empty()) {

        while (_pending.empty()) {

            _cv.wait_for(lock, std::chrono::seconds(1));

            lock.unlock();
            _safe_to_cancel();
            lock.lock();
        }

        // Process all pending MQTT messages.
        std::map<std::string, MqttReading>::iterator it =
            _pending.begin();

        while (it != _pending.end()) {

            const std::string topic = it->first;
            const MqttReading message = it->second;

            double value = 0.0;

            // Case 1: Direct numeric MQTT payload.
            if (parse_numeric_payload(
                    message.payload.c_str(),
                    static_cast<int>(message.payload.size()),
                    value)) {

                ReadyReading ready;
                ready.value = value;
                ready.timestamp = message.timestamp;
                ready.identifier = topic;

                _ready.push_back(ready);

                print(log_debug,
					  "%s = %.6f",
					  "mqtt",
					  topic.c_str(), value);
            }

            // Case 2: JSON payload.
            else {

                // Add whitespace so json-c can finish parsing
                // even if the original payload has no trailing newline.
                std::string jsonText = message.payload;
                jsonText.push_back(' ');

                json_tokener *tokener = json_tokener_new();

                json_object *root = json_tokener_parse_ex(
                    tokener,
                    jsonText.c_str(),
                    static_cast<int>(jsonText.size())
                );

                enum json_tokener_error error =
                    json_tokener_get_error(tokener);

                if (error == json_tokener_success && root != NULL) {

                    // Recursively extract all numeric JSON values.
                    std::function<void(json_object *, const std::string &)> flatten;

                    flatten = [&](json_object *obj,
                                  const std::string &path) {

                        if (obj == NULL)
                            return;

                        enum json_type type = json_object_get_type(obj);

                        // Numeric value.
                        if (type == json_type_int ||
                            type == json_type_double) {

                            ReadyReading ready;
                            ready.value = json_object_get_double(obj);
                            ready.timestamp = message.timestamp;
                            ready.identifier = topic + ":" + path;

                            _ready.push_back(ready);

							print(log_debug,
								  "%s = %.6f",
								  "mqtt",
								  ready.identifier.c_str(), ready.value);
                        }

                        // Nested object.
                        else if (type == json_type_object) {

                            json_object_object_foreach(obj, key, val) {

                                std::string childPath =
                                    path.empty()
                                    ? key
                                    : path + "." + key;

                                flatten(val, childPath);
                            }
                        }

                        // Array.
                        else if (type == json_type_array) {

                            size_t length =
                                json_object_array_length(obj);

                            for (size_t i = 0; i < length; ++i) {

                                json_object *element =
                                    json_object_array_get_idx(obj, i);

                                std::string childPath =
                                    path.empty()
                                    ? std::to_string(i)
                                    : path + "." + std::to_string(i);

                                flatten(element, childPath);
                            }
                        }

                        // Strings, booleans and null are ignored.
                    };

                    flatten(root, "");

                    json_object_put(root);
                }
                else {

                    print(log_debug,
                          "Ignoring invalid or non-numeric MQTT payload on %s", "mqtt", topic.c_str());
                }

                json_tokener_free(tokener);
            }

            it = _pending.erase(it);
        }
    }

    // Transfer ready readings to vzlogger.
    while (!_ready.empty() && count < n) {

        ReadyReading ready = _ready.front();
        _ready.pop_front();

        rds[count].value(ready.value);
        rds[count].time(ready.timestamp);

        ReadingIdentifier *rid(
            new StringIdentifier(ready.identifier)
        );

        rds[count].identifier(rid);

        ++count;
    }

    return static_cast<ssize_t>(count);
}