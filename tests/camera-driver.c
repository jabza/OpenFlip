// The rear camera's kernel driver on a made-up phone: registers, the sensor on
// its two wires, time and memory are all simulated, so a run is always the same.
// It can't tell whether the real VFE behaves like this one. It does show that
// the driver never hands out a picture that is still being written, and how
// often it gets a new one.
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fake-kernel.h"

enum { LINE_US = 27, ROWS = 1200, STRIDE = 2000, RAW = 0x280000, NEVER = -1 };

// Threads take turns. Whoever wakes up first goes on, and time jumps there.
struct task_struct { pthread_t thread; pthread_cond_t turn; int (*run)(void *); void *data; int64_t wake; bool stop, done, used; };
static struct task_struct tasks[8];
static pthread_mutex_t big = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local struct task_struct *me;
static struct task_struct *turn;
static int64_t now_us;
static unsigned hiccup; // one sleep in this many takes up to 40 ms longer, as on a busy phone

static struct {
    u32 reg[0x20000 / 4], gcc[0x80000 / 4], vbif[0x1000 / 4];
    // Sensor
    u8 page, exposure[2], blank[2], amplifier, wanted;
    bool stream, scl, sda_master, sda_slave, listening, reading, ack;
    int bits, bytes;
    u8 shift, address, index, out;
    int64_t start;          // of the picture that is being read out, NEVER while it's off
    u32 number, lines[4];   // pictures so far, exposures on their way to the sensor
    u32 length;             // lines of this picture with its gap
    int row;                // next one to write
    int64_t writes_done;    // the last bytes reach memory a little after they are sent
    // ISPIF and VFE
    bool open, opening;
    u32 irq;
    bool no_amplifier;      // its register does nothing
    bool needs_stop;        // a VFE that only starts again after the sensor stopped
    bool stopped;
    bool dead;
    float light;
    int delay;              // pictures until a new exposure counts
} hw;

struct fake_memory { u8 *data; bool used, cpu; int whole; u32 number, exposure; int rows; };
static struct fake_memory memory[3];
static int allowed = 3;
static struct { u32 pictures, torn, last, repeated; } seen;
static int64_t develop_us = 15000;

static u32 *reg_at(const void *p) { return (u32 *)(uintptr_t)p; }

static struct fake_memory *target(void)
{
    u32 at = hw.reg[(0x10000 + 0x50) / 4];
    assert(at == hw.reg[(0x10000 + 0x54) / 4] && at >= 0x80000000u && !(at & (RAW - 1) & 0xffff));
    u32 i = (at - 0x80000000u) / 0x1000000;
    assert(i < 3 && memory[i].used);
    return &memory[i];
}

static void hardware(void)
{
    while (hw.stream && hw.start != NEVER && now_us >= hw.start) {
        if (!hw.row) {
            // A picture begins. This is where the ISPIF opens or stays shut.
            if (hw.opening) hw.open = true;
            hw.opening = false;
            hw.number++;
            memmove(hw.lines + 1, hw.lines, sizeof hw.lines - sizeof *hw.lines);
            hw.lines[0] = (u32)hw.exposure[0] << 8 | hw.exposure[1];
            // The amplifier isn't quite as strong as the driver thinks, or does nothing at all.
            static const int strength[] = { 100, 150, 190, 300 };
            assert(hw.amplifier < 4);
            if (!hw.no_amplifier) hw.lines[0] = hw.lines[0] * strength[hw.amplifier] / 100;
        }
        int until = (int)((now_us - hw.start) / LINE_US);
        bool written = hw.open && !hw.dead && hw.reg[(0x10000 + 0x4c) / 4] == 3 && !(hw.needs_stop && !hw.stopped);
        if (until > ROWS) until = ROWS;
        if (until > hw.row && written) {
            struct fake_memory *m = target();
            assert(!m->cpu); // nobody may look at it meanwhile
            if (!hw.row) { m->whole = 0; m->rows = 0; }
            u32 exposure = hw.lines[hw.delay];
            float level = hw.light * (float)exposure / 1152 * 255;
            for (int y = hw.row; y < until; y++) memset(m->data + y * STRIDE, level > 255 ? 255 : (int)level, STRIDE);
            m->rows += until - hw.row;
            m->number = hw.number;
            m->exposure = exposure;
            m->whole = m->rows == ROWS;
            if (m->whole) hw.irq |= 0x40;
            hw.writes_done = now_us + 300;
        }
        if (until > hw.row) hw.row = until;
        if (!hw.row) hw.row = 0;
        if (hw.row < ROWS) return;
        hw.stopped = false;
        hw.length = ROWS + ((u32)hw.blank[0] << 8 | hw.blank[1]);
        int64_t next = hw.start + (int64_t)hw.length * LINE_US;
        if (now_us < next) return;
        hw.start = next;
        hw.row = 0;
    }
}

