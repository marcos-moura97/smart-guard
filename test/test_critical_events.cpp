#include "CppUTest/TestHarness.h"
#include "CppUTest/UtestMacros.h"
#include "connectivity/critical_events.hpp"
#include "data.hpp"
#include <cstdio>
#include <string>

namespace
{
    PacketData packet(bool free_fall, bool fall_detected, bool impact = false)
    {
        PacketData p {};
        p.free_fall_event = free_fall;
        p.impact_event = impact;
        p.fall_detected = fall_detected;
        return p;
    }
}

TEST_GROUP(CriticalEvents)
{

};

/// The first packet reports the initial state, then only changes of free_fall / fall_detected count
TEST(CriticalEvents, ReportsOnlyChangesOfCriticalFlags)
{
    CriticalEvents events;
    CHECK_TRUE(events.changed(packet(false, false)));
    CHECK_FALSE(events.changed(packet(false, false)));
    // Other flags are not critical
    CHECK_FALSE(events.changed(packet(false, false, true)));
    CHECK_TRUE(events.changed(packet(true, false)));
    CHECK_FALSE(events.changed(packet(true, false)));
    CHECK_TRUE(events.changed(packet(false, true)));
    CHECK_TRUE(events.changed(packet(false, false)));

    events.reset();
    CHECK_TRUE(events.changed(packet(false, false)));
}

/// The JSON sent over MQTT must be valid: the HMI used to repair a missing comma after "delta_time"
TEST(CriticalEvents, PacketJsonIsWellFormed)
{
    PacketData p {packet(true, false)};
    p.delta_time = PacketData::duration_t(20000);
    p.sensor_data.imu.accel = {-1999.999f, 1999.999f, -1999.999f};
    p.sensor_data.imu.gyro = {-1999.999f, 1999.999f, -1999.999f};
    p.direction = {.pitch = -179.999f, .roll = 179.999f};
    p.direction_filtered = {.pitch = -179.999f, .roll = 179.999f};

    const std::string json {p.format_json()};
    STRCMP_CONTAINS("{\"delta_time\":20000,\"imu\":{", json.c_str());
    STRCMP_CONTAINS("\"events\":{\"free_fall\":1,\"impact\":0,\"tilt_change\":0,\"post_fall_monitor\":0,\"fall_detected\":0}}", json.c_str());
    CHECK_EQUAL('}', json.back());
}
