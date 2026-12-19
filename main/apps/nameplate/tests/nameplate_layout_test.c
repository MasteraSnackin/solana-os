/* Host tests for Nameplate layout.
 *   cc -std=c11 -Wall -Wextra -Werror -O1 -I.. \
 *      nameplate_layout_test.c ../nameplate_layout.c -o /tmp/nameplate_layout_test
 */
#include <stdio.h>

#include "../nameplate_layout.h"

static int fails;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        fails++;
    }
}

static int inside(int x, int y, int w, int h)
{
    return x >= 0 && y >= 0 && w > 0 && h > 0 &&
           x + w <= NP_VIEW_W && y + h <= NP_VIEW_H;
}

int main(void)
{
    nameplate_layout_t lay;

    /* "Dave Cheng" at 32 px is wider than the old side column (~144). */
    nameplate_layout(NP_SIZE_MEDIUM, 196, 32, 20, &lay);
    expect(lay.show_qr, "medium keeps the contact QR");
    expect(lay.name_w >= 280, "medium name uses the panel width");
    expect(!lay.name_wrap, "Dave Cheng stays one line at medium");
    expect(lay.name_px == 32, "medium name is the 32 px face");
    expect(inside(lay.name_x, lay.name_y, lay.name_w, lay.name_h), "medium name stays on panel");
    expect(inside(lay.qr_x, lay.qr_y, lay.qr_box, lay.qr_box), "medium QR stays on panel");
    expect(lay.qr_y >= lay.title_y + lay.title_h, "QR sits below the title");
    expect(lay.name_y < lay.title_y, "title sits under the name");

    nameplate_layout(NP_SIZE_SMALL, 130, 20, 14, &lay);
    expect(lay.name_px == 20, "small uses the 20 px name");
    expect(lay.show_qr, "small keeps the QR");
    expect(lay.name_w >= 280, "small name still spans the panel");

    nameplate_layout(NP_SIZE_LARGE, 196, 32, 20, &lay);
    expect(lay.show_qr, "large keeps the QR");
    expect(lay.name_px == 32, "large name stays 32 px");
    expect(!lay.name_wrap, "large keeps Dave Cheng on one line");

    nameplate_layout(NP_SIZE_FULL, 196, 32, 20, &lay);
    expect(lay.show_qr, "full keeps the QR");
    expect(lay.name_scale > 256, "full scales the name up when it fits");
    expect(lay.name_h > 32, "full name is taller than the 32 px face");
    expect(inside(lay.name_x, lay.name_y, lay.name_w, lay.name_h), "full name stays on panel");
    expect(inside(lay.qr_x, lay.qr_y, lay.qr_box, lay.qr_box), "full QR stays on panel");

    nameplate_layout(NP_SIZE_FULL, 280, 32, 20, &lay);
    expect(lay.name_scale == 256, "full does not scale a name that would overflow");

    nameplate_layout(NP_SIZE_MEDIUM, 340, 32, 20, &lay);
    expect(lay.name_wrap, "a long medium name wraps inside the full width");
    expect(inside(lay.qr_x, lay.qr_y, lay.qr_box, lay.qr_box), "wrapped name still leaves the QR on panel");

    nameplate_layout(99, 196, 32, 20, &lay);
    expect(lay.name_px == 32 && lay.show_qr, "unknown size falls back to medium");

    if (fails) {
        fprintf(stderr, "%d check(s) failed\n", fails);
        return 1;
    }
    printf("nameplate_layout_test: PASS\n");
    return 0;
}
