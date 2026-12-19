// Nameplate layout for the 320×202 app root under the status bar.
#include "nameplate_layout.h"

#include <string.h>

static int clamp_size(int size)
{
    if (size < 0 || size >= NP_SIZE_COUNT) {
        return NP_SIZE_MEDIUM;
    }
    return size;
}

void nameplate_layout(int size, int name_w, int name_h, int title_h,
                      nameplate_layout_t *out)
{
    memset(out, 0, sizeof(*out));
    size = clamp_size(size);
    if (name_h < 1) {
        name_h = 20;
    }
    if (title_h < 1) {
        title_h = 14;
    }
    if (name_w < 0) {
        name_w = 0;
    }

    out->show_qr = true;
    out->name_x = 8;
    out->name_w = NP_VIEW_W - 16;
    out->title_x = 8;
    out->title_w = NP_VIEW_W - 16;
    out->name_scale = 256;

    switch (size) {
    case NP_SIZE_SMALL:
        out->name_px = 20;
        out->title_px = 14;
        break;
    case NP_SIZE_MEDIUM:
        out->name_px = 32;
        out->title_px = 20;
        break;
    case NP_SIZE_LARGE:
        out->name_px = 32;
        out->title_px = 20;
        break;
    case NP_SIZE_FULL:
    default:
        out->name_px = 32;
        out->title_px = 20;
        // Grow the 32 px name when the scaled line still fits the panel.
        if (name_w > 0 && (name_w * 3) / 2 <= out->name_w) {
            out->name_scale = 384;  // 150%
        }
        break;
    }

    int drawn_w = name_w;
    int drawn_h = name_h;
    if (out->name_scale != 256) {
        drawn_w = (name_w * out->name_scale + 255) / 256;
        drawn_h = (name_h * out->name_scale + 255) / 256;
    }
    out->name_wrap = drawn_w > out->name_w;
    out->name_h = out->name_wrap ? drawn_h * 2 + 2 : drawn_h;
    if (out->name_h < out->name_px) {
        out->name_h = out->name_px;
    }
    out->title_h = title_h;

    out->name_y = 4;
    out->title_y = out->name_y + out->name_h + 2;

    int below = out->title_y + out->title_h + 6;
    int qr_box = NP_QR_BOX;
    int qr_size = NP_QR_SIZE;
    int room = NP_VIEW_H - below - 16;  // leave a caption line
    if (room < qr_box) {
        qr_box = room > 72 ? room : 72;
        qr_size = qr_box - 12;
        if (qr_size < 64) {
            qr_size = 64;
        }
    }
    out->qr_box = qr_box;
    out->qr_size = qr_size;
    out->qr_x = 8;
    out->qr_y = below;
    out->cap_x = 4;
    out->cap_y = out->qr_y + out->qr_box + 2;
    out->cap_w = out->qr_box + 12;
    if (out->cap_y + 12 > NP_VIEW_H) {
        out->cap_y = NP_VIEW_H - 12;
    }

    out->edit_x = out->qr_x + out->qr_box + 10;
    out->edit_y = out->qr_y + 8;
    out->edit_w = NP_VIEW_W - out->edit_x - 8;
    if (out->edit_w < 80) {
        out->edit_w = 80;
    }
}
