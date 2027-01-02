#define _GNU_SOURCE
#include "film.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

enum { LIMIT = 1 << 14 };

struct film *film_open(const char *path, int *wake)
{
    char pipe[256];
    if (snprintf(pipe, sizeof pipe, "%s" FILM_PIPE, path) >= (int)sizeof pipe) return NULL;
    unlink(path);
    unlink(pipe);
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return NULL;
    void *film = ftruncate(fd, sizeof(struct film)) ? MAP_FAILED :
        mmap(NULL, sizeof(struct film), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (film == MAP_FAILED) return NULL;
    // Opened for both ends, so that it has no end when a page goes.
    *wake = mkfifo(pipe, 0600) ? -1 : open(pipe, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (*wake >= 0) return film;
    munmap(film, sizeof(struct film));
    return NULL;
}

bool film_box_parse(const char *text, double zoom, struct film_box *box)
{
    double at[4];
    char fit[8];
    if (sscanf(text, "%lf %lf %lf %lf %7s", at, at + 1, at + 2, at + 3, fit) != 5) return false;
    for (int i = 0; i < 4; i++)
        if (!(fabs(at[i] * zoom) < LIMIT)) return false;
    box->x = (int)lround(at[0] * zoom);
    box->y = (int)lround(at[1] * zoom);
    box->width = (int)lround((at[0] + at[2]) * zoom) - box->x;
    box->height = (int)lround((at[1] + at[3]) * zoom) - box->y;
    box->fit = !strcmp(fit, "cover") ? FILM_COVER : !strcmp(fit, "fill") ? FILM_FILL : FILM_CONTAIN;
    return box->width > 0 && box->height > 0;
}

// The largest size with the same shape that fits.
static void fit_into(int *width, int *height, int most_width, int most_height)
{
    double scale = fmin((double)most_width / *width, (double)most_height / *height);
    *width = (int)fmax(1, fmin(most_width, lround(*width * scale)));
    *height = (int)fmax(1, fmin(most_height, lround(*height * scale)));
}

uint32_t film_size(const struct film_box *box)
{
    int width = box->width, height = box->height;
    if (width > WEB_WIDTH || height > WEB_HEIGHT) fit_into(&width, &height, WEB_WIDTH, WEB_HEIGHT);
    return film_wanted(box->fit, width, height);
}

bool film_lay(const struct film *film, const struct film_box *box, uint16_t *screen, int rows)
{
    uint32_t count = atomic_load_explicit(&film->count, memory_order_acquire);
    const struct film_picture *from = &film->picture[count % FILM_PICTURES];
    // The web process can change these at any time, so use a copy of each.
    uint32_t w = *(const volatile uint32_t *)&from->width, h = *(const volatile uint32_t *)&from->height;
    if (!count || !w || !h || w > WEB_WIDTH || h > WEB_HEIGHT) return false;

    // While a paused film or a slow one still has the size of another box.
    int width = (int)w, height = (int)h;
    if (box->fit == FILM_CONTAIN) fit_into(&width, &height, box->width, box->height);
    else width = box->width, height = box->height;
    if (abs(width - (int)w) <= 1 && abs(height - (int)h) <= 1) width = (int)w, height = (int)h;

    int left = box->x + (box->width - width) / 2, top = box->y + (box->height - height) / 2;
    int x0 = left < 0 ? 0 : left, x1 = left + width > WEB_WIDTH ? WEB_WIDTH : left + width;
    int y0 = top < 0 ? 0 : top, y1 = top + height > rows ? rows : top + height;
    if (x0 >= x1) return true;
    uint8_t column[WEB_WIDTH];
    for (int x = x0; x < x1; x++) column[x] = (uint8_t)((x - left) * (int)w / width);
    for (int y = y0; y < y1; y++) {
        const uint16_t *in = from->pixels + (size_t)((y - top) * (int)h / height) * w;
        uint16_t *out = screen + y * WEB_WIDTH;
        int x = x0;
#ifdef __ARM_NEON
        for (; width == (int)w && x + 8 <= x1; x += 8) {
            uint16x8_t page = vld1q_u16(out + x);
            vst1q_u16(out + x, vbslq_u16(vceqq_u16(page, vdupq_n_u16(0)), vld1q_u16(in + x - left), page));
        }
#endif
        for (; x < x1; x++)
            if (!out[x]) out[x] = in[column[x]];
    }
    return true;
}
