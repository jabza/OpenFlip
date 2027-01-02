/* Does the GPU draw right, and is it worth it? Off screen: never opens a display.
 *
 *   openflip-gpu             draw a few pixels and read them back. For scripts: it
 *                            names each good node and ends with OPENFLIP_GPU_OK
 *   openflip-gpu speed       the same picture by the GPU and by the processor, a
 *                            film's picture, and the way back to memory
 *   openflip-gpu long [S]    30 pictures a second for S seconds, all checked, with
 *                            the GPU's heat and clock
 *   openflip-gpu programs    programs that grow in length, registers, texture reads
 *                            and constants. One that stops the GPU or draws
 *                            nothing is too large for how the driver loads it
 *
 * Needs Mesa with the FD304 patch and the kernel's msm module. See
 * board/nokia-beatles/gpu/README.md. OPENFLIP_GPU_ANY=1 accepts another GPU. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <drm_fourcc.h>
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include "../web/film-scale.h"

enum { W = 240, H = 320, LONG = 640, HEAD = 40, ICONS = 12, FILM_W = 640, FILM_H = 360, FILM_OUT = 136 };
#define GPU_SYS "/sys/bus/platform/devices/1c00000.gpu/"

static EGLDisplay display = EGL_NO_DISPLAY;
static EGLContext context = EGL_NO_CONTEXT;
static struct gbm_device *gbm;

static bool is_adreno304(const char *renderer)
{
    return renderer && (!strcmp(renderer, "FD304") || !strcmp(renderer, "Adreno 304") ||
                        !strcmp(renderer, "Adreno (TM) 304") || !strcmp(renderer, "Adreno304"));
}

static double clock_ms(clockid_t which)
{
    struct timespec t;
    clock_gettime(which, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static bool attach(GLuint program, GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    if (!shader) return false;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) glAttachShader(program, shader);
    glDeleteShader(shader);
    return ok;
}

static GLuint link_program(const char *vertex, const char *fragment, const char *attribute)
{
    GLuint program = glCreateProgram();
    if (!program || !attach(program, GL_VERTEX_SHADER, vertex) || !attach(program, GL_FRAGMENT_SHADER, fragment)) return 0;
    glBindAttribLocation(program, 0, attribute);
    glLinkProgram(program);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    return linked ? program : 0;
}

/* ---- the check ---- */

// GBM on Mesa need not expose any pbuffer configs. Draw with real shaders
// into a GLES2 FBO, checking both the clear and the clipped triangle.
static const char *draw(void)
{
    GLuint fbo, colour;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenRenderbuffers(1, &colour);
    glBindRenderbuffer(GL_RENDERBUFFER, colour);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA4, 4, 4);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colour);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return "incomplete-fbo";
    GLuint program = link_program("attribute vec2 p; void main(){ gl_Position = vec4(p, 0.0, 1.0); }",
                                  "precision mediump float; void main(){ gl_FragColor = vec4(0.0, 1.0, 0.0, 1.0); }", "p");
    if (!program) return "shader";
    glUseProgram(program);
    glViewport(0, 0, 4, 4);
    glDisable(GL_DITHER);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 2, 4);
    static const GLfloat vertices[] = { -1, -1, 3, -1, -1, 3 };
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, vertices);
    glEnableVertexAttribArray(0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    GLubyte pixels[16][4] = { { 0 } };
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glDisable(GL_SCISSOR_TEST);
    glDeleteProgram(program);
    glDeleteFramebuffers(1, &fbo);
    glDeleteRenderbuffers(1, &colour);
    if (glGetError() != GL_NO_ERROR) return "gles-draw";
    for (int i = 0; i < 16; ++i) {
        bool left = i % 4 < 2;
        if (pixels[i][0] != (left ? 0 : 255) || pixels[i][1] != (left ? 255 : 0) ||
            pixels[i][2] != 0 || pixels[i][3] != 255) return "readback";
    }
    return NULL;
}

/* ---- the picture of a web page: itself, a fixed head, a menu that shines through, icons ---- */

static uint32_t page[LONG * W], head[HEAD * W], menu[100 * 200], icon[32 * 32], alone[H * W];
static GLuint textures[4], quads, films, film_planes[2];
static GLint film_area;
static const struct part { int texture, x, y, w, h, tw, th; bool blend; } head_part = { 1, 0, 0, W, HEAD, W, HEAD, false },
    menu_part = { 2, 20, 120, 200, 100, 200, 100, true };

