// A modem, a SIM and some people that don't exist, behind phone.h. Until it is
// started it stands for a phone without a modem, which the static test builds
// use. Nothing here reaches a network.
#pragma once
#include "phone.h"

void fake_phone_start(int64_t now);  // With sample people, texts and calls
void fake_phone_ring(const char *number); // "" is a withheld number
void fake_phone_remote_end(enum call_end end); // The other side hangs up
void fake_phone_text(const char *number, const char *text);
void fake_phone_sim(enum phone_sim_state sim); // The PIN is 1234, the PUK 12345678
void fake_phone_signal(int percent); // -1 loses the network
void fake_phone_time(int country, int64_t wall, int offset); // What the network tells
int fake_phone_commands(void); // How often radio, data or access point were set
