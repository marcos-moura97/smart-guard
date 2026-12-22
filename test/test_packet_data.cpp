#include "CppUTest/TestHarness.h"
#include "CppUTest/UtestMacros.h"
#include "data.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

TEST_GROUP(PacketData)
{

};

/// Test deserialization of PacketData in CSV format
TEST(PacketData, SerdeCSV)
{
    // This might not be a plausible scenario. I just set random values here.
    const PacketData packet_lhs {
        .delta_time {PacketData::duration_t(1)},
        .sensor_data {
            .imu {
                .accel {
                    0.534,
                    0.215,
                    -0.95
                },
                // These are are omitted from the CSV representation sadly.
                // Setting to zero for now...
                // We might need a new data-set that also has the gyroscope data
                .gyro { 0.0, 0.0, 0.0 },

                // Unused, so setting to zero for now...
                .temp = 0.0
            }
        },
        .direction {
            .pitch = 3.150,
            .roll = -1.185
        },
        .direction_filtered {
            .pitch = 1.530,
            .roll = 0.21
        },
        .free_fall_event = true,
        .impact_event = false,
        .tilt_change_event = false,
        .in_post_fall_monitor = true,
        .fall_detected = false
    };

    const std::string csv {packet_lhs.format_csv()};
    std::stringstream csv_ss {csv};
    const std::vector<PacketData> packets_rhs {PacketData::parse_csv(csv_ss)};

    CHECK_EQUAL(1, packets_rhs.size());
    const PacketData& packet_rhs {packets_rhs.front()};

    // It's shame that we have to manually list every member here.
    // Not happy with this, but PacketData won't trivially implement operator== because it contains an std::array
    CHECK_EQUAL(packet_lhs.delta_time.count(), packet_rhs.delta_time.count());

    CHECK_EQUAL(packet_lhs.sensor_data.imu.accel[0], packet_rhs.sensor_data.imu.accel[0]);
    CHECK_EQUAL(packet_lhs.sensor_data.imu.accel[1], packet_rhs.sensor_data.imu.accel[1]);
    CHECK_EQUAL(packet_lhs.sensor_data.imu.accel[2], packet_rhs.sensor_data.imu.accel[2]);

    CHECK_EQUAL(packet_lhs.sensor_data.imu.gyro[0], packet_rhs.sensor_data.imu.gyro[0]);
    CHECK_EQUAL(packet_lhs.sensor_data.imu.gyro[1], packet_rhs.sensor_data.imu.gyro[1]);
    CHECK_EQUAL(packet_lhs.sensor_data.imu.gyro[2], packet_rhs.sensor_data.imu.gyro[2]);

    CHECK_EQUAL(packet_lhs.sensor_data.imu.temp, packet_rhs.sensor_data.imu.temp);

    CHECK_EQUAL(packet_lhs.direction.pitch, packet_rhs.direction.pitch);
    CHECK_EQUAL(packet_lhs.direction.roll, packet_rhs.direction.roll);
    
    CHECK_EQUAL(packet_lhs.direction_filtered.pitch, packet_rhs.direction_filtered.pitch);
    CHECK_EQUAL(packet_lhs.direction_filtered.roll, packet_rhs.direction_filtered.roll);

    CHECK_EQUAL(packet_lhs.free_fall_event, packet_rhs.free_fall_event);
    CHECK_EQUAL(packet_lhs.impact_event, packet_rhs.impact_event);
    CHECK_EQUAL(packet_lhs.tilt_change_event, packet_rhs.tilt_change_event);
    CHECK_EQUAL(packet_lhs.in_post_fall_monitor, packet_rhs.in_post_fall_monitor);
    CHECK_EQUAL(packet_lhs.fall_detected, packet_rhs.fall_detected);
}

/// Rows are separated by newlines, so every line must become its own packet
TEST(PacketData, ParseCSVMultipleRows)
{
    std::stringstream csv_ss {
        "1000,0.100,0.200,0.300,1.000,2.000,3.000,4.000,1,0,0,0,0\n"
        "2000,0.400,0.500,0.600,5.000,6.000,7.000,8.000,0,1,0,0,0\n"
        "3000,0.700,0.800,0.900,9.000,10.000,11.000,12.000,0,0,0,0,1\n"
    };
    const std::vector<PacketData> packets {PacketData::parse_csv(csv_ss)};

    CHECK_EQUAL(3, packets.size());

    CHECK_EQUAL(1000, packets[0].delta_time.count());
    CHECK_EQUAL(2000, packets[1].delta_time.count());
    CHECK_EQUAL(3000, packets[2].delta_time.count());

    DOUBLES_EQUAL(0.1, packets[0].sensor_data.imu.accel[0], 1e-6);
    DOUBLES_EQUAL(0.5, packets[1].sensor_data.imu.accel[1], 1e-6);
    DOUBLES_EQUAL(0.9, packets[2].sensor_data.imu.accel[2], 1e-6);
    DOUBLES_EQUAL(12.0, packets[2].direction_filtered.roll, 1e-6);

    CHECK_TRUE(packets[0].free_fall_event);
    CHECK_FALSE(packets[0].impact_event);
    CHECK_TRUE(packets[1].impact_event);
    CHECK_FALSE(packets[1].fall_detected);
    CHECK_TRUE(packets[2].fall_detected);
}

