#pragma once
#include <device/i2c.hpp>
#include <pico/binary_info/code.h>

template<i2c_inst_t* I2C, uint PIN_SDA, uint PIN_SCL, uint BAUD_RATE>
I2c<I2C, PIN_SDA, PIN_SCL, BAUD_RATE>::I2c(void):
    _i2c_dev(),
    _sda(),
    _scl()
{
    bi_decl(bi_2pins_with_func(PIN_SDA, PIN_SCL, GPIO_FUNC_I2C));
}

template<uint PIN>
GpioI2c<PIN>::GpioI2c(void):
    Gpio<PIN>()
{
    gpio_set_function(PIN, GPIO_FUNC_I2C);
    gpio_pull_up(PIN);
}

template<i2c_inst_t* I2C, uint PIN_SDA, uint PIN_SCL, uint BAUD_RATE>
I2c<I2C, PIN_SDA, PIN_SCL, BAUD_RATE>::I2cDevice::I2cDevice(void)
{
    i2c_init(I2C, BAUD_RATE);
}

template<i2c_inst_t* I2C, uint PIN_SDA, uint PIN_SCL, uint BAUD_RATE>
template<typename T>
bool I2c<I2C, PIN_SDA, PIN_SCL, BAUD_RATE>::write_blocking(addr_t addr, const T& src, bool nostop) const
{
    const int result {i2c_write_timeout_us(
        I2C,
        addr,
        reinterpret_cast<const std::uint8_t*>(&src),
        sizeof(T),
        nostop,
        TIMEOUT_US
    )};
    return result == static_cast<int>(sizeof(T));
}

template<i2c_inst_t* I2C, uint PIN_SDA, uint PIN_SCL, uint BAUD_RATE>
template<typename T>
bool I2c<I2C, PIN_SDA, PIN_SCL, BAUD_RATE>::read_blocking(addr_t addr, T& dst, bool nostop) const
{
    const int result {i2c_read_timeout_us(
        I2C,
        addr,
        reinterpret_cast<std::uint8_t*>(&dst),
        sizeof(T),
        nostop,
        TIMEOUT_US
    )};
    return result == static_cast<int>(sizeof(T));
}
template<i2c_inst_t* I2C, uint PIN_SDA, uint PIN_SCL, uint BAUD_RATE>
bool I2c<I2C, PIN_SDA, PIN_SCL, BAUD_RATE>::recover_bus(void) const
{
    
    auto release {[](uint pin) { gpio_set_dir(pin, GPIO_IN); }};
    auto pull_low {[](uint pin) { gpio_put(pin, false); gpio_set_dir(pin, GPIO_OUT); }};
    for(const uint pin : {PIN_SDA, PIN_SCL})
    {
        gpio_set_function(pin, GPIO_FUNC_SIO);
        gpio_put(pin, false);
        gpio_set_dir(pin, GPIO_IN);
        gpio_pull_up(pin);
    }
    sleep_us(10);

    for(int i {0}; i < 9 && !gpio_get(PIN_SDA); ++i)
    {
        pull_low(PIN_SCL);
        sleep_us(10);
        release(PIN_SCL);
        sleep_us(10);
    }
    
    pull_low(PIN_SDA);
    sleep_us(10);
    release(PIN_SCL);
    sleep_us(10);
    release(PIN_SDA);
    sleep_us(10);
    const bool free {gpio_get(PIN_SDA) && gpio_get(PIN_SCL)};

    i2c_init(I2C, BAUD_RATE);
    for(const uint pin : {PIN_SDA, PIN_SCL})
    {
        gpio_set_function(pin, GPIO_FUNC_I2C);
    }
    return free;
}