static void sensor_written(u8 index, u8 value)
{
    if (index == 0xfe) hw.page = value;
    else if (!hw.page && (index == 3 || index == 4 || index == 7 || index == 8 || index == 0xb6)) {
        // Only in the gap between two pictures, unless something kept the driver
        assert(hiccup || !hw.stream || hw.start == NEVER || hw.row == ROWS);
        *(index == 0xb6 ? &hw.amplifier : &(index < 5 ? hw.exposure : hw.blank)[(index - 3) % 4]) = value;
    } else if (!hw.page && index == 0xed) {
        if (value && !hw.stream) { // it has to see light before it can read it out
            hw.start = now_us + 2000 + ((int64_t)hw.exposure[0] << 8 | hw.exposure[1]) * LINE_US;
            hw.row = 0;
        }
        if (!value) { hw.start = NEVER; hw.stopped = true; }
        hw.stream = value != 0;
    }
}

static void wires(bool scl, bool sda)
{
    if (hw.scl && scl && hw.sda_master != sda) { // start or stop
        hw.listening = !sda;
        hw.bits = hw.bytes = 0;
        hw.reading = false;
        hw.sda_slave = true;
    } else if (!hw.scl && scl && hw.listening) { // a bit
        if (hw.bits < 8 && !hw.reading) hw.shift = (u8)(hw.shift << 1 | sda);
        hw.bits++;
    } else if (hw.scl && !scl && hw.listening) { // room for the next
        hw.sda_slave = true;
        if (hw.bits == 8 && !hw.reading) {
            hw.sda_slave = false; // acknowledge
            if (!hw.bytes) hw.address = hw.shift;
            else if (hw.bytes == 1) hw.index = hw.shift;
            else sensor_written(hw.index, hw.shift);
            hw.bytes++;
        } else if (hw.bits == 9) {
            hw.bits = 0;
            if (hw.bytes == 1 && hw.address == 0x6f) {
                hw.reading = true;
                hw.out = hw.index == 0xf0 ? 0x23 : 0x85;
            }
        }
        if (hw.reading && hw.bits < 8) hw.sda_slave = hw.out >> (7 - hw.bits) & 1;
    }
    hw.scl = scl;
    hw.sda_master = sda;
}

static u32 tlmm[2][128];
static bool line(int gpio) { return !(tlmm[0][gpio] & 0x200) || tlmm[1][gpio] & 2; }

u32 fake_read(const volatile void *p)
{
    uintptr_t at = (uintptr_t)p;
    hardware();
    if (at >= FAKE_TLMM) {
        u32 off = (u32)(at - FAKE_TLMM);
        assert(off / 0x1000 == 29);
        return line(29) && hw.sda_slave;
    }
    if (at >= FAKE_GCC) return hw.gcc[(at - FAKE_GCC) / 4] & 0x7ffffffeu;
    u32 off = (u32)(at - FAKE_CAMSS);
    return off == 0x1002c ? hw.irq : *reg_at(&hw.reg[off / 4]);
}

void fake_write(u32 v, volatile void *p)
{
    uintptr_t at = (uintptr_t)p;
    hardware();
    if (at >= FAKE_VBIF) return;
    if (at >= FAKE_TLMM) {
        u32 off = (u32)(at - FAKE_TLMM);
        tlmm[off % 0x1000 / 4][off / 0x1000] = v;
        wires(line(30), line(29));
        return;
    }
    if (at >= FAKE_GCC) { hw.gcc[(at - FAKE_GCC) / 4] = v; return; }
    u32 off = (u32)(at - FAKE_CAMSS);
    hw.reg[off / 4] = v;
    if (off == 0xa248) {
        hw.opening = v == 0xfffffdff;
        if (v == 0xaaaaaaaa) hw.open = false;
    }
    if (off == 0xa008 && v) hw.open = hw.opening = false;
    if (off == 0x10018 && v) hw.irq &= ~hw.reg[0x10024 / 4];
    if (off == 0x1004c && !v) assert(now_us >= hw.writes_done && !hw.open);
}

