#include "connectivity/mqtt_client.hpp"
#include "data.hpp"
#include <lwip/apps/mqtt.h>
#include <lwip/dns.h>
#include <lwip/netif.h>
#include <pico/cyw43_arch.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <pico/unique_id.h>
#include <tuple>

namespace
{
    std::uint32_t now_ms(void)
    {
        return to_ms_since_boot(get_absolute_time());
    }

    const char* connection_status_name(mqtt_connection_status_t status)
    {
        switch(status)
        {
            case MQTT_CONNECT_ACCEPTED:                 return "accepted";
            case MQTT_CONNECT_REFUSED_PROTOCOL_VERSION: return "refused: protocol version";
            case MQTT_CONNECT_REFUSED_IDENTIFIER:       return "refused: client identifier";
            case MQTT_CONNECT_REFUSED_SERVER:           return "refused: server unavailable";
            case MQTT_CONNECT_REFUSED_USERNAME_PASS:    return "refused: bad username or password";
            case MQTT_CONNECT_REFUSED_NOT_AUTHORIZED_:  return "refused: not authorized";
            case MQTT_CONNECT_DISCONNECTED:             return "disconnected";
            case MQTT_CONNECT_TIMEOUT:                  return "timeout";
            default:                                    return "unknown";
        }
    }
}

MqttClient::MqttClient(void):
    _client(nullptr),
    _info{},
    _server_addr{},
    _connect_done(false),
    _connected(false),
    _connecting(false),
    _stop_client(false),
    _has_server_addr(false),
    _last_attempt_ms(0),
    _client_id{},
    _will_topic{},
    _topic{},
    _data{},
    _critical_events(),
    _event_queue{},
    _event_head(0),
    _event_count(0),
    _data_sent(0),
    _data_dropped(0),
    _events_sent(0)
{
    // Build a unique client_id from Pico's unique ID
    pico_unique_board_id_t bid;
    pico_get_unique_board_id(&bid);
    std::snprintf(
        this->_client_id.data(),
        this->_client_id.size(),
        "%s-%02x%02x%02x%02x%02x%02x%02x%02x",
        MQTT_DEVICE_NAME,
        bid.id[0], bid.id[1], bid.id[2], bid.id[3],
        bid.id[4], bid.id[5], bid.id[6], bid.id[7]
    );

    this->_info.client_id  = this->_client_id.data();
    this->_info.keep_alive = MQTT_KEEP_ALIVE_S;
    this->_info.client_user = nullptr;
    this->_info.client_pass = nullptr;

    this->build_full_topic(MQTT_WILL_TOPIC, this->_will_topic);
    this->_info.will_topic   = this->_will_topic.data();
    this->_info.will_msg     = MQTT_WILL_MSG;
    this->_info.will_msg_len = static_cast<u8_t>(std::strlen(MQTT_WILL_MSG));
    this->_info.will_qos     = MQTT_WILL_QOS;
    this->_info.will_retain  = 1;
}

MqttClient::~MqttClient() {
    this->stop();
}

void MqttClient::setAuth(const char* user, const char* pass) {
    // An empty user name means anonymous
    this->_info.client_user = (user && user[0] != '\0') ? user : nullptr;
    this->_info.client_pass = (pass && pass[0] != '\0') ? pass : nullptr;
}

bool MqttClient::resolveAndConnect(const char* hostname) {
    this->_stop_client = false;

    // An IP address needs no DNS lookup
    if(ipaddr_aton(hostname, &this->_server_addr))
    {
        this->_has_server_addr = true;
        this->start_client();
        return true;
    }

    std::printf("MQTT: resolving '%s' (DNS server %s)...\n", hostname, ipaddr_ntoa(dns_getserver(0)));
    
    cyw43_arch_lwip_begin();
    err_t err = dns_gethostbyname(hostname,
                                &this->_server_addr,
                                &MqttClient::s_dns_found,
                                this);
    cyw43_arch_lwip_end();
    
    if(err == ERR_OK)
    {
        // IP available immediately
        this->_has_server_addr = true;
        this->start_client();
        return true;
    }
    else if(err == ERR_INPROGRESS)
    {
        // Will complete in s_dns_found
        return true;
    }
    std::printf("MQTT: dns_gethostbyname failed: %d\n", err);
    return false;
}

