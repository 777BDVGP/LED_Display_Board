// =============================================================================
// weather.h — Weather line pushed by Home Assistant (1.0.6)
// =============================================================================
// Home Assistant POSTs one plain-text line to /weather, e.g.
//   "Partly cloudy, Max 20.4° Now 14.1° Rain 100%"
// The clock keeps the latest line in RAM with the time it arrived. When no
// message is showing, a press of the TERM_BUTTON scrolls it (DisplayTask).
//
//   POST /weather   body = the line (UTF-8, max WEATHER_TEXT_LEN-1 bytes)
//   GET  /weather   shows the stored line and its age (for checking)
// =============================================================================

#ifndef WEATHER_H
#define WEATHER_H

#include <stdbool.h>
#include <stddef.h>

#include "esp_http_server.h"

#define WEATHER_TEXT_LEN     160
#define WEATHER_MAX_AGE_SEC  (2 * 60 * 60)   // older than this -> "No weather from HA"

// Stores a new line. UTF-8 "°" becomes FONT_DEGREE; other non-ASCII is dropped.
void Weather_Set(const char *utf8Text);

// Copies the stored line into buf. Returns false (buf = "") when nothing has
// arrived yet or the line is older than WEATHER_MAX_AGE_SEC.
bool Weather_GetFresh(char *buf, size_t len);

void Weather_RegisterRoutes(httpd_handle_t server);

#endif // WEATHER_H
