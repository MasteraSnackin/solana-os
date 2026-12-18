/* Host unit tests for pkcard CardPicker + history (no LVGL / ESP-IDF). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../card_picker.h"
#include "../pkcard_hist.h"

static uint64_t s_rng;

static uint32_t rng_fn(void *ctx)
{
    uint64_t *st = ctx;
    uint64_t z = (*st += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return (uint32_t)((z ^ (z >> 31)) >> 32);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

/* Equal-weight PKIX v2 for `count` cards, slotBytes = FRAME. */
static uint8_t *make_index(uint32_t count, uint32_t slot_bytes, size_t *out_len)
{
    size_t len = PKCARD_PICKER_HEADER_BYTES + (size_t)count * 4;
    uint8_t *buf = calloc(1, len);
    assert(buf);
    memcpy(buf, "PKIX", 4);
    wr16(buf + 4, 2);
    wr32(buf + 6, slot_bytes);
    wr32(buf + 10, count);
    wr32(buf + 14, count); /* total weight = count when each weight is 1 */
    for (uint32_t i = 0; i < count; i++) {
        wr32(buf + PKCARD_PICKER_HEADER_BYTES + (size_t)i * 4, i + 1);
    }
    uint32_t crc = pkcard_crc32(buf + PKCARD_PICKER_HEADER_BYTES, (size_t)count * 4);
    wr32(buf + 18, crc);
    *out_len = len;
    return buf;
}

static void test_load_ok(void)
{
    size_t len = 0;
    uint8_t *buf = make_index(5, 153600, &len);
    pkcard_picker_t p;
    assert(pkcard_picker_load(&p, buf, len));
    assert(p.count == 5);
    assert(p.slot_bytes == 153600);
    assert(p.total == 5);
    assert(pkcard_picker_weight(&p, 0) == 1);
    assert(pkcard_picker_weight(&p, 4) == 1);
    free(buf);
    printf("  load_ok\n");
}

static void test_load_bad_magic(void)
{
    size_t len = 0;
    uint8_t *buf = make_index(3, 153600, &len);
    buf[0] = 'X';
    pkcard_picker_t p;
    assert(!pkcard_picker_load(&p, buf, len));
    free(buf);
    printf("  load_bad_magic\n");
}

static void test_load_bad_crc(void)
{
    size_t len = 0;
    uint8_t *buf = make_index(3, 153600, &len);
    buf[18] ^= 0xFF;
    pkcard_picker_t p;
    assert(!pkcard_picker_load(&p, buf, len));
    free(buf);
    printf("  load_bad_crc\n");
}

static void test_load_bad_version(void)
{
    size_t len = 0;
    uint8_t *buf = make_index(2, 153600, &len);
    wr16(buf + 4, 1);
    /* CRC still matches table but version rejects */
    pkcard_picker_t p;
    assert(!pkcard_picker_load(&p, buf, len));
    free(buf);
    printf("  load_bad_version\n");
}

static void test_pick_range_and_avoid(void)
{
    size_t len = 0;
    uint8_t *buf = make_index(8, 153600, &len);
    pkcard_picker_t p;
    assert(pkcard_picker_load(&p, buf, len));
    s_rng = 0xC0FFEEULL;
    int32_t recent[4] = {0, 1, 2, 3};
    int counts[8] = {0};
    for (int i = 0; i < 200; i++) {
        int32_t slot = pkcard_picker_pick(&p, rng_fn, &s_rng, recent, 4);
        assert(slot >= 0 && slot < 8);
        /* Prefer avoiding recent when pool allows */
        if (i < 100) {
            assert(slot >= 4); /* with 8 cards and 4 recent, should always avoid */
        }
        counts[slot]++;
    }
    /* Over many picks without recent filter, all slots appear — spot-check avoid worked. */
    for (int i = 4; i < 8; i++) {
        assert(counts[i] > 0);
    }
    free(buf);
    printf("  pick_range_and_avoid\n");
}

