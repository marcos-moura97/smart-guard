#include <device/gpio.hpp>

#ifdef PICO_BOARD_PICO2_W
#include <pico/cyw43_arch.h>

CywLed::CywLed(bool on):
    _on(on)
{
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

void CywLed::write(bool on)
{
    this->_on = on;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

void CywLed::toggle(void)
{
    this->write(!this->_on);
}
#endif
