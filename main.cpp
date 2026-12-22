#include "connectivity/critical_events.hpp"
#include "connectivity/send.hpp"
#include "data.hpp"
#include "device/gpio.hpp"
#include "device/i2c.hpp"
#include "device/output.hpp"
#include "process/fall_detector.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <device/imu/mpu6050.hpp>
#include <device/timer.hpp>
#include <memory>
#include <string>
#include <pico/stdlib.h>
#include <pico/time.h>
#include <hardware/i2c.h>

#ifdef PICO_BOARD_PICO2_W
#include "connectivity/wifi_wrapper.hpp"
#include "connectivity/mqtt_client.hpp"
#include <pico/cyw43_arch.h>
#endif

namespace
{
    /// Fall detector period (50 Hz, the rate the algorithm and its thresholds were designed for)
    constexpr std::chrono::milliseconds DETECTOR_PERIOD {20};

    /// Emergency LED: drives the pin of the PCB and, if enabled, the pin of the earlier perfboard prototype
    class EmergencyLed final : public Output<bool>
    {
    private:
        GpioEmergencyLed _led {false};
#if SMARTGUARD_LEGACY_LED_PIN >= 0 && SMARTGUARD_LEGACY_LED_PIN != SMARTGUARD_LED_PIN
        GpioOut<SMARTGUARD_LEGACY_LED_PIN> _legacy_led {false};
#endif

    public:
        virtual void write(bool on) override
        {
            this->_led.write(on);
#if SMARTGUARD_LEGACY_LED_PIN >= 0 && SMARTGUARD_LEGACY_LED_PIN != SMARTGUARD_LED_PIN
            this->_legacy_led.write(on);
#endif
        }
    };

    std::uint32_t now_ms(void)
    {
        return to_ms_since_boot(get_absolute_time());
    }

    class SensorGuard final : public process::Process
    {
    private:
        static constexpr duration_t RETRY_INTERVAL {std::chrono::seconds(1)};

        process::FallDetector _detector;
        Mpu6050* _imu;
        duration_t _since_retry {duration_t::zero()};
        bool _was_ok;

    public:
        SensorGuard(process::FallDetector detector, Mpu6050* imu):
            _detector(std::move(detector)),
            _imu(imu),
            _was_ok(imu->is_ok())
        {

        }

        virtual process::Update update(duration_t dt) override
        {
            if(!this->_imu->is_ok())
            {
                this->_since_retry += dt;
                if(this->_since_retry < RETRY_INTERVAL || !this->_imu->recover())
                {
                    if(this->_since_retry >= RETRY_INTERVAL)
                    {
                        this->_since_retry = duration_t::zero();
                    }
                    return process::Update::pending;
                }
                std::printf("MPU-6050: found at 0x%02x, fall detector running\n", this->_imu->address());
                this->_since_retry = duration_t::zero();
                this->_was_ok = true;
            }

            const process::Update result {this->_detector.update(dt)};
            if(this->_was_ok && !this->_imu->is_ok())
            {
                std::printf("MPU-6050: not responding, fall detector paused\n");
                this->_was_ok = false;
            }
            return result;
        }
    };

    /// Open-drain emulation for the bit-banged probe: low = driven low, high = released to the pull-up
    uint od_delay_us {10};

    void od_write(uint pin, bool high)
    {
        gpio_set_dir(pin, high ? GPIO_IN : GPIO_OUT);
        sleep_us(od_delay_us);
    }

