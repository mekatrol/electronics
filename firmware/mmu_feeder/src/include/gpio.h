#ifndef GPIO_H
#define GPIO_H

#include <stdbool.h>
#include <stdint.h>

void gpio_configure_output(uint32_t pin, bool initial_high);
void gpio_configure_input(uint32_t pin, bool pull_up);
bool gpio_read(uint32_t pin);
void gpio_write(uint32_t pin, bool high);

#endif // GPIO_H
