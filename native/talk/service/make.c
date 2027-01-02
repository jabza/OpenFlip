// The encoders are libraries of the system: x264, and vo-aacenc as Android had it.
#include "make.h"
#include <stdlib.h>
#include <string.h>
#include <vo-aacenc/cmnMemory.h>
#include <vo-aacenc/voAAC.h>
#include <x264.h>

struct pictures { x264_t *x; x264_picture_t in; int width, height; };

static void quiet(void *to, int level, const char *what, va_list with) { (void)to; (void)level; (void)what; (void)with; }

struct pictures *make_pictures(int width, int height)
{
    struct pictures *p = calloc(1, sizeof *p);
    x264_param_t how;
    if (!p || x264_param_default_preset(&how, "superfast", "zerolatency") < 0) goto failed;
    how.pf_log = quiet;
    how.i_width = p->width = width;
    how.i_height = p->height = height;
    how.i_csp = X264_CSP_I420;
    how.i_threads = 1; // The other processor has the screen and the sound.
    how.i_fps_num = 15;
    how.i_fps_den = 1;
    how.i_keyint_max = 30;
    how.b_repeat_headers = 0;
    how.b_annexb = 0;
    how.rc.i_rc_method = X264_RC_CRF;
    how.rc.f_rf_constant = 24;
    how.rc.i_vbv_max_bitrate = 900;
    how.rc.i_vbv_buffer_size = 1800;
    how.vui.i_colorprim = how.vui.i_transfer = how.vui.i_colmatrix = 6; // BT.601
    if (x264_param_apply_profile(&how, "main") < 0 || x264_picture_alloc(&p->in, how.i_csp, width, height) < 0) goto failed;
    if ((p->x = x264_encoder_open(&how))) return p;
    x264_picture_clean(&p->in);
failed:
    free(p);
    return NULL;
}

int make_pictures_head(struct pictures *p, uint8_t *out, int room)
{
    x264_nal_t *nal;
    int count, used = 0;
    if (x264_encoder_headers(p->x, &nal, &count) < 0) return -1;
    for (int i = 0; i < count; ++i) {
        if (nal[i].i_type != NAL_SPS && nal[i].i_type != NAL_PPS) continue;
        if (used + nal[i].i_payload > room) return -1;
        memcpy(out + used, nal[i].p_payload, (size_t)nal[i].i_payload);
        used += nal[i].i_payload;
    }
    return used;
}

// BT.601 with the usual range. The colour of four pixels is that of them all.
static void split(const struct pictures *p, const uint16_t *from)
{
    for (int y = 0; y < p->height; y += 2) {
        const uint16_t *two[] = {from + y * p->width, from + (y + 1) * p->width};
        uint8_t *luma[] = {p->in.img.plane[0] + y * p->in.img.i_stride[0], p->in.img.plane[0] + (y + 1) * p->in.img.i_stride[0]};
        uint8_t *u = p->in.img.plane[1] + y / 2 * p->in.img.i_stride[1], *v = p->in.img.plane[2] + y / 2 * p->in.img.i_stride[2];
        for (int x = 0; x < p->width; x += 2) {
            int red = 0, green = 0, blue = 0;
            for (int i = 0; i < 4; ++i) {
                unsigned c = two[i / 2][x + i % 2];
                int r = (int)(c >> 11), g = (int)(c >> 5 & 63), b = (int)(c & 31);
                r = r << 3 | r >> 2, g = g << 2 | g >> 4, b = b << 3 | b >> 2;
                luma[i / 2][x + i % 2] = (uint8_t)(16 + ((66 * r + 129 * g + 25 * b + 128) >> 8));
                red += r, green += g, blue += b;
            }
            u[x / 2] = (uint8_t)(128 + ((-38 * red - 74 * green + 112 * blue + 512) >> 10));
            v[x / 2] = (uint8_t)(128 + ((112 * red - 94 * green - 18 * blue + 512) >> 10));
        }
    }
}

int make_picture(struct pictures *p, const uint16_t *rgb565, const uint8_t **out, bool *key)
{
    x264_picture_t done;
    x264_nal_t *nal;
    int count;
    ++p->in.i_pts;
    split(p, rgb565);
    int size = x264_encoder_encode(p->x, &nal, &count, &p->in, &done);
    if (size > 0) *out = nal[0].p_payload, *key = done.b_keyframe;
    return size;
}

void make_pictures_end(struct pictures *p)
{
    if (!p) return;
    x264_encoder_close(p->x);
    x264_picture_clean(&p->in);
    free(p);
}

struct sound { VO_AUDIO_CODECAPI api; VO_HANDLE on; VO_MEM_OPERATOR memory; };

struct sound *make_sound(int bits)
{
    struct sound *s = calloc(1, sizeof *s);
    VO_CODEC_INIT_USERDATA with = {.memflag = VO_IMF_USERMEMOPERATOR};
    AACENC_PARAM how = {.sampleRate = MAKE_SOUND_RATE, .bitRate = bits, .nChannels = 1, .adtsUsed = 0};
    if (!s) return NULL;
    s->memory = (VO_MEM_OPERATOR){.Alloc = cmnMemAlloc, .Copy = cmnMemCopy, .Free = cmnMemFree, .Set = cmnMemSet, .Check = cmnMemCheck};
    with.memData = &s->memory;
    if (voGetAACEncAPI(&s->api) == VO_ERR_NONE && s->api.Init(&s->on, VO_AUDIO_CodingAAC, &with) == VO_ERR_NONE) {
        if (s->api.SetParam(s->on, VO_PID_AAC_ENCPARAM, &how) == VO_ERR_NONE) return s;
        s->api.Uninit(s->on);
    }
    free(s);
    return NULL;
}

int make_sound_pack(struct sound *s, const int16_t *frames, uint8_t *out, int room)
{
    VO_CODECBUFFER in = {.Buffer = (VO_PBYTE)(uintptr_t)frames, .Length = MAKE_SOUND_FRAMES * 2}, to = {.Buffer = out, .Length = (VO_U32)room};
    VO_AUDIO_OUTPUTINFO about = {0};
    if (s->api.SetInputData(s->on, &in) != VO_ERR_NONE || s->api.GetOutputData(s->on, &to, &about) != VO_ERR_NONE) return -1;
    return (int)to.Length;
}

void make_sound_end(struct sound *s)
{
    if (!s) return;
    s->api.Uninit(s->on);
    free(s);
}