static void test_pick_uniformish(void)
{
    size_t len = 0;
    uint8_t *buf = make_index(4, 153600, &len);
    pkcard_picker_t p;
    assert(pkcard_picker_load(&p, buf, len));
    s_rng = 1;
    int counts[4] = {0};
    const int N = 4000;
    for (int i = 0; i < N; i++) {
        int32_t slot = pkcard_picker_pick(&p, rng_fn, &s_rng, NULL, 0);
        assert(slot >= 0 && slot < 4);
        counts[slot]++;
    }
    for (int i = 0; i < 4; i++) {
        /* Roughly equal: within 25% of expected */
        assert(counts[i] > N / 4 - N / 8);
        assert(counts[i] < N / 4 + N / 8);
    }
    free(buf);
    printf("  pick_uniformish\n");
}

static void test_hist_browse(void)
{
    pkcard_hist_t h;
    pkcard_hist_init(&h);
    pkcard_hist_push(&h, 10);
    pkcard_hist_push(&h, 20);
    pkcard_hist_push(&h, 30);
    assert(h.hist_n == 3);
    assert(h.hist_i == 2);
    assert(h.hist[2] == 30);

    bool need = false;
    assert(pkcard_hist_step(&h, -1, &need));
    assert(!need && h.hist_i == 1 && h.hist[1] == 20);
    assert(pkcard_hist_step(&h, -1, &need));
    assert(h.hist_i == 0 && h.hist[0] == 10);
    assert(!pkcard_hist_step(&h, -1, &need));
    assert(!need);

    assert(pkcard_hist_step(&h, 1, &need));
    assert(h.hist_i == 1);
    assert(pkcard_hist_step(&h, 1, &need));
    assert(h.hist_i == 2);
    assert(!pkcard_hist_step(&h, 1, &need));
    assert(need); /* RIGHT past end → caller should pick */

    /* Branch after going back: drop forward history */
    assert(pkcard_hist_step(&h, -1, &need));
    pkcard_hist_push(&h, 99);
    assert(h.hist_n == 3);
    assert(h.hist[0] == 10);
    assert(h.hist[1] == 20);
    assert(h.hist[2] == 99);
    assert(h.hist_i == 2);
    printf("  hist_browse\n");
}

static void test_hist_recent_ring(void)
{
    pkcard_hist_t h;
    pkcard_hist_init(&h);
    for (int i = 0; i < PKCARD_HIST_N + 2; i++) {
        pkcard_hist_remember(&h, i);
    }
    assert(h.recent_n == PKCARD_HIST_N);
    assert(h.recent[0] == 2);
    assert(h.recent[PKCARD_HIST_N - 1] == PKCARD_HIST_N + 1);
    assert(pkcard_hist_recent_contains(&h, 2));
    assert(!pkcard_hist_recent_contains(&h, 0));
    printf("  hist_recent_ring\n");
}

static void test_sample_index_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("  sample_index SKIP (no file %s)\n", path);
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    uint8_t *buf = malloc((size_t)sz);
    assert(buf && fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    fclose(f);
    pkcard_picker_t p;
    assert(pkcard_picker_load(&p, buf, (size_t)sz));
    assert(p.slot_bytes == 153600);
    assert(p.count >= 1);
    free(buf);
    printf("  sample_index %s count=%lu\n", path, (unsigned long)p.count);
}

int main(int argc, char **argv)
{
    printf("pkcard card_picker_test:\n");
    test_load_ok();
    test_load_bad_magic();
    test_load_bad_crc();
    test_load_bad_version();
    test_pick_range_and_avoid();
    test_pick_uniformish();
    test_hist_browse();
    test_hist_recent_ring();
    if (argc > 1) {
        test_sample_index_file(argv[1]);
    }
    printf("pkcard card_picker_test: PASSED\n");
    return 0;
}
