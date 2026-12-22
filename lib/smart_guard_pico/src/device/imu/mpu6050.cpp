#include "data.hpp"
#include <bit>
#include <cstdio>
#include <device/imu/mpu6050.hpp>
#include <pico/time.h>

Mpu6050::Mpu6050(i2c_t i2c, std::uint8_t addr, AccelRange accel_range, GyroRange gyro_range):
    Mpu6050(std::make_shared<i2c_t>(std::move(i2c)), addr, accel_range, gyro_range)
{
    
}
Mpu6050::Mpu6050(std::shared_ptr<i2c_t> i2c, std::uint8_t addr, AccelRange accel_range, GyroRange gyro_range):
    _i2c(std::move(i2c)),
    _addr(addr),
    _accel_sensitivity(0.0),
    _gyro_sensitivity(0.0),
    _accel_range(accel_range),
    _gyro_range(gyro_range)
{
    // Ranges are stored first so the conversion is valid even if the sensor is missing at boot
    this->_accel_sensitivity = this->accel_sensitivity(accel_range);
    this->_gyro_sensitivity = this->gyro_sensitivity(gyro_range);

    this->_is_ok = this->recover();
    if(this->_is_ok)
    {
        std::printf("MPU-6050: found at 0x%02x (WHO_AM_I=0x%02x, I2C %u kHz)\n", this->_addr, this->device_id(), BAUD_RATE / 1000);
    }
    else
    {
        std::printf("MPU-6050: no answer at 0x%02x or 0x%02x, check the I2C wiring (SDA=GP%d, SCL=GP%d)\n",
            DEFAULT_SLAVE_ADDRESS, ALTERNATE_SLAVE_ADDRESS, PICO_DEFAULT_I2C_SDA_PIN, PICO_DEFAULT_I2C_SCL_PIN);
    }
}

bool Mpu6050::configure(AccelRange accel_range, GyroRange gyro_range)
{
    if(!this->_i2c)
    {
        return false;
    }
    this->_i2c->recover_bus();
    if(!this->is_connected())
    {
        return false;
    }
    this->reset();
    this->set_accel_range(accel_range);
    this->set_gyro_range(gyro_range);
    this->set_accel_hpf(AccelHpf::Reset);
    return true;
}

ImuDataRaw Mpu6050::read_raw(void)
{
    if(!this->_i2c)
    {
        // Return all zeroes if no i2c interface exists
        return ImuDataRaw {
            .accel = {0, 0, 0},
            .gyro = {0, 0 , 0},
            .temp = 0
        };
    }

    // One burst read of ACCEL_XOUT_H (0x3B) .. GYRO_ZOUT_L (0x48), so the accelerometer, temperature and
    // gyroscope values all belong to the same sample. Registers are big endian.
    static constexpr std::uint8_t REG_ACCEL {0x3B};
    std::array<std::int16_t, 7> burst {};
    const bool ok {
        this->_i2c->write_blocking(this->_addr, REG_ACCEL, true)
        && this->_i2c->read_blocking(this->_addr, burst, false)
    };

    if(!ok)
    {
        ++this->_read_errors;
        if(this->_is_ok)
        {
            std::printf("MPU-6050: read failed\n");
            this->_is_ok = false;
        }
        return this->_last_raw;
    }

    for(std::int16_t& x : burst)
    {
        this->swap_msb_lsb(x);
    }

    this->_read_errors = 0;
    this->_is_ok = true;
    this->_last_raw = ImuDataRaw {
        .accel = {burst[0], burst[1], burst[2]},
        .gyro = {burst[4], burst[5], burst[6]},
        .temp = burst[3]
    };
    return this->_last_raw;
}

ImuData Mpu6050::read(void)
{
    ImuDataRaw raw {this->read_raw()};

    return {
        .accel = this->accel_from_raw(raw.accel),
        .gyro = this->gyro_from_raw(raw.gyro),
        .temp = this->temp_from_raw(raw.temp)
    };
}

