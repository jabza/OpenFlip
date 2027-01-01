#ifndef OPENFLIP_WIFI_SETUP_H
#define OPENFLIP_WIFI_SETUP_H

/* One-shot 240x320 RGB565 LVGL process. The caller owns the time limit.
 * 0 connected, 10 continue offline, 11 display or input setup failed. */
int wifi_setup(void);
/* The RAM profile always runs onboarding without reading or saving state.
 * An installed profile uses the launcher's private STATE_DIRECTORY. */
int wifi_first_run(void);

/* Supplied by the RAM network service. No credentials go to the monitor. */
int wifi_scan(char names[12][33]);
int wifi_join(const char *name, const char *password);

#endif