static void pass(int64_t until)
{
    me->wake = until;
    struct task_struct *next = NULL;
    for (unsigned i = 0; i < ARRAY_SIZE(tasks); i++)
        if (tasks[i].used && !tasks[i].done && (!next || tasks[i].wake < next->wake)) next = &tasks[i];
    assert(next);
    if (next != me) {
        turn = next;
        pthread_cond_signal(&next->turn);
        while (turn != me) pthread_cond_wait(&me->turn, &big);
    }
    if (now_us < me->wake) now_us = me->wake;
    hardware();
}

void udelay(unsigned us) { now_us += us; hardware(); }
void usleep_range(unsigned least, unsigned most)
{
    unsigned us = least + (unsigned)rand() % (most - least + 1);
    if (hiccup && !((unsigned)rand() % hiccup)) us += (unsigned)rand() % 40000;
    pass(now_us + us);
}
ktime_t ktime_get(void) { return now_us; }
void fake_nap(void) { pass(now_us + 100); }

static void *task_main(void *data)
{
    me = data;
    pthread_mutex_lock(&big);
    while (turn != me) pthread_cond_wait(&me->turn, &big);
    if (now_us < me->wake) now_us = me->wake;
    me->run(me->data);
    me->done = true;
    struct task_struct *next = NULL;
    for (unsigned i = 0; i < ARRAY_SIZE(tasks); i++)
        if (tasks[i].used && !tasks[i].done && (!next || tasks[i].wake < next->wake)) next = &tasks[i];
    turn = next;
    pthread_cond_signal(&next->turn);
    pthread_mutex_unlock(&big);
    return NULL;
}

struct task_struct *kthread_create(int (*run)(void *), void *data, const char *name)
{
    (void)name;
    for (unsigned i = 1; i < ARRAY_SIZE(tasks); i++) {
        struct task_struct *t = &tasks[i];
        if (t->used) continue;
        memset(t, 0, sizeof *t);
        pthread_cond_init(&t->turn, NULL);
        t->run = run;
        t->data = data;
        return t;
    }
    abort();
}
void wake_up_process(struct task_struct *t)
{
    t->wake = now_us;
    t->used = true;
    assert(!pthread_create(&t->thread, NULL, task_main, t));
}
bool kthread_should_stop(void) { return me->stop; }
int kthread_stop_put(struct task_struct *t)
{
    t->stop = true;
    while (!t->done) pass(now_us + 100);
    pthread_mutex_unlock(&big);
    pthread_join(t->thread, NULL);
    pthread_mutex_lock(&big);
    t->used = false;
    return 0;
}

void *fake_dma_alloc(dma_addr_t *dma)
{
    for (int i = 0; i < allowed; i++) {
        if (memory[i].used) continue;
        memset(&memory[i], 0, sizeof memory[i]);
        memory[i].data = calloc(1, RAW);
        memory[i].used = memory[i].cpu = true;
        *dma = 0x80000000u + (u32)i * 0x1000000;
        return memory[i].data;
    }
    return NULL;
}
void fake_dma_free(void *data, dma_addr_t dma)
{
    struct fake_memory *m = &memory[(dma - 0x80000000u) / 0x1000000];
    assert(m->used && m->data == data && !hw.stream);
    m->used = false;
    free(data);
}
void fake_dma_cpu(dma_addr_t dma)
{
    struct fake_memory *m = &memory[(dma - 0x80000000u) / 0x1000000];
    hardware();
    assert(!m->cpu);
    m->cpu = true;
    seen.pictures++;
    if (!m->whole || (m == target() && hw.open && hw.row && hw.row < ROWS)) seen.torn++;
    if (m->number <= seen.last) seen.repeated++;
    seen.last = m->number;
}
void fake_dma_device(dma_addr_t dma)
{
    struct fake_memory *m = &memory[(dma - 0x80000000u) / 0x1000000];
    if (m->whole) pass(now_us + develop_us); // the time that it took
    m->cpu = false;
}

