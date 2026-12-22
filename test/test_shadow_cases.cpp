#include "CppUTest/TestHarness.h"
#include "CppUTest/UtestMacros.h"
#include "connectivity/send.hpp"
#include "data.hpp"
#include "device/input.hpp"
#include "device/output.hpp"
#include "process/fall_detector.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace test_shadow_cases
{
    struct Sample final
    {
        std::chrono::microseconds dt;
        ImuData imu;
    };

    std::filesystem::path fixture_directory(void)
    {
        return std::filesystem::path(__FILE__).parent_path() / "data" / "shadow_cases";
    }

    std::vector<Sample> load(const std::filesystem::path& path)
    {
        std::ifstream file {path};
        CHECK_TEXT(file.is_open(), path.c_str());

        std::vector<Sample> samples;
        std::string line;
        while(std::getline(file, line))
        {
            if(line.empty() || std::isalpha(static_cast<unsigned char>(line.front())))
            {
                continue;
            }
            std::stringstream ss {line};
            std::string tok;
            std::vector<float> v;
            while(std::getline(ss, tok, ','))
            {
                v.push_back(std::stof(tok));
            }
            CHECK_EQUAL_TEXT(7, v.size(), path.c_str());
            samples.push_back(Sample {
                .dt {std::chrono::microseconds(static_cast<long long>(v[0]))},
                .imu {.accel {v[1], v[2], v[3]}, .gyro {v[4], v[5], v[6]}, .temp = 25.0f}
            });
        }
        return samples;
    }

    /// Runs a fresh detector over the recording; true if a fall was reported
    bool detects_fall(const std::vector<Sample>& samples)
    {
        bool fall {false};
        bool led {false};
        std::size_t index {0};

        process::FallDetector detector(
            std::make_unique<InputFn<bool>>([]() { return true; }), // button never pressed
            std::make_unique<OutputFn<bool>>([&led](bool on) { led = on; }),
            std::make_unique<InputFn<ImuData>>([&samples, &index]() { return samples[index].imu; }),
            std::make_shared<SendFn<PacketData>>(
                [&fall](PacketData packet)
                {
                    fall = fall || packet.fall_detected;
                    return true;
                }
            )
        );

        for(; index < samples.size(); ++index)
        {
            detector.update(samples[index].dt);
        }
        // The alarm stays latched since the button is never pressed
        CHECK_EQUAL(fall, led);
        return fall;
    }

    std::vector<std::filesystem::path> fixtures(void)
    {
        std::vector<std::filesystem::path> files;
        if(std::filesystem::exists(fixture_directory()))
        {
            for(const auto& entry : std::filesystem::directory_iterator(fixture_directory()))
            {
                if(entry.path().extension() == ".csv")
                {
                    files.push_back(entry.path());
                }
            }
        }
        std::sort(files.begin(), files.end());
        return files;
    }
}

TEST_GROUP(ShadowCases)
{

};

TEST(ShadowCases, FixturesPresent)
{
    // 10 recordings x 5 seeds
    CHECK_TRUE(test_shadow_cases::fixtures().size() >= 10);
}

TEST(ShadowCases, SameDecisionAsOriginalRecording)
{
    using namespace test_shadow_cases;

    for(const auto& path : fixtures())
    {
        const std::string name {path.filename().string()};
        const bool expected_fall {name.rfind("test_fall", 0) == 0};

        CHECK_EQUAL_TEXT(expected_fall, detects_fall(load(path)), name.c_str());
    }
}
