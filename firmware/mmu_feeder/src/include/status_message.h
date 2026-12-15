/* Timed panel dialog shared by foreground message producers and the renderer. */
#ifndef STATUS_MESSAGE_H
#define STATUS_MESSAGE_H

#include <stdbool.h>
#include <stdint.h>

/* The Setup picker and SD format use whole seconds. Keep the shortest choice
 * readable and cap long messages at one minute.
 */
enum {
  STATUS_MESSAGE_MIN_SECONDS = 1u,
  STATUS_MESSAGE_MAX_SECONDS = 60u,
  STATUS_MESSAGE_DEFAULT_SECONDS = 1u, /* Initial dialog duration in seconds. */
};

/* Copy text for the dialog and start a fresh interval, even for repeated
 * text. The caller can release the source string after this call.
 * Pass the current millisecond tick and the committed duration in seconds.
 */
void status_message_show(const char *text, uint32_t now_ms, uint8_t seconds);

/* Return the current dialog text, clearing expired messages. The module
 * owns the returned buffer, and later calls can overwrite its contents.
 */
const char *status_message_text(uint32_t now_ms);

/* Close a live dialog and return true so the panel can consume the click.
 * Expired dialogs release the click to the underlying screen.
 */
bool status_message_dismiss(uint32_t now_ms);

#endif