#include "msm8905-cam.c"

static struct msm8905_cam_dev *cam;
static struct file file;

static void boot(void)
{
    me = turn = &tasks[0];
    me->used = true;
    pthread_cond_init(&me->turn, NULL);
    pthread_mutex_lock(&big);
    hw.start = NEVER;
    hw.scl = hw.sda_master = hw.sda_slave = true;
    static struct platform_device pdev;
    assert(!msm8905_cam_probe(&pdev));
    cam = platform_get_drvdata(&pdev);
}

static int begin(unsigned format, int grey)
{
    assert(!msm8905_cam_open(&file));
    struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
    f.fmt.pix.pixelformat = format;
    if (format) assert(!msm8905_cam_s_fmt_vid_cap(&file, NULL, &f) && f.fmt.pix.pixelformat == format);
    assert(!msm8905_cam_g_fmt_vid_cap(&file, NULL, &f));
    assert(f.fmt.pix.pixelformat == (format ? format : V4L2_PIX_FMT_RGB24));
    struct v4l2_streamparm p = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
    p.parm.capture.capturemode = grey ? V4L2_MODE_HIGHQUALITY : 0;
    assert(!msm8905_cam_s_parm(&file, NULL, &p));
    struct v4l2_requestbuffers r = { .count = 4, .type = p.type, .memory = V4L2_MEMORY_MMAP };
    assert(!msm8905_cam_reqbufs(&file, NULL, &r) && r.count == 1);
    assert(msm8905_cam_s_fmt_vid_cap(&file, NULL, &f) == -EBUSY);
    memset(&seen, 0, sizeof seen);
    seen.last = hw.number;
    return msm8905_cam_streamon(&file, NULL, V4L2_BUF_TYPE_VIDEO_CAPTURE);
}

