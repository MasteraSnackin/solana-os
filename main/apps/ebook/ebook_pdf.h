#pragma once

// Minimal on-device PDF page viewer for Ebook.
// Full PDF layout (fonts + vectors) does not fit ESP32-C5 RAM/flash.
// Instead we open a .pdf when a companion page raster set exists:
//   <path>.pages.zip   with 001.jpg … NNN.jpg   (preferred, one sd_put)
//   <path>.pages/001.jpg …                     (directory form)
// Pages are baseline JPEGs decoded via TJpgDec into a PSRAM RGB565 buffer.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ebook_pdf ebook_pdf_t;

// Probe companions for path ending in .pdf. Returns page count, or 0 if none.
int ebook_pdf_page_count(const char *pdf_path);

// Open viewer under parent. page is 0-based (clamped). Returns NULL on failure.
ebook_pdf_t *ebook_pdf_open(lv_obj_t *parent, const char *pdf_path, int page,
                            int view_w, int view_h);

void ebook_pdf_close(ebook_pdf_t *pdf);

int ebook_pdf_page(const ebook_pdf_t *pdf);     // current 0-based
int ebook_pdf_pages(const ebook_pdf_t *pdf);    // total

// Show page (0-based). Returns false on decode/IO failure (keeps prior page).
bool ebook_pdf_goto(ebook_pdf_t *pdf, int page);

#ifdef __cplusplus
}
#endif
