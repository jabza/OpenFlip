// Just enough of Linux for tests/camera-driver.c to compile the camera driver.
#pragma once
#include <linux/videodev2.h>
#include <poll.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint32_t dma_addr_t;
typedef int64_t ktime_t; // microseconds here
typedef struct { int unused; } wait_queue_head_t, spinlock_t;
struct mutex { bool held; };
#define __iomem
#define __user
#define GFP_KERNEL 0
#define __GFP_NOWARN 0
#define DMA_FROM_DEVICE 2
#define ERESTARTSYS 512
#define PAGE_ALIGN(n) (((n) + 4095UL) & ~4095UL)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof *(a))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define clamp(v, low, high) min(max(v, low), high)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define IS_ERR(p) ((uintptr_t)(p) > (uintptr_t)-4096)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define DMA_BIT_MASK(n) (~0ULL >> (64 - (n)))
#define EPOLLIN POLLIN
#define EPOLLRDNORM POLLRDNORM
#define THIS_MODULE NULL
#define module_param(name, type, mode) _Static_assert(1, "")
#define MODULE_PARM_DESC(name, text) _Static_assert(1, "")
#define MODULE_DEVICE_TABLE(type, table) _Static_assert(1, "")
#define MODULE_DESCRIPTION(text) _Static_assert(1, "")
#define MODULE_AUTHOR(text) _Static_assert(1, "")
#define MODULE_LICENSE(text) _Static_assert(1, "")
#define module_platform_driver(d) void *fake_driver = &d
#define strscpy(to, from, size) ((void)snprintf((char *)(to), size, "%s", from))

struct device { void *data; };
struct of_device_id { const char *compatible; };
struct platform_device { struct device dev; };
struct platform_driver {
    int (*probe)(struct platform_device *);
    void (*remove)(struct platform_device *);
    struct { const char *name; const struct of_device_id *of_match_table; bool suppress_bind_attrs; } driver;
};
struct regulator_bulk_data { const char *supply; };
struct clk_bulk_data { int unused; };
struct icc_path { int unused; };
struct dev_pm_domain_attach_data { u32 pd_flags; };
struct dev_pm_domain_list { int num_pds; struct device **pd_devs; };
#define PD_FLAG_NO_DEV_LINK 1
struct vm_area_struct { unsigned long vm_pgoff; };
struct file { int unused; };
typedef struct poll_table_struct { int unused; } poll_table;
struct v4l2_device { char name[36]; };
struct v4l2_ioctl_ops {
#define OP(name, type) int (*vidioc_##name)(struct file *, void *, type *)
    OP(querycap, struct v4l2_capability); OP(enum_fmt_vid_cap, struct v4l2_fmtdesc);
    OP(g_fmt_vid_cap, struct v4l2_format); OP(try_fmt_vid_cap, struct v4l2_format); OP(s_fmt_vid_cap, struct v4l2_format);
    OP(enum_framesizes, struct v4l2_frmsizeenum); OP(enum_frameintervals, struct v4l2_frmivalenum);
    OP(enum_input, struct v4l2_input); OP(g_input, unsigned int); int (*vidioc_s_input)(struct file *, void *, unsigned int);
    OP(g_parm, struct v4l2_streamparm); OP(s_parm, struct v4l2_streamparm); OP(reqbufs, struct v4l2_requestbuffers);
    OP(querybuf, struct v4l2_buffer); OP(qbuf, struct v4l2_buffer); OP(dqbuf, struct v4l2_buffer);
    int (*vidioc_streamon)(struct file *, void *, enum v4l2_buf_type);
    int (*vidioc_streamoff)(struct file *, void *, enum v4l2_buf_type);
#undef OP
};
struct v4l2_file_operations {
    void *owner;
    int (*open)(struct file *), (*release)(struct file *), (*mmap)(struct file *, struct vm_area_struct *);
    __poll_t (*poll)(struct file *, poll_table *);
    void *unlocked_ioctl;
};
struct video_device {
    char name[64];
    struct v4l2_device *v4l2_dev;
    const struct v4l2_file_operations *fops;
    const struct v4l2_ioctl_ops *ioctl_ops;
    void *release;
    struct mutex *lock;
    u32 device_caps;
};
#define VFL_TYPE_VIDEO 0
#define video_ioctl2 NULL
#define video_device_release_empty NULL

