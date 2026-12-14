/* Digital pin access for LPC1769 pins encoded as port times 32 plus bit.
 * Output setup chooses the starting level before driving the pin. An input
 * can use an internal pull-up, which weakly holds the line high when nothing
 * is driving it.
 */

#ifndef GPIO_H
#define GPIO_H

#include <stdbool.h>
#include <stdint.h>

void gpio_configure_output(uint32_t pin, bool initial_high);
void gpio_configure_input(uint32_t pin, bool pull_up);
bool gpio_read(uint32_t pin);
void gpio_write(uint32_t pin, bool high);

#endif // GPIO_H
