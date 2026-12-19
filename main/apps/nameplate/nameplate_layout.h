// Nameplate 320×218 layout (host-testable). Status bar stays with the OS.
#pragma once

#include <stdbool.h>

#define NP_VIEW_W           320
#define NP_VIEW_H           202
#define NP_QR_SIZE          120
#define NP_QR_BOX           132

enum {
    NP_SIZE_SMALL = 0,
    NP_SIZE_MEDIUM,
    NP_SIZE_LARGE,
    NP_SIZE_FULL,
    NP_SIZE_COUNT
};

typedef struct {
    int name_px;            // unscaled name font height
    int title_px;
    int name_scale;         // 256 = 100%; Full may grow the name
    int name_x, name_y, name_w, name_h;
    int title_x, title_y, title_w, title_h;
    int qr_x, qr_y, qr_box, qr_size;
    int cap_x, cap_y, cap_w;
    int edit_x, edit_y, edit_w;
    bool show_qr;
    bool name_wrap;
} nameplate_layout_t;

// name_w / name_h are the unscaled measured name size. title_h is the title
// font height. Unknown sizes fall back to Medium.
void nameplate_layout(int size, int name_w, int name_h, int title_h,
                      nameplate_layout_t *out);
