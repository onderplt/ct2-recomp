#include "ines.h"
#include "patcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap > 0) {
        snprintf(err, cap, "%s", msg);
    }
}

uint32_t ct2_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static uint8_t *read_entire_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    buf[sz] = 0;
    *out_len = (size_t)sz;
    return buf;
}

bool ct2_ines_load_memory(const uint8_t *buf, size_t len, ct2_rom_t *out, char *err, size_t err_cap) {
    memset(out, 0, sizeof(*out));
    if (!buf || len < 16) {
        set_err(err, err_cap, "ROM buffer too small (< 16 bytes)");
        return false;
    }
    if (buf[0] != 'N' || buf[1] != 'E' || buf[2] != 'S' || buf[3] != 0x1A) {
        set_err(err, err_cap, "Invalid iNES magic header (expected NES\\x1A)");
        return false;
    }

    bool nes2 = ((buf[7] & 0x0C) == 0x08);
    size_t prg_banks = buf[4];
    size_t chr_banks = buf[5];
    uint8_t flags6 = buf[6];
    uint8_t flags7 = buf[7];

    uint16_t mapper = (uint16_t)((flags6 >> 4) | (flags7 & 0xF0));
    uint8_t submapper = 0;
    if (nes2) {
        mapper |= (uint16_t)((buf[8] & 0x0F) << 8);
        submapper = (uint8_t)(buf[8] >> 4);
        prg_banks |= ((size_t)(buf[9] & 0x0F) << 8);
        chr_banks |= ((size_t)(buf[9] >> 4) << 8);
    }

    size_t prg_size = prg_banks * 16384u;
    size_t chr_size = chr_banks * 8192u;
    bool has_trainer = (flags6 & 0x04) != 0;
    size_t offset = 16u + (has_trainer ? 512u : 0u);

    if (prg_size == 0 || offset + prg_size + chr_size > len) {
        set_err(err, err_cap, "ROM file truncated or invalid PRG/CHR sizes");
        return false;
    }

    out->prg_rom = (uint8_t *)malloc(prg_size);
    if (!out->prg_rom) {
        set_err(err, err_cap, "Out of memory allocating PRG-ROM");
        return false;
    }
    memcpy(out->prg_rom, buf + offset, prg_size);
    out->prg_size = prg_size;

    if (chr_size > 0) {
        out->chr_rom = (uint8_t *)malloc(chr_size);
        if (!out->chr_rom) {
            free(out->prg_rom);
            memset(out, 0, sizeof(*out));
            set_err(err, err_cap, "Out of memory allocating CHR-ROM");
            return false;
        }
        memcpy(out->chr_rom, buf + offset + prg_size, chr_size);
        out->chr_size = chr_size;
        out->chr_is_ram = false;
    } else {
        out->chr_size = 8192u;
        out->chr_rom = (uint8_t *)calloc(1, out->chr_size);
        if (!out->chr_rom) {
            free(out->prg_rom);
            memset(out, 0, sizeof(*out));
            set_err(err, err_cap, "Out of memory allocating CHR-RAM");
            return false;
        }
        out->chr_is_ram = true;
    }

    out->mapper = mapper;
    out->submapper = submapper;
    out->has_battery_ram = (flags6 & 0x02) != 0;
    out->has_trainer = has_trainer;
    if (flags6 & 0x08) {
        out->mirroring = CT2_MIRROR_FOUR_SCREEN;
    } else {
        out->mirroring = (flags6 & 0x01) ? CT2_MIRROR_VERTICAL : CT2_MIRROR_HORIZONTAL;
    }

    out->prg_crc32 = ct2_crc32(out->prg_rom, out->prg_size);
    out->full_crc32 = ct2_crc32(buf, len);
    return true;
}

bool ct2_ines_load_file(const char *rom_path, const char *patch_path, ct2_rom_t *out, char *err, size_t err_cap) {
    if (!rom_path || !rom_path[0]) {
        set_err(err, err_cap, "No ROM path provided");
        return false;
    }

    size_t rom_len = 0;
    uint8_t *rom_buf = read_entire_file(rom_path, &rom_len);
    if (!rom_buf) {
        set_err(err, err_cap, "Failed to open ROM file");
        return false;
    }

    if (patch_path && patch_path[0]) {
        size_t patch_len = 0;
        uint8_t *patch_buf = read_entire_file(patch_path, &patch_len);
        if (!patch_buf) {
            free(rom_buf);
            set_err(err, err_cap, "Failed to open patch file");
            return false;
        }
        uint8_t *patched = NULL;
        size_t patched_len = 0;
        bool ok = ct2_patch_apply(rom_buf, rom_len, patch_buf, patch_len, &patched, &patched_len, err, err_cap);
        free(patch_buf);
        free(rom_buf);
        if (!ok) return false;
        rom_buf = patched;
        rom_len = patched_len;
    }

    bool ok = ct2_ines_load_memory(rom_buf, rom_len, out, err, err_cap);
    free(rom_buf);
    return ok;
}

void ct2_ines_free(ct2_rom_t *rom) {
    if (!rom) return;
    free(rom->prg_rom);
    free(rom->chr_rom);
    memset(rom, 0, sizeof(*rom));
}