void MqttClient::poll(void)
{
    if(this->_stop_client || !this->_has_server_addr)
    {
        return;
    }

    if(this->_connected)
    {
        this->flush_events();
        return;
    }

    if(!this->_connecting && now_ms() - this->_last_attempt_ms >= RECONNECT_INTERVAL_MS)
    {
        this->start_client();
    }
}

bool MqttClient::send(PingData)
{
    return this->publish("/ping", "helloworld", 0, MQTT_PUBLISH_RETAIN, /*treat_as_basic_topic=*/true);
}


bool MqttClient::publish(std::string_view topic,
                         std::string_view payload,
                         u8_t qos,
                         u8_t retain,
                         bool treat_as_basic_topic)
{
    if(!this->_client)
    {
        return false;
    }
    cyw43_arch_lwip_begin();
    bool ok = mqtt_client_is_connected(this->_client);
    cyw43_arch_lwip_end();
    if(!ok)
    {
        return false;
    }

    // `treat_as_basic_topic`: prefix the device id when MQTT_UNIQUE_TOPIC is enabled. Either way the topic is
    // copied, since mqtt_publish needs a null-terminated string.
    std::array<char, MQTT_TOPIC_LEN> full_topic {};
    if (treat_as_basic_topic) {
        this->build_full_topic(topic, full_topic);
    } else {
        std::snprintf(full_topic.data(), full_topic.size(), "%.*s", static_cast<int>(topic.size()), topic.data());
    }

    cyw43_arch_lwip_begin();
    err_t err = mqtt_publish(this->_client,
                             full_topic.data(),
                             payload.data(),
                             static_cast<u16_t>(payload.size()),
                             qos,
                             retain,
                             &MqttClient::s_pub_request_cb,
                             this);
    cyw43_arch_lwip_end();

    if (err != ERR_OK) {
        // ERR_MEM: output buffer full (the link is slower than the stream), the packet is dropped
        if(err != ERR_MEM)
        {
            std::printf("mqtt_publish failed: %d\n", err);
        }
        return false;
    }

    return true;
}

bool MqttClient::send(PacketData packet)
{
    const std::string json {packet.format_json()};

    // A change of a critical flag must reach the HMI even if stream packets are lost
    if(this->_critical_events.changed(packet))
    {
        this->queue_event(json);
    }

    const bool ok {this->publish(
        MQTT_DATA_TOPIC,
        json,
        MQTT_DATA_QOS,
        MQTT_PUBLISH_RETAIN,
        true
    )};
    if(ok)
    {
        ++this->_data_sent;
    }
    else
    {
        ++this->_data_dropped;
    }

    this->flush_events();
    return ok;
}

void MqttClient::queue_event(const std::string& payload)
{
    if(this->_event_count == EVENT_QUEUE_LENGTH)
    {
        // Full: drop the oldest event, the newest state matters most
        this->_event_head = (this->_event_head + 1) % EVENT_QUEUE_LENGTH;
        --this->_event_count;
    }
    const std::size_t index {(this->_event_head + this->_event_count) % EVENT_QUEUE_LENGTH};
    std::array<char, EVENT_PAYLOAD_LEN>& slot {this->_event_queue[index]};
    const std::size_t length {std::min(payload.size(), slot.size() - 1)};
    std::memcpy(slot.data(), payload.data(), length);
    slot[length] = '\0';
    ++this->_event_count;
}

void MqttClient::flush_events(void)
{
    while(this->_event_count > 0)
    {
        const char* payload {this->_event_queue[this->_event_head].data()};
        if(!this->publish(MQTT_EVENT_TOPIC, payload, MQTT_EVENT_QOS, 0, true))
        {
            // Not connected or lwIP busy: retried on the next call
            return;
        }
        ++this->_events_sent;
        std::printf("MQTT: event published on %s (QoS %d)\n", MQTT_EVENT_TOPIC, MQTT_EVENT_QOS);
        this->_event_head = (this->_event_head + 1) % EVENT_QUEUE_LENGTH;
        --this->_event_count;
    }
}

