#ifndef DISPLAY_H
#define DISPLAY_H

/*
 * Interface for the Mini 12864 panel attached directly to the SKR mainboard.
 * The module has no MCU, startup code, linker script, scheduler, or separate
 * firmware image.
 */
void display_module_initialize_hardware(void);

/* Run bounded LCD, encoder, and button service work. */
void display_module_run_background_tasks(void);

/* Run bounded buzzer, RGB LED, or backlight feedback work. */
void display_module_run_feedback_tasks(void);

#endif // DISPLAY_MODULE_H
