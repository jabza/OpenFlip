// The phone's camera, for photos, films and video calls
#ifndef OPENFLIP_TALK_CAMERA_H
#define OPENFLIP_TALK_CAMERA_H

// The view is upright, 240 x 320, RGB565. A large picture is 800 x 600, RGB24, as
// the sensor lies in the phone: its left side is the lower edge.
enum { CAMERA_VIEW_W = 240, CAMERA_VIEW_H = 320, CAMERA_LARGE_W = 800, CAMERA_LARGE_H = 600 };
struct talk_camera;
struct talk_camera *talk_camera_open(int large);
// Waits for the next picture. It stays until the next call. NULL if the camera stopped.
const void *talk_camera_next(struct talk_camera *c);
void talk_camera_close(struct talk_camera *c);

#endif
