// =============================================================================
// zones.c — Alarm zone states pushed by Home Assistant (1.0.8)
// =============================================================================
// See zones.h. The list lives only in RAM: after a restart every zone counts
// as "not open" until Home Assistant's next push (on change / every 5 min).
// =============================================================================

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "cJSON.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "zones.h"

static const char *TAG = "zones";

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static ZoneState s_zones[ZONES_MAX];
static int       s_count = 0;
static int64_t   s_rxUs  = 0;   // esp_timer time of the last push, 0 = never

// Keeps ids/names safe to drop into HTML/JS/CSV: letters, digits and . _ - ( ) space.
static void cleanText(const char *in, char *out, size_t outsz, bool allowSpace)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 1 < outsz; p++) {
        unsigned char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-' || c == '(' || c == ')' || (allowSpace && c == ' ');
        if (ok) out[o++] = (char)c;
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = '\0';
}

static int ageSecondsLocked(void)
{
    if (s_rxUs == 0) return -1;
    return (int)((esp_timer_get_time() - s_rxUs) / 1000000LL);
}

bool Zones_IsOpen(const char *id)
{
    if (!id || !id[0]) return false;
    bool open = false;
    taskENTER_CRITICAL(&s_lock);
    int age = ageSecondsLocked();
    if (age >= 0 && age <= ZONES_MAX_AGE_SEC) {
        for (int i = 0; i < s_count; i++) {
            if (strcmp(s_zones[i].id, id) == 0) { open = s_zones[i].on; break; }
        }
    }
    taskEXIT_CRITICAL(&s_lock);
    return open;
}

int Zones_List(ZoneState *out, int maxOut)
{
    taskENTER_CRITICAL(&s_lock);
    int n = s_count < maxOut ? s_count : maxOut;
    memcpy(out, s_zones, n * sizeof(ZoneState));
    taskEXIT_CRITICAL(&s_lock);
    return n;
}

bool Zones_GetName(const char *id, char *out, size_t outsz)
{
    bool found = false;
    if (outsz) out[0] = '\0';
    taskENTER_CRITICAL(&s_lock);
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_zones[i].id, id) == 0) {
            strlcpy(out, s_zones[i].name, outsz);
            found = true;
            break;
        }
    }
    taskEXIT_CRITICAL(&s_lock);
    return found;
}

// POST /zones — JSON body, see zones.h.
static esp_err_t zones_post_handler(httpd_req_t *req)
{
    int total = req->content_len;
    if (total <= 0 || total > 6000) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Body must be 1-6000 bytes of JSON");
        return ESP_FAIL;
    }
    char *body = malloc(total + 1);
    if (!body) return ESP_FAIL;
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, body + got, total - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) { free(body); return ESP_FAIL; }
        got += r;
    }
    body[got] = '\0';
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *arr = root ? cJSON_GetObjectItemCaseSensitive(root, "zones") : NULL;
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Expected {\"zones\":[...]}");
        return ESP_FAIL;
    }

    ZoneState *tmp = calloc(ZONES_MAX, sizeof(ZoneState));
    if (!tmp) { cJSON_Delete(root); return ESP_FAIL; }
    int n = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (n >= ZONES_MAX) break;
        cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
        cJSON *nm = cJSON_GetObjectItemCaseSensitive(it, "name");
        cJSON *on = cJSON_GetObjectItemCaseSensitive(it, "on");
        if (!cJSON_IsString(id)) continue;
        cleanText(id->valuestring, tmp[n].id, sizeof(tmp[n].id), false);
        if (!tmp[n].id[0]) continue;
        cleanText(cJSON_IsString(nm) ? nm->valuestring : id->valuestring,
                  tmp[n].name, sizeof(tmp[n].name), true);
        tmp[n].on = cJSON_IsTrue(on);
        n++;
    }
    cJSON_Delete(root);

    taskENTER_CRITICAL(&s_lock);
    memcpy(s_zones, tmp, sizeof(ZoneState) * ZONES_MAX);
    s_count = n;
    s_rxUs = esp_timer_get_time();
    taskEXIT_CRITICAL(&s_lock);
    free(tmp);

    ESP_LOGI(TAG, "Zones updated (%d)", n);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "OK");
}

// GET /zones — plain-text view of what the clock knows.
static esp_err_t zones_get_handler(httpd_req_t *req)
{
    ZoneState *tmp = calloc(ZONES_MAX, sizeof(ZoneState));
    if (!tmp) return ESP_FAIL;
    taskENTER_CRITICAL(&s_lock);
    int n = s_count;
    memcpy(tmp, s_zones, sizeof(ZoneState) * ZONES_MAX);
    int age = ageSecondsLocked();
    taskEXIT_CRITICAL(&s_lock);

    httpd_resp_set_type(req, "text/plain");
    char line[160];
    if (age < 0) snprintf(line, sizeof(line), "No zones received since restart\n");
    else snprintf(line, sizeof(line), "%d zones, age %d s%s\n", n, age,
                  age > ZONES_MAX_AGE_SEC ? " (too old - all count as NOT open)" : "");
    httpd_resp_send_chunk(req, line, HTTPD_RESP_USE_STRLEN);
    for (int i = 0; i < n; i++) {
        snprintf(line, sizeof(line), "%-6s %s  (%s)\n", tmp[i].on ? "OPEN" : "closed", tmp[i].name, tmp[i].id);
        httpd_resp_send_chunk(req, line, HTTPD_RESP_USE_STRLEN);
    }
    free(tmp);
    return httpd_resp_send_chunk(req, NULL, 0);
}

void Zones_RegisterRoutes(httpd_handle_t server)
{
    static const httpd_uri_t post_uri = { .uri = "/zones", .method = HTTP_POST, .handler = zones_post_handler };
    static const httpd_uri_t get_uri  = { .uri = "/zones", .method = HTTP_GET,  .handler = zones_get_handler };
    httpd_register_uri_handler(server, &post_uri);
    httpd_register_uri_handler(server, &get_uri);
}
