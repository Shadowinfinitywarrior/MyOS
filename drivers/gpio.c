#include "gpio.h"
#include "driver.h"
#include "../lib/printf.h"

#define GPIO_MAX_PINS 64

static gpio_t gpio;
static uint64_t gpio_bank_state = 0;

int gpio_init(void) {
    gpio.base_addr = 0;
    gpio.bank = 0;
    gpio_bank_state = 0;
    driver_register("gpio", "bus", "ready", "Platform GPIO Bank Controller");
    kprintf("[GPIO] Platform GPIO controller initialized (%d pins)\n", GPIO_MAX_PINS);
    return 0;
}

void gpio_set(int pin, int val) {
    if (pin < 0 || pin >= GPIO_MAX_PINS) return;
    if (val) gpio_bank_state |= (1ULL << pin);
    else     gpio_bank_state &= ~(1ULL << pin);
}

int gpio_get(int pin) {
    if (pin < 0 || pin >= GPIO_MAX_PINS) return -1;
    return (gpio_bank_state >> pin) & 1;
}
