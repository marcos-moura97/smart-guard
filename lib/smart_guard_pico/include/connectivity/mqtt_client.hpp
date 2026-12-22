#pragma once
// MQTT client for the Raspberry Pi Pico 2 W (CYW43 + lwIP MQTT), encapsulating the lwIP client and its callbacks.
//
// Topics used with the HMI (see hmi/smart-guard/README.md):
//   /data    QoS 0  every PacketData (50 Hz stream), losing one only drops a point of the plots
//   /events  QoS 2  the same packet, only when free_fall or fall_detected changes (never lost)
//   /online  QoS 2, retained: "1" while connected, "0" as last will

#include "connectivity/send.hpp"
#include "connectivity/critical_events.hpp"
#include <data.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "lwip/apps/mqtt.h"

#if LWIP_ALTCP && LWIP_ALTCP_TLS
#include "mbedtls/ssl.h"
#endif

#ifndef MQTT_SERVER
#error Need to define MQTT_SERVER
#endif

#ifdef MQTT_CERT_INC
#include MQTT_CERT_INC
#endif
#ifndef MQTT_TOPIC_LEN
#define MQTT_TOPIC_LEN 100
#endif

#ifndef MQTT_KEEP_ALIVE_S
#define MQTT_KEEP_ALIVE_S 60
#endif

#ifndef MQTT_SUBSCRIBE_QOS
#define MQTT_SUBSCRIBE_QOS 1
#endif
#ifndef MQTT_PUBLISH_QOS
#define MQTT_PUBLISH_QOS 1
#endif
#ifndef MQTT_PUBLISH_RETAIN
#define MQTT_PUBLISH_RETAIN 0
#endif

#ifndef MQTT_DEVICE_NAME
#define MQTT_DEVICE_NAME "smartguard"
#endif

#ifndef MQTT_UNIQUE_TOPIC
#define MQTT_UNIQUE_TOPIC 0
#endif

// LWT
#define MQTT_WILL_TOPIC "/online"
#define MQTT_WILL_MSG   "0"
#define MQTT_WILL_QOS   2

// Topics read by the HMI
#define MQTT_DATA_TOPIC  "/data"
#define MQTT_DATA_QOS    0
#define MQTT_EVENT_TOPIC "/events"
#define MQTT_EVENT_QOS   2

#define MQTT_INCOMING_BUFFER_SIZE 300

class MqttClient final : public Send<PingData>, public Send<PacketData>
{
private:
    // Time between two connection attempts to the broker
    static constexpr std::uint32_t RECONNECT_INTERVAL_MS {3000};
    // Critical events waiting to be published (with QoS 2) while the broker is unreachable
    static constexpr std::size_t EVENT_QUEUE_LENGTH {16};
    static constexpr std::size_t EVENT_PAYLOAD_LEN {512};

    mqtt_client_t* _client;
    mqtt_connect_client_info_t _info;
    ip_addr_t _server_addr;
    volatile bool _connect_done;
    volatile bool _connected;
    volatile bool _connecting;
    bool _stop_client;
    bool _has_server_addr;
    std::uint32_t _last_attempt_ms;

    std::array<char, 64> _client_id;
    std::array<char, MQTT_TOPIC_LEN> _will_topic;
    std::array<char, MQTT_TOPIC_LEN> _topic;
    std::array<char, MQTT_INCOMING_BUFFER_SIZE> _data;

    // Detects the packets to publish on the event topic
    CriticalEvents _critical_events;
    // Ring buffer of event payloads not yet accepted by lwIP
    std::array<std::array<char, EVENT_PAYLOAD_LEN>, EVENT_QUEUE_LENGTH> _event_queue;
    std::size_t _event_head;
    std::size_t _event_count;

    // Statistics
    std::uint32_t _data_sent;
    std::uint32_t _data_dropped;
    std::uint32_t _events_sent;

public:
    MqttClient(void);
    ~MqttClient();

