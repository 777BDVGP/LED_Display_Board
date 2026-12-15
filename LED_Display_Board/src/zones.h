// =============================================================================
// zones.h — Alarm zone states pushed by Home Assistant (1.0.8)
// =============================================================================
// Home Assistant POSTs the full list of Olarm zones (JSON) to /zones on every
// zone change and every 5 minutes:
//   {"zones":[{"id":"binary_sensor.house_zone_17_backdoor",
//              "name":"17 Back door","on":true}, ...]}
// The clock keeps the latest list in RAM with the time it arrived. A Valid
// Period of kind "Zone open" asks Zones_IsOpen() at the moment its reminder
// is due: the reminder only shows when the zone is open (on) right then.
//
//   POST /zones   body = JSON above (max ZONES_MAX entries)
//   GET  /zones   shows the stored list and its age (for checking)
// =============================================================================

#ifndef ZONES_H
#define ZONES_H

#include <stdbool.h>
#include <stddef.h>

#include "esp_http_server.h"

#define ZONES_MAX           40
#define ZONE_ID_LEN         64
#define ZONE_NAME_LEN       40
#define ZONES_MAX_AGE_SEC   (15 * 60)   // older than this -> treated as "not open"

typedef struct {
    char id[ZONE_ID_LEN];
    char name[ZONE_NAME_LEN];
    bool on;
} ZoneState;

// True only if the zone is in the latest list, the list is fresh
// (<= ZONES_MAX_AGE_SEC) and the zone is on/open. Anything unknown -> false,
// so a reminder is skipped rather than shown by mistake.
bool Zones_IsOpen(const char *id);

// Copies the latest list (fresh or not) into out; returns the count.
int Zones_List(ZoneState *out, int maxOut);

// Display name for id ("" if unknown). Returns true if found.
bool Zones_GetName(const char *id, char *out, size_t outsz);

void Zones_RegisterRoutes(httpd_handle_t server);

#endif // ZONES_H