// Registers, time, threads and memory are in camera-driver.c.
#define FAKE_CAMSS 0x10000000UL
#define FAKE_GCC 0x20000000UL
#define FAKE_TLMM 0x30000000UL
#define FAKE_VBIF 0x40000000UL
u32 fake_read(const volatile void *p);
void fake_write(u32 v, volatile void *p);
#define readl_relaxed(p) fake_read(p)
#define writel_relaxed(v, p) fake_write(v, p)
#define wmb() ((void)0)
void udelay(unsigned us);
void usleep_range(unsigned least, unsigned most);
ktime_t ktime_get(void);
#define ktime_get_ns() ((u64)ktime_get() * 1000)
#define ktime_us_delta(a, b) ((a) - (b))
void fake_nap(void);
struct task_struct;
struct task_struct *kthread_create(int (*run)(void *), void *data, const char *name);
#define get_task_struct(t) (t)
void wake_up_process(struct task_struct *t);
bool kthread_should_stop(void);
int kthread_stop_put(struct task_struct *t);
#define current NULL
#define sched_set_fifo(t) ((void)(t))
#define init_waitqueue_head(q) ((void)(q))
#define wake_up(q) ((void)(q))
#define msecs_to_jiffies(ms) ((long)(ms))
#define wait_event_interruptible_timeout(q, condition, ms) ({ \
    ktime_t end_ = ktime_get() + (ms) * 1000; \
    while (!(condition) && ktime_get() < end_) fake_nap(); \
    (condition) ? 1L : 0L; })
#define spin_lock_init(l) ((void)(l))
#define spin_lock(l) ((void)(l))
#define spin_unlock(l) ((void)(l))
static inline void mutex_lock(struct mutex *m) { assert(!m->held); m->held = true; }
static inline void mutex_unlock(struct mutex *m) { assert(m->held); m->held = false; }
#define devm_mutex_init(dev, m) ((void)(m), 0)

void *fake_dma_alloc(dma_addr_t *dma);
void fake_dma_free(void *data, dma_addr_t dma);
void fake_dma_cpu(dma_addr_t dma);
void fake_dma_device(dma_addr_t dma);
#define dma_alloc_noncoherent(dev, size, dma, dir, gfp) fake_dma_alloc(dma)
#define dma_free_noncoherent(dev, size, data, dma, dir) fake_dma_free(data, dma)
#define dma_sync_single_for_cpu(dev, dma, size, dir) fake_dma_cpu(dma)
#define dma_sync_single_for_device(dev, dma, size, dir) fake_dma_device(dma)
#define dma_set_mask_and_coherent(dev, mask) 0
#define vmalloc_user(size) calloc(1, size)
#define vfree(p) free(p)
#define remap_vmalloc_range(vma, p, offset) ((void)(vma), 0)

#define dev_err(dev, ...) fprintf(stderr, __VA_ARGS__)
#define dev_warn(dev, ...) printf("Driver says: " __VA_ARGS__)
#define dev_dbg(dev, ...) ((void)0)
#define dev_err_probe(dev, err, ...) (fprintf(stderr, __VA_ARGS__), err)
#define devm_kzalloc(dev, size, gfp) calloc(1, size)
#define platform_set_drvdata(p, d) ((p)->dev.data = (d))
#define platform_get_drvdata(p) ((p)->dev.data)
#define devm_platform_ioremap_resource(p, i) ((void *)((i) ? FAKE_VBIF : FAKE_CAMSS))
#define devm_ioremap(dev, at, size) ((void *)((at) == 0x01800000UL ? FAKE_GCC : FAKE_TLMM))
#define devm_regulator_bulk_get(dev, n, s) 0
#define regulator_bulk_enable(n, s) 0
#define regulator_bulk_disable(n, s) ((void)0)
#define devm_clk_bulk_get_all(dev, c) 0
#define clk_bulk_prepare_enable(n, c) 0
#define clk_bulk_disable_unprepare(n, c) ((void)0)
#define devm_of_icc_get(dev, name) NULL
#define icc_set_bw(p, a, b) 0
#define pm_runtime_resume_and_get(d) ((void)(d), 0)
#define pm_runtime_put_sync(d) ((void)(d))
static inline int devm_pm_domain_attach_list(struct device *dev, const struct dev_pm_domain_attach_data *data, struct dev_pm_domain_list **list)
{
    static struct dev_pm_domain_list one;
    static struct device *devices[1];
    (void)dev, (void)data;
    one.num_pds = 1;
    one.pd_devs = devices;
    *list = &one;
    return 1;
}
static inline struct platform_device *platform_device_register_simple(const char *name, int id, void *r, int n)
{
    static struct platform_device p;
    (void)name, (void)id, (void)r, (void)n;
    return &p;
}
#define platform_device_unregister(p) ((void)(p))
#define v4l2_device_register(dev, v) 0
#define v4l2_device_unregister(v) ((void)(v))
#define video_register_device(v, type, n) 0
#define video_unregister_device(v) ((void)(v))
static void *fake_video;
#define video_set_drvdata(v, d) (fake_video = (d))
#define video_drvdata(f) ((void)(f), fake_video)
#define v4l2_fh_open(f) ((void)(f), 0)
#define v4l2_fh_release(f) ((void)(f), 0)
#define v4l2_buffer_set_timestamp(b, ns) ((b)->timestamp.tv_sec = (long)((ns) / 1000000000))