bool MqttClient::subscribe(std::string_view name, u8_t qos)
{
    if(!this->_client)
    {
        return false;
    }
    cyw43_arch_lwip_begin();
    if (!mqtt_client_is_connected(this->_client))
    {
        cyw43_arch_lwip_end();
        return false;
    }
    cyw43_arch_lwip_end();

    std::array<char, MQTT_TOPIC_LEN> full_topic;
    this->build_full_topic(name, full_topic);

    cyw43_arch_lwip_begin();
    err_t err = mqtt_subscribe(this->_client,
                               full_topic.data(),
                               qos,
                               &MqttClient::s_sub_request_cb,
                               this);
    cyw43_arch_lwip_end();

    if (err != ERR_OK) {
        std::printf("mqtt_subscribe failed: %d\n", err);
        return false;
    }

    return true;
}
bool MqttClient::waitUntilConnected(uint32_t timeout_ms) const
{
    absolute_time_t until = make_timeout_time_ms(timeout_ms);
    while(!this->_connect_done)
    {
        if(absolute_time_diff_us(get_absolute_time(), until) <= 0)
        {
            return false;
        }
        sleep_ms(10);
    }
    return true;
}

bool MqttClient::isConnected(void) const
{
    return this->_connected;
}

void MqttClient::stop()
{
    if(this->_client)
    {
        cyw43_arch_lwip_begin();
        if(mqtt_client_is_connected(this->_client))
        {
            mqtt_disconnect(this->_client);
        }
        cyw43_arch_lwip_end();
        this->_client = nullptr;
    }
    this->_connected = false;
    this->_connecting = false;
    this->_stop_client = true;
}

void MqttClient::s_pub_request_cb(void* arg, err_t err)
{
    std::ignore = arg;

    if(err != ERR_OK && err != ERR_TIMEOUT)
    {
        std::printf("pub_request_cb failed %d\n", err);
    }
}

void MqttClient::s_sub_request_cb(void* arg, err_t err)
{
    std::ignore = arg;

    if(err != ERR_OK)
    {
        std::printf("sub_request_cb failed %d\n", err);
    }
}

void MqttClient::s_dns_found(const char* hostname, const ip_addr_t* ipaddr, void* arg)
{
    std::ignore = hostname;
    auto* self = static_cast<MqttClient*>(arg);
    self->handle_dns_found(ipaddr);
}

void MqttClient::s_connection_cb(mqtt_client_t* client, void* arg, mqtt_connection_status_t status) {
    std::ignore = client;
    auto* self = static_cast<MqttClient*>(arg);
    self->handle_connection_status(status);
}

void MqttClient::s_incoming_publish_cb(void* arg, const char* topic, u32_t tot_len) {
    std::ignore = tot_len;
    auto* self = static_cast<MqttClient*>(arg);
    self->handle_incoming_publish(topic);
}

void MqttClient::s_incoming_data_cb(void* arg, const u8_t* data, u16_t len, u8_t flags) {
    std::ignore = flags;
    auto* self = static_cast<MqttClient*>(arg);
    self->handle_incoming_data(data, len);
}

void MqttClient::handle_dns_found(const ip_addr_t* ipaddr)
{
    if(!ipaddr)
    {
        std::printf("MQTT: DNS request failed\n");
        return;
    }

    this->_server_addr = *ipaddr;
    this->_has_server_addr = true;
    this->start_client();
}

void MqttClient::handle_connection_status(mqtt_connection_status_t status)
{
    // Runs in the lwIP context (lock already held)
    this->_connecting = false;
    if(status == MQTT_CONNECT_ACCEPTED)
    {
        this->_connect_done = true;
        this->_connected = true;

        // Announce that the device is online (the broker publishes the will "0" if the device disappears)
        if (this->_info.will_topic) {
            mqtt_publish(this->_client,
                            this->_info.will_topic,
                            "1", 1, MQTT_WILL_QOS, /*retain=*/1,
                            &MqttClient::s_pub_request_cb, this);
        }
        // The HMI must learn the current state of the critical flags again
        this->_critical_events.reset();
        std::printf("MQTT: connected to %s as %s\n", ipaddr_ntoa(&this->_server_addr), this->_client_id.data());
        return;
    }

    if(this->_connected)
    {
        std::printf("MQTT: connection lost (%s), reconnecting...\n", connection_status_name(status));
    }
    else
    {
        std::printf("MQTT: could not connect to %s:%d (%s), retrying in %lu s\n",
            ipaddr_ntoa(&this->_server_addr), MQTT_PORT_, connection_status_name(status),
            static_cast<unsigned long>(RECONNECT_INTERVAL_MS / 1000));
    }
    this->_connected = false;
}