    /// Sends a START, the address byte (write) and checks the ACK bit, then a STOP
    bool bitbang_probe(uint sda, uint scl, std::uint8_t addr)
    {
        for(const uint pin : {sda, scl})
        {
            gpio_init(pin);
            gpio_put(pin, false);
            gpio_set_dir(pin, GPIO_IN);
            gpio_pull_up(pin);
        }
        sleep_us(5 * od_delay_us);
        bool ack {false};
        if(gpio_get(sda) && gpio_get(scl))
        {
            od_write(sda, false);  // START
            od_write(scl, false);
            const std::uint8_t byte {static_cast<std::uint8_t>(addr << 1)};
            for(int bit {7}; bit >= 0; --bit)
            {
                od_write(sda, (byte >> bit) & 1);
                od_write(scl, true);
                od_write(scl, false);
            }
            od_write(sda, true);   // release SDA for the ACK
            od_write(scl, true);
            ack = !gpio_get(sda);
            od_write(scl, false);
            od_write(sda, false);  // STOP
            od_write(scl, true);
            od_write(sda, true);
        }
        for(const uint pin : {sda, scl})
        {
            gpio_disable_pulls(pin);
            gpio_init(pin);
        }
        return ack;
    }

    void scan_all_i2c_pins(void)
    {
        static constexpr std::array<std::array<uint, 2>, 12> PAIRS {{
            {0, 1}, {2, 3}, {4, 5}, {6, 7}, {8, 9}, {10, 11},
            {12, 13}, {14, 15}, {16, 17}, {18, 19}, {20, 21}, {26, 27}
        }};
        std::printf("I2C scan of all pin pairs:\n");
        for(const auto& [sda, scl] : PAIRS)
        {
            i2c_inst_t* inst {(sda / 2) % 2 == 0 ? i2c0 : i2c1};
            i2c_init(inst, 100 * 1000);
            gpio_set_function(sda, GPIO_FUNC_I2C);
            gpio_set_function(scl, GPIO_FUNC_I2C);
            gpio_pull_up(sda);
            gpio_pull_up(scl);
            sleep_ms(2);

            int found {0};
            int timeouts {0};
            for(std::uint8_t addr {0x08}; addr < 0x78; ++addr)
            {
                std::uint8_t byte {0};
                const int rc {i2c_read_timeout_us(inst, addr, &byte, 1, false, 2000)};
                if(rc == PICO_ERROR_TIMEOUT)
                {
                    ++timeouts;
                }
                if(rc >= 0)
                {
                    if(found == 0)
                    {
                        std::printf("  I2C%d SDA=GP%u SCL=GP%u:", inst == i2c0 ? 0 : 1, sda, scl);
                    }
                    std::printf(" 0x%02x", addr);
                    ++found;
                }
            }
            if(found)
            {
                std::printf("\n");
            }
            if(timeouts)
            {
                // A line held low (short, unpowered device, SDA/SCL swapped...) makes every transfer time out
                std::printf("  I2C%d SDA=GP%u SCL=GP%u: bus stuck (%d timeouts)\n", inst == i2c0 ? 0 : 1, sda, scl, timeouts);
            }

            i2c_deinit(inst);
            gpio_disable_pulls(sda);
            gpio_disable_pulls(scl);
            gpio_init(sda);
            gpio_init(scl);
        }
        std::printf("I2C scan done\n");

        std::array<uint, 29> pulled_up {};
        std::size_t pulled_up_count {0};
        std::printf("Pins with an external pull-up:");
        for(uint pin {0}; pin <= 28; ++pin)
        {
            if(pin >= 23 && pin <= 25)
            {
                continue;
            }
            gpio_init(pin);
            gpio_disable_pulls(pin);
            gpio_put(pin, false);
            gpio_set_dir(pin, GPIO_OUT);
            sleep_us(20);
            gpio_set_dir(pin, GPIO_IN);
            sleep_us(20);
            if(gpio_get(pin))
            {
                std::printf(" GP%u", pin);
                pulled_up[pulled_up_count++] = pin;
            }
        }
        std::printf("\n");

        // Same check the other way round: drive high, release, read. A pin that falls low has an external load to
        // ground (a short, or an unpowered chip whose protection diodes pull the line down).
        std::printf("Pins with an external pull-down or load:");
        for(uint pin {0}; pin <= 28; ++pin)
        {
            if(pin >= 23 && pin <= 25)
            {
                continue;
            }
            gpio_init(pin);
            gpio_disable_pulls(pin);
            gpio_put(pin, true);
            gpio_set_dir(pin, GPIO_OUT);
            sleep_us(20);
            gpio_set_dir(pin, GPIO_IN);
            sleep_us(20);
            const bool fast {!gpio_get(pin)};
            gpio_pull_up(pin);
            sleep_us(200);
            const bool against_pull_up {!gpio_get(pin)};
            gpio_disable_pulls(pin);
            if(fast || against_pull_up)
            {
                std::printf(" GP%u%s", pin, against_pull_up ? "(strong)" : "(weak)");
            }
        }
        std::printf("\n");

        // Rise time through the internal pull-up (~50 kOhm): a bare pin rises in about a microsecond, a pin with a
        // wire attached takes longer (the wire's capacitance), which shows where cables are connected
        std::array<uint, 29> slow_pins {};
        std::size_t slow_count {0};
        std::int64_t max_rise_us {0};
        std::printf("Rise time with internal pull-up (pins slower than 3 us):");
        for(uint pin {0}; pin <= 28; ++pin)
        {
            if(pin >= 23 && pin <= 25)
            {
                continue;
            }
            gpio_init(pin);
            gpio_put(pin, false);
            gpio_set_dir(pin, GPIO_OUT);
            sleep_us(20);
            gpio_pull_up(pin);
            const absolute_time_t start {get_absolute_time()};
            gpio_set_dir(pin, GPIO_IN);
            while(!gpio_get(pin) && absolute_time_diff_us(start, get_absolute_time()) < 1000)
            {
            }
            const std::int64_t rise_us {absolute_time_diff_us(start, get_absolute_time())};
            gpio_disable_pulls(pin);
            if(rise_us > 3)
            {
                std::printf(" GP%u=%s%lldus", pin, rise_us >= 1000 ? ">" : "", static_cast<long long>(rise_us));
                slow_pins[slow_count++] = pin;
                max_rise_us = std::max<std::int64_t>(max_rise_us, rise_us);
            }
        }
        std::printf("\n");

        // Long-time behaviour of the suspicious pins: an unpowered breakout board connects its SDA/SCL pull-up
        // resistors to an unpowered supply rail with large capacitors, a slow RC load (milliseconds)
        for(const uint pin : {14u, 15u, 20u, 21u})
        {
            gpio_init(pin);
            gpio_disable_pulls(pin);
            gpio_put(pin, false);
            gpio_set_dir(pin, GPIO_OUT);
            sleep_ms(100);
            gpio_pull_up(pin);
            const absolute_time_t start {get_absolute_time()};
            gpio_set_dir(pin, GPIO_IN);
            while(!gpio_get(pin) && absolute_time_diff_us(start, get_absolute_time()) < 2000 * 1000)
            {
            }
            const std::int64_t rise_us {absolute_time_diff_us(start, get_absolute_time())};
            gpio_disable_pulls(pin);
            // Held high for 100 ms, then released without pulls: does it keep its level?
            gpio_put(pin, true);
            gpio_set_dir(pin, GPIO_OUT);
            sleep_ms(100);
            gpio_set_dir(pin, GPIO_IN);
            std::array<int, 3> after_high {};
            for(std::size_t i {0}; i < 3; ++i)
            {
                sleep_ms(i == 0 ? 1 : (i == 1 ? 9 : 90));
                after_high[i] = gpio_get(pin);
            }
            gpio_put(pin, false);
            gpio_set_dir(pin, GPIO_OUT);
            sleep_ms(100);
            gpio_set_dir(pin, GPIO_IN);
            std::array<int, 3> after_low {};
            for(std::size_t i {0}; i < 3; ++i)
            {
                sleep_ms(i == 0 ? 1 : (i == 1 ? 9 : 90));
                after_low[i] = gpio_get(pin);
            }
            std::printf("GP%u: rise with pull-up %lld us%s; floating after high: %d%d%d, after low: %d%d%d (1/10/100 ms)\n",
                pin, static_cast<long long>(rise_us), rise_us >= 2000 * 1000 ? " (never)" : "",
                after_high[0], after_high[1], after_high[2], after_low[0], after_low[1], after_low[2]);
        }

        // Bit-banged probe of the MPU-6050 addresses on every pin pair, in both orientations (catches SDA/SCL swapped)
        std::printf("Bit-banged probe for 0x68/0x69:");
        int hits {0};
        static constexpr std::array<uint, 25> PINS {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,26,27};
        for(const uint sda : PINS)
        {
            for(const uint scl : PINS)
            {
                if(sda == scl || (sda > scl ? sda - scl : scl - sda) > 1)
                {
                    continue;  // adjacent pins only, like a 4-pin connector
                }
                // A slow (long cable) or loaded SDA line reads low at every address: only count an answer that a
                // non-existent address doesn't give
                if(bitbang_probe(sda, scl, 0x0A))
                {
                    continue;
                }
                for(const std::uint8_t addr : {std::uint8_t{0x68}, std::uint8_t{0x69}})
                {
                    if(bitbang_probe(sda, scl, addr))
                    {
                        std::printf(" [SDA=GP%u SCL=GP%u addr 0x%02x]", sda, scl, addr);
                        ++hits;
                    }
                }
            }
        }
        std::printf(hits ? "\n" : " no answer\n");

        // Slow probe for a sensor without pull-up resistors on long wires: the internal pull-ups are too weak
        // for 100 kHz, so each pin with a wire is paired with every other pin, at a pace set by the rise time
        for(std::size_t i {0}; i < pulled_up_count; ++i)
        {
            if(std::find(slow_pins.begin(), slow_pins.begin() + slow_count, pulled_up[i]) == slow_pins.begin() + slow_count)
            {
                slow_pins[slow_count++] = pulled_up[i];
            }
        }
        max_rise_us = std::max<std::int64_t>(max_rise_us, 4);
        if(slow_count > 0)
        {
            od_delay_us = static_cast<uint>(std::min<std::int64_t>(std::max<std::int64_t>(5 * max_rise_us, 20), 2000));
            std::printf("Slow probe (%u us per step) of the wired / pulled-up pins with every other pin:", od_delay_us);
            int slow_hits {0};
            for(std::size_t i {0}; i < slow_count; ++i)
            {
                for(const uint other : PINS)
                {
                    if(other == slow_pins[i])
                    {
                        continue;
                    }
                    for(const auto& [sda, scl] : {std::array<uint, 2>{slow_pins[i], other}, std::array<uint, 2>{other, slow_pins[i]}})
                    {
                        if(bitbang_probe(sda, scl, 0x0A))
                        {
                            continue;
                        }
                        for(const std::uint8_t addr : {std::uint8_t{0x68}, std::uint8_t{0x69}})
                        {
                            if(bitbang_probe(sda, scl, addr))
                            {
                                std::printf(" [SDA=GP%u SCL=GP%u addr 0x%02x]", sda, scl, addr);
                                ++slow_hits;
                            }
                        }
                    }
                }
            }
            std::printf(slow_hits ? "\n" : " no answer\n");
            od_delay_us = 10;
        }
    }