    // Set the authorization information used for the client to connect with the broker
    // this is used in "start_client" when doing the connection
    void setAuth(const char* user, const char* pass);
    // Resolve a hostname into an IP address and try to connect by using "start_client"
    // if the hostname resolvs immediately, it imediately calls the "start_client"
    // otherwise it waits and the "start_client" is called in the callback
    bool resolveAndConnect(const char* hostname);

    /**
    * Keeps the connection alive: reconnects to the broker after a disconnection (every few seconds),
    * and publishes the queued critical events. Call it from the main loop once the network is up.
    */
    void poll(void);

    // publishes a message to a specific topic, it checks if the client is still connected,
    // than handles topic and payload to be added to the "mqtt_publish" function
    bool publish(std::string_view topic,
                 std::string_view payload,
                 u8_t qos,
                 u8_t retain,
                 bool treat_as_basic_topic);

    /**
    * Publishes PacketData as JSON to "/data" (QoS 0), and also to "/events" (QoS 2) when free_fall or
    * fall_detected changed. Events are queued while the broker is unreachable.
    *
    * @param packet Packet data used by FallDetector
    * @returns True if the stream packet was handed to lwIP
    */
    virtual bool send(PacketData packet) override;
    
    /**
    * Publishes "helloworld" to the channel "/ping"
    *
    * @returns True if successful
    */
    virtual bool send(PingData) override;

    /** 
    * Start the subscription of a topic, we will use it when receiving info
    * from the broker / GUI
    */
    bool subscribe(std::string_view topic,
                   u8_t qos = MQTT_SUBSCRIBE_QOS);

    
    bool waitUntilConnected(uint32_t timeout_ms) const;
    bool isConnected(void) const;
    void stop();

    std::uint32_t dataSent(void) const { return this->_data_sent; }
    std::uint32_t dataDropped(void) const { return this->_data_dropped; }
    std::uint32_t eventsSent(void) const { return this->_events_sent; }
    std::size_t eventsPending(void) const { return this->_event_count; }

private:
    /**
    * Callback for connection with broker (every data we send)
    *
    * @param arg Pointer to `MqttClient` (unchecked)
    * @param err Error code corresponding to `err_enum_t` in <lwip/err.h>
    */
    static void s_pub_request_cb(void* arg, err_t err);
    
    /**
    * Callback for connection from the broker (every data we receive)
    *
    * @param arg Pointer to MqttClient (unchecked)
    * @param err Error code corresponding to `err_enum_t` in <lwip/err.h>
    */
    static void s_sub_request_cb(void* arg, err_t err);
    
    /**
    * Callback for resolved hostname, it checks if the IP is valid
    * and call "start_client"
    *
    * @param arg Pointer to MqttClient (unchecked)
    */
    static void s_dns_found(const char* hostname, const ip_addr_t* ipaddr, void* arg); 
    
    /**
    * Callback for connection attempt
    *
    * @param arg Pointer to MqttClient (unchecked)
    */
    static void s_connection_cb(mqtt_client_t* client, void* arg, mqtt_connection_status_t status);
    
    /**
    * Callback for handle when we publish data
    *
    * @param arg Pointer to MqttClient (unchecked)
    */
    static void s_incoming_publish_cb(void* arg, const char* topic, u32_t tot_len);
    
    /**
    * Callback for handle every fragment of payload that arrives
    *
    * @param arg Pointer to MqttClient (unchecked)
    */
    static void s_incoming_data_cb(void* arg, const u8_t* data, u16_t len, u8_t flags);

    void handle_dns_found(const ip_addr_t* ipaddr);
    void handle_connection_status(mqtt_connection_status_t status);
    void handle_incoming_publish(const char* topic);
    void handle_incoming_data(const u8_t* data, u16_t len);

    void start_client();

    void queue_event(const std::string& payload);
    void flush_events(void);

    void build_full_topic(std::string_view name,
                          std::array<char, MQTT_TOPIC_LEN>& out) const;
};