static struct part icon_part(int i) { return (struct part){ 3, 4 + i % 6 * 39, 230 + i / 6 * 44, 32, 32, 32, 32, true }; }

static uint32_t argb(unsigned a, unsigned r, unsigned g, unsigned b) /* in memory: blue first, as WPE has it */
{
    return a << 24 | r * a / 255 << 16 | g * a / 255 << 8 | b * a / 255;
}

static void fill_pictures(void)
{
    for (int y = 0; y < LONG; ++y)
        for (int x = 0; x < W; ++x)
            page[y * W + x] = y / 20 % 2 && (x * 7 + y * 13) % 11 < 4 ? argb(255, 30, 30, 40) : argb(255, 255 - y * 60 / LONG, 250, 200 + x * 50 / W);
    for (int i = 0; i < HEAD * W; ++i) head[i] = argb(255, 0, 90 + i / W, 160);
    for (int i = 0; i < 100 * 200; ++i) menu[i] = argb(200, 20, i % 200, 60);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            int far = (x - 16) * (x - 16) + (y - 16) * (y - 16);
            icon[y * 32 + x] = far < 200 ? argb(255, 250, 120, 0) : far < 256 ? argb((unsigned)(256 - far) * 4, 250, 120, 0) : 0;
        }
}

static void put(const uint32_t *from, const struct part *p)
{
    for (int y = 0; y < p->h; ++y) {
        uint32_t *to = alone + (p->y + y) * W + p->x;
        const uint32_t *row = from + y * p->tw;
        if (!p->blend) memcpy(to, row, (size_t)p->w * 4);
        else {
            uint8_t *d = (uint8_t *)to;
            const uint8_t *s = (const uint8_t *)row;
            for (int i = 0; i < p->w * 4; i += 4) {
                unsigned left = 255u - s[i + 3];
                for (int c = 0; c < 4; ++c) d[i + c] = (uint8_t)(s[i + c] + (d[i + c] * left + 128) * 257 / 65536);
            }
        }
    }
}

static void by_processor(int scroll)
{
    memcpy(alone, page + scroll * W, sizeof alone);
    put(head, &head_part);
    put(menu, &menu_part);
    for (int i = 0; i < ICONS; ++i) { struct part p = icon_part(i); put(icon, &p); }
}

static void quad(GLfloat *v, const struct part *p, float u, float w)
{
    float x1 = (float)p->x / W * 2 - 1, x2 = (float)(p->x + p->w) / W * 2 - 1;
    float y1 = (float)p->y / H * 2 - 1, y2 = (float)(p->y + p->h) / H * 2 - 1;
    const GLfloat all[24] = { x1, y1, 0, u, x2, y1, 1, u, x1, y2, 0, w, x2, y1, 1, u, x2, y2, 1, w, x1, y2, 0, w };
    memcpy(v, all, sizeof all);
}

static void by_gpu(int scroll)
{
    static GLfloat v[(3 + ICONS) * 24];
    struct part whole = { 0, 0, 0, W, H, W, LONG, false };
    quad(v, &whole, (float)scroll / LONG, (float)(scroll + H) / LONG);
    quad(v + 24, &head_part, 0, 1);
    quad(v + 48, &menu_part, 0, 1);
    for (int i = 0; i < ICONS; ++i) { struct part p = icon_part(i); quad(v + 72 + i * 24, &p, 0, 1); }
    glUseProgram(quads);
    glViewport(0, 0, W, H);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
    glEnableVertexAttribArray(0);
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_BLEND);
    for (int i = 0; i < 4; ++i) {
        if (i == 2) { glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); }
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glDrawArrays(GL_TRIANGLES, i * 6, i == 3 ? 6 * ICONS : 6);
    }
    glDisable(GL_BLEND);
}

/* ---- where the GPU draws: a buffer that another process could map, as WebKit's is ---- */

struct target { struct gbm_bo *bo; int fd; uint32_t stride, bytes; uint8_t *map; GLuint fbo, texture; bool narrow; };