    bool imu_on_default_bus(void)
    {
        {
            Mpu6050::i2c_t bus;
            if(!bus.recover_bus())
            {
                std::printf("I2C: SDA=GP%d/SCL=GP%d still held low after bus recovery (short or unpowered device?)\n",
                    PICO_DEFAULT_I2C_SDA_PIN, PICO_DEFAULT_I2C_SCL_PIN);
            }
            i2c_deinit(i2c_default);
        }

        i2c_init(i2c_default, Mpu6050::BAUD_RATE);
        gpio_set_function(PICO_DEFAULT_I2C_SDA_PIN, GPIO_FUNC_I2C);
        gpio_set_function(PICO_DEFAULT_I2C_SCL_PIN, GPIO_FUNC_I2C);
        gpio_pull_up(PICO_DEFAULT_I2C_SDA_PIN);
        gpio_pull_up(PICO_DEFAULT_I2C_SCL_PIN);
        sleep_ms(2);
        auto acks {[](std::uint8_t addr) {
            std::uint8_t byte {0};
            return i2c_read_timeout_us(i2c_default, addr, &byte, 1, false, 2000) >= 0;
        }};
        const bool ack_68 {acks(Mpu6050::DEFAULT_SLAVE_ADDRESS)};
        const bool ack_69 {acks(Mpu6050::ALTERNATE_SLAVE_ADDRESS)};
        // A line held low makes every address look acknowledged: a non-existent address must not answer
        const bool ack_bogus {acks(0x0A)};
        std::printf("I2C probe SDA=GP%d SCL=GP%d: 0x68 %s, 0x69 %s, 0x0a (none) %s; lines SDA=%d SCL=%d\n",
            PICO_DEFAULT_I2C_SDA_PIN, PICO_DEFAULT_I2C_SCL_PIN,
            ack_68 ? "ACK" : "-", ack_69 ? "ACK" : "-", ack_bogus ? "ACK (line stuck!)" : "-",
            gpio_get(PICO_DEFAULT_I2C_SDA_PIN), gpio_get(PICO_DEFAULT_I2C_SCL_PIN));
        i2c_deinit(i2c_default);
        return (ack_68 || ack_69) && !ack_bogus;
    }


#ifdef PICO_BOARD_PICO2_W
    /// Joins the Wi-Fi network and keeps the MQTT connection to the broker alive, without ever blocking
    class Network final
    {
    private:
        static constexpr std::uint32_t WIFI_RETRY_MS {10 * 1000};

