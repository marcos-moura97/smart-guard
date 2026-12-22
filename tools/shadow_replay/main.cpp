/**
Host-side replay of IMU recordings through the firmware's fall detector.

Runs the exact `process::FallDetector` from smart_guard_core (same code that is
flashed on the Pico) on CSV input instead of the MPU-6050, so recordings that
were produced by the IMU digital shadow can be tested on a PC.

Input CSV (one row per sample, optional header line starting with a letter):
    dt_us,ax_g,ay_g,az_g,gx_rads,gy_rads,gz_rads   (gyro in rad/s, like Mpu6050::read())

Usage:
    shadow_replay [--packets] FILE.csv [FILE.csv ...]

Default output: one summary line per file (CSV, with header).
Lines without a comma are the firmware's own printf event log.
With --packets: every packet, as `PacketData::format_csv`, prefixed by the
sample index (single file only).
*/
#include "connectivity/send.hpp"
#include "data.hpp"
#include "device/input.hpp"
#include "device/output.hpp"
#include "process/fall_detector.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    struct Sample final
    {
        std::chrono::microseconds dt;
        ImuData imu;
    };

    struct Summary final
    {
        std::size_t samples {0};
        std::size_t free_fall {0};
        std::size_t impact {0};
        std::size_t tilt_change {0};
        std::size_t post_fall_monitor {0};
        std::size_t fall_detected {0};
        std::optional<std::size_t> first_fall_detected {};
        bool emergency_led {false};
    };

    std::optional<std::vector<Sample>> load(const std::string& path)
    {
        std::ifstream file {path};
        if(!file.is_open())
        {
            return std::nullopt;
        }

        std::vector<Sample> samples;
        std::string line;
        while(std::getline(file, line))
        {
            if(line.empty() || std::isalpha(static_cast<unsigned char>(line.front())))
            {
                continue; // header or blank
            }
            std::stringstream ss {line};
            std::string tok;
            std::vector<double> v;
            while(std::getline(ss, tok, ','))
            {
                v.push_back(std::stod(tok));
            }
            if(v.size() != 7)
            {
                continue;
            }
            samples.push_back(Sample {
                .dt {std::chrono::microseconds(static_cast<long long>(v[0]))},
                .imu {
                    .accel {static_cast<float>(v[1]), static_cast<float>(v[2]), static_cast<float>(v[3])},
                    .gyro {static_cast<float>(v[4]), static_cast<float>(v[5]), static_cast<float>(v[6])},
                    .temp = 25.0f
                }
            });
        }
        return samples;
    }

    Summary run(const std::vector<Sample>& samples, bool print_packets)
    {
        Summary summary {};
        std::size_t index {0};

        process::FallDetector detector(
            // Active-low button, never pressed: a detected fall stays latched
            std::make_unique<InputFn<bool>>([]() { return true; }),
            std::make_unique<OutputFn<bool>>([&summary](bool led) { summary.emergency_led = led; }),
            std::make_unique<InputFn<ImuData>>([&samples, &index]() { return samples[index].imu; }),
            std::make_shared<SendFn<PacketData>>(
                [&summary, &index, print_packets](PacketData packet)
                {
                    summary.free_fall += packet.free_fall_event;
                    summary.impact += packet.impact_event;
                    summary.tilt_change += packet.tilt_change_event;
                    summary.post_fall_monitor += packet.in_post_fall_monitor;
                    summary.fall_detected += packet.fall_detected;
                    if(packet.fall_detected && !summary.first_fall_detected)
                    {
                        summary.first_fall_detected = index;
                    }
                    if(print_packets)
                    {
                        std::cout << index << ',' << packet.format_csv() << '\n';
                    }
                    return true;
                }
            )
        );

        for(; index < samples.size(); ++index)
        {
            detector.update(samples[index].dt);
            ++summary.samples;
        }
        return summary;
    }

    /// Times every detector.update() call (without packet printing); returns ns per call
    std::vector<double> bench(const std::vector<Sample>& samples)
    {
        std::size_t index {0};
        process::FallDetector detector(
            std::make_unique<InputFn<bool>>([]() { return true; }),
            std::make_unique<OutputFn<bool>>([](bool) {}),
            std::make_unique<InputFn<ImuData>>([&samples, &index]() { return samples[index].imu; }),
            std::make_shared<SendFn<PacketData>>([](PacketData) { return true; })
        );
        std::vector<double> ns;
        ns.reserve(samples.size());
        for(; index < samples.size(); ++index)
        {
            const auto t0 {std::chrono::steady_clock::now()};
            detector.update(samples[index].dt);
            const auto t1 {std::chrono::steady_clock::now()};
            ns.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count());
        }
        return ns;
    }
}