static bool target_open(struct target *t, bool narrow)
{
    static PFNEGLCREATEIMAGEKHRPROC image_new;
    static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_use;
    *t = (struct target){ .fd = -1, .narrow = narrow };
    glGenTextures(1, &t->texture);
    glBindTexture(GL_TEXTURE_2D, t->texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (gbm) {
        uint32_t format = narrow ? GBM_FORMAT_RGB565 : GBM_FORMAT_XRGB8888;
        t->bo = gbm_bo_create(gbm, W, H, format, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
        if (!t->bo) return false;
        t->fd = gbm_bo_get_fd(t->bo);
        t->stride = gbm_bo_get_stride(t->bo);
        t->bytes = t->stride * H;
        t->map = mmap(NULL, t->bytes, PROT_READ, MAP_SHARED, t->fd, 0);
        if (t->map == MAP_FAILED) t->map = NULL;
        image_new = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
        image_use = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
        const EGLint how[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_LINUX_DRM_FOURCC_EXT, (EGLint)format, EGL_DMA_BUF_PLANE0_FD_EXT, t->fd,
                               EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0, EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)t->stride, EGL_NONE };
        EGLImageKHR image = image_new ? image_new(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, how) : EGL_NO_IMAGE_KHR;
        if (image == EGL_NO_IMAGE_KHR || !image_use) return false;
        image_use(GL_TEXTURE_2D, image);
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_BGRA_EXT, W, H, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, NULL);
        t->stride = W * 4;
        t->map = malloc(W * H * 4);
    }
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->texture, 0);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR;
}

/* Waits for the GPU, then makes the phone's 16 bit picture from the shared one. */
static bool take(const struct target *t, uint16_t *out)
{
    if (!t->map) return false;
    struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    if (t->bo) { if (ioctl(t->fd, DMA_BUF_IOCTL_SYNC, &sync)) return false; }
    else glReadPixels(0, 0, W, H, GL_BGRA_EXT, GL_UNSIGNED_BYTE, t->map);
    for (int y = 0; y < H; ++y, out += W) {
        uint32_t row[W]; /* the shared memory isn't cached, so fetch each row once and at once */
        memcpy(row, t->map + (size_t)y * t->stride, t->narrow ? W * 2 : W * 4);
        if (t->narrow) memcpy(out, row, W * 2);
        else for (int x = 0; x < W; ++x) out[x] = (uint16_t)((row[x] >> 8 & 0xf800) | (row[x] >> 5 & 0x07e0) | (row[x] >> 3 & 0x1f));
    }
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    if (t->bo) ioctl(t->fd, DMA_BUF_IOCTL_SYNC, &sync);
    return true;
}

/* Pixels that differ from the processor's by more than one step of the panel's. */
static int wrong(const uint16_t *seen)
{
    int count = 0;
    for (int i = 0; i < W * H; ++i) {
        int r = (int)(alone[i] >> 19 & 31) - (seen[i] >> 11), g = (int)(alone[i] >> 10 & 63) - (seen[i] >> 5 & 63), b = (int)(alone[i] >> 3 & 31) - (seen[i] & 31);
        count += abs(r) > 1 || abs(g) > 2 || abs(b) > 1;
    }
    return count;
}