        WifiWrapper& _wifi;
        MqttClient& _mqtt;
        bool _wifi_started {false};
        bool _mqtt_started {false};
        int _last_status {CYW43_LINK_DOWN};
        std::uint32_t _wifi_attempt_ms {0};

    public:
        Network(WifiWrapper& wifi, MqttClient& mqtt):
            _wifi(wifi),
            _mqtt(mqtt)
        {

        }

        void poll(void)
        {
            const std::uint32_t now {now_ms()};
            if(!this->_wifi_started)
            {
                this->_wifi_started = this->_wifi.connectAsync(WIFI_SSID, WIFI_PASSWORD);
                this->_wifi_attempt_ms = now;
                return;
            }

            const int status {this->_wifi.linkStatus()};
            if(status != this->_last_status)
            {
                std::printf("Wi-Fi: %s\n", WifiWrapper::linkStatusName(status));
                if(status == CYW43_LINK_UP)
                {
                    std::printf("Wi-Fi: connected to '%s', IP address %s\n", WIFI_SSID, this->_wifi.ipAddress());
                }
                this->_last_status = status;
            }

            if(status == CYW43_LINK_UP)
            {
                if(!this->_mqtt_started)
                {
                    this->_mqtt_started = this->_mqtt.resolveAndConnect(MQTT_SERVER);
                }
                this->_mqtt.poll();
                return;
            }

            // Not connected (yet): start over if the attempt failed or is taking too long
            if(now - this->_wifi_attempt_ms >= WIFI_RETRY_MS
                && (status <= CYW43_LINK_DOWN || status == CYW43_LINK_JOIN || status == CYW43_LINK_NOIP))
            {
                std::printf("Wi-Fi: retrying...\n");
                this->_wifi.connectAsync(WIFI_SSID, WIFI_PASSWORD);
                this->_wifi_attempt_ms = now;
            }
        }

