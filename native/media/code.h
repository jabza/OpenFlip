// Finds an Aztec code, as on a train ticket, or a QR code among grey pixels, and reads its dark and light
// fields. It doesn't know what the code says. Nothing in here needs MuPDF or Linux.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct code_box { int x0, y0, x1, y1; };
enum { CODE_PAGE = 640, CODE_CLOSE = 720, CODE_MOST = 177, CODE_TRIES = 4 }; // Widths to draw at, and fields a side
// The likely ones on a page, largest first. Returns how many.
int code_find(const uint8_t *grey, int w, int h, struct code_box out[CODE_TRIES]);
// A closer look at one, n by n pixels with some white around it. Returns its fields a side and fills them in,
// 1 for dark, or 0 if it's something else.
int code_read(const uint8_t *grey, int n, uint8_t fields[CODE_MOST * CODE_MOST]);
// How many fields of white it needs on each side to be read.
int code_edge(const uint8_t *fields, int side);