static int take(struct v4l2_buffer *b)
{
    *b = (struct v4l2_buffer){ .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
    assert(!msm8905_cam_qbuf(&file, NULL, b));
    return msm8905_cam_dqbuf(&file, NULL, b);
}

static void end(void)
{
    assert(!msm8905_cam_streamoff(&file, NULL, V4L2_BUF_TYPE_VIDEO_CAPTURE));
    assert(!msm8905_cam_release(&file) && !cam->film && !hw.stream);
    for (int i = 0; i < 3; i++) assert(!memory[i].used);
}

// Pictures in ten seconds
static double rate(unsigned format, int pause_us)
{
    struct v4l2_buffer b;
    assert(!begin(format, 0));
    for (int i = 0; i < 12; i++) assert(!take(&b)); // let the exposure settle
    u32 before = seen.pictures;
    int64_t from = now_us;
    while (now_us - from < 10000000) {
        int ret = take(&b);
        assert(!ret);
        if (pause_us) pass(now_us + pause_us);
    }
    double pictures = (seen.pictures - before) / ((double)(now_us - from) / 1e6);
    assert(!seen.torn && !seen.repeated);
    end();
    return pictures;
}

static u32 middle(void) { return *((u16 *)cam->out_buf + 160 * 240 + 120); }

static void view_matches(void)
{
    static u8 raw[1200 * STRIDE], rgb[600][800 * 3], grey[600][800];
    static u16 view[320][240];
    static struct cam_tone t;
    static u8 table[CAM_GREY_LEVELS];
    cam_tone_reset(&t);
    t.red = 300; t.blue = 400; t.black = 20;
    cam_tone_tables(&t);
    for (size_t i = 0; i < sizeof raw; i++) raw[i] = (u8)(rand() & 127);
    for (u32 y = 0; y < 600; y++) cam_tone_row(&t, raw + (1199 - 2 * y - 1) * STRIDE, raw + (1199 - 2 * y) * STRIDE, rgb[y], 800);
    cam_grey_table(&t, table);
    for (u32 y = 0; y < 600; y++) cam_grey_row(table, raw + 2 * y * STRIDE, raw + (2 * y + 1) * STRIDE, grey[y]);
    for (u32 x = 0; x < 240; x++) {
        assert(cam_view_pair(x) < 600 && (!x || cam_view_pair(x) > cam_view_pair(x - 1)));
        const u8 *r0 = raw + 2 * cam_view_pair(x) * STRIDE;
        cam_view_column(&t, r0, r0 + STRIDE, view[0] + x);
    }
    for (u32 y = 0; y < 320; y++) // as native/qr/camera.c makes it from the large picture
        for (u32 x = 0; x < 240; x++) {
            const u8 *p = rgb[599 - (x * 600 + 300) / 240] + (y * 800 + 400) / 320 * 3;
            assert(view[y][x] == ((p[0] & 0xf8) << 8 | (p[1] & 0xfc) << 3 | p[2] >> 3));
        }
    for (u32 y = 0; y < 600; y++) // upside down, and half a level of light off at most
        for (u32 x = 0; x < 800; x++) assert(abs(grey[y][x] - rgb[599 - y][(799 - x) * 3 + 1]) <= 6);
}

int main(void)
{
    struct v4l2_buffer b;
    setvbuf(stdout, NULL, _IOLBF, 0);
    view_matches();
    boot();
    hw.light = 0.2f;

    // What everybody got before: one picture at a time.
    single = true;
    double before = rate(0, 0);
    develop_us = 36000;
    double old = rate(0, 0);
    single = false;
    develop_us = 6000;
    double after = rate(V4L2_PIX_FMT_RGB565, 0);
    printf("Good light: %.1f pictures per second one by one, %.1f with the old developing, %.1f now\n", before, old, after);
    assert(after > 20 && after > old * 1.5);
    double slow = rate(V4L2_PIX_FMT_RGB565, 60000); // a program that can't keep up gets each newest one
    assert(slow > 13);
    allowed = 2;
    assert(rate(V4L2_PIX_FMT_RGB565, 0) > 20);
    allowed = 1; // too little memory for more than one
    assert(rate(V4L2_PIX_FMT_RGB565, 0) > 5);
    allowed = 3;
    assert(rate(0, 0) > 20); // old programs gain as well

    // A busy phone: pictures are lost, but none is ever mixed from two.
    hiccup = 60;
    for (int i = 0; i < 4; i++) printf("Busy phone: %.1f\n", rate(V4L2_PIX_FMT_RGB565, i * 15000));
    hiccup = 0;

    // The exposure settles, doesn't swing, and a dim room stays at 15 per second.
    for (int kind = 0; kind < 6; kind++) {
        hw.delay = kind % 3;
        hw.no_amplifier = kind > 2;
        for (float light = 0.001f; light < 30; light *= 3) {
            hw.light = light;
            assert(!begin(V4L2_PIX_FMT_RGB565, 1));
            int moved = 0;
            u32 last = 0;
            int64_t from = now_us;
            for (int i = 0; i < 60; i++) {
                assert(!take(&b) && b.bytesused == CAM_VIEW_BYTES + CAM_GREY_BYTES && b.sequence);
                if (cam->tone.light != last) moved = i;
                last = cam->tone.light;
            }
            if (moved >= 40) printf("delay %d light %g: still moving at %d, lines %u gain %u\n", hw.delay, light, moved, cam->tone.lines, cam->tone.gain);
            assert(moved < 40 && !seen.torn);
            if (kind == 1) printf("Light %6.3f: settled after picture %2d, %4u lines, amplifier %u, gain %.2f, view %04x, %.1f per second\n", light, moved, cam->tone.lines, cam->tone.analog, cam->tone.gain / 256.0, middle(), 60e6 / (double)(now_us - from));
            end();
        }
    }
    hw.no_amplifier = false;
    hw.delay = 1;
    hw.light = 0.2f;

    // Should the VFE only go on after the sensor stopped, it's one by one again.
    hw.needs_stop = true;
    assert(!begin(V4L2_PIX_FMT_RGB565, 0));
    for (int i = 0; i < 8; i++) assert(!take(&b) && b.bytesused == CAM_VIEW_BYTES);
    assert(!cam->film && !seen.torn);
    end();
    hw.needs_stop = false;
    // And nothing hangs when no picture comes at all.
    hw.dead = true;
    assert(!begin(V4L2_PIX_FMT_RGB565, 0));
    int64_t from = now_us;
    assert(take(&b) == -ETIMEDOUT && now_us - from < 3000000);
    end();
    hw.dead = false;
    assert(rate(V4L2_PIX_FMT_RGB565, 0) > 20);
    puts("OPENFLIP_CAMERA_DRIVER_OK");
}
