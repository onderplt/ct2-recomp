#ifndef CT2_MOD_H
#define CT2_MOD_H

#include "nes_runtime.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CT2_MOD_MAX_ROM_PATCHES 512
#define CT2_MOD_MAX_RAM_PATCHES 128
#define CT2_MOD_MAX_PLAYERS     64

typedef struct {
    uint32_t prg_offset; /* Byte offset inside PRG-ROM (without 16-byte iNES header) */
    uint8_t  value;
} ct2_rom_override_t;

typedef struct {
    uint16_t addr;       /* NES RAM / SRAM address (0x0000..0x7FFF) */
    uint8_t  value;
    bool     freeze;     /* Re-apply every frame if true */
} ct2_ram_override_t;

typedef struct {
    uint8_t  id;
    char     name[24];
    int16_t  guts;       /* -1 = unchanged */
    int16_t  dribble;
    int16_t  pass;
    int16_t  shot;
    int16_t  tackle;
    int16_t  block;
    int16_t  intercept;
    int16_t  speed;
    uint32_t prg_table_offset; /* Optional explicit PRG offset for this player's stat block */
} ct2_player_override_t;

typedef struct {
    bool     loaded;
    char     name[64];
    char     author[48];
    char     version[24];

    /* Configurable RAM addresses for HUD calibration (defaults target CT2 JP) */
    uint16_t hud_addr_p1_score;
    uint16_t hud_addr_p2_score;
    uint16_t hud_addr_clock_min;
    uint16_t hud_addr_clock_sec;
    uint16_t hud_addr_guts_lo;
    uint16_t hud_addr_guts_hi;
    uint16_t hud_addr_enemy_pow;
    uint16_t hud_addr_player_pow;

    ct2_player_override_t players[CT2_MOD_MAX_PLAYERS];
    size_t                player_count;

    ct2_rom_override_t    rom_patches[CT2_MOD_MAX_ROM_PATCHES];
    size_t                rom_patch_count;

    ct2_ram_override_t    ram_patches[CT2_MOD_MAX_RAM_PATCHES];
    size_t                ram_patch_count;
} ct2_mod_t;

/* Initialize mod struct with default CT2 JP HUD addresses and empty overrides */
void ct2_mod_init(ct2_mod_t *mod);

/* Parse a JSON roster/mod buffer into *mod */
bool ct2_mod_load_json(const char *json_text, size_t len, ct2_mod_t *mod, char *err, size_t err_cap);

/* Load a JSON roster/mod file from disk */
bool ct2_mod_load_file(const char *path, ct2_mod_t *mod, char *err, size_t err_cap);

/* Apply PRG-ROM overrides to a loaded ct2_nes_t (call right after loading ROM) */
void ct2_mod_apply_rom(const ct2_mod_t *mod, ct2_nes_t *nes);

/* Apply per-frame RAM overrides (if any freeze entries exist) */
void ct2_mod_tick_ram(const ct2_mod_t *mod, ct2_nes_t *nes);

#ifdef __cplusplus
}
#endif

#endif /* CT2_MOD_H */
