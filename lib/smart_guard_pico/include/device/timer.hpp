#pragma once
#include "delta_time.hpp"
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <memory>
#include <pico/time.h>
#include <process/process.hpp>


/**
A hook for a hardware timer running a Process at a given regular interval using Raspbarry Pico hardware-timers.

The timer will start right away as soon as the object is initialized, and will be stopped when the object exits the scope (i.e. its destructor is called).

To stop a timer early, you can assign nullptr to it.
*/

class Timer final
{
private:
    using microseconds_t = std::chrono::duration<std::uint64_t, std::micro>;
    static_assert(std::same_as<microseconds_t::rep, decltype(to_us_since_boot(get_absolute_time()))>, "Microsecond representation mismatch!");

    struct TimerData
    {
        DeltaTime delta_time;
        std::unique_ptr<process::Process> process;
        std::atomic<std::uint32_t> pending {0};
        bool done {false};
    };

public:
    enum class Status
    {
        stopped,
        running,
        done,
    };

private:
    std::unique_ptr<TimerData> _timer_data;
    std::unique_ptr<repeating_timer_t> _timer;


public:
    Timer(void) noexcept;
    Timer(Timer&& timer) noexcept;
    Timer(const Timer& timer) = delete;
    
    template<std::derived_from<process::Process> T, typename DRepr, typename DUnit>
    Timer(T process, std::chrono::duration<DRepr, DUnit> delay);
    template<typename DRepr, typename DUnit>
    Timer(std::unique_ptr<process::Process>&& process, std::chrono::duration<DRepr, DUnit> delay);
    Timer(std::unique_ptr<process::Process>&& process, microseconds_t delay);

    ~Timer(void) noexcept;

    Timer& operator=(std::nullptr_t);
    Timer& operator=(Timer&& timer);
    Timer& operator=(const Timer& timer) = delete;

    std::unique_ptr<process::Process> operator*(void) &&;

    /**
    Updates the process if a tick is due. Call it often from the main loop.

    @return True if the process was updated
    */
    bool poll(void);

    microseconds_t get_delay(void) const;
    Status status(void) const;

private:
    void cancel(void);

    static bool __process_update_timer_callback(repeating_timer_t* timer);
};

#include <device/timer.tpp>
