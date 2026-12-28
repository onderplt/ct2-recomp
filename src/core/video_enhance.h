#ifndef CT2_VIDEO_ENHANCE_H
#define CT2_VIDEO_ENHANCE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CT2_FILTER_NEAREST  = 0, /* Crisp 2x nearest-neighbor */
    CT2_FILTER_SCALE2X  = 1, /* AdvMAME Scale2x smooth pixel-art HD */
    CT2_FILTER_SCANLINE = 2  /* Scale2x + subtle CRT scanlines */
} ct2_video_filter_t;

typedef enum {
    CT2_PALETTE_VIBRANT = 0, /* Crisp anime-style vibrant colors (default) */
    CT2_PALETTE_CLASSIC = 1, /* Authentic NTSC 2C02 */
    CT2_PALETTE_WARM    = 2  /* Warm CRT broadcast */
} ct2_palette_mode_t;

/* Return 64-entry 0xFFRRGGBB palette table */
const uint32_t *ct2_get_palette(ct2_palette_mode_t mode);

/* Upscale src (256 x src_h) -> dst (512 x src_h*2).
 * If to_abgr is true, outputs 0xAABBGGRR (for Android RGBA_8888);
 * otherwise outputs 0xFFRRGGBB (for Windows BI_RGB). */
void ct2_video_upscale_2x(const uint32_t *src, int src_w, int src_h,
                          uint32_t *dst, int dst_stride,
                          ct2_video_filter_t filter, bool to_abgr);

#ifdef __cplusplus
}
#endif

#endif /* CT2_VIDEO_ENHANCE_H */
