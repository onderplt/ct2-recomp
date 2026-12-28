#include "video_enhance.h"

/* Vibrant Anime-Style Palette (Sony CXA2025AS inspired — rich greens, deep blues, clean whites) */
static const uint32_t k_pal_vibrant[64] = {
    0xFF585858, 0xFF00238C, 0xFF00139B, 0xFF2D0585, 0xFF5D0052, 0xFF7A0017, 0xFF7A0800, 0xFF5F1800,
    0xFF352A00, 0xFF093900, 0xFF003F00, 0xFF003C22, 0xFF00325D, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFA1A1A1, 0xFF0053EE, 0xFF153CFE, 0xFF6028E4, 0xFFA91D98, 0xFFD41E41, 0xFFD22C00, 0xFFAA4400,
    0xFF6C5E00, 0xFF2D7300, 0xFF007D06, 0xFF007852, 0xFF0069A9, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFFFFFFF, 0xFF1FA5FE, 0xFF5E89FE, 0xFFB572FE, 0xFFFE65F6, 0xFFFE6790, 0xFFFE773C, 0xFFFE9308,
    0xFFC4B200, 0xFF79CA10, 0xFF3AD54A, 0xFF11D1A4, 0xFF06BFFE, 0xFF424242, 0xFF000000, 0xFF000000,
    0xFFFFFFFF, 0xFFA0D9FE, 0xFFBDCCFE, 0xFFE1C2FE, 0xFFFEBCFB, 0xFFFEBDD0, 0xFFFEC5A9, 0xFFFED18E,
    0xFFE9DE86, 0xFFC7E992, 0xFFA8EEB0, 0xFF95ECD9, 0xFF91E4FE, 0xFFACACAC, 0xFF000000, 0xFF000000
};

/* Classic 2C02 NTSC Palette */
static const uint32_t k_pal_classic[64] = {
    0xFF626262, 0xFF001FB2, 0xFF2404C8, 0xFF5200B2, 0xFF730076, 0xFF800024, 0xFF730B00, 0xFF522800,
    0xFF244400, 0xFF005700, 0xFF005C00, 0xFF005324, 0xFF003C76, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFABABAB, 0xFF0D57FF, 0xFF4B30FF, 0xFF8A13FF, 0xFFBC08D6, 0xFFD21269, 0xFFC72E00, 0xFF9D5400,
    0xFF607B00, 0xFF209800, 0xFF00A300, 0xFF009942, 0xFF007DB4, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFFFFFFF, 0xFF53AEFF, 0xFF9085FF, 0xFFD365FF, 0xFFFF57FF, 0xFFFF5DCF, 0xFFFF7757, 0xFFFA9E00,
    0xFFBDC700, 0xFF7AE700, 0xFF43F611, 0xFF26EF7E, 0xFF2CD5F6, 0xFF4E4E4E, 0xFF000000, 0xFF000000,
    0xFFFFFFFF, 0xFFB6E1FF, 0xFFCED1FF, 0xFFE9C3FF, 0xFFFFBCFF, 0xFFFFBDF4, 0xFFFFC6C3, 0xFFFFD59A,
    0xFFE9E681, 0xFFCEF481, 0xFFB6FB9A, 0xFFA9FACC, 0xFFA9F0F4, 0xFFB8B8B8, 0xFF000000, 0xFF000000
};

