// Shared ROM browser for the badge emulators. See rom_browser.h.

#include "rom_browser.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_log.h"
#include "nvs.h"

#include "core/ui.h"

static const char *TAG = "rombrowse";

// Trailing dump tags / regions that sd_put leaves after stripping "()"/",".
static const char *const s_tags[] = {
    "USA", "Japan", "Europe", "World", "Unl", "Unlicensed",
    "SGB", "Enhanced", "Rev", "RevA", "RevB", "Rev1", "Rev2",
    "Proto", "Beta", "Sample", "Demo", "Hack",
    "En", "Fr", "De", "Es", "It", "Pt", "Nl", "Sv", "No", "Da", "Fi",
    "Zh", "Ko", "Ru", "Ja", "EnFr", "EnEs",
    NULL,
};

static bool path_join(char *out, size_t n, const char *dir, const char *name)
{
    size_t dl = strlen(dir), nl = strlen(name);
    if (dl + 1 + nl >= n) {
        return false;
    }
    memcpy(out, dir, dl);
    out[dl] = '/';
    memcpy(out + dl + 1, name, nl + 1);
    return true;
}

static const char *basename_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool file_exists(const char *path)
{
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool is_tag(const char *tok)
{
    for (int i = 0; s_tags[i]; i++) {
        if (!strcasecmp(tok, s_tags[i])) {
            return true;
        }
    }
    // RevN / v1.1 style leftovers already handled; bare "v1" kept.
    return false;
}

void rom_browser_title(const char *filename_or_path, char *out, size_t n)
{
    if (!out || n == 0) {
        return;
    }
    out[0] = 0;
    if (!filename_or_path || !filename_or_path[0]) {
        return;
    }

    char buf[ROM_BROWSER_NAME_MAX];
    strlcpy(buf, basename_of(filename_or_path), sizeof(buf));

    char *dot = strrchr(buf, '.');
    if (dot && dot != buf) {
        *dot = 0;
    }

    // "II_-_The" → "II - The"
    for (char *p = buf; *p; ) {
        if (p[0] == '_' && p[1] == '-' && p[2] == '_') {
            p[0] = ' ';
            p[1] = '-';
            p[2] = ' ';
            p += 3;
        } else {
            p++;
        }
    }
    for (char *p = buf; *p; p++) {
        if (*p == '_') {
            *p = ' ';
        }
    }

    // Collapse spaces and trim.
    char clean[ROM_BROWSER_NAME_MAX];
    size_t j = 0;
    bool space = true;
    for (size_t i = 0; buf[i] && j + 1 < sizeof(clean); i++) {
        if (buf[i] == ' ' || buf[i] == '\t') {
            if (!space) {
                clean[j++] = ' ';
                space = true;
            }
        } else {
            clean[j++] = buf[i];
            space = false;
        }
    }
    while (j > 0 && clean[j - 1] == ' ') {
        j--;
    }
    clean[j] = 0;

    // Strip trailing region / language tags repeatedly.
    for (;;) {
        char *sp = strrchr(clean, ' ');
        char *tok = sp ? sp + 1 : clean;
        if (!tok[0] || !is_tag(tok)) {
            break;
        }
        if (sp) {
            *sp = 0;
        } else {
            clean[0] = 0;
            break;
        }
        // Trim trailing space left behind.
        size_t L = strlen(clean);
        while (L > 0 && clean[L - 1] == ' ') {
            clean[--L] = 0;
        }
    }

    // Drop a dangling "." after tag strip ("Bros." stays; lone "." gone).
    size_t L = strlen(clean);
    while (L > 0 && clean[L - 1] == ' ') {
        clean[--L] = 0;
    }

    if (!clean[0]) {
        strlcpy(out, basename_of(filename_or_path), n);
        return;
    }
    strlcpy(out, clean, n);
}

static void load_last(rom_browser_t *b)
{
    b->last[0] = 0;
    if (!b->nvs_ns[0]) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open(b->nvs_ns, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t len = sizeof(b->last);
    if (nvs_get_str(h, "last", b->last, &len) != ESP_OK) {
        b->last[0] = 0;
    }
    nvs_close(h);
}

void rom_browser_remember(rom_browser_t *b, const char *path)
{
    if (!b || !path || !path[0]) {
        return;
    }
    strlcpy(b->last, path, sizeof(b->last));
    if (!b->nvs_ns[0]) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open(b->nvs_ns, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_set_str(h, "last", b->last) == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
}

void rom_browser_init(rom_browser_t *b, const char *root, const char *nvs_ns,
                      rom_browser_match_fn match)
{
    memset(b, 0, sizeof(*b));
    strlcpy(b->root, root && root[0] ? root : "/sdcard/roms", sizeof(b->root));
    strlcpy(b->cwd, b->root, sizeof(b->cwd));
    if (nvs_ns) {
        strlcpy(b->nvs_ns, nvs_ns, sizeof(b->nvs_ns));
    }
    b->match = match;
    b->focus = -1;
    load_last(b);
}

void rom_browser_reset(rom_browser_t *b)
{
    if (!b) {
        return;
    }
    strlcpy(b->cwd, b->root, sizeof(b->cwd));
    b->count = 0;
    b->focus = -1;
    load_last(b);
}

bool rom_browser_at_root(const rom_browser_t *b)
{
    return b && strcmp(b->cwd, b->root) == 0;
}

bool rom_browser_up(rom_browser_t *b)
{
    if (!b || rom_browser_at_root(b)) {
        return false;
    }
    char *slash = strrchr(b->cwd, '/');
    if (!slash) {
        strlcpy(b->cwd, b->root, sizeof(b->cwd));
        return true;
    }
    *slash = 0;
    if (strlen(b->cwd) < strlen(b->root) ||
        strncmp(b->cwd, b->root, strlen(b->root)) != 0) {
        strlcpy(b->cwd, b->root, sizeof(b->cwd));
    }
    return true;
}

bool rom_browser_enter_dir(rom_browser_t *b, int index)
{
    if (!b || index < 0 || index >= b->count) {
        return false;
    }
    const rom_browser_ent_t *e = &b->ents[index];
    if (e->is_up) {
        return rom_browser_up(b);
    }
    if (!e->is_dir) {
        return false;
    }
    strlcpy(b->cwd, e->path, sizeof(b->cwd));
    return true;
}

const char *rom_browser_rom_path(const rom_browser_t *b, int index)
{
    if (!b || index < 0 || index >= b->count) {
        return NULL;
    }
    const rom_browser_ent_t *e = &b->ents[index];
    if (e->is_dir || e->is_up) {
        return NULL;
    }
    return e->path;
}

const char *rom_browser_rel_cwd(const rom_browser_t *b)
{
    static char rel[ROM_BROWSER_PATH_MAX];
    if (!b) {
        return "/";
    }
    size_t rl = strlen(b->root);
    if (!strncmp(b->cwd, b->root, rl)) {
        const char *rest = b->cwd + rl;
        if (!rest[0]) {
            return "/";
        }
        strlcpy(rel, rest, sizeof(rel));
        return rel;
    }
    return b->cwd;
}

static int cmp_ent(const void *a, const void *b)
{
    const rom_browser_ent_t *ea = a, *eb = b;
    if (ea->is_last != eb->is_last) {
        return ea->is_last ? -1 : 1;
    }
    if (ea->is_up != eb->is_up) {
        return ea->is_up ? -1 : 1;
    }
    if (ea->is_dir != eb->is_dir) {
        return ea->is_dir ? -1 : 1;
    }
    return strcasecmp(ea->name, eb->name);
}

static bool parent_of_last_is_cwd(const rom_browser_t *b)
{
    if (!b->last[0]) {
        return false;
    }
    const char *base = basename_of(b->last);
    size_t parent_len = (size_t)(base - b->last);
    if (parent_len == 0) {
        return false;
    }
    // parent path without trailing slash
    parent_len--;
    return parent_len == strlen(b->cwd) && !strncmp(b->last, b->cwd, parent_len);
}

void rom_browser_scan(rom_browser_t *b)
{
    b->count = 0;
    b->focus = -1;
    memset(b->ents, 0, sizeof(b->ents));

    bool last_ok = b->last[0] && b->match && b->match(basename_of(b->last)) &&
                   file_exists(b->last);
    bool last_here = last_ok && parent_of_last_is_cwd(b);

    // Pinned last-played when at root and the file lives elsewhere.
    if (last_ok && !last_here && rom_browser_at_root(b) &&
        b->count < ROM_BROWSER_MAX_ENTS) {
        rom_browser_ent_t *e = &b->ents[b->count++];
        strlcpy(e->name, basename_of(b->last), sizeof(e->name));
        strlcpy(e->path, b->last, sizeof(e->path));
        e->is_last = true;
        b->focus = 0;
    }

    if (!rom_browser_at_root(b) && b->count < ROM_BROWSER_MAX_ENTS) {
        rom_browser_ent_t *e = &b->ents[b->count++];
        strlcpy(e->name, "..", sizeof(e->name));
        strlcpy(e->path, b->cwd, sizeof(e->path));
        e->is_dir = true;
        e->is_up = true;
    }

    DIR *d = opendir(b->cwd);
    if (!d) {
        ESP_LOGW(TAG, "opendir %s failed", b->cwd);
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) && b->count < ROM_BROWSER_MAX_ENTS) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) {
            continue;
        }
        if (de->d_name[0] == '.') {
            continue;
        }
        if (strlen(de->d_name) >= ROM_BROWSER_NAME_MAX) {
            continue;
        }
        char full[ROM_BROWSER_PATH_MAX];
        if (!path_join(full, sizeof(full), b->cwd, de->d_name)) {
            continue;
        }
        struct stat st;
        if (stat(full, &st) != 0) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            rom_browser_ent_t *e = &b->ents[b->count++];
            strlcpy(e->name, de->d_name, sizeof(e->name));
            strlcpy(e->path, full, sizeof(e->path));
            e->is_dir = true;
            continue;
        }
        if (!S_ISREG(st.st_mode) || !b->match || !b->match(de->d_name)) {
            continue;
        }
        rom_browser_ent_t *e = &b->ents[b->count++];
        strlcpy(e->name, de->d_name, sizeof(e->name));
        strlcpy(e->path, full, sizeof(e->path));
        if (last_here && !strcmp(full, b->last)) {
            e->is_last = true;
        }
    }
    closedir(d);

    if (b->count > 1) {
        qsort(b->ents, (size_t)b->count, sizeof(b->ents[0]), cmp_ent);
    }

    // Focus last-played after sort.
    if (last_ok) {
        for (int i = 0; i < b->count; i++) {
            if (b->ents[i].is_last ||
                (!b->ents[i].is_dir && !strcmp(b->ents[i].path, b->last))) {
                b->ents[i].is_last = true;
                b->focus = i;
                break;
            }
        }
    }

    ESP_LOGI(TAG, "scan %s (%d entries, last=%s)", b->cwd, b->count,
             b->last[0] ? basename_of(b->last) : "-");
}

void rom_browser_fill_row(const rom_browser_t *b, int i, ui_row_t *row)
{
    if (!b || !row || i < 0 || i >= b->count) {
        return;
    }
    const rom_browser_ent_t *e = &b->ents[i];
    memset(row, 0, sizeof(*row));

    if (e->is_up) {
        strlcpy(row->title, "..", sizeof(row->title));
        strlcpy(row->sub, "Parent folder", sizeof(row->sub));
        strlcpy(row->right, "up", sizeof(row->right));
        row->right_color = COL_DIM;
        row->title_color = COL_AQUA;
        return;
    }
    if (e->is_dir) {
        strlcpy(row->title, e->name, sizeof(row->title));
        strlcpy(row->sub, "Folder", sizeof(row->sub));
        strlcpy(row->right, "dir", sizeof(row->right));
        row->right_color = COL_AQUA;
        row->title_color = COL_AQUA;
        return;
    }

    rom_browser_title(e->name, row->title, sizeof(row->title));
    if (e->is_last) {
        strlcpy(row->sub, "Last played", sizeof(row->sub));
        strlcpy(row->right, "last", sizeof(row->right));
        row->right_color = COL_GREEN;
    } else {
        strlcpy(row->sub, e->name, sizeof(row->sub));
    }
}