static bool prepare(double *shader)
{
    fill_pictures();
    static const char vertex[] = "attribute vec4 a; varying vec2 t; void main(){ t = a.zw; gl_Position = vec4(a.xy, 0.0, 1.0); }";
    double start = clock_ms(CLOCK_MONOTONIC);
    quads = link_program(vertex, "precision mediump float; varying vec2 t; uniform sampler2D s; void main(){ gl_FragColor = texture2D(s, t); }", "a");
    *shader = clock_ms(CLOCK_MONOTONIC) - start;
    films = link_program(vertex, "precision mediump float; varying vec2 t; uniform sampler2D y, c; void main(){"
        "float l = 1.164 * (texture2D(y, t).r - 0.0627); vec2 k = texture2D(c, t).ra - 0.502;"
        "gl_FragColor = vec4(l + 1.596 * k.y, l - 0.392 * k.x - 0.813 * k.y, l + 2.017 * k.x, 1.0); }", "a");
    if (!quads || !films) return false;
    glUseProgram(films);
    film_area = glGetUniformLocation(films, "c");
    glUniform1i(film_area, 1);
    static const uint32_t *const from[] = { page, head, menu, icon };
    static const int size[][2] = { { W, LONG }, { W, HEAD }, { 200, 100 }, { 32, 32 } };
    glGenTextures(4, textures);
    for (int i = 0; i < 4; ++i) {
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_BGRA_EXT, size[i][0], size[i][1], 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, from[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    return glGetError() == GL_NO_ERROR;
}

/* ---- the comparison ---- */

enum { COUNT = 60 };
static struct target wide, narrow;
static uint16_t shown[W * H];
static uint8_t film[FILM_W * FILM_H * 3 / 2];
static struct film_scaler *scaler;
static GLuint shared_film, shared_program;      // the same film in a buffer, as the video chip leaves it
static bool failed;

static void gpu_page(int n) { glBindFramebuffer(GL_FRAMEBUFFER, wide.fbo); by_gpu(n * 4); glFinish(); }
static void gpu_page_out(int n) { glBindFramebuffer(GL_FRAMEBUFFER, wide.fbo); by_gpu(n * 4); glFlush(); failed |= !take(&wide, shown); }
static void gpu_narrow_out(int n) { glBindFramebuffer(GL_FRAMEBUFFER, narrow.fbo); by_gpu(n * 4); glFlush(); failed |= !take(&narrow, shown); }
static void own_page(int n)
{
    by_processor(n * 4);
    for (int i = 0; i < W * H; ++i) shown[i] = (uint16_t)((alone[i] >> 8 & 0xf800) | (alone[i] >> 5 & 0x07e0) | (alone[i] >> 3 & 0x1f));
}
static void gpu_part(int n)
{
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, n % 8 * 32, W, 256, GL_BGRA_EXT, GL_UNSIGNED_BYTE, page + n % 8 * 32 * W);
    glFinish();
}
static void gpu_film(int n)
{
    static const GLfloat v[16] = { -1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1 };
    (void)n;
    for (int i = 0; i < 2; ++i) {
        glActiveTexture(i ? GL_TEXTURE1 : GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, film_planes[i]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, FILM_W >> i, FILM_H >> i, i ? GL_LUMINANCE_ALPHA : GL_LUMINANCE, GL_UNSIGNED_BYTE,
                        film + (i ? FILM_W * FILM_H : 0));
    }
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, narrow.fbo);
    glViewport(0, 0, W, FILM_OUT);
    glUseProgram(films);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glFlush();
    failed |= !take(&narrow, shown);
}
static void gpu_shared_film(int n)
{
    static const GLfloat v[16] = { -1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1 };
    (void)n;
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, shared_film);
    glBindFramebuffer(GL_FRAMEBUFFER, narrow.fbo);
    glViewport(0, 0, W, FILM_OUT);
    glUseProgram(shared_program);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glFlush();
    failed |= !take(&narrow, shown);
}
static void own_film(int n)
{
    (void)n;
    const uint8_t *const plane[3] = { film, film + FILM_W * FILM_H, NULL };
    film_scaler_run(scaler, plane, (const int[3]){ FILM_W, FILM_W, 0 }, shown);
}

static void measure(const char *what, void (*run)(int))
{
    for (int i = 0; i < 4; ++i) run(i); /* the first ones also compile and allocate */
    double wall = clock_ms(CLOCK_MONOTONIC), own = clock_ms(CLOCK_PROCESS_CPUTIME_ID);
    for (int i = 0; i < COUNT; ++i) run(i);
    wall = clock_ms(CLOCK_MONOTONIC) - wall;
    own = clock_ms(CLOCK_PROCESS_CPUTIME_ID) - own;
    printf("%-38s %7.2f ms, the processor's part %6.2f ms\n", what, wall / COUNT, own / COUNT);
}

