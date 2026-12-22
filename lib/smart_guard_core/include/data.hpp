#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <istream>
#include <string>
#include <vector>

struct ImuData;

struct ImuDataRaw final
{
    std::array<std::int16_t, 3> accel;
    std::array<std::int16_t, 3> gyro;
    std::int16_t temp;
};

struct ImuData final
{
    std::array<float, 3> accel;
    std::array<float, 3> gyro;
    float temp;

    std::array<float, 2> accel_angles(void) const;
};

struct Direction final
{
    float pitch;
    float roll;
};

struct SensorData final
{
    ImuData imu;
};

struct PingData final
{
    
};

// The data to be sent to the client or host system
struct PacketData final
{
    using duration_t = std::chrono::microseconds;

    duration_t delta_time;
    SensorData sensor_data;
    Direction direction;
    Direction direction_filtered;
    bool free_fall_event;
    bool impact_event;
    bool tilt_change_event;
    bool in_post_fall_monitor;
    bool fall_detected;

    std::string format_csv(void) const;
    std::string format_json(void) const;

    /**
    Parses rows in the format of `format_csv`, or of the older datasets:
    - 13 columns: as written by `format_csv`
    - 12 columns: without delta-time, which defaults to 50 Hz
    - 7 columns: without delta-time and events, which default to false

    Lines with any other number of columns (e.g. firmware log lines) are skipped.
    */
    static std::vector<PacketData> parse_csv(std::istream& input_stream);
};