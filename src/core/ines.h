#ifndef CT2_INES_H
#define CT2_INES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CT2_MIRROR_HORIZONTAL = 0,
    CT2_MIRROR_VERTICAL   = 1,
    CT2_MIRROR_FOUR_SCREEN = 2,
    CT2_MIRROR_SINGLE_LOW = 3,
    CT2_MIRROR_SINGLE_HIGH = 4
} ct2_mirror_t;

typedef struct {
    uint8_t *prg_rom;
    size_t   prg_size;
    uint8_t *chr_rom;
    size_t   chr_size;
    bool     chr_is_ram;

    uint16_t mapper;
    uint8_t  submapper;
    ct2_mirror_t mirroring;
    bool     has_battery_ram;
    bool     has_trainer;
    uint32_t prg_crc32;
    uint32_t full_crc32;
} ct2_rom_t;

/* Compute standard IEEE 802.3 CRC32 */
uint32_t ct2_crc32(const uint8_t *data, size_t len);

/* Parse an iNES 1.0 / NES 2.0 buffer into a ct2_rom_t (copies PRG/CHR). */
bool ct2_ines_load_memory(const uint8_t *buf, size_t len, ct2_rom_t *out, char *err, size_t err_cap);

/* Load a .nes file from disk (and optionally apply an .ips or .bps patch file). */
bool ct2_ines_load_file(const char *rom_path, const char *patch_path, ct2_rom_t *out, char *err, size_t err_cap);

/* Free allocated buffers inside ct2_rom_t. */
void ct2_ines_free(ct2_rom_t *rom);

#ifdef __cplusplus
}
#endif

#endif /* CT2_INES_H */