/* Brightness and then colour in one buffer: what the video chip writes. */
static bool share_film(void)
{
    if (!gbm) return false;
    struct gbm_bo *bo = gbm_bo_create(gbm, FILM_W, FILM_H * 3 / 2, GBM_FORMAT_R8, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
    if (!bo) return false;
    int fd = gbm_bo_get_fd(bo);
    EGLint stride = (EGLint)gbm_bo_get_stride(bo);
    size_t bytes = (size_t)stride * FILM_H * 3 / 2;
    uint8_t *map = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) return false;
    for (int y = 0; y < FILM_H * 3 / 2; ++y) memcpy(map + y * stride, film + y * FILM_W, FILM_W);
    munmap(map, bytes);
    PFNEGLCREATEIMAGEKHRPROC image_new = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_use = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    const EGLint how[] = { EGL_WIDTH, FILM_W, EGL_HEIGHT, FILM_H, EGL_LINUX_DRM_FOURCC_EXT, GBM_FORMAT_NV12,
                           EGL_DMA_BUF_PLANE0_FD_EXT, fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0, EGL_DMA_BUF_PLANE0_PITCH_EXT, stride,
                           EGL_DMA_BUF_PLANE1_FD_EXT, fd, EGL_DMA_BUF_PLANE1_OFFSET_EXT, stride * FILM_H, EGL_DMA_BUF_PLANE1_PITCH_EXT, stride,
                           EGL_YUV_COLOR_SPACE_HINT_EXT, EGL_ITU_REC601_EXT, EGL_SAMPLE_RANGE_HINT_EXT, EGL_YUV_NARROW_RANGE_EXT, EGL_NONE };
    EGLImageKHR image = image_new && image_use ? image_new(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, how) : EGL_NO_IMAGE_KHR;
    if (image == EGL_NO_IMAGE_KHR) return false;
    glGenTextures(1, &shared_film);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, shared_film);
    image_use(GL_TEXTURE_EXTERNAL_OES, image);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    shared_program = link_program("attribute vec4 a; varying vec2 t; void main(){ t = a.zw; gl_Position = vec4(a.xy, 0.0, 1.0); }",
        "#extension GL_OES_EGL_image_external : require\nprecision mediump float; varying vec2 t; uniform samplerExternalOES s;"
        "void main(){ gl_FragColor = texture2D(s, t); }", "a");
    return shared_program && glGetError() == GL_NO_ERROR;
}

/* How far two pictures of the film are apart, in steps of the panel's green, at the worst pixel and on average. */
static void compare_film(const char *what, void (*run)(int), const uint16_t *own)
{
    long all = 0;
    int worst = 0;
    run(0);
    for (int i = 0; i < W * FILM_OUT; ++i) {
        int off = abs((shown[i] >> 5 & 63) - (own[i] >> 5 & 63));
        all += off;
        if (off > worst) worst = off;
    }
    printf("%s differs from the processor's by %.2f steps of 64, %d at most\n", what, (double)all / (W * FILM_OUT), worst);
}

static void line(const char *what, const char *path)
{
    char text[64] = "none";
    FILE *f = fopen(path, "re");
    if (f) { if (!fgets(text, sizeof text, f)) text[0] = 0; fclose(f); }
    text[strcspn(text, "\n")] = 0;
    printf("%s %s", what, text);
}

static void state(void)
{
    char zone[64], type[32] = "";
    for (int i = 0; i < 16 && strncmp(type, "gpu", 3); ++i) {
        snprintf(zone, sizeof zone, "/sys/class/thermal/thermal_zone%d/type", i);
        FILE *f = fopen(zone, "re");
        if (!f) break;
        if (!fgets(type, sizeof type, f)) type[0] = 0;
        fclose(f);
        snprintf(zone, sizeof zone, "/sys/class/thermal/thermal_zone%d/temp", i);
    }
    line("GPU: heat", strncmp(type, "gpu", 3) ? "/nowhere" : zone);
    line(", clock", "/sys/class/devfreq/1c00000.gpu/cur_freq");
    line(", power", GPU_SYS "power/runtime_status");
    printf("\n");
}

static bool begin(void)
{
    double shader = 0;
    if (!prepare(&shader) || !target_open(&wide, false) || (gbm && !target_open(&narrow, true))) {
        printf("can't prepare, GL error %#x, EGL error %#x\n", glGetError(), eglGetError());
        return false;
    }
    if (!gbm) narrow = wide;
    printf("%s, compiling one shader %.1f ms\n", (const char *)glGetString(GL_VERSION), shader);
    return true;
}

static int correct(const struct target *t)
{
    int count = 0;
    for (int n = 0; n < 3; ++n) {
        glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
        by_gpu(n * 100);
        glFlush();
        by_processor(n * 100);
        if (!take(t, shown)) return -1;
        count += wrong(shown);
    }
    return count;
}

