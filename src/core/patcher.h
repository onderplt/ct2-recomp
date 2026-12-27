#ifndef CT2_PATCHER_H
#define CT2_PATCHER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CT2_PATCH_UNKNOWN = 0,
    CT2_PATCH_IPS     = 1,
    CT2_PATCH_BPS     = 2
} ct2_patch_type_t;

/* Detect patch format from header magic ("PATCH" for IPS, "BPS1" for BPS). */
ct2_patch_type_t ct2_patch_detect(const uint8_t *patch, size_t patch_len);

/* Apply an IPS or BPS patch to src[0..src_len). Allocates *out_buf (caller frees). */
bool ct2_patch_apply(const uint8_t *src, size_t src_len,
                     const uint8_t *patch, size_t patch_len,
                     uint8_t **out_buf, size_t *out_len,
                     char *err, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif /* CT2_PATCHER_H */
