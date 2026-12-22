#include "delta_time.hpp"
#include "process/process.hpp"
#include <cassert>
#include <device/timer.hpp>

Timer::Timer(void) noexcept:
    _timer_data(nullptr),
    _timer(nullptr)
{
    
}
Timer::Timer(Timer&& timer) noexcept:
    _timer_data(std::move(timer._timer_data)),
    _timer(std::move(timer._timer))
{
    assert(!timer._timer_data);
    assert(!timer._timer);
}

Timer::Timer(std::unique_ptr<process::Process>&& process, microseconds_t delay):
    _timer_data(nullptr),
    _timer(nullptr)
{
    if(!process)
    {
        return;
    }

    this->_timer_data = std::make_unique<TimerData>();
    this->_timer_data->process = std::move(process);
    this->_timer = std::make_unique<repeating_timer_t>();

    // Negative delay: the period is measured between the starts of the callbacks, so the rate doesn't drift
    const bool ok {add_repeating_timer_us(
        -static_cast<std::int64_t>(delay.count()),
        Timer::__process_update_timer_callback,
        this->_timer_data.get(),
        this->_timer.get()
    )};
    if(!ok)
    {
        // No alarm slot available
        this->_timer = nullptr;
    }
}

Timer::~Timer(void) noexcept
{
    this->cancel();
}

void Timer::cancel(void)
{
    if(this->_timer)
    {
        cancel_repeating_timer(this->_timer.get());
        this->_timer = nullptr;
    }
}

Timer& Timer::operator=(std::nullptr_t)
{
    this->cancel();
    return *this;
}
Timer& Timer::operator=(Timer&& timer)
{
    this->cancel();
    this->_timer_data = std::move(timer._timer_data);
    this->_timer = std::move(timer._timer);
    assert(!timer._timer_data);
    assert(!timer._timer);

    return *this;
}

std::unique_ptr<process::Process> Timer::operator*(void) &&
{
    this->cancel();
    if(!this->_timer_data)
    {
        return nullptr;
    }

    std::unique_ptr<process::Process> process {std::move(this->_timer_data->process)};
    this->_timer_data = nullptr;
    
    return process;
}

bool Timer::poll(void)
{
    if(!this->_timer || !this->_timer_data || this->_timer_data->done)
    {
        return false;
    }

    TimerData& timer_data {*this->_timer_data};
    if(timer_data.pending.exchange(0) == 0)
    {
        return false;
    }

    // Delta-time since the previous update (or since the timer was started)
    timer_data.delta_time.tick();
    const process::Update result {timer_data.process->update(timer_data.delta_time.dt())};

    if(result == process::Update::done)
    {
        timer_data.done = true;
        this->cancel();
    }
    return true;
}

Timer::microseconds_t Timer::get_delay(void) const
{
    if(!this->_timer)
    {
        return microseconds_t::zero();
    }
    const std::int64_t delay_us {this->_timer->delay_us};
    return microseconds_t(static_cast<std::uint64_t>(delay_us < 0 ? -delay_us : delay_us));
}
Timer::Status Timer::status(void) const
{
    if(this->_timer_data && this->_timer_data->done)
    {
        return Status::done;
    }
    if(this->_timer)
    {
        return Status::running;
    }
    return Status::stopped;
}

bool Timer::__process_update_timer_callback(repeating_timer_t* timer)
{
    // Interrupt context: only mark the tick as due, `poll()` runs the process
    assert(timer);
    assert(timer->user_data);

    TimerData* timer_data {static_cast<TimerData*>(timer->user_data)};
    timer_data->pending.fetch_add(1);
    return true;
}