static const char *speed(void)
{
    if (!begin()) return "prepare";
    for (int i = 0; i < FILM_W * FILM_H; ++i) film[i] = (uint8_t)(16 + (i % FILM_W + i / FILM_W) % 220);
    for (int i = FILM_W * FILM_H; i < (int)sizeof film; ++i) film[i] = (uint8_t)(64 + i % 128);
    scaler = film_scaler_new(&(struct film_scale){ .width = FILM_W, .height = FILM_H, .across = FILM_W, .down = FILM_H,
                                                   .out_width = W, .out_height = FILM_OUT, .pairs = true });
    glGenTextures(2, film_planes);
    for (int i = 0; i < 2; ++i) {
        GLenum format = i ? GL_LUMINANCE_ALPHA : GL_LUMINANCE;
        glBindTexture(GL_TEXTURE_2D, film_planes[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)format, FILM_W >> i, FILM_H >> i, 0, format, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    int bad = correct(&wide), bad_narrow = correct(&narrow);
    printf("pixels that are wrong: %d in 32 bit, %d in 16 bit, of %d\n", bad, bad_narrow, 3 * W * H);
    measure("A page by the GPU", gpu_page);
    measure("  and back to memory", gpu_page_out);
    measure("  and back, drawn in 16 bit", gpu_narrow_out);
    measure("The same page by the processor", own_page);
    measure("240 x 256 new pixels for the GPU", gpu_part);
    measure("A film's picture by the GPU", gpu_film);
    bool shared = share_film();
    if (shared) measure("  from the video chip's buffer", gpu_shared_film);
    else printf("  from the video chip's buffer: not possible, GL error %#x, EGL error %#x\n", glGetError(), eglGetError());
    if (scaler) {
        static uint16_t own[W * H];
        measure("The same by the processor", own_film);
        memcpy(own, shown, sizeof own);
        compare_film("The GPU's film", gpu_film, own);
        if (shared) compare_film("  from the video chip's buffer, it", gpu_shared_film, own);
    }
    state();
    sleep(1);
    state(); /* resting: the power must be off by now */
    return failed ? "readback" : glGetError() != GL_NO_ERROR ? "gles" : bad || bad_narrow ? "wrong-pixels" : NULL;
}

static const char *long_run(int seconds)
{
    if (!begin()) return "prepare";
    double start = clock_ms(CLOCK_MONOTONIC), next = start, told = start;
    long pictures = 0, late = 0, bad = 0;
    for (double now = start; now < start + seconds * 1e3; now = clock_ms(CLOCK_MONOTONIC)) {
        const struct target *t = pictures % 2 ? &narrow : &wide;
        int scroll = (int)(pictures * 4 % (LONG - H));
        glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
        by_gpu(scroll);
        glFlush();
        by_processor(scroll);
        if (!take(t, shown)) return "readback";
        int count = wrong(shown);
        if (count && !bad) printf("picture %ld: %d pixels are wrong\n", pictures, count);
        bad += count > 0;
        ++pictures;
        next += 1000.0 / 30;
        double left = next - clock_ms(CLOCK_MONOTONIC);
        if (left > 0) usleep((unsigned)(left * 1e3));
        else { ++late; next -= left; }
        if (now >= told) { printf("%4.0f s, %ld pictures, %ld late, %ld wrong. ", (now - start) / 1e3, pictures, late, bad); state(); told += 10000; }
    }
    printf("%ld pictures in %d s, %ld late, %ld wrong\n", pictures, seconds, late, bad);
    return bad ? "wrong-pixels" : glGetError() != GL_NO_ERROR ? "gles" : NULL;
}

/* ---- the node ---- */

/* ---- programs of all sizes ---- */

enum { SIDE = 64, CONSTANTS = 224 }; /* as many vec4 as GLES promises the fragment program */
static char vertex[32768], fragment[32768];

__attribute__((format(printf, 2, 3))) static void more(char *text, const char *format, ...)
{
    size_t n = strlen(text);
    va_list list;
    va_start(list, format);
    vsnprintf(text + n, sizeof vertex - n, format, list);
    va_end(list);
}

// N steps that the compiler can't leave out. Each needs the one before it.
static void steps(char *text, int n)
{
    for (int i = 0; i < n; i++) more(text, "x = fract(x.yzwx * w[%d] + x * w[%d]);\n", i % 16, (i + 5) % 16);
}

static GLuint sized(const char *kind, int n)
{
    bool constants = !strcmp(kind, "constants"), both = !strcmp(kind, "both"), registers = !strcmp(kind, "registers");
    sprintf(vertex, "attribute vec2 a; varying vec2 p; varying vec4 o; uniform vec4 %s[%d];\nvoid main() { vec4 x = vec4(a, a.yx);\n",
            constants ? "m" : "w", constants ? n : 16);
    if (both || !strcmp(kind, "vertex")) steps(vertex, n);
    for (int i = 0; constants && i < n; i++) more(vertex, "x %s m[%d] * %d.0;\n", i ? "+=" : "=", i, i % 7 + 1);
    more(vertex, "o = x; p = a * 0.5 + 0.5; gl_Position = vec4(a, 0.0, 1.0); }");

    sprintf(fragment, "precision highp float; varying vec2 p; varying vec4 o; uniform sampler2D t; uniform vec4 w[%d];\n"
                      "void main() { vec4 x = vec4(p, p.yx) + o;\n", constants ? n : 16);
    if (both || !strcmp(kind, "length")) steps(fragment, n);
    for (int i = 0; constants && i < n; i++) more(fragment, "x %s w[%d] * %d.0;\n", i ? "+=" : "=", i, i % 5 + 1);
    for (int i = 0; !strcmp(kind, "textures") && i < n; i++) more(fragment, "x = x * 0.5 + texture2D(t, p + w[%d].%s);\n", i / 2 % 16, i & 1 ? "zw" : "xy");
    for (int i = 0; registers && i < n; i++) more(fragment, "vec4 r%d = fract(p.xyxy * w[%d] + o); x += r%d;\n", i, i % 16, i);
    for (int i = 0; registers && i < n; i++) more(fragment, "x = max(x * 0.5, r%d * x.wzyx);\n", i);
    more(fragment, "gl_FragColor = vec4(x.x, %s, 1.0, 1.0); }", constants ? "o.y" : "x.y");
    return link_program(vertex, fragment, "a");
}

static const char *programs(void)
{
    static const struct { const char *kind; int from, to, step; } all[] = {
        { "length", 4, 60, 4 }, { "vertex", 4, 60, 4 }, { "both", 4, 60, 4 },
        { "registers", 4, 20, 2 }, { "textures", 2, 16, 2 }, { "constants", 28, CONSTANTS, 28 },
    };
    static const GLfloat corners[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    static uint32_t texture[SIDE * SIDE], seen[SIDE * SIDE];
    static GLfloat own[CONSTANTS][4], others[CONSTANTS][4];
    GLuint names[2], fbo;
    int bad = 0;
    for (int i = 0; i < SIDE * SIDE; i++) texture[i] = (uint32_t)i * 2654435761u;
    glGenTextures(2, names);
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, names[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SIDE, SIDE, 0, GL_RGBA, GL_UNSIGNED_BYTE, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, names[0], 0);
    glViewport(0, 0, SIDE, SIDE);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, corners);
    glEnableVertexAttribArray(0);
    for (size_t k = 0; k < sizeof all / sizeof *all; k++) {
        printf("%-10s", all[k].kind);
        for (int n = all[k].from; n <= all[k].to; n += all[k].step) {
            bool constants = !strcmp(all[k].kind, "constants");
            GLuint program = sized(all[k].kind, n);
            if (!program) return "programs-compile";
            glUseProgram(program);
            GLint w = glGetUniformLocation(program, "w"), m = glGetUniformLocation(program, "m");
            glClearColor(1, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT); /* red, and each program writes blue */
            glFinish();
            int wrong = 0;
            double start = clock_ms(CLOCK_MONOTONIC);
            // Of the constants only one counts at a time, and another one in each program.
            for (int i = 0; i < (constants ? n : 1); i++) {
                int j = (i + n / 2) % n;
                memset(own, 0, sizeof own);
                memset(others, 0, sizeof others);
                if (constants) own[i][0] = .5f / (float)(i % 5 + 1), others[j][1] = .25f / (float)(j % 7 + 1);
                else for (int c = 0; c < 64; c++) own[c / 4][c % 4] = .3f + (float)(c * 7 % 13) * .11f;
                glUniform4fv(w, constants ? n : 16, *own);
                if (m >= 0) glUniform4fv(m, n, *others);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                if (!constants) continue;
                GLubyte one[4];
                glReadPixels(SIDE / 3, SIDE / 3, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, one);
                wrong += abs(one[0] - 128) > 2 || abs(one[1] - 64) > 2;
            }
            glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, seen);
            double took = clock_ms(CLOCK_MONOTONIC) - start;
            for (int i = 0; i < SIDE * SIDE; i++) wrong += (seen[i] >> 16 & 255) != 255;
            bool stopped = took > 300 && !constants; /* the kernel waits longer than that before it resets the GPU */
            bad += wrong || stopped;
            printf(" %d%s", n, stopped ? " STOPPED" : wrong ? " WRONG" : "");
            glDeleteProgram(program);
        }
        puts("");
    }
    printf("%d programs failed\n", bad);
    return bad ? "programs" : glGetError() != GL_NO_ERROR ? "programs-gl" : NULL;
}

static const char *probe(const char *name, int fd, int argc, char **argv)
{
    if (fd >= 0) {
        if (drmGetNodeTypeFromFd(fd) != DRM_NODE_RENDER) return "not-render-node";
        gbm = gbm_create_device(fd);
        if (!gbm) return "gbm-device";
    }
    double start = clock_ms(CLOCK_MONOTONIC);
    display = gbm ? eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL)
                  : eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    const char *error = "egl-init";
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL)) goto done;

    EGLConfig config;
    EGLint count = 0;
    const EGLint attrs[] = { EGL_SURFACE_TYPE, 0, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    const EGLint version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    error = "egl-config";
    if (!eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(display, attrs, &config, 1, &count) || count != 1) goto done;
    error = "egl-surfaceless";
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) goto done;

    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("OPENFLIP_GPU_RENDERER %s %s\n", name, renderer ? renderer : "(unavailable)");
    bool any = getenv("OPENFLIP_GPU_ANY");
    error = is_adreno304(renderer) || any ? draw() : "expected-fd304";
    if (argc > 1 && (!error || any)) {
        printf("started in %.0f ms\n", clock_ms(CLOCK_MONOTONIC) - start);
        error = !strcmp(argv[1], "programs") ? programs() : !strcmp(argv[1], "long") ? long_run(argc > 2 ? atoi(argv[2]) : 60) : speed();
    }
    // Destroying the single-use context also releases its private GL objects.
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
done:
    if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
    if (display != EGL_NO_DISPLAY) eglTerminate(display);
    if (gbm) gbm_device_destroy(gbm);
    context = EGL_NO_CONTEXT;
    display = EGL_NO_DISPLAY;
    gbm = NULL;
    return error;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc > 1 && strcmp(argv[1], "speed") && strcmp(argv[1], "long") && strcmp(argv[1], "programs")) {
        fprintf(stderr, "Usage: openflip-gpu [speed | long [SECONDS] | programs]\n");
        return 2;
    }
    if (getenv("OPENFLIP_GPU_NO_NODE")) { /* for the test on a PC */
        const char *error = probe("-", -1, argc, argv);
        puts(error ? error : "OPENFLIP_GPU_OK");
        return error != NULL;
    }
    DIR *dir = opendir("/dev/dri");
    if (!dir && errno != ENOENT) {
        fprintf(stderr, "OPENFLIP_GPU_FAIL /dev/dri: %s\n", strerror(errno));
        return 2;
    }
    bool found = false, passed = false;
    struct dirent *entry;
    while (dir && (entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (strncmp(name, "renderD", 7) || !name[7] || strspn(name + 7, "0123456789") != strlen(name + 7)) continue;
        found = true;
        char path[300];
        snprintf(path, sizeof path, "/dev/dri/%s", name);
        int fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        const char *error = fd < 0 ? strerror(errno) : probe(path, fd, argc, argv);
        if (error) fprintf(stderr, "OPENFLIP_GPU_NODE %s %s\n", path, error);
        else {
            printf("OPENFLIP_GPU_NODE_OK %s\n", path);
            passed = true;
        }
        if (fd >= 0) close(fd);
    }
    if (dir) closedir(dir);
    if (!passed) {
        fprintf(stderr, "OPENFLIP_GPU_FAIL %s\n", found ? "no-verified-fd304" : "no-render-node");
        return found ? 1 : 2;
    }
    puts("OPENFLIP_GPU_OK");
    return 0;
}
