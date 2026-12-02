// Favorites and recent app ids for the home launcher. Packed as a single
// NVS blob so the emulator's localStorage-backed NVS stays one key.

#include <string.h>
#include "esp_log.h"
#include "nvs.h"
#include "launcher_prefs.h"

static const char *TAG = "launcher";

typedef struct {
    uint8_t n_favs;
    uint8_t n_recent;
    char favs[LAUNCHER_FAV_MAX][LAUNCHER_ID_MAX];
    char recent[LAUNCHER_RECENT_MAX][LAUNCHER_ID_MAX];
} prefs_blob_t;

static prefs_blob_t s_prefs;
static bool s_loaded;

static void clamp(void)
{
    if (s_prefs.n_favs > LAUNCHER_FAV_MAX) {
        s_prefs.n_favs = LAUNCHER_FAV_MAX;
    }
    if (s_prefs.n_recent > LAUNCHER_RECENT_MAX) {
        s_prefs.n_recent = LAUNCHER_RECENT_MAX;
    }
    for (int i = 0; i < s_prefs.n_favs; i++) {
        s_prefs.favs[i][LAUNCHER_ID_MAX - 1] = 0;
    }
    for (int i = 0; i < s_prefs.n_recent; i++) {
        s_prefs.recent[i][LAUNCHER_ID_MAX - 1] = 0;
    }
}

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "can't open NVS");
        return;
    }
    nvs_set_blob(h, "prefs", &s_prefs, sizeof(s_prefs));
    nvs_commit(h);
    nvs_close(h);
}

void launcher_prefs_load(void)
{
    if (s_loaded) {
        return;
    }
    memset(&s_prefs, 0, sizeof(s_prefs));
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_prefs);
        if (nvs_get_blob(h, "prefs", &s_prefs, &n) != ESP_OK || n != sizeof(s_prefs)) {
            memset(&s_prefs, 0, sizeof(s_prefs));
        }
        nvs_close(h);
    }
    clamp();
    s_loaded = true;
}

bool launcher_fav_has(const char *id)
{
    if (!id || !id[0]) {
        return false;
    }
    launcher_prefs_load();
    for (int i = 0; i < s_prefs.n_favs; i++) {
        if (!strcmp(s_prefs.favs[i], id)) {
            return true;
        }
    }
    return false;
}

bool launcher_fav_toggle(const char *id)
{
    if (!id || !id[0]) {
        return false;
    }
    launcher_prefs_load();
    for (int i = 0; i < s_prefs.n_favs; i++) {
        if (!strcmp(s_prefs.favs[i], id)) {
            memmove(&s_prefs.favs[i], &s_prefs.favs[i + 1],
                    (s_prefs.n_favs - i - 1) * sizeof(s_prefs.favs[0]));
            s_prefs.n_favs--;
            save();
            return false;
        }
    }
    if (s_prefs.n_favs >= LAUNCHER_FAV_MAX) {
        // Drop oldest favorite to make room.
        memmove(&s_prefs.favs[0], &s_prefs.favs[1],
                (LAUNCHER_FAV_MAX - 1) * sizeof(s_prefs.favs[0]));
        s_prefs.n_favs = LAUNCHER_FAV_MAX - 1;
    }
    strlcpy(s_prefs.favs[s_prefs.n_favs], id, LAUNCHER_ID_MAX);
    s_prefs.n_favs++;
    save();
    return true;
}

int launcher_fav_count(void)
{
    launcher_prefs_load();
    return s_prefs.n_favs;
}

const char *launcher_fav_at(int i)
{
    launcher_prefs_load();
    return (i >= 0 && i < s_prefs.n_favs) ? s_prefs.favs[i] : NULL;
}

void launcher_recent_push(const char *id)
{
    if (!id || !id[0]) {
        return;
    }
    launcher_prefs_load();
    // Remove existing entry, then insert at front.
    for (int i = 0; i < s_prefs.n_recent; i++) {
        if (!strcmp(s_prefs.recent[i], id)) {
            memmove(&s_prefs.recent[i], &s_prefs.recent[i + 1],
                    (s_prefs.n_recent - i - 1) * sizeof(s_prefs.recent[0]));
            s_prefs.n_recent--;
            break;
        }
    }
    if (s_prefs.n_recent >= LAUNCHER_RECENT_MAX) {
        s_prefs.n_recent = LAUNCHER_RECENT_MAX - 1;
    }
    memmove(&s_prefs.recent[1], &s_prefs.recent[0],
            s_prefs.n_recent * sizeof(s_prefs.recent[0]));
    strlcpy(s_prefs.recent[0], id, LAUNCHER_ID_MAX);
    s_prefs.n_recent++;
    save();
}

int launcher_recent_count(void)
{
    launcher_prefs_load();
    return s_prefs.n_recent;
}

const char *launcher_recent_at(int i)
{
    launcher_prefs_load();
    return (i >= 0 && i < s_prefs.n_recent) ? s_prefs.recent[i] : NULL;
}
