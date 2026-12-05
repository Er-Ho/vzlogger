/**
 * Native MQTT input protocol
 *
 * @package vzlogger
 * @copyright Copyright (c) 2011 - 2026 The volkszaehler.org project
 * @license http://www.gnu.org/licenses/gpl.txt GNU Public License
 */

#ifndef VZ_PROTOCOLS_METER_MQTT_HPP
#define VZ_PROTOCOLS_METER_MQTT_HPP

#include <map>
#include <mutex>
#include <string>
#include <deque>
#include <condition_variable>
#include <sys/time.h>

#include <protocols/Protocol.hpp>

struct mosquitto;
struct mosquitto_message;

class MeterMqtt : public vz::protocol::Protocol {

  public:
    MeterMqtt(std::list<Option> options);
    virtual ~MeterMqtt();

    int open();
    int close();
    ssize_t read(std::vector<Reading> &rds, size_t n);

  private:

    struct MqttReading {
        std::string payload;
        struct timeval timestamp;
    };

    struct ReadyReading {
        double value;
        struct timeval timestamp;
        std::string identifier;
    };

    bool _libAcquired;
    std::condition_variable _cv;
    std::mutex _mutex;

    std::map<std::string, MqttReading> _pending;
    std::deque<ReadyReading> _ready;

    static void connect_callback(
        struct mosquitto *mosq,
        void *userdata,
        int result
    );

    static void disconnect_callback(
        struct mosquitto *mosq,
        void *userdata,
        int result
    );

    static void message_callback(
        struct mosquitto *mosq,
        void *userdata,
        const struct mosquitto_message *msg
    );

    bool parse_numeric_payload(
        const void *payload,
        int length,
        double &value
    ) const;

    std::string _host;
    std::string _subscription;
    std::string _user;
    std::string _pass;
    std::string _clientId;

    int _port;
    int _keepalive;

    struct mosquitto *_client;
    bool _loopStarted;
};

#endif /* VZ_PROTOCOLS_METER_MQTT_HPP */
