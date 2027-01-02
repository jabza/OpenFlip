"""The queue of a USB endpoint when a transfer fails, with the kernel's own functions.

usage: python3 tests/usb-endpoint.py LINUX    (patched sources of scripts/handset-kernel.py)
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

SOURCE = (Path(sys.argv[1]) / 'drivers/usb/chipidea/udc.c').read_text()
HEAD = r'''
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef uint32_t u32, __le32; typedef uint64_t dma_addr_t;
#define BIT(n) (1u << (n))
#define __ffs(x) __builtin_ctz(x)
#define cpu_to_le32(x) (x)
#define le32_to_cpu(x) (x)
#define READ_ONCE(x) (*(volatile __typeof__(x) *)&(x))
#define __releases(x)
#define __acquires(x)
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define list_entry container_of
#define list_for_each_entry_safe(p, n, head, m) \
    for (p = container_of((head)->next, __typeof__(*p), m), n = container_of(p->m.next, __typeof__(*p), m); \
         &p->m != (head); p = n, n = container_of(n->m.next, __typeof__(*n), m))
struct list_head { struct list_head *next, *prev; };
static void list_init(struct list_head *l) { l->next = l->prev = l; }
static void list_del_init(struct list_head *l) { l->prev->next = l->next; l->next->prev = l->prev; list_init(l); }
static void list_add_tail(struct list_head *l, struct list_head *head)
{ l->prev = head->prev; l->next = head; head->prev->next = l; head->prev = l; }
enum { RX, TX };
enum { USB_ENDPOINT_XFER_CONTROL, USB_ENDPOINT_XFER_ISOC, USB_ENDPOINT_XFER_BULK };
enum { CI_REVISION_22 = 22, CI_REVISION_24 = 24 };
enum { OP_ENDPTPRIME, OP_ENDPTSTAT };
#define TD_STATUS 0xff
#define TD_STATUS_TR_ERR BIT(3)
#define TD_STATUS_DT_ERR BIT(5)
#define TD_STATUS_HALTED BIT(6)
#define TD_STATUS_ACTIVE BIT(7)
#define TD_TOTAL_BYTES (0x7fffu << 16)
struct ci_hw_td { u32 next, token; };
struct ci_hw_qh { u32 cap, curr; struct ci_hw_td td; };
struct td_node { struct list_head td; dma_addr_t dma; struct ci_hw_td *ptr; int td_remaining_size; };
struct usb_request { int length, actual, status; void (*complete)(void); };
struct sg { void *sgl; };
struct ci_hw_req { struct usb_request req; struct list_head queue, tds; struct sg sgt; };
struct usb_ep { int dummy; };
struct device { struct device *parent; };
struct ci_hdrc { struct device *dev; int rev; struct ci_hw_ep *ep0in; };
struct ci_hw_ep {
    struct usb_ep ep; int dir, num, type; struct { struct list_head queue; struct ci_hw_qh *ptr; } qh;
    struct ci_hdrc *ci; int *lock; struct td_node *pending_td; void *td_pool;
};
static int freed;
#define dma_pool_free(pool, p, dma) ((void)(pool), (void)(dma), freed++, free(p))
#define kfree free
#define spin_lock(l) (void)(l)
#define spin_unlock(l) (void)(l)
#define trace_ci_complete_td(a, b, c) (void)0
#define usb_gadget_unmap_request_by_dev(a, b, c) (void)0
#define sglist_do_debounce(a, b) (void)0
static int given[8], count;
static void usb_gadget_giveback_request(struct usb_ep *ep, struct usb_request *r) { (void)ep; given[count++] = r->status; }

/* The controller. It writes a result down a moment after it has told of it. */
static u32 status_bits;
static struct ci_hw_td *late; static u32 late_token;
static int primed;
static u32 hw_read(struct ci_hdrc *ci, int reg, u32 mask) { (void)ci; return reg == OP_ENDPTSTAT ? status_bits & mask : 0; }
static void udelay(int us) { (void)us; if (late) late->token = late_token; late = NULL; }
static int hw_ep_prime(struct ci_hdrc *ci, int num, int dir, int control)
{ (void)ci; (void)control; primed++; status_bits |= BIT(num + (dir == TX ? 16 : 0)); return 0; }
'''
MAIN = r'''
static struct device parent, device = {&parent};
static struct ci_hdrc ci = {&device, 25, NULL};
static struct ci_hw_qh qh;
static struct ci_hw_ep ep = {.dir = TX, .num = 1, .type = USB_ENDPOINT_XFER_BULK, .qh.ptr = &qh, .ci = &ci};
static void done(void) {}

static struct ci_hw_req *queue(u32 token)
{
    struct ci_hw_req *r = calloc(1, sizeof *r);
    struct td_node *n = calloc(1, sizeof *n);
    n->ptr = calloc(1, sizeof *n->ptr);
    n->ptr->token = token;
    n->dma = (uintptr_t)n->ptr & 0xffffffff;
    r->req.length = 100; r->req.status = -EALREADY; r->req.complete = done;
    list_init(&r->tds); list_add_tail(&n->td, &r->tds); list_add_tail(&r->queue, &ep.qh.queue);
    return r;
}
static struct ci_hw_td *td(struct ci_hw_req *r) { return container_of(r->tds.next, struct td_node, td)->ptr; }
static void start(int type) { list_init(&ep.qh.queue); count = primed = 0; status_bits = 0; late = NULL; ep.type = type; }
#define CHECK(x) do { if (!(x)) { printf("line %d: %s (given %d, primed %d)\n", __LINE__, #x, count, primed); return 1; } } while (0)

int main(void)
{
    /* Two good ones, and the controller goes on with the second. */
    start(USB_ENDPOINT_XFER_BULK);
    queue(0); struct ci_hw_req *r = queue(TD_STATUS_ACTIVE); status_bits = BIT(17);
    isr_tr_complete_low(&ep);
    CHECK(count == 1 && !given[0] && !primed);
    td(r)->token = 0; status_bits = 0;
    isr_tr_complete_low(&ep);
    CHECK(count == 2 && !given[1] && !primed && ep.qh.queue.next == &ep.qh.queue);

    /* The first fails: both it and the rest get on. */
    start(USB_ENDPOINT_XFER_BULK);
    queue(TD_STATUS_DT_ERR | 100 << 16); r = queue(TD_STATUS_ACTIVE);
    isr_tr_complete_low(&ep);
    CHECK(count == 1 && given[0] == -EPROTO);
    CHECK(primed == 1 && qh.td.next == (u32)((uintptr_t)td(r) & 0xffffffff));
    td(r)->token = 0; status_bits = 0;
    isr_tr_complete_low(&ep);
    CHECK(count == 2 && !given[1] && primed == 1);

    /* Told of before it was written down: wait, don't send it twice. */
    start(USB_ENDPOINT_XFER_BULK);
    late = td(queue(TD_STATUS_ACTIVE)); late_token = 0;
    isr_tr_complete_low(&ep);
    CHECK(count == 1 && !given[0] && !primed);

    /* The control endpoint stays as it was. */
    start(USB_ENDPOINT_XFER_CONTROL);
    queue(TD_STATUS_TR_ERR | 100 << 16);
    CHECK(isr_tr_complete_low(&ep) == -EILSEQ && !count);
    puts("OPENFLIP_USB_ENDPOINT_OK");
    return 0;
}
'''


def function(name):
    found = re.search(rf'^static [^\n;]*\b{name}\([^;{{]*\)\n(?:__\w+\([^\n]*\)\n)*\{{.*?^}}\n', SOURCE, re.M | re.S)
    return found[0] if found else ''


parts = [function(name) for name in ('hw_ep_bit', 'free_pending_td', 'reprime_dtd', 'hwep_primed', 'drop_tds', '_hardware_dequeue',
                                     'isr_tr_complete_low')]
assert parts[0] and parts[1] and parts[2] and parts[5] and parts[6], 'The driver has changed'
with tempfile.TemporaryDirectory(prefix='openflip-usb-endpoint-') as tmp:
    source, program = Path(tmp) / 'test.c', Path(tmp) / 'test'
    source.write_text(HEAD + '\n'.join(parts) + MAIN)
    subprocess.run(['gcc', '-std=gnu11', '-w', '-g', '-fsanitize=address,undefined', source, '-o', program], check=True)
    raise SystemExit(subprocess.run([program], env={'ASAN_OPTIONS': 'detect_leaks=0'}).returncode)