/* Warm CRT Broadcast Palette */
static const uint32_t k_pal_warm[64] = {
    0xFF66635E, 0xFF0B248F, 0xFF2B12A8, 0xFF560A96, 0xFF780B62, 0xFF841020, 0xFF7B2005, 0xFF5D3404,
    0xFF364904, 0xFF105A0A, 0xFF065E18, 0xFF065632, 0xFF06426E, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFB2AEA6, 0xFF1A60E8, 0xFF5240EE, 0xFF8E2CEB, 0xFFC022C4, 0xFFD62862, 0xFFD04012, 0xFFAA6208,
    0xFF728208, 0xFF349C14, 0xFF14A422, 0xFF129A52, 0xFF1282AE, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFFFFBF2, 0xFF60B4F8, 0xFF9890F8, 0xFFD678F8, 0xFFFC6CF2, 0xFFFC72C4, 0xFFFC8860, 0xFFFCA81A,
    0xFFCACC16, 0xFF8AE624, 0xFF54F036, 0xFF3CEB8A, 0xFF42D6EE, 0xFF56524C, 0xFF000000, 0xFF000000,
    0xFFFFFBF2, 0xFFC0E4F8, 0xFFD6D6F8, 0xFFEECAF8, 0xFFFEC4F6, 0xFFFEC6EA, 0xFFFECDC2, 0xFFFEDCA0,
    0xFFEEE88C, 0xFFD4F48C, 0xFFC0F8A4, 0xFFB4F8D0, 0xFFB4EEF2, 0xFFC2BEB6, 0xFF000000, 0xFF000000
};

const uint32_t *ct2_get_palette(ct2_palette_mode_t mode) {
    switch (mode) {
    case CT2_PALETTE_CLASSIC: return k_pal_classic;
    case CT2_PALETTE_WARM:    return k_pal_warm;
    case CT2_PALETTE_VIBRANT:
    default:                  return k_pal_vibrant;
    }
}

static inline uint32_t convert_px(uint32_t c, bool to_abgr) {
    if (!to_abgr) return c;
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

static inline uint32_t darken_scanline(uint32_t c) {
    /* ~84% brightness for subtle CRT scanlines */
    uint32_t r = ((c >> 16) & 0xFFu) * 215u >> 8;
    uint32_t g = ((c >> 8) & 0xFFu) * 215u >> 8;
    uint32_t b = (c & 0xFFu) * 215u >> 8;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

void ct2_video_upscale_2x(const uint32_t *src, int src_w, int src_h,
                          uint32_t *dst, int dst_stride,
                          ct2_video_filter_t filter, bool to_abgr) {
    bool use_scale2x = (filter == CT2_FILTER_SCALE2X || filter == CT2_FILTER_SCANLINE);
    bool use_scanline = (filter == CT2_FILTER_SCANLINE);

    for (int y = 0; y < src_h; ++y) {
        int y_up = (y > 0) ? (y - 1) : 0;
        int y_dn = (y + 1 < src_h) ? (y + 1) : (src_h - 1);

        const uint32_t *row_u = src + y_up * src_w;
        const uint32_t *row_c = src + y * src_w;
        const uint32_t *row_d = src + y_dn * src_w;

        uint32_t *out0 = dst + (y * 2) * dst_stride;
        uint32_t *out1 = dst + (y * 2 + 1) * dst_stride;

        for (int x = 0; x < src_w; ++x) {
            uint32_t E = row_c[x];
            uint32_t e0 = E, e1 = E, e2 = E, e3 = E;

            if (use_scale2x) {
                int x_l = (x > 0) ? (x - 1) : 0;
                int x_r = (x + 1 < src_w) ? (x + 1) : (src_w - 1);
                uint32_t B = row_u[x];
                uint32_t H = row_d[x];
                uint32_t D = row_c[x_l];
                uint32_t F = row_c[x_r];

                if (B != H && D != F) {
                    e0 = (D == B) ? D : E;
                    e1 = (B == F) ? F : E;
                    e2 = (D == H) ? D : E;
                    e3 = (H == F) ? F : E;
                }
            }

            if (use_scanline) {
                e2 = darken_scanline(e2);
                e3 = darken_scanline(e3);
            }

            out0[x * 2 + 0] = convert_px(e0, to_abgr);
            out0[x * 2 + 1] = convert_px(e1, to_abgr);
            out1[x * 2 + 0] = convert_px(e2, to_abgr);
            out1[x * 2 + 1] = convert_px(e3, to_abgr);
        }
    }
}
