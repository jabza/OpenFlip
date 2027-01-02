#include "code.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { CELL = 8, LEAST = 56, GREY = 128, FIELDS_LEAST = 15 };

static bool dark(const uint8_t *grey, int w, int x, int y) { return grey[y * w + x] < GREY; }

static bool any(const uint8_t *grey, int w, int x0, int y0, int x1, int y1)
{
    for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) if (dark(grey, w, x, y)) return true;
    return false;
}

// Out to the white around it, and in to the first dark line
static struct code_box trim(const uint8_t *grey, int w, int h, struct code_box b)
{
    while (b.x0 > 0 && any(grey, w, b.x0 - 1, b.y0, b.x0, b.y1)) --b.x0;
    while (b.x1 < w && any(grey, w, b.x1, b.y0, b.x1 + 1, b.y1)) ++b.x1;
    while (b.y0 > 0 && any(grey, w, b.x0, b.y0 - 1, b.x1, b.y0)) --b.y0;
    while (b.y1 < h && any(grey, w, b.x0, b.y1, b.x1, b.y1 + 1)) ++b.y1;
    while (b.x0 < b.x1 && !any(grey, w, b.x0, b.y0, b.x0 + 1, b.y1)) ++b.x0;
    while (b.x0 < b.x1 && !any(grey, w, b.x1 - 1, b.y0, b.x1, b.y1)) --b.x1;
    while (b.y0 < b.y1 && !any(grey, w, b.x0, b.y0, b.x1, b.y0 + 1)) ++b.y0;
    while (b.y0 < b.y1 && !any(grey, w, b.x0, b.y1 - 1, b.x1, b.y1)) --b.y1;
    return b;
}

// Half of a code is dark, and it changes often both ways. Letters are lighter, and lines and pictures change less.
int code_find(const uint8_t *grey, int w, int h, struct code_box out[CODE_TRIES])
{
    int across = w / CELL, down = h / CELL, found = 0, used = 0;
    if (across < 3 || down < 3) return 0;
    struct count { uint16_t dark, wide, high; } *cells = calloc((size_t)across * (size_t)down, sizeof *cells);
    uint8_t *busy = calloc((size_t)across * (size_t)down, 1);
    int *queue = malloc((size_t)across * (size_t)down * sizeof *queue);
    for (int y = 0; cells && busy && queue && y < down * CELL; ++y)
        for (int x = 0; x < across * CELL; ++x) {
            struct count *c = &cells[y / CELL * across + x / CELL];
            bool d = dark(grey, w, x, y);
            c->dark += d;
            c->wide += x && d != dark(grey, w, x - 1, y);
            c->high += y && d != dark(grey, w, x, y - 1);
        }
    for (int y = 1; cells && busy && queue && y < down - 1; ++y)
        for (int x = 1; x < across - 1; ++x) {
            int all = 9 * CELL * CELL, ink = 0, wide = 0, high = 0;
            for (int i = 0; i < 9; ++i) {
                const struct count *c = &cells[(y + i / 3 - 1) * across + x + i % 3 - 1];
                ink += c->dark, wide += c->wide, high += c->high;
            }
            busy[y * across + x] = ink * 10 > all * 3 && ink * 10 < all * 7 && wide > 3 * CELL / 2 && high > 3 * CELL / 2;
        }
    for (int start = 0; cells && busy && queue && start < across * down; ++start) {
        if (!busy[start]) continue;
        struct code_box b = { across, down, 0, 0 };
        int count = 0;
        queue[used = 0] = start;
        busy[start] = 0;
        for (int next = 0; next <= used; ++next, ++count) {
            int x = queue[next] % across, y = queue[next] / across;
            if (x < b.x0) b.x0 = x;
            if (x >= b.x1) b.x1 = x + 1;
            if (y < b.y0) b.y0 = y;
            if (y >= b.y1) b.y1 = y + 1;
            const int beside[4] = { x ? -1 : 0, x < across - 1 ? 1 : 0, y ? -across : 0, y < down - 1 ? across : 0 };
            for (int i = 0; i < 4; ++i)
                if (beside[i] && busy[queue[next] + beside[i]]) busy[queue[++used] = queue[next] + beside[i]] = 0;
        }
        if (count * 2 < (b.x1 - b.x0) * (b.y1 - b.y0)) continue;
        b = trim(grey, w, h, (struct code_box){ b.x0 * CELL, b.y0 * CELL, b.x1 * CELL, b.y1 * CELL });
        int wide = b.x1 - b.x0, high = b.y1 - b.y0, at = found;
        if (wide < LEAST || high < LEAST || abs(wide - high) * 25 > wide) continue;
        while (at && out[at - 1].x1 - out[at - 1].x0 < wide) --at;
        if (at == CODE_TRIES) continue;
        if (found < CODE_TRIES) ++found;
        memmove(out + at + 1, out + at, (size_t)(found - 1 - at) * sizeof *out);
        out[at] = b;
    }
    free(cells);
    free(busy);
    free(queue);
    return found;
}