void Mpu6050::set_accel_range(AccelRange range)
{
    static constexpr std::uint8_t REG_ACCEL_CONFIG {0x1C};

    std::uint8_t accel_config;
    this->_i2c->write_blocking(this->_addr, REG_ACCEL_CONFIG, true);
    this->_i2c->read_blocking(this->_addr, accel_config, false);

    static constexpr std::uint8_t SHIFT {3};
    static constexpr std::uint8_t MASK {0x3};
    accel_config &= ~(MASK << SHIFT);
    accel_config |= (static_cast<std::uint8_t>(range) & MASK) << SHIFT;

    this->_i2c->write_blocking(this->_addr, std::array{REG_ACCEL_CONFIG, accel_config}, false);

    this->_accel_sensitivity = this->accel_sensitivity(range);
}
void Mpu6050::set_accel_hpf(AccelHpf hpf)
{
    static constexpr std::uint8_t REG_ACCEL_CONFIG {0x1C};

    std::uint8_t accel_config;
    this->_i2c->write_blocking(this->_addr, REG_ACCEL_CONFIG, true);
    this->_i2c->read_blocking(this->_addr, accel_config, false);

    static constexpr std::uint8_t MASK {0x7};
    accel_config &= ~MASK;
    accel_config |= static_cast<std::uint8_t>(hpf) & MASK;

    this->_i2c->write_blocking(this->_addr, std::array{REG_ACCEL_CONFIG, accel_config}, false);
}
void Mpu6050::set_gyro_range(GyroRange range)
{
    static constexpr std::uint8_t REG_GYRO_CONFIG {0x1B};

    std::uint8_t gyro_config;
    this->_i2c->write_blocking(this->_addr, REG_GYRO_CONFIG, true);
    this->_i2c->read_blocking(this->_addr, gyro_config, false);

    static constexpr std::uint8_t SHIFT {3};
    static constexpr std::uint8_t MASK {0x3};
    gyro_config &= ~(MASK << SHIFT);
    gyro_config |= (static_cast<std::uint8_t>(range) & MASK) << SHIFT;

    this->_i2c->write_blocking(this->_addr, std::array{REG_GYRO_CONFIG, gyro_config}, false);

    this->_gyro_sensitivity = this->gyro_sensitivity(range);
}

Mpu6050::AccelRange Mpu6050::get_accel_range(void) const
{
    static constexpr std::uint8_t REG_ACCEL_CONFIG {0x1C};

    std::uint8_t accel_config;
    this->_i2c->write_blocking(this->_addr, REG_ACCEL_CONFIG, true);
    this->_i2c->read_blocking(this->_addr, accel_config, false);

    static constexpr std::uint8_t SHIFT {3};
    static constexpr std::uint8_t MASK {0x3};
    return static_cast<AccelRange>((accel_config >> SHIFT) & MASK);
}
Mpu6050::AccelHpf Mpu6050::get_accel_hpf(void) const
{
    static constexpr std::uint8_t REG_ACCEL_CONFIG {0x1C};

    std::uint8_t accel_config;
    this->_i2c->write_blocking(this->_addr, REG_ACCEL_CONFIG, true);
    this->_i2c->read_blocking(this->_addr, accel_config, false);

    static constexpr std::uint8_t MASK {0x7};
    return static_cast<AccelHpf>(accel_config & MASK);
}
Mpu6050::GyroRange Mpu6050::get_gyro_range(void) const
{
    static constexpr std::uint8_t REG_GYRO_CONFIG {0x1B};

    std::uint8_t gyro_config;
    this->_i2c->write_blocking(this->_addr, REG_GYRO_CONFIG, true);
    this->_i2c->read_blocking(this->_addr, gyro_config, false);

    static constexpr std::uint8_t SHIFT {3};
    static constexpr std::uint8_t MASK {0x3};
    return static_cast<GyroRange>((gyro_config >> SHIFT) & MASK);
}

