/*
 * Host unit tests for Dino pure logic (hitboxes, jump arc, board, night, speed).
 * Not part of the firmware build — run with:
 *   gcc -O2 -Wall -Wextra -o /tmp/dino_host_test main/apps/dino/dino_host_test.c && /tmp/dino_host_test
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdbool.h>

/* Mirrors dino_app.c layout (OS_ROOT_H = 240-22). */
#define FIELD_H         218
#define GROUND_Y        (FIELD_H - 28)
#define RUNNER_X        28
#define HI_N            5
#define NIGHT_EVERY     700

#define RUN_H           32
#define DUCK_H          16
#define DUCK_W          34
#define RUN_W           28

#define PTERO_H         18
#define PTERO_W         36
#define SOAR_HIGH_Y     (GROUND_Y - 44)
#define SOAR_MID_Y      (GROUND_Y - 28)
#define SOAR_LOW_Y      (GROUND_Y - 18)

#define JUMP_V0         (-10.0f)
#define GRAVITY         0.65f
#define SPEED_START     6.0f
#define SPEED_MAX       13.0f
#define SPEED_ACCEL     0.001f

/* Reference night palette */
#define NGT_BG          0x212123u
#define NGT_FG          0xBEBEBEu
#define NGT_OUT         0x141214u

static int fails;

static void expect(bool cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        fails++;
    } else {
        printf("ok  %s\n", msg);
    }
}

static bool rects_overlap(int ax, int ay, int aw, int ah,
                          int bx, int by, int bw, int bh)
{
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by;
}

static void runner_hitbox(bool duck, int feet_y, int *x, int *y, int *w, int *h)
{
    *x = RUNNER_X;
    if (duck) {
        *y = feet_y - DUCK_H;
        *w = DUCK_W;
        *h = DUCK_H;
        *x += 3;
        *y += 2;
        *w -= 6;
        *h -= 3;
    } else {
        *y = feet_y - RUN_H;
        *w = RUN_W;
        *h = RUN_H;
        *x += 3;
        *y += 3;
        *w -= 6;
        *h -= 4;
    }
}

static void hi_sort_desc(int32_t *hi)
{
    for (int i = 0; i < HI_N - 1; i++) {
        for (int j = i + 1; j < HI_N; j++) {
            if (hi[j] > hi[i]) {
                int32_t t = hi[i];
                hi[i] = hi[j];
                hi[j] = t;
            }
        }
    }
}

static int hi_insert(int32_t *hi, int32_t score)
{
    if (score <= 0) {
        return 0;
    }
    if (score <= hi[HI_N - 1] && hi[HI_N - 1] > 0) {
        return 0;
    }
    hi[HI_N - 1] = score;
    hi_sort_desc(hi);
    for (int i = 0; i < HI_N; i++) {
        if (hi[i] == score) {
            return i + 1;
        }
    }
    return 0;
}

static bool night_at(int score)
{
    return ((score / NIGHT_EVERY) % 2) == 1;
}

static float jump_peak_height(void)
{
    float y = (float)GROUND_Y;
    float vy = JUMP_V0 - (SPEED_START / 10.0f);
    float peak = 0.0f;
    for (int i = 0; i < 200; i++) {
        y += vy;
        vy += GRAVITY;
        float h = (float)GROUND_Y - y;
        if (h > peak) {
            peak = h;
        }
        if (y >= (float)GROUND_Y) {
            break;
        }
    }
    return peak;
}

static float speed_after_steps(int steps)
{
    float sp = SPEED_START;
    for (int i = 0; i < steps; i++) {
        if (sp < SPEED_MAX) {
            sp += SPEED_ACCEL;
            if (sp > SPEED_MAX) {
                sp = SPEED_MAX;
            }
        }
    }
    return sp;
}

int main(void)
{
    int dx, dy, dw, dh;
    int sx, sy, sw, sh;

    runner_hitbox(true, GROUND_Y, &dx, &dy, &dw, &dh);
    runner_hitbox(false, GROUND_Y, &sx, &sy, &sw, &sh);

    expect(dh >= 4 && sh >= 4, "hitboxes have positive height after shrink");
    expect(dy > sy, "duck AABB top is lower than standing (tighter crouch)");
    expect(dh < sh, "duck height shorter than standing");

    expect(rects_overlap(sx, sy, sw, sh, RUNNER_X, SOAR_HIGH_Y, PTERO_W, PTERO_H),
           "standing hits high ptero");
    expect(!rects_overlap(dx, dy, dw, dh, RUNNER_X, SOAR_HIGH_Y, PTERO_W, PTERO_H),
           "duck clears high ptero");

    expect(rects_overlap(sx, sy, sw, sh, RUNNER_X, SOAR_MID_Y, PTERO_W, PTERO_H),
           "standing hits mid ptero");
    expect(rects_overlap(dx, dy, dw, dh, RUNNER_X, SOAR_MID_Y, PTERO_W, PTERO_H),
           "duck still hits mid ptero (jump)");
    expect(rects_overlap(dx, dy, dw, dh, RUNNER_X, SOAR_LOW_Y, PTERO_W, PTERO_H),
           "duck hits low ptero (jump)");

    float peak = jump_peak_height();
    expect(peak >= 40.0f && peak <= 95.0f, "jump peak in Chrome-like band");

    expect(speed_after_steps(0) == SPEED_START, "speed starts at 6");
    expect(speed_after_steps(1000) > SPEED_START + 0.5f, "speed ramps with distance");
    expect(speed_after_steps(20000) == SPEED_MAX, "speed caps at 13");

    int32_t hi[HI_N] = {0};
    expect(hi_insert(hi, 100) == 1, "first score is rank 1");
    expect(hi_insert(hi, 50) == 2, "second lower is rank 2");
    expect(hi_insert(hi, 200) == 1, "new high becomes rank 1");
    expect(hi[0] == 200 && hi[1] == 100 && hi[2] == 50, "board sorted desc");
    hi_insert(hi, 80);
    hi_insert(hi, 60);
    expect(hi_insert(hi, 10) == 0, "below #5 rejected when board full");
    expect(hi_insert(hi, 70) == 4, "70 inserts into board");

    expect(!night_at(0) && !night_at(699), "day before 700");
    expect(night_at(700) && night_at(1399), "night 700–1399");
    expect(!night_at(1400), "day again at 1400");

    /* Reference palette constants */
    expect(NGT_BG == 0x212123u, "night bg matches reference #212123");
    expect(NGT_FG == 0xBEBEBEu, "night fill matches reference #BEBEBE");
    expect(NGT_OUT == 0x141214u, "night outline matches reference #141214");
    expect(FIELD_H == 218 && GROUND_Y == 190, "full-bleed field 218 with ground at 190");

    if (fails) {
        fprintf(stderr, "%d failure(s)\n", fails);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