void MqttClient::handle_incoming_publish(const char* topic)
{
    std::snprintf(
        this->_topic.data(),
        this->_topic.size(),
        "%s",
        topic
    );
}

void MqttClient::handle_incoming_data(const u8_t* data, u16_t len)
{
    // NOTE: this might need documentation, the MQTT_UNIQUE_TOPIC thing
#if MQTT_UNIQUE_TOPIC
    const char* basic_topic = this->_topic.data() + std::strlen(this->_client_id.data()) + 1;
#else
    const char* basic_topic = this->_topic.data();
#endif

    std::size_t copy_len = std::min<std::size_t>(len, this->_data.size() - 1);

    std::memcpy(this->_data.data(), data, copy_len);
    this->_data[copy_len] = '\0';

    std::printf(
        "Topic: %s, Message: %s\n",
        this->_topic.data(),
        this->_data.data()
    );

    if(std::strcmp(basic_topic, "/ping") == 0)
    {
        char buf[16];
        std::snprintf(
            buf,
            sizeof(buf),
            "%lu",
            static_cast<unsigned long>(to_ms_since_boot(get_absolute_time()) / 1000)
        );

        this->publish(
            "/uptime",
            buf,
            MQTT_PUBLISH_QOS,
            MQTT_PUBLISH_RETAIN,
            true
        );
    }
}

void MqttClient::start_client()
{
#if LWIP_ALTCP && LWIP_ALTCP_TLS
    const int port = MQTT_TLS_PORT;
#else
    const int port = MQTT_PORT_;
#endif
    this->_last_attempt_ms = now_ms();

    cyw43_arch_lwip_begin();
    if(!this->_client)
    {
        this->_client = mqtt_client_new();
    }
    cyw43_arch_lwip_end();
    
    if(!this->_client)
    {
        std::printf("MQTT client instance creation error\n");
        return;
    }

    // ipaddr_ntoa uses a static buffer, so one address per printf
    std::printf("MQTT: connecting to %s:%d", ipaddr_ntoa(&this->_server_addr), port);
    std::printf(" from %s...\n", netif_default ? ipaddr_ntoa(&netif_default->ip_addr) : "?");

    this->_connecting = true;
    cyw43_arch_lwip_begin();
    err_t err = mqtt_client_connect(
        this->_client,
        &this->_server_addr,
        static_cast<u16_t>(port),
        &MqttClient::s_connection_cb,
        this,
        &this->_info
    );
                                    
    if(err != ERR_OK)
    {
        this->_connecting = false;
        std::printf("MQTT: broker connection error %d\n", err);
    }
    else
    {
#if LWIP_ALTCP && LWIP_ALTCP_TLS
        if(this->_client->conn)
        {
            mbedtls_ssl_set_hostname(altcp_tls_context(this->_client->conn), MQTT_SERVER);
        }
#endif
        // mqtt_client_connect clears the callbacks, so they are set after every connection attempt
        mqtt_set_inpub_callback(
            this->_client,
            &MqttClient::s_incoming_publish_cb,
            &MqttClient::s_incoming_data_cb,
            this);
    }
    cyw43_arch_lwip_end();
}

void MqttClient::build_full_topic(std::string_view name,
                                  std::array<char, MQTT_TOPIC_LEN>& out) const
{
#if MQTT_UNIQUE_TOPIC
    std::snprintf(out.data(),
                  out.size(),
                  "/%s%.*s",
                  this->_client_id.data(),
                  static_cast<int>(name.size()),
                  name.data());
#else
    std::snprintf(out.data(),
                  out.size(),
                  "%.*s",
                  static_cast<int>(name.size()),
                  name.data());
#endif

    out.back() = '\0';
}