        bool wifi_up(void) const
        {
            return this->_last_status == CYW43_LINK_UP;
        }
    };
#endif
}

#if SMARTGUARD_LINK_TEST
namespace
{
    struct LinkTestScript
    {
        std::uint32_t sample {0};
        static constexpr std::uint32_t CYCLE {600};  // samples at 50 Hz

        std::uint32_t phase(void) const { return this->sample % CYCLE; }
    };

    class LinkTestImu final : public Input<ImuData>
    {
    private:
        std::shared_ptr<LinkTestScript> _script;
    public:
        explicit LinkTestImu(std::shared_ptr<LinkTestScript> script): _script(std::move(script)) {}

        virtual ImuData read(void) override
        {
            const std::uint32_t t {this->_script->phase()};
            ++this->_script->sample;
            std::array<float, 3> accel {0.0f, 1.0f, 0.0f};                 // upright
            if(t >= 150 && t < 165)      { accel = {0.0f, 0.1f, 0.0f}; }  // free fall
            else if(t == 165)            { accel = {0.0f, 3.0f, 0.0f}; }  // impact
            else if(t > 165 && t < 416)  { accel = {1.0f, 0.0f, 0.0f}; }  // lying
            return ImuData {.accel = accel, .gyro = {0.0f, 0.0f, 0.0f}, .temp = 25.0f};
        }
    };

