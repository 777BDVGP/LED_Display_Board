// =============================================================================
// weather.c — Weather line pushed by Home Assistant (1.0.6)
// =============================================================================
// See weather.h. The line lives only in RAM: after a restart the clock shows
// "No weather from HA" until Home Assistant's next push (every 15 min).
// =============================================================================

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_timer.h"

#include "font5x7.h"
#include "weather.h"

static const char *TAG = "weather";

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static char    s_text[WEATHER_TEXT_LEN] = "";
static int64_t s_rxUs = 0;   // esp_timer time of the last push, 0 = never

void Weather_Set(const char *in)
{
    char clean[WEATHER_TEXT_LEN];
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o < sizeof(clean) - 1; p++) {
        if (p[0] == 0xC2 && p[1] == 0xB0) {          // UTF-8 "°"
            clean[o++] = FONT_DEGREE;
            p++;
        } else if (*p >= 0x20 && *p <= 0x7E) {
            clean[o++] = (char)*p;
        } else if (*p == '\n' || *p == '\r' || *p == '\t') {
            clean[o++] = ' ';
        }
        // any other byte (rest of a UTF-8 sequence) is dropped
    }
    while (o > 0 && clean[o - 1] == ' ') o--;
    clean[o] = '\0';

    taskENTER_CRITICAL(&s_lock);
    memcpy(s_text, clean, o + 1);
    s_rxUs = esp_timer_get_time();
    taskEXIT_CRITICAL(&s_lock);

    ESP_LOGI(TAG, "New weather line (%u chars)", (unsigned)o);
}

static int ageSeconds(void)
{
    if (s_rxUs == 0) return -1;
    return (int)((esp_timer_get_time() - s_rxUs) / 1000000LL);
}

bool Weather_GetFresh(char *buf, size_t len)
{
    bool ok;
    taskENTER_CRITICAL(&s_lock);
    int age = ageSeconds();
    ok = (age >= 0 && age <= WEATHER_MAX_AGE_SEC && s_text[0] != '\0');
    if (ok) strlcpy(buf, s_text, len);
    taskEXIT_CRITICAL(&s_lock);
    if (!ok && len) buf[0] = '\0';
    return ok;
}

// POST /weather — body is the line itself (text/plain).
static esp_err_t weather_post_handler(httpd_req_t *req)
{
    char body[WEATHER_TEXT_LEN * 2]; // room for UTF-8 before cleaning
    int total = req->content_len;
    if (total <= 0 || total >= (int)sizeof(body)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Body must be 1-319 bytes of text");
        return ESP_FAIL;
    }
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, body + got, total - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) return ESP_FAIL;
        got += r;
    }
    body[got] = '\0';
    Weather_Set(body);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "OK");
}

// GET /weather — what the button would show now.
static esp_err_t weather_get_handler(httpd_req_t *req)
{
    char text[WEATHER_TEXT_LEN];
    char out[WEATHER_TEXT_LEN + 64];
    taskENTER_CRITICAL(&s_lock);
    strlcpy(text, s_text, sizeof(text));
    int age = ageSeconds();
    taskEXIT_CRITICAL(&s_lock);
    for (char *p = text; *p; p++) if (*p == FONT_DEGREE) *p = '*'; // plain-ASCII view
    if (age < 0) snprintf(out, sizeof(out), "No weather received since restart\n");
    else         snprintf(out, sizeof(out), "%s\nAge: %d s%s\n", text, age,
                          age > WEATHER_MAX_AGE_SEC ? " (too old - button shows: No weather from HA)" : "");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, out);
}

void Weather_RegisterRoutes(httpd_handle_t server)
{
    static const httpd_uri_t post_uri = { .uri = "/weather", .method = HTTP_POST, .handler = weather_post_handler };
    static const httpd_uri_t get_uri  = { .uri = "/weather", .method = HTTP_GET,  .handler = weather_get_handler };
    httpd_register_uri_handler(server, &post_uri);
    httpd_register_uri_handler(server, &get_uri);
}
