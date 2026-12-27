#include "patcher.h"
#include "ines.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap > 0) {
        snprintf(err, cap, "%s", msg);
    }
}

ct2_patch_type_t ct2_patch_detect(const uint8_t *patch, size_t patch_len) {
    if (!patch) return CT2_PATCH_UNKNOWN;
    if (patch_len >= 5 && memcmp(patch, "PATCH", 5) == 0) {
        return CT2_PATCH_IPS;
    }
    if (patch_len >= 4 && memcmp(patch, "BPS1", 4) == 0) {
        return CT2_PATCH_BPS;
    }
    return CT2_PATCH_UNKNOWN;
}

static bool apply_ips(const uint8_t *src, size_t src_len,
                      const uint8_t *patch, size_t patch_len,
                      uint8_t **out_buf, size_t *out_len,
                      char *err, size_t err_cap) {
    if (patch_len < 8 || memcmp(patch, "PATCH", 5) != 0) {
        set_err(err, err_cap, "Invalid IPS header");
        return false;
    }

    size_t cap = src_len > 0 ? src_len : 1024;
    size_t cur_len = src_len;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) {
        set_err(err, err_cap, "Out of memory allocating IPS target");
        return false;
    }
    if (src_len > 0) memcpy(buf, src, src_len);

    size_t pos = 5;
    while (pos + 3 <= patch_len) {
        if (patch[pos] == 'E' && patch[pos + 1] == 'O' && patch[pos + 2] == 'F') {
            pos += 3;
            /* Optional 3-byte IPS truncation extension */
            if (pos + 3 == patch_len) {
                size_t trunc_len = ((size_t)patch[pos] << 16) |
                                   ((size_t)patch[pos + 1] << 8) |
                                   (size_t)patch[pos + 2];
                if (trunc_len < cur_len) cur_len = trunc_len;
            }
            *out_buf = buf;
            *out_len = cur_len;
            return true;
        }

        size_t offset = ((size_t)patch[pos] << 16) |
                        ((size_t)patch[pos + 1] << 8) |
                        (size_t)patch[pos + 2];
        pos += 3;
        if (pos + 2 > patch_len) {
            free(buf);
            set_err(err, err_cap, "Truncated IPS record size");
            return false;
        }
        uint16_t size = (uint16_t)(((uint16_t)patch[pos] << 8) | patch[pos + 1]);
        pos += 2;

        if (size == 0) {
            /* RLE record */
            if (pos + 3 > patch_len) {
                free(buf);
                set_err(err, err_cap, "Truncated IPS RLE record");
                return false;
            }
            uint16_t rle_len = (uint16_t)(((uint16_t)patch[pos] << 8) | patch[pos + 1]);
            uint8_t val = patch[pos + 2];
            pos += 3;

            size_t end = offset + rle_len;
            if (end > cap) {
                size_t new_cap = end + (end >> 2) + 4096;
                uint8_t *nb = (uint8_t *)realloc(buf, new_cap);
                if (!nb) {
                    free(buf);
                    set_err(err, err_cap, "Out of memory growing IPS buffer");
                    return false;
                }
                memset(nb + cap, 0, new_cap - cap);
                buf = nb;
                cap = new_cap;
            }
            memset(buf + offset, val, rle_len);
            if (end > cur_len) cur_len = end;
        } else {
            /* Normal hunk */
            if (pos + size > patch_len) {
                free(buf);
                set_err(err, err_cap, "Truncated IPS data hunk");
                return false;
            }
            size_t end = offset + size;
            if (end > cap) {
                size_t new_cap = end + (end >> 2) + 4096;
                uint8_t *nb = (uint8_t *)realloc(buf, new_cap);
                if (!nb) {
                    free(buf);
                    set_err(err, err_cap, "Out of memory growing IPS buffer");
                    return false;
                }
                memset(nb + cap, 0, new_cap - cap);
                buf = nb;
                cap = new_cap;
            }
            memcpy(buf + offset, patch + pos, size);
            pos += size;
            if (end > cur_len) cur_len = end;
        }
    }

    free(buf);
    set_err(err, err_cap, "Missing EOF marker in IPS patch");
    return false;
}

