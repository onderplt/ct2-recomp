#include "ct2_mod.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ct2_mod_init(ct2_mod_t *mod) {
    memset(mod, 0, sizeof(*mod));
    snprintf(mod->name, sizeof(mod->name), "Default");
    /* Sensible CT2 (JP) match RAM defaults — overrideable via "hud_map" in roster.json */
    mod->hud_addr_p1_score   = 0x0044u;
    mod->hud_addr_p2_score   = 0x0045u;
    mod->hud_addr_clock_min  = 0x0042u;
    mod->hud_addr_clock_sec  = 0x0043u;
    mod->hud_addr_guts_lo    = 0x031Cu;
    mod->hud_addr_guts_hi    = 0x031Du;
    mod->hud_addr_player_pow = 0x0064u;
    mod->hud_addr_enemy_pow  = 0x0065u;
}

/* ---------- Minimal Zero-Dependency JSON Helpers ---------- */

static void skip_ws(const char **p, const char *end) {
    while (*p < end && (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n')) (*p)++;
}

static bool parse_string(const char **p, const char *end, char *out, size_t cap) {
    skip_ws(p, end);
    if (*p >= end || **p != '"') return false;
    (*p)++;
    size_t i = 0;
    while (*p < end && **p != '"') {
        char c = *(*p)++;
        if (c == '\\' && *p < end) {
            c = *(*p)++;
        }
        if (out && i + 1 < cap) out[i++] = c;
    }
    if (out && cap > 0) out[i] = '\0';
    if (*p < end && **p == '"') { (*p)++; return true; }
    return false;
}

static bool parse_int_or_hex(const char **p, const char *end, int64_t *out) {
    skip_ws(p, end);
    if (*p >= end) return false;
    bool quoted = (**p == '"');
    if (quoted) (*p)++;
    const char *start = *p;
    char *after = NULL;
    long long v = strtoll(start, &after, 0);
    if (after == start) return false;
    *p = after;
    if (quoted && *p < end && **p == '"') (*p)++;
    *out = (int64_t)v;
    return true;
}

static bool parse_bool(const char **p, const char *end, bool *out) {
    skip_ws(p, end);
    if (*p + 4 <= end && strncmp(*p, "true", 4) == 0)  { *p += 4; *out = true; return true; }
    if (*p + 5 <= end && strncmp(*p, "false", 5) == 0) { *p += 5; *out = false; return true; }
    return false;
}

static void skip_value(const char **p, const char *end);

static void skip_object(const char **p, const char *end) {
    if (*p >= end || **p != '{') return;
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == '}') { (*p)++; return; }
        char dummy[8];
        if (!parse_string(p, end, dummy, sizeof(dummy))) { (*p)++; continue; }
        skip_ws(p, end);
        if (*p < end && **p == ':') (*p)++;
        skip_value(p, end);
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

static void skip_array(const char **p, const char *end) {
    if (*p >= end || **p != '[') return;
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == ']') { (*p)++; return; }
        skip_value(p, end);
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

static void skip_value(const char **p, const char *end) {
    skip_ws(p, end);
    if (*p >= end) return;
    if (**p == '"') {
        parse_string(p, end, NULL, 0);
    } else if (**p == '{') {
        skip_object(p, end);
    } else if (**p == '[') {
        skip_array(p, end);
    } else {
        while (*p < end && **p != ',' && **p != '}' && **p != ']' && !isspace((unsigned char)**p)) {
            (*p)++;
        }
    }
}

static void parse_hud_map(const char **p, const char *end, ct2_mod_t *mod) {
    skip_ws(p, end);
    if (*p >= end || **p != '{') { skip_value(p, end); return; }
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == '}') { (*p)++; return; }
        char key[32] = {0};
        if (!parse_string(p, end, key, sizeof(key))) break;
        skip_ws(p, end);
        if (*p < end && **p == ':') (*p)++;
        int64_t val = 0;
        if (parse_int_or_hex(p, end, &val)) {
            if (strcmp(key, "p1_score") == 0)        mod->hud_addr_p1_score = (uint16_t)val;
            else if (strcmp(key, "p2_score") == 0)   mod->hud_addr_p2_score = (uint16_t)val;
            else if (strcmp(key, "clock_min") == 0)  mod->hud_addr_clock_min = (uint16_t)val;
            else if (strcmp(key, "clock_sec") == 0)  mod->hud_addr_clock_sec = (uint16_t)val;
            else if (strcmp(key, "guts_lo") == 0)    mod->hud_addr_guts_lo = (uint16_t)val;
            else if (strcmp(key, "guts_hi") == 0)    mod->hud_addr_guts_hi = (uint16_t)val;
            else if (strcmp(key, "player_pow") == 0) mod->hud_addr_player_pow = (uint16_t)val;
            else if (strcmp(key, "enemy_pow") == 0)  mod->hud_addr_enemy_pow = (uint16_t)val;
        } else {
            skip_value(p, end);
        }
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

static void parse_players_array(const char **p, const char *end, ct2_mod_t *mod) {
    skip_ws(p, end);
    if (*p >= end || **p != '[') { skip_value(p, end); return; }
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == ']') { (*p)++; return; }
        if (*p < end && **p == '{') {
            ct2_player_override_t pl;
            memset(&pl, 0, sizeof(pl));
            pl.guts = pl.dribble = pl.pass = pl.shot = pl.tackle = pl.block = pl.intercept = pl.speed = -1;
            (*p)++;
            while (*p < end) {
                skip_ws(p, end);
                if (*p < end && **p == '}') { (*p)++; break; }
                char key[32] = {0};
                if (!parse_string(p, end, key, sizeof(key))) break;
                skip_ws(p, end);
                if (*p < end && **p == ':') (*p)++;
                int64_t iv = 0;
                if (strcmp(key, "name") == 0) {
                    parse_string(p, end, pl.name, sizeof(pl.name));
                } else if (parse_int_or_hex(p, end, &iv)) {
                    if (strcmp(key, "id") == 0)               pl.id = (uint8_t)iv;
                    else if (strcmp(key, "guts") == 0)        pl.guts = (int16_t)iv;
                    else if (strcmp(key, "dribble") == 0)     pl.dribble = (int16_t)iv;
                    else if (strcmp(key, "pass") == 0)        pl.pass = (int16_t)iv;
                    else if (strcmp(key, "shot") == 0)        pl.shot = (int16_t)iv;
                    else if (strcmp(key, "tackle") == 0)      pl.tackle = (int16_t)iv;
                    else if (strcmp(key, "block") == 0)       pl.block = (int16_t)iv;
                    else if (strcmp(key, "intercept") == 0)   pl.intercept = (int16_t)iv;
                    else if (strcmp(key, "speed") == 0)       pl.speed = (int16_t)iv;
                    else if (strcmp(key, "prg_offset") == 0)  pl.prg_table_offset = (uint32_t)iv;
                } else {
                    skip_value(p, end);
                }
                skip_ws(p, end);
                if (*p < end && **p == ',') (*p)++;
            }
            if (mod->player_count < CT2_MOD_MAX_PLAYERS) {
                mod->players[mod->player_count++] = pl;
            }
        } else {
            skip_value(p, end);
        }
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

static void parse_rom_overrides(const char **p, const char *end, ct2_mod_t *mod) {
    skip_ws(p, end);
    if (*p >= end || **p != '[') { skip_value(p, end); return; }
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == ']') { (*p)++; return; }
        if (*p < end && **p == '{') {
            uint32_t off = 0;
            bool has_off = false;
            uint8_t bytes[32];
            size_t bcount = 0;
            (*p)++;
            while (*p < end) {
                skip_ws(p, end);
                if (*p < end && **p == '}') { (*p)++; break; }
                char key[32] = {0};
                if (!parse_string(p, end, key, sizeof(key))) break;
                skip_ws(p, end);
                if (*p < end && **p == ':') (*p)++;
                if (strcmp(key, "offset") == 0) {
                    int64_t iv = 0;
                    if (parse_int_or_hex(p, end, &iv)) { off = (uint32_t)iv; has_off = true; }
                } else if (strcmp(key, "value") == 0) {
                    int64_t iv = 0;
                    if (parse_int_or_hex(p, end, &iv) && bcount < sizeof(bytes)) {
                        bytes[bcount++] = (uint8_t)(iv & 0xFF);
                    }
                } else if (strcmp(key, "bytes") == 0) {
                    skip_ws(p, end);
                    if (*p < end && **p == '[') {
                        (*p)++;
                        while (*p < end) {
                            skip_ws(p, end);
                            if (*p < end && **p == ']') { (*p)++; break; }
                            int64_t iv = 0;
                            if (parse_int_or_hex(p, end, &iv) && bcount < sizeof(bytes)) {
                                bytes[bcount++] = (uint8_t)(iv & 0xFF);
                            } else {
                                skip_value(p, end);
                            }
                            skip_ws(p, end);
                            if (*p < end && **p == ',') (*p)++;
                        }
                    } else {
                        skip_value(p, end);
                    }
                } else {
                    skip_value(p, end);
                }
                skip_ws(p, end);
                if (*p < end && **p == ',') (*p)++;
            }
            if (has_off) {
                for (size_t i = 0; i < bcount && mod->rom_patch_count < CT2_MOD_MAX_ROM_PATCHES; ++i) {
                    mod->rom_patches[mod->rom_patch_count].prg_offset = off + (uint32_t)i;
                    mod->rom_patches[mod->rom_patch_count].value = bytes[i];
                    mod->rom_patch_count++;
                }
            }
        } else {
            skip_value(p, end);
        }
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

static void parse_ram_overrides(const char **p, const char *end, ct2_mod_t *mod) {
    skip_ws(p, end);
    if (*p >= end || **p != '[') { skip_value(p, end); return; }
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == ']') { (*p)++; return; }
        if (*p < end && **p == '{') {
            ct2_ram_override_t r;
            memset(&r, 0, sizeof(r));
            r.freeze = true;
            bool has_addr = false;
            (*p)++;
            while (*p < end) {
                skip_ws(p, end);
                if (*p < end && **p == '}') { (*p)++; break; }
                char key[32] = {0};
                if (!parse_string(p, end, key, sizeof(key))) break;
                skip_ws(p, end);
                if (*p < end && **p == ':') (*p)++;
                int64_t iv = 0;
                bool bv = false;
                if (strcmp(key, "addr") == 0 && parse_int_or_hex(p, end, &iv)) {
                    r.addr = (uint16_t)iv; has_addr = true;
                } else if (strcmp(key, "value") == 0 && parse_int_or_hex(p, end, &iv)) {
                    r.value = (uint8_t)(iv & 0xFF);
                } else if (strcmp(key, "freeze") == 0 && parse_bool(p, end, &bv)) {
                    r.freeze = bv;
                } else {
                    skip_value(p, end);
                }
                skip_ws(p, end);
                if (*p < end && **p == ',') (*p)++;
            }
            if (has_addr && mod->ram_patch_count < CT2_MOD_MAX_RAM_PATCHES) {
                mod->ram_patches[mod->ram_patch_count++] = r;
            }
        } else {
            skip_value(p, end);
        }
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

bool ct2_mod_load_json(const char *json_text, size_t len, ct2_mod_t *mod, char *err, size_t err_cap) {
    ct2_mod_init(mod);
    if (!json_text || len == 0) {
        if (err && err_cap) snprintf(err, err_cap, "Empty roster JSON");
        return false;
    }

    const char *p = json_text;
    const char *end = json_text + len;
    skip_ws(&p, end);
    if (p >= end || *p != '{') {
        if (err && err_cap) snprintf(err, err_cap, "Invalid JSON: expected '{'");
        return false;
    }
    p++;

    while (p < end) {
        skip_ws(&p, end);
        if (p < end && *p == '}') {
            mod->loaded = true;
            return true;
        }
        char key[32] = {0};
        if (!parse_string(&p, end, key, sizeof(key))) break;
        skip_ws(&p, end);
        if (p < end && *p == ':') p++;

        if (strcmp(key, "name") == 0)               parse_string(&p, end, mod->name, sizeof(mod->name));
        else if (strcmp(key, "author") == 0)        parse_string(&p, end, mod->author, sizeof(mod->author));
        else if (strcmp(key, "version") == 0)       parse_string(&p, end, mod->version, sizeof(mod->version));
        else if (strcmp(key, "hud_map") == 0)       parse_hud_map(&p, end, mod);
        else if (strcmp(key, "players") == 0)       parse_players_array(&p, end, mod);
        else if (strcmp(key, "rom_overrides") == 0) parse_rom_overrides(&p, end, mod);
        else if (strcmp(key, "ram_overrides") == 0) parse_ram_overrides(&p, end, mod);
        else                                        skip_value(&p, end);

        skip_ws(&p, end);
        if (p < end && *p == ',') p++;
    }

    if (err && err_cap) snprintf(err, err_cap, "Malformed JSON: unexpected end");
    return false;
}

bool ct2_mod_load_file(const char *path, ct2_mod_t *mod, char *err, size_t err_cap) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err && err_cap) snprintf(err, err_cap, "Cannot open roster file");
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0 || sz > 2 * 1024 * 1024) {
        fclose(f);
        if (err && err_cap) snprintf(err, err_cap, "Invalid roster file size");
        return false;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return false; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[got] = '\0';
    bool ok = ct2_mod_load_json(buf, got, mod, err, err_cap);
    free(buf);
    return ok;
}

