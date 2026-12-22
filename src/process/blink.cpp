#include <cstdio>
#include <tuple>
#include <hardware/gpio.h>
#include <process/blink.hpp>

process::Blink::Blink(void):
    _led(false)
{
    std::printf("Blink process started!\n");
}

process::Update process::Blink::update(duration_t dt)
{
    std::ignore = dt;
    this->_led.toggle();

    return Update::pending;
}