// =============================================================================
// files.c — SPIFFS File System Setup
// =============================================================================
// Mounts SPIFFS and, on a normal (non-first) boot, loads persisted application
// state. Ported from LED_Display_Board_ARD's 03_Files.cpp (InitFileSystem /
// InitOperationalObjects).
// =============================================================================

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_spiffs.h"

#include "datetime.h"
#include "files.h"
#include "settings_store.h"

static const char *TAG = "files";

#define FORMAT_COMPLETE_PATH  SPIFFS_BASE_PATH "/FormatComplete.txt"

// -----------------------------------------------------------------------------
// InitOperationalObjects
// Loads all persisted application objects from SPIFFS JSON files.
// Called by InitFileSystem() on a normal (non-first-boot) boot.
//
// TODO(Phase D/E): LoadTheme() / LoadClockNetwork() from ARD's 03_Files.cpp /
// 11_About.cpp once those modules are ported.
// -----------------------------------------------------------------------------
static void InitOperationalObjects(void)
{
    CreateSettingObject();
}

// -----------------------------------------------------------------------------
// SaveGenReport
// Appends a timestamped message to /spiffs/GeneralEvents.txt. Logging is
// gated by the S_SAVELOG setting so it can be disabled at runtime.
// -----------------------------------------------------------------------------
void SaveGenReport(const char *message)
{
    if (!Settings_GetBool(S_SAVELOG)) return;

    char stamp[20];
    GetCurrentDateAndTime(stamp, sizeof(stamp));

    FILE *f = fopen(SPIFFS_BASE_PATH "/GeneralEvents.txt", "a");
    if (!f) return;
    fprintf(f, "%s %s\n", stamp, message);
    fclose(f);
}

// -----------------------------------------------------------------------------
// InitFileSystem
// Mounts SPIFFS (auto-formatting on first mount / corruption). If the
// format-sentinel file (/spiffs/FormatComplete.txt) is absent, this boot is
// treated as a fresh start: the sentinel is written and InitOperationalObjects()
// is skipped. On a normal boot (sentinel present), InitOperationalObjects() is
// called to load all persisted application state.
// Called once from app_main() before any networking is set up.
// -----------------------------------------------------------------------------
void InitFileSystem(void)
{
    ESP_LOGI(TAG, "Mounting SPIFFS...");

    esp_vfs_spiffs_conf_t conf = {
        .base_path              = SPIFFS_BASE_PATH,
        .partition_label        = NULL,
        .max_files               = 8,
        .format_if_mount_failed = true,
    };

    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount or format SPIFFS");
        } else if (ret == ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "Failed to find SPIFFS partition");
        } else {
            ESP_LOGE(TAG, "Failed to initialize SPIFFS (%s)", esp_err_to_name(ret));
        }
        return;
    }

    size_t total = 0, used = 0;
    if (esp_spiffs_info(conf.partition_label, &total, &used) == ESP_OK) {
        ESP_LOGI(TAG, "SPIFFS: %u / %u bytes used", (unsigned)used, (unsigned)total);
    }

    struct stat st;
    if (stat(FORMAT_COMPLETE_PATH, &st) != 0) {
        ESP_LOGI(TAG, "First boot - writing format sentinel");
        FILE *f = fopen(FORMAT_COMPLETE_PATH, "w");
        if (f) {
            fputs("Deleting this file will re-format SPIFFS.\n", f);
            fclose(f);
            ESP_LOGI(TAG, "FormatComplete.txt created");
        } else {
            ESP_LOGE(TAG, "Failed to create %s", FORMAT_COMPLETE_PATH);
        }
    } else {
        ESP_LOGI(TAG, "File system started");
        Files_RecoverTmp();
        InitOperationalObjects();
    }
}

// -----------------------------------------------------------------------------
// Files_WriteAtomic
// Writes data to "<fullPath>.tmp", checks that every byte landed, and only then
// swaps it in for fullPath. A power cut or restart mid-save leaves the old file
// (or, between remove and rename, a complete .tmp that Files_RecoverTmp() puts
// back at the next boot) - never an empty or half-written file.
// -----------------------------------------------------------------------------
bool Files_WriteAtomic(const char *fullPath, const char *data)
{
    if (!fullPath || !data) return false;
    size_t len = strlen(data);
    size_t baseLen = strlen(SPIFFS_BASE_PATH);
    size_t relLen = strlen(fullPath) > baseLen ? strlen(fullPath) - baseLen : 0;

    char tmp[112];
    bool useTmp = relLen + strlen(FILES_TMP_SUFFIX) < 32 &&               // SPIFFS name limit
                  snprintf(tmp, sizeof(tmp), "%s" FILES_TMP_SUFFIX, fullPath) < (int)sizeof(tmp);
    if (!useTmp) {
        FILE *f = fopen(fullPath, "w");
        if (!f) return false;
        bool ok = fwrite(data, 1, len, f) == len;
        if (fclose(f) != 0) ok = false;
        return ok;
    }

    FILE *f = fopen(tmp, "w");
    if (!f) {
        ESP_LOGE(TAG, "Safe write: cannot open %s", tmp);
        return false;
    }
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;

    struct stat st;
    if (ok && (stat(tmp, &st) != 0 || (size_t)st.st_size != len)) ok = false;
    if (!ok) {
        ESP_LOGE(TAG, "Safe write: %s incomplete - old file kept", fullPath);
        remove(tmp);
        return false;
    }

    remove(fullPath);                 // SPIFFS rename will not overwrite
    if (rename(tmp, fullPath) != 0) {
        ESP_LOGE(TAG, "Safe write: rename to %s failed", fullPath);
        return false;
    }
    return true;
}

// -----------------------------------------------------------------------------
// Files_RecoverTmp
// Boot-time clean-up of "<name>.tmp" files left by an interrupted save:
// target missing or empty -> the .tmp is complete, so it becomes the file;
// target present         -> the save never finished, so the .tmp is dropped.
// -----------------------------------------------------------------------------
void Files_RecoverTmp(void)
{
    DIR *dir = opendir(SPIFFS_BASE_PATH);
    if (!dir) return;

    char names[8][40];
    int n = 0;
    struct dirent *ent;
    size_t sfx = strlen(FILES_TMP_SUFFIX);
    while ((ent = readdir(dir)) != NULL && n < 8) {
        size_t l = strlen(ent->d_name);
        if (l > sfx && l < sizeof(names[0]) && strcmp(ent->d_name + l - sfx, FILES_TMP_SUFFIX) == 0) {
            strlcpy(names[n++], ent->d_name, sizeof(names[0]));
        }
    }
    closedir(dir);

    for (int i = 0; i < n; i++) {
        char tmp[96], dst[96];
        snprintf(tmp, sizeof(tmp), SPIFFS_BASE_PATH "/%s", names[i]);
        strlcpy(dst, tmp, sizeof(dst));
        dst[strlen(dst) - sfx] = '\0';

        struct stat st;
        if (stat(dst, &st) != 0 || st.st_size == 0) {
            remove(dst);
            if (rename(tmp, dst) == 0) ESP_LOGW(TAG, "Recovered %s from interrupted save", dst);
        } else {
            remove(tmp);
            ESP_LOGW(TAG, "Dropped unfinished %s", tmp);
        }
    }
}