struct square { const uint32_t *sum; int n; struct code_box at; };

// How clear the fields are with m of them a side: 1 if each one is all dark or all light. Only the middle of
// a field counts, as its edges may be blurred.
static float clarity(const struct square *s, int m, uint8_t *fields)
{
    float side = (float)(s->at.x1 - s->at.x0) / (float)m, tall = (float)(s->at.y1 - s->at.y0) / (float)m, total = 0;
    const uint32_t *sum = s->sum;
    for (int i = 0, row = s->n + 1; i < m * m; ++i) {
        int x0 = s->at.x0 + (int)(((float)(i % m) + 0.2f) * side), x1 = s->at.x0 + (int)ceilf(((float)(i % m) + 0.8f) * side);
        int y0 = s->at.y0 + (int)(((float)(i / m) + 0.2f) * tall), y1 = s->at.y0 + (int)ceilf(((float)(i / m) + 0.8f) * tall);
        uint32_t ink = sum[y1 * row + x1] - sum[y0 * row + x1] - sum[y1 * row + x0] + sum[y0 * row + x0];
        float share = (float)ink / (255.0f * (float)((x1 - x0) * (y1 - y0)));
        total += fabsf(2 * share - 1);
        fields[i] = share > 0.5f;
    }
    return total / (float)(m * m);
}

// The rings in the middle of an Aztec code, or the squares in three corners of a QR code. Without them it's a
// picture, or the number of fields is wrong, and no gate would read it.
static bool rings(const uint8_t *fields, int m, int x, int y, int most)
{
    int wrong = 0;
    for (int i = -most; i <= most; ++i)
        for (int k = -most; k <= most; ++k) {
            int ring = abs(i) > abs(k) ? abs(i) : abs(k);
            wrong += fields[(y + i) * m + x + k] != (most == 3 ? ring != 2 : ring % 2 == 0);
        }
    return wrong <= 2;
}

static bool known(const uint8_t *fields, int m)
{
    return m % 2 && (rings(fields, m, m / 2, m / 2, 4) || // Of a QR code every quarter turn is fine
        rings(fields, m, 3, 3, 3) + rings(fields, m, m - 4, 3, 3) + rings(fields, m, 3, m - 4, 3) + rings(fields, m, m - 4, m - 4, 3) == 3);
}

int code_edge(const uint8_t *fields, int side) { return rings(fields, side, side / 2, side / 2, 4) ? 0 : 2; }

int code_read(const uint8_t *grey, int n, uint8_t fields[CODE_MOST * CODE_MOST])
{
    struct square s = { .n = n, .at = trim(grey, n, n, (struct code_box){ 0, 0, n, n }) };
    int wide = s.at.x1 - s.at.x0, high = s.at.y1 - s.at.y0, best = 0, end = wide / 3 < CODE_MOST ? wide / 3 : CODE_MOST;
    uint32_t *sum = wide < LEAST || high < LEAST ? NULL : calloc((size_t)(n + 1) * (size_t)(n + 1), sizeof *sum);
    float most = 0.6f;
    if (!sum) return 0;
    for (int y = 0; y < n; ++y) {
        uint32_t line = 0;
        for (int x = 0; x < n; ++x) {
            line += 255u - grey[y * n + x];
            sum[(y + 1) * (n + 1) + x + 1] = sum[y * (n + 1) + x + 1] + line;
        }
    }
    s.sum = sum;
    for (int m = FIELDS_LEAST; m <= end; m += 2) {
        float clear = clarity(&s, m, fields);
        if (clear > most && known(fields, m)) most = clear, best = m;
    }
    if (best) clarity(&s, best, fields);
    free(sum);
    return best;
}
