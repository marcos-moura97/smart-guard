#pragma once
#include <cstdio>
#include <hardware/gpio.h>
#include <pico/types.h>
#include <device/input.hpp>
#include <device/output.hpp>

#ifdef PICO_BOARD_PICO2_W
#include <boards/pico2_w.h>
#else
#include <boards/pico2.h>
#endif

#ifndef SMARTGUARD_LED_PIN
#define SMARTGUARD_LED_PIN 16
#endif
#ifndef SMARTGUARD_LEGACY_LED_PIN
#define SMARTGUARD_LEGACY_LED_PIN 19
#endif
#ifndef SMARTGUARD_BUTTON_PIN
#define SMARTGUARD_BUTTON_PIN 9
#endif

template<uint PIN>
class Gpio
{
public:
    Gpio(void);

    ~Gpio(void);

    uint pin(void) const;
};

template<uint PIN>
class GpioOut : public Gpio<PIN>, public Output<bool>
{
private:
    bool _on = false;

public:
    GpioOut(bool on = false);

    virtual void write(bool on) override;
    void toggle(void);
};

enum class GpioInMode
{
    PullUp,
    PullDown
};

template<uint PIN, GpioInMode MODE>
class GpioIn : public Gpio<PIN>, public Input<bool>
{
public:
    GpioIn(void);

    virtual bool read(void) override;
};

#ifdef PICO_BOARD_PICO2_W
class CywLed final : public Output<bool>
{
private:
    bool _on = false;

public:
    CywLed(bool on = false);

    virtual void write(bool on) override;
    void toggle(void);
};
using BuiltinLed = CywLed;
#else
using BuiltinLed = GpioOut<PICO_DEFAULT_LED_PIN>;
#endif

using GpioEmergencyLed = GpioOut<SMARTGUARD_LED_PIN>;
using GpioButton = GpioIn<SMARTGUARD_BUTTON_PIN, GpioInMode::PullUp>;

#include <device/gpio.tpp>