void ct2_mod_apply_rom(const ct2_mod_t *mod, ct2_nes_t *nes) {
    if (!mod || !mod->loaded || !nes || !nes->rom_loaded || !nes->rom.prg_rom) return;

    /* Apply explicit PRG-ROM byte overrides */
    for (size_t i = 0; i < mod->rom_patch_count; ++i) {
        uint32_t off = mod->rom_patches[i].prg_offset;
        if (off < nes->rom.prg_size) {
            nes->rom.prg_rom[off] = mod->rom_patches[i].value;
        }
    }

    /* Apply structured player stat overrides when prg_offset is provided */
    for (size_t i = 0; i < mod->player_count; ++i) {
        const ct2_player_override_t *pl = &mod->players[i];
        if (pl->prg_table_offset == 0 || pl->prg_table_offset + 8 >= nes->rom.prg_size) continue;
        uint8_t *base = &nes->rom.prg_rom[pl->prg_table_offset];
        if (pl->guts >= 0)      { base[0] = (uint8_t)(pl->guts & 0xFF); base[1] = (uint8_t)((pl->guts >> 8) & 0xFF); }
        if (pl->dribble >= 0)   base[2] = (uint8_t)pl->dribble;
        if (pl->pass >= 0)      base[3] = (uint8_t)pl->pass;
        if (pl->shot >= 0)      base[4] = (uint8_t)pl->shot;
        if (pl->tackle >= 0)    base[5] = (uint8_t)pl->tackle;
        if (pl->block >= 0)     base[6] = (uint8_t)pl->block;
        if (pl->intercept >= 0) base[7] = (uint8_t)pl->intercept;
        if (pl->speed >= 0)     base[8] = (uint8_t)pl->speed;
    }
}

void ct2_mod_tick_ram(const ct2_mod_t *mod, ct2_nes_t *nes) {
    if (!mod || !mod->loaded || !nes || !nes->rom_loaded) return;
    for (size_t i = 0; i < mod->ram_patch_count; ++i) {
        const ct2_ram_override_t *r = &mod->ram_patches[i];
        if (!r->freeze) continue;
        if (r->addr < 0x2000u) {
            nes->ram[r->addr & 0x07FFu] = r->value;
        } else if (r->addr >= 0x6000u && r->addr < 0x8000u) {
            nes->sram[r->addr - 0x6000u] = r->value;
        }
    }
}
