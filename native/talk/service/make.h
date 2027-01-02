// Makes films: H.264 of the camera's view, and AAC of the microphone
#ifndef OPENFLIP_TALK_MAKE_H
#define OPENFLIP_TALK_MAKE_H
#include <stdbool.h>
#include <stdint.h>

struct pictures;
struct pictures *make_pictures(int width, int height);              // Both even
int make_pictures_head(struct pictures *p, uint8_t *out, int room);  // Its SPS and PPS, each after four bytes of its length. Returns the bytes
// The next one, in RGB565. Returns the bytes, or -1.
int make_picture(struct pictures *p, const uint16_t *rgb565, const uint8_t **out, bool *key);
void make_pictures_end(struct pictures *p);

enum { MAKE_SOUND_RATE = 48000, MAKE_SOUND_FRAMES = 1024 };          // One channel
struct sound;
struct sound *make_sound(int bits);                                  // In a second
int make_sound_pack(struct sound *s, const int16_t *frames, uint8_t *out, int room); // Returns the bytes, or -1
void make_sound_end(struct sound *s);

#endif