    class LinkTestButton final : public Input<bool>
    {
    private:
        std::shared_ptr<LinkTestScript> _script;
    public:
        explicit LinkTestButton(std::shared_ptr<LinkTestScript> script): _script(std::move(script)) {}

        // Active low: pressed between 8.4 s and 8.6 s of the cycle
        virtual bool read(void) override
        {
            const std::uint32_t t {this->_script->phase()};
            return !(t >= 420 && t < 430);
        }
    };
}
#endif

// ----------------- main -----------------
int main()
{
    stdio_init_all();

    // Give a serial monitor a moment to attach, so the boot log can be read
    for(int i {0}; i < 30 && !stdio_usb_connected(); ++i)
    {
        sleep_ms(100);
    }
    std::printf("\n=== SmartGuard firmware ===\n");

#ifdef PICO_BOARD_PICO2_W
    // The CYW43 chip drives both the Wi-Fi and the on-board LED
    const bool cyw43_ok {cyw43_arch_init() == 0};
    if(!cyw43_ok)
    {
        std::printf("CYW43: failed to initialise, running without network\n");
    }
    WifiWrapper wifi;
    std::unique_ptr<BuiltinLed> status_led;
    if(cyw43_ok)
    {
        wifi.init();
        wifi.enableSta();
        status_led = std::make_unique<BuiltinLed>(true);
    }

    MqttClient mqtt;
    mqtt.setAuth(MQTT_USERNAME, MQTT_PASSWORD);
    Network network(wifi, mqtt);
    std::printf("Wi-Fi network '%s', MQTT broker %s:%d\n", WIFI_SSID, MQTT_SERVER, MQTT_PORT_);
    
    CriticalEvents usb_events;
    auto client {std::make_shared<SendFn<PacketData>>(
        [&mqtt, &usb_events](PacketData packet)
        {
            if(mqtt.isConnected() || !stdio_usb_connected())
            {
                usb_events.reset();
                return mqtt.send(std::move(packet));
            }
            const std::string json {packet.format_json()};
            if(usb_events.changed(packet))
            {
                std::printf("@SG " MQTT_EVENT_TOPIC " %s\n", json.c_str());
            }
            std::printf("@SG " MQTT_DATA_TOPIC " %s\n", json.c_str());
            return true;
        }
    )};
#else
    auto client {std::make_shared<SendFn<PacketData>>(
        [](PacketData packet) { std::printf("%s\n", packet.format_csv().c_str()); return true; }
    )};
#endif

    std::printf("Emergency LED on GP%d", SMARTGUARD_LED_PIN);
#if SMARTGUARD_LEGACY_LED_PIN >= 0 && SMARTGUARD_LEGACY_LED_PIN != SMARTGUARD_LED_PIN
    std::printf(" and GP%d", SMARTGUARD_LEGACY_LED_PIN);
#endif
    std::printf(", reset button on GP%d\n", SMARTGUARD_BUTTON_PIN);

#if SMARTGUARD_LINK_TEST
    std::printf("*** LINK TEST BUILD: synthetic movement instead of the MPU-6050 ***\n");
    auto script {std::make_shared<LinkTestScript>()};
    Timer fall_detector(
        process::FallDetector(
            std::make_unique<LinkTestButton>(script),
            std::make_unique<EmergencyLed>(),
            std::make_unique<LinkTestImu>(script),
            client
        ),
        DETECTOR_PERIOD
    );
    struct { bool is_ok(void) const { return true; } } link_test_imu;
    auto* imu_status {&link_test_imu};
#else
    if(!imu_on_default_bus())
    {
        std::printf("MPU-6050 not found on SDA=GP%d SCL=GP%d, looking for it on the other pins...\n",
            PICO_DEFAULT_I2C_SDA_PIN, PICO_DEFAULT_I2C_SCL_PIN);
        scan_all_i2c_pins();
    }
    auto i2c {std::make_shared<Mpu6050::i2c_t>()};
    auto imu {std::make_unique<Mpu6050>(i2c, Mpu6050::DEFAULT_SLAVE_ADDRESS, Mpu6050::AccelRange::G2, Mpu6050::GyroRange::D250)};
    Mpu6050* imu_status {imu.get()};
    if(!imu_status->is_ok())
    {
        std::printf("Fall detector paused until the MPU-6050 answers\n");
    }

    Timer fall_detector(
        SensorGuard(
            process::FallDetector(
                std::make_unique<GpioButton>(),
                std::make_unique<EmergencyLed>(),
                std::move(imu),
                client
            ),
            imu_status
        ),
        DETECTOR_PERIOD
    );
#endif
    std::printf("Fall detector at %d Hz\n", static_cast<int>(1000 / DETECTOR_PERIOD.count()));

    std::uint32_t last_led_ms {0};
    std::uint32_t last_report_ms {now_ms()};
    bool led_on {true};

    while(fall_detector.status() == Timer::Status::running)
    {
        fall_detector.poll();

#ifdef PICO_BOARD_PICO2_W
        if(cyw43_ok)
        {
            network.poll();

            // Status LED
            const std::uint32_t now {now_ms()};
            const bool connected {mqtt.isConnected()};
            const std::uint32_t blink_ms {connected ? 0u : (network.wifi_up() ? 500u : 100u)};
            if(blink_ms == 0)
            {
                if(!led_on)
                {
                    status_led->write(true);
                    led_on = true;
                }
            }
            else if(now - last_led_ms >= blink_ms)
            {
                led_on = !led_on;
                status_led->write(led_on);
                last_led_ms = now;
            }

            // Periodic status report on the serial port
            if(now - last_report_ms >= 10 * 1000)
            {
                std::printf("Status: Wi-Fi %s (%ld dBm), MQTT %s, IMU %s, /data sent %lu dropped %lu, /events sent %lu pending %u\n",
                    network.wifi_up() ? "up" : "down",
                    static_cast<long>(network.wifi_up() ? wifi.rssi() : 0),
                    connected ? "connected" : "disconnected",
                    imu_status->is_ok() ? "ok" : "NOT RESPONDING",
                    static_cast<unsigned long>(mqtt.dataSent()),
                    static_cast<unsigned long>(mqtt.dataDropped()),
                    static_cast<unsigned long>(mqtt.eventsSent()),
                    static_cast<unsigned>(mqtt.eventsPending()));
                last_report_ms = now;
            }
        }
#endif
        sleep_us(500);
    }
    
    return 0;
}