std::array<float, 3> Mpu6050::accel_from_raw(std::span<std::int16_t, 3> accel_raw) const
{
    std::array<float, 3> accel;
    
    for(std::size_t i {0}; i < 3; ++i)
    {
        accel[i] = static_cast<float>(accel_raw[i]) / this->_accel_sensitivity;
    }
    
    return accel;
}

std::array<float, 3> Mpu6050::gyro_from_raw(std::span<std::int16_t, 3> gyro_raw) const
{
    std::array<float, 3> gyro;
    
    for(std::size_t i {0}; i < 3; ++i)
    {
        gyro[i] = static_cast<float>(gyro_raw[i]) * (RADS_PER_DEGREE / this->_gyro_sensitivity);
    }
    
    return gyro;
}

float Mpu6050::temp_from_raw(std::int16_t temp_raw) const
{
    return static_cast<float>(temp_raw) / TEMP_SENSITIVITY + TEMP_OFFSET;
}

void Mpu6050::reset() const
{
    if(!this->_i2c)
    {
        // Do nothing if no I2C interface exists
        return;
    }

    // Resets
    static constexpr std::array<std::uint8_t, 2> RESET {0x6B, 0x80};
    this->_i2c->write_blocking(this->_addr, RESET, false);
    // The datasheet asks for 100 ms after a device reset
    sleep_ms(100);

    // Configures internal clock
    static constexpr std::array<std::uint8_t, 2> RUN_INTERNAL_CLOCK {0x6B, 0x00};
    this->_i2c->write_blocking(this->_addr, RUN_INTERNAL_CLOCK, false);
    sleep_ms(10);
}
std::uint8_t Mpu6050::device_id(void) const
{
    static constexpr std::uint8_t WHOAMI {0x75};
    std::uint8_t device_id;
    this->_i2c->write_blocking(this->_addr, WHOAMI, true);
    this->_i2c->read_blocking(this->_addr, device_id, false);
    return device_id;
}
bool Mpu6050::is_connected(void) const
{
    static constexpr std::uint8_t WHOAMI {0x75};
    std::uint8_t device_id {0};
    if(!this->_i2c->write_blocking(this->_addr, WHOAMI, true)
        || !this->_i2c->read_blocking(this->_addr, device_id, false))
    {
        return false;
    }
    // WHO_AM_I is 0x68 on a genuine MPU-6050, but compatible clones report other values (0x70, 0x72, 0x98...).
    // Any answer means a device is there.
    return true;
}

bool Mpu6050::is_ok(void) const
{
    return this->_is_ok;
}

bool Mpu6050::recover(void)
{
    if(this->_is_ok)
    {
        return true;
    }
    for(const std::uint8_t addr : {this->_addr, DEFAULT_SLAVE_ADDRESS, ALTERNATE_SLAVE_ADDRESS})
    {
        this->_addr = addr;
        if(this->configure(this->_accel_range, this->_gyro_range))
        {
            this->_is_ok = true;
            this->_read_errors = 0;
            return true;
        }
    }
    this->_addr = DEFAULT_SLAVE_ADDRESS;
    return false;
}

std::uint8_t Mpu6050::address(void) const
{
    return this->_addr;
}

void Mpu6050::swap_msb_lsb(std::int16_t& x)
{
    if(std::endian::native == std::endian::little)
    {
        std::uint8_t* msb {reinterpret_cast<std::uint8_t*>(&x)};
        std::uint8_t* lsb {msb + 1};
        std::swap(*msb, *lsb);
    }
}

float Mpu6050::accel_sensitivity(AccelRange range)
{
    return ACCEL_SENSITIVITY[static_cast<std::uint8_t>(range)];
}
float Mpu6050::gyro_sensitivity(GyroRange range)
{
    return GYRO_SENSITIVITY[static_cast<std::uint8_t>(range)];
}