static bool bps_read_varint(const uint8_t *p, size_t len, size_t *pos, uint64_t *out) {
    uint64_t data = 0;
    uint64_t shift = 1;
    while (*pos < len) {
        uint8_t x = p[(*pos)++];
        data += (uint64_t)(x & 0x7F) * shift;
        if (x & 0x80) {
            *out = data;
            return true;
        }
        shift <<= 7;
        data += shift;
    }
    return false;
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static bool apply_bps(const uint8_t *src, size_t src_len,
                      const uint8_t *patch, size_t patch_len,
                      uint8_t **out_buf, size_t *out_len,
                      char *err, size_t err_cap) {
    if (patch_len < 16 || memcmp(patch, "BPS1", 4) != 0) {
        set_err(err, err_cap, "Invalid BPS header");
        return false;
    }

    uint32_t expected_patch_crc = read_le32(patch + patch_len - 4);
    uint32_t actual_patch_crc = ct2_crc32(patch, patch_len - 4);
    if (expected_patch_crc != actual_patch_crc) {
        set_err(err, err_cap, "BPS patch file CRC32 mismatch");
        return false;
    }

    uint32_t expected_src_crc = read_le32(patch + patch_len - 12);
    uint32_t expected_dst_crc = read_le32(patch + patch_len - 8);
    uint32_t actual_src_crc = ct2_crc32(src, src_len);
    if (expected_src_crc != actual_src_crc) {
        set_err(err, err_cap, "BPS source ROM CRC32 mismatch (wrong base ROM?)");
        return false;
    }

    size_t pos = 4;
    size_t body_end = patch_len - 12;
    uint64_t s_size = 0, t_size = 0, meta_size = 0;
    if (!bps_read_varint(patch, body_end, &pos, &s_size) ||
        !bps_read_varint(patch, body_end, &pos, &t_size) ||
        !bps_read_varint(patch, body_end, &pos, &meta_size)) {
        set_err(err, err_cap, "Malformed BPS header fields");
        return false;
    }
    if (pos + meta_size > body_end) {
        set_err(err, err_cap, "Malformed BPS metadata length");
        return false;
    }
    pos += (size_t)meta_size;

    uint8_t *dst = (uint8_t *)calloc(1, (size_t)t_size + 1);
    if (!dst) {
        set_err(err, err_cap, "Out of memory allocating BPS output");
        return false;
    }

    size_t out_off = 0;
    int64_t src_rel = 0;
    int64_t dst_rel = 0;

    while (pos < body_end) {
        uint64_t cmd = 0;
        if (!bps_read_varint(patch, body_end, &pos, &cmd)) {
            free(dst);
            set_err(err, err_cap, "Truncated BPS command");
            return false;
        }
        uint64_t action = cmd & 3;
        uint64_t length = (cmd >> 2) + 1;

        if (out_off + length > t_size) {
            free(dst);
            set_err(err, err_cap, "BPS write exceeds target size");
            return false;
        }

        if (action == 0) {
            /* SourceRead */
            for (uint64_t i = 0; i < length; ++i) {
                dst[out_off] = (out_off < src_len) ? src[out_off] : 0;
                out_off++;
            }
        } else if (action == 1) {
            /* TargetRead */
            if (pos + length > body_end) {
                free(dst);
                set_err(err, err_cap, "BPS TargetRead out of bounds");
                return false;
            }
            memcpy(dst + out_off, patch + pos, (size_t)length);
            pos += (size_t)length;
            out_off += (size_t)length;
        } else if (action == 2) {
            /* SourceCopy */
            uint64_t d = 0;
            if (!bps_read_varint(patch, body_end, &pos, &d)) {
                free(dst);
                set_err(err, err_cap, "BPS SourceCopy offset missing");
                return false;
            }
            src_rel += (d & 1) ? -(int64_t)(d >> 1) : (int64_t)(d >> 1);
            for (uint64_t i = 0; i < length; ++i) {
                if (src_rel < 0 || (size_t)src_rel >= src_len) {
                    free(dst);
                    set_err(err, err_cap, "BPS SourceCopy out of bounds");
                    return false;
                }
                dst[out_off++] = src[src_rel++];
            }
        } else {
            /* TargetCopy */
            uint64_t d = 0;
            if (!bps_read_varint(patch, body_end, &pos, &d)) {
                free(dst);
                set_err(err, err_cap, "BPS TargetCopy offset missing");
                return false;
            }
            dst_rel += (d & 1) ? -(int64_t)(d >> 1) : (int64_t)(d >> 1);
            for (uint64_t i = 0; i < length; ++i) {
                if (dst_rel < 0 || (size_t)dst_rel >= out_off) {
                    free(dst);
                    set_err(err, err_cap, "BPS TargetCopy out of bounds");
                    return false;
                }
                dst[out_off++] = dst[dst_rel++];
            }
        }
    }

    uint32_t actual_dst_crc = ct2_crc32(dst, (size_t)t_size);
    if (expected_dst_crc != actual_dst_crc) {
        free(dst);
        set_err(err, err_cap, "BPS output CRC32 mismatch");
        return false;
    }

    *out_buf = dst;
    *out_len = (size_t)t_size;
    return true;
}

bool ct2_patch_apply(const uint8_t *src, size_t src_len,
                     const uint8_t *patch, size_t patch_len,
                     uint8_t **out_buf, size_t *out_len,
                     char *err, size_t err_cap) {
    ct2_patch_type_t type = ct2_patch_detect(patch, patch_len);
    if (type == CT2_PATCH_IPS) {
        return apply_ips(src, src_len, patch, patch_len, out_buf, out_len, err, err_cap);
    }
    if (type == CT2_PATCH_BPS) {
        return apply_bps(src, src_len, patch, patch_len, out_buf, out_len, err, err_cap);
    }
    set_err(err, err_cap, "Unsupported patch format (expected .ips or .bps)");
    return false;
}
