/* Own the text and lifetime of the status dialog. The panel decides which
 * LCD page to draw and producers supply their own message text.
 */

#include "status_message.h"
#include "feeder_home.h"

enum {
  STATUS_MILLISECONDS_PER_SECOND = 1000u, /* Convert saved seconds to clock ticks. */
};

static char message[FEEDER_HOME_COLUMNS + 1u]; /* One LCD row and its terminator. */
static uint32_t shown_at_ms;                   /* Millisecond tick when the latest post arrived. */
static uint32_t duration_ms;                   /* Interval captured at posting. Zero means expired. */

void status_message_show(const char *text, uint32_t now_ms, uint8_t seconds) {
  /* Copy only the visible columns so a long string cannot overrun the row
   * and temporary caller buffers need not outlive the post.
   */
  uint8_t column = 0u;
  while (column < FEEDER_HOME_COLUMNS && text[column] != '\0') {
    message[column] = text[column];
    ++column;
  }
  message[column] = '\0';

  /* Replace the previous interval along with the text. */
  shown_at_ms = now_ms;
  duration_ms = (uint32_t)seconds * STATUS_MILLISECONDS_PER_SECOND;
}

const char *status_message_text(uint32_t now_ms) {
  /* Unsigned elapsed time works across millisecond tick rollover. Retire
   * expired posts so they cannot reappear on a later rollover.
   */
  if (now_ms - shown_at_ms >= duration_ms) {
    duration_ms = 0u;
    message[0] = '\0';
  }
  return message;
}


bool status_message_dismiss(uint32_t now_ms) {
  /* Check the deadline before consuming the press, then retire the post so
   * subsequent input and display passes both see the underlying screen.
   */
  if (status_message_text(now_ms)[0] == '\0') {
    return false;
  }
  duration_ms = 0u;
  message[0] = '\0';
  return true;
}
