// Offline only. Pipes stand in for evdev, the web host and sd-bus.
#include "../native/handset.c"
#include <assert.h>

int main(void)
{
    int keys[2], web[2], bus[2];
    assert(!pipe(keys) && !pipe(web) && !pipe(bus));
    for (int i = 0; i < INPUTS; ++i) inputs[i].fd = -1;
    inputs[0] = (struct pollfd){ .fd = keys[0], .events = POLLIN };
    ready = true;
    next_scan = now_ms() + 60000; // never discover physical event devices
    alarm(2);
    struct pollfd phone = { .fd = bus[1], .events = POLLOUT };
    assert(handset_poll_with_peers(-1, web[0], &phone, 1) == HS_NONE);
    phone = (struct pollfd){ .fd = bus[0], .events = POLLIN };
    assert(write(bus[1], "b", 1) == 1);
    assert(handset_poll_with_peers(-1, web[0], &phone, 1) == HS_NONE);
    assert(write(web[1], "w", 1) == 1);
    const struct input_event events[] = {
        { .type = EV_SW, .code = SW_LID, .value = 1 },
        { .type = EV_SW, .code = SW_LID, .value = 0 },
        { .type = EV_KEY, .code = KEY_ENTER, .value = 1 }
    };
    assert(write(keys[1], events, sizeof events) == sizeof events);
    assert(handset_poll_with_peers(-1, web[0], &phone, 1) == HS_CLOSED);
    assert(handset_poll_with_peers(0, web[0], &phone, 1) == HS_OPENED);
    assert(handset_poll_with_peers(0, web[0], &phone, 1) == HS_OK);
    char data;
    assert(read(bus[0], &data, 1) == 1 && data == 'b');
    assert(handset_poll_with_peers(-1, web[0], &phone, 1) == HS_NONE);
    assert(read(web[0], &data, 1) == 1 && data == 'w');
    assert(handset_poll_with_peers(0, web[0], &phone, 1) == HS_NONE);
    close(bus[1]);
    assert(handset_poll_with_peers(-1, web[0], &phone, 1) == HS_NONE);
    puts("OPENFLIP_HANDSET_POLL_OK");
    return 0;
}