/// The last row may lack a trailing newline, and must not get its last character duplicated
TEST(PacketData, ParseCSVNoTrailingNewline)
{
    std::stringstream csv_ss {
        "1000,0.100,0.200,0.300,1.000,2.000,3.000,4.000,0,0,0,0,0\n"
        "2000,0.400,0.500,0.600,5.000,6.000,7.000,8.5,0,0,0,0,0"
    };
    const std::vector<PacketData> packets {PacketData::parse_csv(csv_ss)};

    CHECK_EQUAL(2, packets.size());
    DOUBLES_EQUAL(8.5, packets[1].direction_filtered.roll, 1e-6);
}

/// CRLF line endings and blank lines are tolerated
TEST(PacketData, ParseCSVLineEndings)
{
    std::stringstream csv_ss {
        "1000,0.100,0.200,0.300,1.000,2.000,3.000,4.000,0,0,0,0,1\r\n"
        "\r\n"
        "2000,0.400,0.500,0.600,5.000,6.000,7.000,8.000,0,0,0,0,0\r\n"
    };
    const std::vector<PacketData> packets {PacketData::parse_csv(csv_ss)};

    CHECK_EQUAL(2, packets.size());
    CHECK_TRUE(packets[0].fall_detected);
    CHECK_EQUAL(2000, packets[1].delta_time.count());
}

/// Rows from the 2024 dataset have no delta-time column, and were recorded at 50 Hz
TEST(PacketData, ParseCSVLegacyDeltaTime)
{
    std::stringstream csv_ss {
        "-0.262,0.914,-0.233,17.101,109.991,16.253,109.235,0,0,0,0,0\n"
        "-0.250,0.926,-0.229,16.301,109.488,16.251,109.263,0,1,0,0,0\n"
    };
    const std::vector<PacketData> packets {PacketData::parse_csv(csv_ss)};

    CHECK_EQUAL(2, packets.size());
    CHECK_EQUAL(20000, packets[0].delta_time.count());
    CHECK_EQUAL(20000, packets[1].delta_time.count());
    DOUBLES_EQUAL(-0.262, packets[0].sensor_data.imu.accel[0], 1e-6);
    CHECK_TRUE(packets[1].impact_event);
}

/// A full recording from the dataset parses into one packet per line
TEST(PacketData, ParseCSVDataset)
{
    const std::filesystem::path csv_path {
        std::filesystem::path(__FILE__).parent_path() / "data" / "cases" / "walking.csv"
    };
    std::ifstream file {csv_path};
    CHECK_TEXT(file.is_open(), csv_path.c_str());

    const std::vector<PacketData> packets {PacketData::parse_csv(file)};

    CHECK_EQUAL(3144, packets.size());
    DOUBLES_EQUAL(-0.248, packets.front().sensor_data.imu.accel[0], 1e-6);
}

/// Rows from the 2024 dataset without events default to no events, and firmware log lines in between are skipped
TEST(PacketData, ParseCSVLegacyNoEvents)
{
    std::stringstream csv_ss {
        "-0.124,0.954,-0.146,9.134,104.307,27.089,98.390\n"
        "Event: IMPACT  mag=2.84\n"
        "-0.152,1.009,-0.110,10.237,101.544,26.314,101.054\n"
    };
    const std::vector<PacketData> packets {PacketData::parse_csv(csv_ss)};

    CHECK_EQUAL(2, packets.size());
    CHECK_EQUAL(20000, packets[0].delta_time.count());
    DOUBLES_EQUAL(-0.124, packets[0].sensor_data.imu.accel[0], 1e-6);
    DOUBLES_EQUAL(101.054, packets[1].direction_filtered.roll, 1e-6);
    for(const PacketData& packet : packets)
    {
        CHECK_FALSE(packet.free_fall_event);
        CHECK_FALSE(packet.impact_event);
        CHECK_FALSE(packet.tilt_change_event);
        CHECK_FALSE(packet.in_post_fall_monitor);
        CHECK_FALSE(packet.fall_detected);
    }
}

/// A full recording without events, with firmware log lines, parses into one packet per data line
TEST(PacketData, ParseCSVDatasetNoEvents)
{
    const std::filesystem::path csv_path {
        std::filesystem::path(__FILE__).parent_path() / "data" / "cases" / "test_fall2_roll.csv"
    };
    std::ifstream file {csv_path};
    CHECK_TEXT(file.is_open(), csv_path.c_str());

    const std::vector<PacketData> packets {PacketData::parse_csv(file)};

    // 361 lines, of which 4 are firmware log lines
    CHECK_EQUAL(357, packets.size());
    DOUBLES_EQUAL(0.330, packets.front().sensor_data.imu.accel[0], 1e-6);
}