int main(int argc, char** argv)
{
    bool print_packets {false};
    int bench_repeats {0};
    std::vector<std::string> files;
    for(int i {1}; i < argc; ++i)
    {
        const std::string arg {argv[i]};
        if(arg == "--packets")
        {
            print_packets = true;
        }
        else if(arg == "--bench" && i + 1 < argc)
        {
            bench_repeats = std::stoi(argv[++i]);
        }
        else
        {
            files.push_back(arg);
        }
    }
    if(files.empty() || (print_packets && files.size() != 1))
    {
        std::cerr << "usage: shadow_replay [--packets | --bench REPEATS] FILE.csv [FILE.csv ...]\n";
        return 2;
    }

    if(bench_repeats > 0)
    {
        // Timing goes to stderr; run with stdout -> /dev/null to drop the firmware's printf log
        std::vector<std::vector<Sample>> all;
        for(const auto& path : files)
        {
            if(auto s {load(path)}) { all.push_back(std::move(*s)); }
        }
        std::vector<double> ns;
        for(int r {0}; r < bench_repeats; ++r)
        {
            for(const auto& s : all)
            {
                const auto v {bench(s)};
                ns.insert(ns.end(), v.begin(), v.end());
            }
        }
        std::sort(ns.begin(), ns.end());
        double sum {0.0};
        for(double v : ns) { sum += v; }
        const auto q = [&ns](double p) { return ns[static_cast<std::size_t>(p * static_cast<double>(ns.size() - 1))]; };
        std::cerr << "updates,mean_ns,median_ns,p99_ns,max_ns,detector_state_bytes\n"
                  << ns.size() << ',' << sum / static_cast<double>(ns.size()) << ',' << q(0.5) << ','
                  << q(0.99) << ',' << ns.back() << ',' << sizeof(process::FallDetector) << '\n';
        return 0;
    }

    if(print_packets)
    {
        std::cout << "index,dt_us,ax_g,ay_g,az_g,pitch,roll,pitch_f,roll_f,"
                     "free_fall,impact,tilt_change,post_fall_monitor,fall_detected\n";
    }
    else
    {
        std::cout << "file,samples,free_fall,impact,tilt_change,post_fall_monitor,"
                     "fall_detected,first_fall_index,fall\n";
    }

    int status {0};
    for(const auto& path : files)
    {
        const auto samples {load(path)};
        if(!samples)
        {
            std::cerr << "cannot open " << path << '\n';
            status = 1;
            continue;
        }

        // NOTE: the detector also printf()s its event log ("Event: IMPACT ...") to
        // stdout; those lines contain no comma, so CSV consumers can drop them.
        std::fflush(stdout);
        const Summary s {run(*samples, print_packets)};
        std::fflush(stdout);

        if(!print_packets)
        {
            std::cout << path << ',' << s.samples << ',' << s.free_fall << ',' << s.impact << ','
                      << s.tilt_change << ',' << s.post_fall_monitor << ',' << s.fall_detected << ','
                      << (s.first_fall_detected ? static_cast<long long>(*s.first_fall_detected) : -1LL) << ','
                      << (s.fall_detected > 0 ? 1 : 0) << '\n';
        }
    }
    return status;
}
