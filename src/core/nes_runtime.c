#include "nes_runtime.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Active palette lookup uses video_enhance.c (Vibrant / Classic / Warm) */

static const uint8_t k_apu_length_table[32] = {
    10, 254, 20,  2, 40,  4, 80,  6, 160,  8, 60, 10, 14, 12, 26, 14,
    12,  16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30
};

static const uint8_t k_pulse_duty[4][8] = {
    {0, 1, 0, 0, 0, 0, 0, 0},
    {0, 1, 1, 0, 0, 0, 0, 0},
    {0, 1, 1, 1, 1, 0, 0, 0},
    {1, 0, 0, 1, 1, 1, 1, 1}
};

static const uint8_t k_tri_seq[32] = {
    15, 14, 13, 12, 11, 10,  9,  8,  7,  6,  5,  4,  3,  2,  1,  0,
     0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15
};

static const uint16_t k_noise_period[16] = {
    4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068
};

/* ---------- Mapper / Bank Helpers ---------- */

uint8_t ct2_nes_prg_bank_for_addr(const ct2_nes_t *nes, uint16_t addr) {
    size_t num_8k = nes->rom.prg_size / 8192u;
    if (num_8k == 0) return 0;

    if (nes->rom.mapper == 4) {
        uint8_t b6 = (uint8_t)(nes->mmc3_regs[6] % num_8k);
        uint8_t b7 = (uint8_t)(nes->mmc3_regs[7] % num_8k);
        uint8_t b_last2 = (uint8_t)((num_8k - 2u) % num_8k);
        uint8_t b_last1 = (uint8_t)((num_8k - 1u) % num_8k);

        if (addr < 0xA000u) return nes->mmc3_prg_mode ? b_last2 : b6;
        if (addr < 0xC000u) return b7;
        if (addr < 0xE000u) return nes->mmc3_prg_mode ? b6 : b_last2;
        return b_last1;
    }

    /* NROM (Mapper 0) fallback */
    size_t offset = (addr - 0x8000u) % nes->rom.prg_size;
    return (uint8_t)(offset / 8192u);
}

static uint8_t prg_read(const ct2_nes_t *nes, uint16_t addr) {
    if (!nes->rom_loaded || !nes->rom.prg_rom) return 0;
    if (nes->rom.mapper == 4) {
        uint8_t bank = ct2_nes_prg_bank_for_addr(nes, addr);
        size_t off = ((size_t)bank * 8192u) + (addr & 0x1FFFu);
        return nes->rom.prg_rom[off % nes->rom.prg_size];
    }
    return nes->rom.prg_rom[(addr - 0x8000u) % nes->rom.prg_size];
}

static uint8_t chr_read(const ct2_nes_t *nes, uint16_t addr) {
    if (!nes->rom_loaded || !nes->rom.chr_rom) return 0;
    addr &= 0x1FFFu;
    if (nes->rom.mapper == 4 && !nes->rom.chr_is_ram) {
        size_t num_1k = nes->rom.chr_size / 1024u;
        if (num_1k == 0) return 0;
        uint16_t a = nes->mmc3_chr_mode ? (uint16_t)(addr ^ 0x1000u) : addr;
        size_t bank = 0;
        if (a < 0x0400u)      bank = (nes->mmc3_regs[0] & 0xFEu);
        else if (a < 0x0800u) bank = (nes->mmc3_regs[0] & 0xFEu) + 1u;
        else if (a < 0x0C00u) bank = (nes->mmc3_regs[1] & 0xFEu);
        else if (a < 0x1000u) bank = (nes->mmc3_regs[1] & 0xFEu) + 1u;
        else if (a < 0x1400u) bank = nes->mmc3_regs[2];
        else if (a < 0x1800u) bank = nes->mmc3_regs[3];
        else if (a < 0x1C00u) bank = nes->mmc3_regs[4];
        else                  bank = nes->mmc3_regs[5];
        bank %= num_1k;
        return nes->rom.chr_rom[(bank * 1024u) + (a & 0x03FFu)];
    }
    return nes->rom.chr_rom[addr % nes->rom.chr_size];
}

static void chr_write(ct2_nes_t *nes, uint16_t addr, uint8_t val) {
    if (!nes->rom_loaded || !nes->rom.chr_rom || !nes->rom.chr_is_ram) return;
    nes->rom.chr_rom[(addr & 0x1FFFu) % nes->rom.chr_size] = val;
}

static void mmc3_write(ct2_nes_t *nes, uint16_t addr, uint8_t val) {
    if (nes->rom.mapper != 4) return;
    bool even = ((addr & 1u) == 0u);
    if (addr < 0xA000u) {
        if (even) {
            nes->mmc3_bank_select = val & 0x07u;
            nes->mmc3_prg_mode = (val >> 6) & 1u;
            nes->mmc3_chr_mode = (val >> 7) & 1u;
        } else {
            nes->mmc3_regs[nes->mmc3_bank_select] = val;
        }
    } else if (addr < 0xC000u) {
        if (even) {
            if (nes->rom.mirroring != CT2_MIRROR_FOUR_SCREEN) {
                nes->mirroring = (val & 1u) ? CT2_MIRROR_HORIZONTAL : CT2_MIRROR_VERTICAL;
            }
        }
    } else if (addr < 0xE000u) {
        if (even) {
            nes->mmc3_irq_latch = val;
        } else {
            nes->mmc3_irq_counter = 0;
            nes->mmc3_irq_reload = true;
        }
    } else {
        if (even) {
            nes->mmc3_irq_enabled = false;
            nes->mmc3_irq_pending = false;
        } else {
            nes->mmc3_irq_enabled = true;
        }
    }
}

static void mmc3_clock_irq(ct2_nes_t *nes) {
    if (nes->rom.mapper != 4) return;
    if (nes->mmc3_irq_counter == 0 || nes->mmc3_irq_reload) {
        nes->mmc3_irq_counter = nes->mmc3_irq_latch;
        nes->mmc3_irq_reload = false;
    } else {
        nes->mmc3_irq_counter--;
    }
    if (nes->mmc3_irq_counter == 0 && nes->mmc3_irq_enabled) {
        nes->mmc3_irq_pending = true;
    }
}

/* ---------- PPU Memory & Register Helpers ---------- */

static uint16_t mirror_nametable_addr(const ct2_nes_t *nes, uint16_t addr) {
    uint16_t a = (uint16_t)((addr - 0x2000u) & 0x0FFFu);
    uint16_t nt = a / 0x0400u;
    uint16_t off = a & 0x03FFu;
    if (nes->mirroring == CT2_MIRROR_HORIZONTAL) {
        static const uint16_t map[4] = {0, 0, 1, 1};
        return (uint16_t)(map[nt] * 0x0400u + off);
    }
    /* Vertical mirroring */
    static const uint16_t map[4] = {0, 1, 0, 1};
    return (uint16_t)(map[nt] * 0x0400u + off);
}

static uint8_t ppu_vram_read(const ct2_nes_t *nes, uint16_t addr) {
    addr &= 0x3FFFu;
    if (addr < 0x2000u) return chr_read(nes, addr);
    if (addr < 0x3F00u) return nes->vram[mirror_nametable_addr(nes, addr)];
    uint16_t pal = addr & 0x1Fu;
    if ((pal & 0x13u) == 0x10u) pal &= ~0x10u;
    return nes->palette[pal];
}

static void ppu_vram_write(ct2_nes_t *nes, uint16_t addr, uint8_t val) {
    addr &= 0x3FFFu;
    if (addr < 0x2000u) {
        chr_write(nes, addr, val);
    } else if (addr < 0x3F00u) {
        nes->vram[mirror_nametable_addr(nes, addr)] = val;
    } else {
        uint16_t pal = addr & 0x1Fu;
        if ((pal & 0x13u) == 0x10u) pal &= ~0x10u;
        nes->palette[pal] = val & 0x3Fu;
    }
}

static uint8_t ppu_reg_read(ct2_nes_t *nes, uint16_t reg) {
    switch (reg & 7u) {
    case 2: {
        uint8_t v = nes->ppu_status;
        nes->ppu_status &= ~0x80u;
        nes->ppu_w = 0;
        return v;
    }
    case 4:
        return nes->oam[nes->oam_addr];
    case 7: {
        uint16_t a = nes->ppu_v & 0x3FFFu;
        uint8_t data;
        if (a < 0x3F00u) {
            data = nes->ppu_read_buf;
            nes->ppu_read_buf = ppu_vram_read(nes, a);
        } else {
            data = ppu_vram_read(nes, a);
            nes->ppu_read_buf = ppu_vram_read(nes, (uint16_t)(a - 0x1000u));
        }
        nes->ppu_v = (uint16_t)((nes->ppu_v + ((nes->ppu_ctrl & 0x04u) ? 32u : 1u)) & 0x7FFFu);
        return data;
    }
    default:
        return 0;
    }
}

static void ppu_reg_write(ct2_nes_t *nes, uint16_t reg, uint8_t val) {
    switch (reg & 7u) {
    case 0: {
        bool old_nmi = (nes->ppu_ctrl & 0x80u) != 0;
        nes->ppu_ctrl = val;
        nes->ppu_t = (uint16_t)((nes->ppu_t & ~0x0C00u) | ((uint16_t)(val & 3u) << 10));
        if (!old_nmi && (val & 0x80u) && (nes->ppu_status & 0x80u)) {
            nes->nmi_pending = true;
        }
        break;
    }
    case 1:
        nes->ppu_mask = val;
        break;
    case 3:
        nes->oam_addr = val;
        break;
    case 4:
        nes->oam[nes->oam_addr++] = val;
        break;
    case 5:
        if (nes->ppu_w == 0) {
            nes->ppu_fine_x = val & 7u;
            nes->ppu_t = (uint16_t)((nes->ppu_t & ~0x001Fu) | (val >> 3));
            nes->ppu_w = 1;
        } else {
            nes->ppu_t = (uint16_t)((nes->ppu_t & ~0x73E0u) |
                                    ((uint16_t)(val & 7u) << 12) |
                                    ((uint16_t)(val & 0xF8u) << 2));
            nes->ppu_w = 0;
        }
        break;
    case 6:
        if (nes->ppu_w == 0) {
            nes->ppu_t = (uint16_t)((nes->ppu_t & 0x00FFu) | ((uint16_t)(val & 0x3Fu) << 8));
            nes->ppu_w = 1;
        } else {
            nes->ppu_t = (uint16_t)((nes->ppu_t & 0xFF00u) | val);
            nes->ppu_v = nes->ppu_t;
            nes->ppu_w = 0;
        }
        break;
    case 7:
        ppu_vram_write(nes, nes->ppu_v, val);
        nes->ppu_v = (uint16_t)((nes->ppu_v + ((nes->ppu_ctrl & 0x04u) ? 32u : 1u)) & 0x7FFFu);
        break;
    default:
        break;
    }
}

static void ppu_inc_y(ct2_nes_t *nes) {
    if ((nes->ppu_v & 0x7000u) != 0x7000u) {
        nes->ppu_v += 0x1000u;
    } else {
        nes->ppu_v &= ~0x7000u;
        uint16_t y = (nes->ppu_v & 0x03E0u) >> 5;
        if (y == 29u) {
            y = 0;
            nes->ppu_v ^= 0x0800u;
        } else if (y == 31u) {
            y = 0;
        } else {
            y++;
        }
        nes->ppu_v = (uint16_t)((nes->ppu_v & ~0x03E0u) | (y << 5));
    }
}

static void ppu_render_scanline(ct2_nes_t *nes, int y) {
    const uint32_t *pal_rgb = ct2_get_palette(nes->palette_mode);
    uint32_t *dst = &nes->framebuffer[y * CT2_SCREEN_W];
    uint32_t bg_universal = pal_rgb[nes->palette[0] & 0x3Fu];
    uint8_t bg_opaque[CT2_SCREEN_W];
    memset(bg_opaque, 0, sizeof(bg_opaque));

    bool show_bg  = (nes->ppu_mask & 0x08u) != 0;
    bool show_spr = (nes->ppu_mask & 0x10u) != 0;
    bool bg_left  = (nes->ppu_mask & 0x02u) != 0;
    bool spr_left = (nes->ppu_mask & 0x04u) != 0;

    if (!show_bg) {
        for (int x = 0; x < CT2_SCREEN_W; ++x) dst[x] = bg_universal;
    } else {
        uint16_t bg_pt = (nes->ppu_ctrl & 0x10u) ? 0x1000u : 0x0000u;
        uint16_t v = nes->ppu_v;
        uint16_t fine_y = (v >> 12) & 7u;
        uint16_t coarse_y = (v >> 5) & 31u;
        uint16_t coarse_x = v & 31u;
        uint16_t nt_x = (v >> 10) & 1u;
        uint16_t nt_y = (v >> 11) & 1u;
        uint8_t fx = nes->ppu_fine_x;

        for (int sx = 0; sx < CT2_SCREEN_W; ++sx) {
            if (sx < 8 && !bg_left) {
                dst[sx] = bg_universal;
                continue;
            }
            uint16_t total_x = (uint16_t)(coarse_x * 8u + fx + (uint16_t)sx);
            uint16_t tx = (total_x >> 3) & 31u;
            uint16_t cur_nt_x = nt_x ^ ((total_x >> 8) & 1u);
            uint16_t nt_base = (uint16_t)(0x2000u | (nt_y << 11) | (cur_nt_x << 10));

            uint8_t tile = ppu_vram_read(nes, (uint16_t)(nt_base + coarse_y * 32u + tx));
            uint8_t attr = ppu_vram_read(nes, (uint16_t)(nt_base + 0x03C0u + ((coarse_y >> 2) * 8u) + (tx >> 2)));
            uint8_t shift = (uint8_t)(((coarse_y & 2u) ? 4u : 0u) | ((tx & 2u) ? 2u : 0u));
            uint8_t pal_hi = (uint8_t)(((attr >> shift) & 3u) << 2);

            uint16_t tile_addr = (uint16_t)(bg_pt + tile * 16u + fine_y);
            uint8_t p0 = chr_read(nes, tile_addr);
            uint8_t p1 = chr_read(nes, (uint16_t)(tile_addr + 8u));
            uint8_t bit = (uint8_t)(7u - (total_x & 7u));
            uint8_t px = (uint8_t)(((p0 >> bit) & 1u) | (((p1 >> bit) & 1u) << 1));

            if (px != 0) {
                bg_opaque[sx] = 1;
                dst[sx] = pal_rgb[nes->palette[(pal_hi | px) & 0x1Fu] & 0x3Fu];
            } else {
                dst[sx] = bg_universal;
            }
        }
    }

    if (show_spr) {
        bool tall = (nes->ppu_ctrl & 0x20u) != 0;
        int spr_h = tall ? 16 : 8;
        uint16_t spr_pt = (nes->ppu_ctrl & 0x08u) ? 0x1000u : 0x0000u;
        uint8_t spr_drawn[CT2_SCREEN_W];
        memset(spr_drawn, 0, sizeof(spr_drawn));

        int count = 0;
        for (int i = 0; i < 64; ++i) {
            int sy = (int)nes->oam[i * 4 + 0] + 1;
            if (y < sy || y >= sy + spr_h) continue;
            if (count >= 8) {
                nes->ppu_status |= 0x20u; /* sprite overflow */
                break;
            }
            count++;

            uint8_t tile = nes->oam[i * 4 + 1];
            uint8_t attr = nes->oam[i * 4 + 2];
            int sx_base  = (int)nes->oam[i * 4 + 3];
            bool flip_h  = (attr & 0x40u) != 0;
            bool flip_v  = (attr & 0x80u) != 0;
            bool behind  = (attr & 0x20u) != 0;
            uint8_t pal  = (uint8_t)(0x10u | ((attr & 3u) << 2));

            int row = y - sy;
            if (flip_v) row = (spr_h - 1) - row;

            uint16_t tile_addr;
            if (tall) {
                uint16_t pt = (tile & 1u) ? 0x1000u : 0x0000u;
                uint8_t t = (uint8_t)((tile & 0xFEu) + (row >= 8 ? 1u : 0u));
                tile_addr = (uint16_t)(pt + t * 16u + (row & 7));
            } else {
                tile_addr = (uint16_t)(spr_pt + tile * 16u + row);
            }

            uint8_t p0 = chr_read(nes, tile_addr);
            uint8_t p1 = chr_read(nes, (uint16_t)(tile_addr + 8u));

            for (int col = 0; col < 8; ++col) {
                int x = sx_base + col;
                if (x < 0 || x >= CT2_SCREEN_W) continue;
                if (x < 8 && !spr_left) continue;
                int bit = flip_h ? col : (7 - col);
                uint8_t px = (uint8_t)(((p0 >> bit) & 1u) | (((p1 >> bit) & 1u) << 1));
                if (px == 0) continue;

                if (i == 0 && show_bg && bg_opaque[x] && x < 255) {
                    nes->ppu_status |= 0x40u; /* sprite-0 hit */
                }
                if (!spr_drawn[x]) {
                    spr_drawn[x] = 1;
                    if (!behind || !bg_opaque[x]) {
                        dst[x] = pal_rgb[nes->palette[(pal | px) & 0x1Fu] & 0x3Fu];
                    }
                }
            }
        }
    }
}

/* ---------- 2A03 APU ---------- */

static void apu_write(ct2_nes_t *nes, uint16_t addr, uint8_t val) {
    if (addr <= 0x4007u) {
        ct2_apu_pulse_t *p = &nes->pulse[(addr >> 2) & 1u];
        switch (addr & 3u) {
        case 0:
            p->duty = (val >> 6) & 3u;
            p->length_halt = (val >> 5) & 1u;
            p->const_vol = (val >> 4) & 1u;
            p->vol_env = val & 0x0Fu;
            break;
        case 1:
            p->sweep_enabled = (val >> 7) & 1u;
            p->sweep_period = (val >> 4) & 7u;
            p->sweep_negate = (val >> 3) & 1u;
            p->sweep_shift = val & 7u;
            p->sweep_reload = 1;
            break;
        case 2:
            p->timer_period = (uint16_t)((p->timer_period & 0x0700u) | val);
            break;
        case 3:
            p->timer_period = (uint16_t)((p->timer_period & 0x00FFu) | ((uint16_t)(val & 7u) << 8));
            if (p->enabled) p->length_counter = k_apu_length_table[val >> 3];
            p->duty_pos = 0;
            p->env_start = 1;
            break;
        }
    } else if (addr <= 0x400Bu) {
        ct2_apu_tri_t *t = &nes->tri;
        switch (addr & 3u) {
        case 0:
            t->control_flag = (val >> 7) & 1u;
            t->linear_reload_val = val & 0x7Fu;
            break;
        case 2:
            t->timer_period = (uint16_t)((t->timer_period & 0x0700u) | val);
            break;
        case 3:
            t->timer_period = (uint16_t)((t->timer_period & 0x00FFu) | ((uint16_t)(val & 7u) << 8));
            if (t->enabled) t->length_counter = k_apu_length_table[val >> 3];
            t->linear_reload_flag = 1;
            break;
        }
    } else if (addr <= 0x400Fu) {
        ct2_apu_noise_t *n = &nes->noise;
        switch (addr & 3u) {
        case 0:
            n->length_halt = (val >> 5) & 1u;
            n->const_vol = (val >> 4) & 1u;
            n->vol_env = val & 0x0Fu;
            break;
        case 2:
            n->mode = (val >> 7) & 1u;
            n->timer_period = k_noise_period[val & 0x0Fu];
            break;
        case 3:
            if (n->enabled) n->length_counter = k_apu_length_table[val >> 3];
            n->env_start = 1;
            break;
        }
    } else if (addr == 0x4015u) {
        nes->pulse[0].enabled = (val & 1u) != 0;
        if (!nes->pulse[0].enabled) nes->pulse[0].length_counter = 0;
        nes->pulse[1].enabled = (val & 2u) != 0;
        if (!nes->pulse[1].enabled) nes->pulse[1].length_counter = 0;
        nes->tri.enabled = (val & 4u) != 0;
        if (!nes->tri.enabled) nes->tri.length_counter = 0;
        nes->noise.enabled = (val & 8u) != 0;
        if (!nes->noise.enabled) nes->noise.length_counter = 0;
    } else if (addr == 0x4017u) {
        nes->apu_frame_mode = (val >> 7) & 1u;
    }
}

static void apu_clock_quarter(ct2_nes_t *nes) {
    for (int i = 0; i < 2; ++i) {
        ct2_apu_pulse_t *p = &nes->pulse[i];
        if (p->env_start) {
            p->env_start = 0;
            p->env_decay = 15;
            p->env_divider = p->vol_env;
        } else if (p->env_divider > 0) {
            p->env_divider--;
        } else {
            p->env_divider = p->vol_env;
            if (p->env_decay > 0) p->env_decay--;
            else if (p->length_halt) p->env_decay = 15;
        }
    }
    ct2_apu_noise_t *n = &nes->noise;
    if (n->env_start) {
        n->env_start = 0;
        n->env_decay = 15;
        n->env_divider = n->vol_env;
    } else if (n->env_divider > 0) {
        n->env_divider--;
    } else {
        n->env_divider = n->vol_env;
        if (n->env_decay > 0) n->env_decay--;
        else if (n->length_halt) n->env_decay = 15;
    }
    ct2_apu_tri_t *t = &nes->tri;
    if (t->linear_reload_flag) t->linear_counter = t->linear_reload_val;
    else if (t->linear_counter > 0) t->linear_counter--;
    if (!t->control_flag) t->linear_reload_flag = 0;
}

static void apu_clock_half(ct2_nes_t *nes) {
    for (int i = 0; i < 2; ++i) {
        ct2_apu_pulse_t *p = &nes->pulse[i];
        if (!p->length_halt && p->length_counter > 0) p->length_counter--;
        if (p->sweep_divider == 0 && p->sweep_enabled && p->sweep_shift > 0 && p->timer_period >= 8) {
            uint16_t delta = p->timer_period >> p->sweep_shift;
            if (p->sweep_negate) {
                p->timer_period = (uint16_t)(p->timer_period - delta - (i == 0 ? 1u : 0u));
            } else if (p->timer_period + delta <= 0x7FFu) {
                p->timer_period = (uint16_t)(p->timer_period + delta);
            }
        }
        if (p->sweep_divider == 0 || p->sweep_reload) {
            p->sweep_divider = p->sweep_period;
            p->sweep_reload = 0;
        } else {
            p->sweep_divider--;
        }
    }
    if (!nes->tri.control_flag && nes->tri.length_counter > 0) nes->tri.length_counter--;
    if (!nes->noise.length_halt && nes->noise.length_counter > 0) nes->noise.length_counter--;
}

static void apu_step_cycles(ct2_nes_t *nes, int cpu_cycles) {
    static const double k_cpu_per_sample = 1789773.0 / (double)CT2_AUDIO_RATE;

    for (int c = 0; c < cpu_cycles; ++c) {
        /* Triangle ticks every CPU cycle */
        if (nes->tri.timer_val == 0) {
            nes->tri.timer_val = nes->tri.timer_period;
            if (nes->tri.length_counter > 0 && nes->tri.linear_counter > 0 && nes->tri.timer_period >= 2) {
                nes->tri.seq_pos = (uint8_t)((nes->tri.seq_pos + 1u) & 31u);
            }
        } else {
            nes->tri.timer_val--;
        }

        /* Pulse & Noise tick every 2 CPU cycles */
        if ((nes->apu_frame_step & 1u) == 0u) {
            for (int i = 0; i < 2; ++i) {
                ct2_apu_pulse_t *p = &nes->pulse[i];
                if (p->timer_val == 0) {
                    p->timer_val = p->timer_period;
                    p->duty_pos = (uint8_t)((p->duty_pos + 1u) & 7u);
                } else {
                    p->timer_val--;
                }
            }
            ct2_apu_noise_t *n = &nes->noise;
            if (n->timer_val == 0) {
                n->timer_val = n->timer_period;
                uint16_t fb = (uint16_t)((n->lfsr & 1u) ^ ((n->lfsr >> (n->mode ? 6u : 1u)) & 1u));
                n->lfsr = (uint16_t)((n->lfsr >> 1) | (fb << 14));
            } else {
                n->timer_val--;
            }
        }

        nes->apu_frame_step++;
        if (nes->apu_frame_step == 7457u) {
            apu_clock_quarter(nes);
        } else if (nes->apu_frame_step == 14913u) {
            apu_clock_quarter(nes);
            apu_clock_half(nes);
        } else if (nes->apu_frame_step == 22371u) {
            apu_clock_quarter(nes);
        } else if (nes->apu_frame_step >= 29829u) {
            apu_clock_quarter(nes);
            apu_clock_half(nes);
            nes->apu_frame_step = 0;
        }

        nes->apu_sample_acc += 1.0;
        if (nes->apu_sample_acc >= k_cpu_per_sample) {
            nes->apu_sample_acc -= k_cpu_per_sample;
            if (nes->audio_samples < CT2_AUDIO_BUF_CAP) {
                float p_out = 0.0f;
                for (int i = 0; i < 2; ++i) {
                    ct2_apu_pulse_t *p = &nes->pulse[i];
                    if (p->enabled && p->length_counter > 0 && p->timer_period >= 8 && p->timer_period <= 0x7FFu) {
                        if (k_pulse_duty[p->duty][p->duty_pos]) {
                            p_out += (float)(p->const_vol ? p->vol_env : p->env_decay);
                        }
                    }
                }
                float t_out = 0.0f;
                if (nes->tri.enabled && nes->tri.length_counter > 0 && nes->tri.linear_counter > 0) {
                    t_out = (float)k_tri_seq[nes->tri.seq_pos];
                }
                float n_out = 0.0f;
                if (nes->noise.enabled && nes->noise.length_counter > 0 && (nes->noise.lfsr & 1u) == 0u) {
                    n_out = (float)(nes->noise.const_vol ? nes->noise.vol_env : nes->noise.env_decay);
                }
                float mix = 0.00752f * p_out + 0.00851f * t_out + 0.00494f * n_out;
                /* Authentic NES analog filter: DC-blocking high-pass + warm 10kHz low-pass */
                float hp = 0.996f * (nes->apu_hp_prev_out + mix - nes->apu_hp_prev_in);
                nes->apu_hp_prev_in = mix;
                nes->apu_hp_prev_out = hp;
                float lp = nes->apu_lp_prev + 0.55f * (hp - nes->apu_lp_prev);
                nes->apu_lp_prev = lp;
                int32_t s = (int32_t)(lp * 32000.0f);
                if (s > 32767) s = 32767;
                if (s < -32768) s = -32768;
                nes->audio_buf[nes->audio_samples++] = (int16_t)s;
            }
        }
    }
}

/* ---------- CPU Bus Read / Write ---------- */

uint8_t ct2_nes_read(ct2_nes_t *nes, uint16_t addr) {
    if (addr < 0x2000u) return nes->ram[addr & 0x07FFu];
    if (addr < 0x4000u) return ppu_reg_read(nes, addr);
    if (addr == 0x4015u) {
        uint8_t s = 0;
        if (nes->pulse[0].length_counter > 0) s |= 1u;
        if (nes->pulse[1].length_counter > 0) s |= 2u;
        if (nes->tri.length_counter > 0)      s |= 4u;
        if (nes->noise.length_counter > 0)    s |= 8u;
        return s;
    }
    if (addr == 0x4016u || addr == 0x4017u) {
        int idx = (addr == 0x4017u) ? 1 : 0;
        if (nes->pad_strobe) return (uint8_t)((nes->pad_state[idx] & 1u) | 0x40u);
        uint8_t v = (uint8_t)((nes->pad_shift[idx] & 1u) | 0x40u);
        nes->pad_shift[idx] = (uint8_t)((nes->pad_shift[idx] >> 1) | 0x80u);
        return v;
    }
    if (addr >= 0x6000u && addr < 0x8000u) return nes->sram[addr - 0x6000u];
    if (addr >= 0x8000u) return prg_read(nes, addr);
    return 0;
}

void ct2_nes_write(ct2_nes_t *nes, uint16_t addr, uint8_t val) {
    if (addr < 0x2000u) {
        nes->ram[addr & 0x07FFu] = val;
    } else if (addr < 0x4000u) {
        ppu_reg_write(nes, addr, val);
    } else if (addr == 0x4014u) {
        uint16_t base = (uint16_t)val << 8;
        for (int i = 0; i < 256; ++i) {
            nes->oam[(uint8_t)(nes->oam_addr + i)] = ct2_nes_read(nes, (uint16_t)(base + i));
        }
        nes->stall_cycles += 513;
    } else if (addr == 0x4016u) {
        nes->pad_strobe = val & 1u;
        if (nes->pad_strobe) {
            nes->pad_shift[0] = nes->pad_state[0];
            nes->pad_shift[1] = nes->pad_state[1];
        }
    } else if (addr >= 0x4000u && addr <= 0x4017u) {
        apu_write(nes, addr, val);
    } else if (addr >= 0x6000u && addr < 0x8000u) {
        nes->sram[addr - 0x6000u] = val;
    } else if (addr >= 0x8000u) {
        mmc3_write(nes, addr, val);
    }
}

/* ---------- 6502 CPU Core (Fallback + Interrupts) ---------- */

static inline uint16_t read16(ct2_nes_t *nes, uint16_t addr) {
    return (uint16_t)(ct2_nes_read(nes, addr) | ((uint16_t)ct2_nes_read(nes, (uint16_t)(addr + 1u)) << 8));
}

static void cpu_adc(ct2_nes_t *nes, uint8_t v) {
    uint16_t sum = (uint16_t)nes->a + (uint16_t)v + (uint16_t)(nes->p & CT2_FLAG_C);
    uint8_t res = (uint8_t)sum;
    uint8_t ovf = (uint8_t)((~(nes->a ^ v) & (nes->a ^ res) & 0x80u) ? CT2_FLAG_V : 0u);
    nes->p = (uint8_t)((nes->p & ~(CT2_FLAG_C | CT2_FLAG_V)) | (sum > 0xFFu ? CT2_FLAG_C : 0u) | ovf);
    nes->a = res;
    ct2_nes_set_zn(nes, res);
}

static void cpu_cmp(ct2_nes_t *nes, uint8_t r, uint8_t v) {
    uint8_t diff = (uint8_t)(r - v);
    nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (r >= v ? CT2_FLAG_C : 0u));
    ct2_nes_set_zn(nes, diff);
}

static int cpu_branch(ct2_nes_t *nes, bool cond) {
    int8_t rel = (int8_t)ct2_nes_read(nes, nes->pc++);
    if (!cond) return 2;
    uint16_t next = (uint16_t)(nes->pc + rel);
    int cyc = ((next & 0xFF00u) != (nes->pc & 0xFF00u)) ? 4 : 3;
    nes->pc = next;
    return cyc;
}

static int cpu_step_one(ct2_nes_t *nes) {
    if (nes->stall_cycles > 0) {
        int s = nes->stall_cycles;
        nes->stall_cycles = 0;
        nes->total_cycles += (uint64_t)s;
        return s;
    }

    if (nes->nmi_pending) {
        nes->nmi_pending = false;
        ct2_nes_push(nes, (uint8_t)(nes->pc >> 8));
        ct2_nes_push(nes, (uint8_t)(nes->pc & 0xFFu));
        ct2_nes_push(nes, (uint8_t)((nes->p & ~CT2_FLAG_B) | CT2_FLAG_U));
        nes->p |= CT2_FLAG_I;
        nes->pc = read16(nes, 0xFFFAu);
        nes->total_cycles += 7;
        return 7;
    }

    if ((nes->irq_pending || nes->mmc3_irq_pending) && !(nes->p & CT2_FLAG_I)) {
        nes->irq_pending = false;
        nes->mmc3_irq_pending = false;
        ct2_nes_push(nes, (uint8_t)(nes->pc >> 8));
        ct2_nes_push(nes, (uint8_t)(nes->pc & 0xFFu));
        ct2_nes_push(nes, (uint8_t)((nes->p & ~CT2_FLAG_B) | CT2_FLAG_U));
        nes->p |= CT2_FLAG_I;
        nes->pc = read16(nes, 0xFFFEu);
        nes->total_cycles += 7;
        return 7;
    }

    /* Try statically recompiled C code first when active & in PRG-ROM space */
    if (nes->recomp_active && nes->recomp_fn && nes->pc >= 0x8000u) {
        uint64_t before = nes->total_cycles;
        uint8_t bank = ct2_nes_prg_bank_for_addr(nes, nes->pc);
        if (nes->recomp_fn(nes, bank, nes->pc)) {
            int delta = (int)(nes->total_cycles - before);
            return delta > 0 ? delta : 2;
        }
    }

    /* Fallback 6502 execution (for RAM code, runtime-patched banks, or uncompiled blocks) */
    uint8_t op = ct2_nes_read(nes, nes->pc++);
    uint16_t addr = 0;
    int cyc = 2;

#define AM_ZP()  (addr = ct2_nes_read(nes, nes->pc++))
#define AM_ZPX() (addr = (uint8_t)(ct2_nes_read(nes, nes->pc++) + nes->x))
#define AM_ZPY() (addr = (uint8_t)(ct2_nes_read(nes, nes->pc++) + nes->y))
#define AM_ABS() (addr = read16(nes, nes->pc), nes->pc += 2)
#define AM_ABX() (addr = (uint16_t)(read16(nes, nes->pc) + nes->x), nes->pc += 2)
#define AM_ABY() (addr = (uint16_t)(read16(nes, nes->pc) + nes->y), nes->pc += 2)
#define AM_IZX() do { uint8_t t = (uint8_t)(ct2_nes_read(nes, nes->pc++) + nes->x); addr = (uint16_t)(ct2_nes_read(nes, t) | (ct2_nes_read(nes, (uint8_t)(t + 1u)) << 8)); } while (0)
#define AM_IZY() do { uint8_t t = ct2_nes_read(nes, nes->pc++); addr = (uint16_t)((ct2_nes_read(nes, t) | (ct2_nes_read(nes, (uint8_t)(t + 1u)) << 8)) + nes->y); } while (0)

    switch (op) {
    /* LDA */
    case 0xA9: nes->a = ct2_nes_read(nes, nes->pc++); ct2_nes_set_zn(nes, nes->a); cyc = 2; break;
    case 0xA5: AM_ZP();  nes->a = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 3; break;
    case 0xB5: AM_ZPX(); nes->a = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0xAD: AM_ABS(); nes->a = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0xBD: AM_ABX(); nes->a = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0xB9: AM_ABY(); nes->a = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0xA1: AM_IZX(); nes->a = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 6; break;
    case 0xB1: AM_IZY(); nes->a = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 5; break;
    /* LDX */
    case 0xA2: nes->x = ct2_nes_read(nes, nes->pc++); ct2_nes_set_zn(nes, nes->x); cyc = 2; break;
    case 0xA6: AM_ZP();  nes->x = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->x); cyc = 3; break;
    case 0xB6: AM_ZPY(); nes->x = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->x); cyc = 4; break;
    case 0xAE: AM_ABS(); nes->x = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->x); cyc = 4; break;
    case 0xBE: AM_ABY(); nes->x = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->x); cyc = 4; break;
    /* LDY */
    case 0xA0: nes->y = ct2_nes_read(nes, nes->pc++); ct2_nes_set_zn(nes, nes->y); cyc = 2; break;
    case 0xA4: AM_ZP();  nes->y = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->y); cyc = 3; break;
    case 0xB4: AM_ZPX(); nes->y = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->y); cyc = 4; break;
    case 0xAC: AM_ABS(); nes->y = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->y); cyc = 4; break;
    case 0xBC: AM_ABX(); nes->y = ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->y); cyc = 4; break;
    /* STA / STX / STY */
    case 0x85: AM_ZP();  ct2_nes_write(nes, addr, nes->a); cyc = 3; break;
    case 0x95: AM_ZPX(); ct2_nes_write(nes, addr, nes->a); cyc = 4; break;
    case 0x8D: AM_ABS(); ct2_nes_write(nes, addr, nes->a); cyc = 4; break;
    case 0x9D: AM_ABX(); ct2_nes_write(nes, addr, nes->a); cyc = 5; break;
    case 0x99: AM_ABY(); ct2_nes_write(nes, addr, nes->a); cyc = 5; break;
    case 0x81: AM_IZX(); ct2_nes_write(nes, addr, nes->a); cyc = 6; break;
    case 0x91: AM_IZY(); ct2_nes_write(nes, addr, nes->a); cyc = 6; break;
    case 0x86: AM_ZP();  ct2_nes_write(nes, addr, nes->x); cyc = 3; break;
    case 0x96: AM_ZPY(); ct2_nes_write(nes, addr, nes->x); cyc = 4; break;
    case 0x8E: AM_ABS(); ct2_nes_write(nes, addr, nes->x); cyc = 4; break;
    case 0x84: AM_ZP();  ct2_nes_write(nes, addr, nes->y); cyc = 3; break;
    case 0x94: AM_ZPX(); ct2_nes_write(nes, addr, nes->y); cyc = 4; break;
    case 0x8C: AM_ABS(); ct2_nes_write(nes, addr, nes->y); cyc = 4; break;
    /* Transfers & Stack */
    case 0xAA: nes->x = nes->a; ct2_nes_set_zn(nes, nes->x); break;
    case 0xA8: nes->y = nes->a; ct2_nes_set_zn(nes, nes->y); break;
    case 0x8A: nes->a = nes->x; ct2_nes_set_zn(nes, nes->a); break;
    case 0x98: nes->a = nes->y; ct2_nes_set_zn(nes, nes->a); break;
    case 0xBA: nes->x = nes->sp; ct2_nes_set_zn(nes, nes->x); break;
    case 0x9A: nes->sp = nes->x; break;
    case 0x48: ct2_nes_push(nes, nes->a); cyc = 3; break;
    case 0x08: ct2_nes_push(nes, (uint8_t)(nes->p | CT2_FLAG_B | CT2_FLAG_U)); cyc = 3; break;
    case 0x68: nes->a = ct2_nes_pop(nes); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x28: nes->p = (uint8_t)((ct2_nes_pop(nes) & ~CT2_FLAG_B) | CT2_FLAG_U); cyc = 4; break;
    /* Logic */
    case 0x29: nes->a &= ct2_nes_read(nes, nes->pc++); ct2_nes_set_zn(nes, nes->a); break;
    case 0x25: AM_ZP();  nes->a &= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 3; break;
    case 0x35: AM_ZPX(); nes->a &= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x2D: AM_ABS(); nes->a &= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x3D: AM_ABX(); nes->a &= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x39: AM_ABY(); nes->a &= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x21: AM_IZX(); nes->a &= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 6; break;
    case 0x31: AM_IZY(); nes->a &= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 5; break;
    case 0x09: nes->a |= ct2_nes_read(nes, nes->pc++); ct2_nes_set_zn(nes, nes->a); break;
    case 0x05: AM_ZP();  nes->a |= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 3; break;
    case 0x15: AM_ZPX(); nes->a |= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x0D: AM_ABS(); nes->a |= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x1D: AM_ABX(); nes->a |= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x19: AM_ABY(); nes->a |= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x01: AM_IZX(); nes->a |= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 6; break;
    case 0x11: AM_IZY(); nes->a |= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 5; break;
    case 0x49: nes->a ^= ct2_nes_read(nes, nes->pc++); ct2_nes_set_zn(nes, nes->a); break;
    case 0x45: AM_ZP();  nes->a ^= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 3; break;
    case 0x55: AM_ZPX(); nes->a ^= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x4D: AM_ABS(); nes->a ^= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x5D: AM_ABX(); nes->a ^= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x59: AM_ABY(); nes->a ^= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 4; break;
    case 0x41: AM_IZX(); nes->a ^= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 6; break;
    case 0x51: AM_IZY(); nes->a ^= ct2_nes_read(nes, addr); ct2_nes_set_zn(nes, nes->a); cyc = 5; break;
    case 0x24: { AM_ZP();  uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~(CT2_FLAG_Z|CT2_FLAG_V|CT2_FLAG_N)) | ((nes->a & v)==0?CT2_FLAG_Z:0u) | (v&0xC0u)); cyc = 3; break; }
    case 0x2C: { AM_ABS(); uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~(CT2_FLAG_Z|CT2_FLAG_V|CT2_FLAG_N)) | ((nes->a & v)==0?CT2_FLAG_Z:0u) | (v&0xC0u)); cyc = 4; break; }
    /* ADC / SBC */
    case 0x69: cpu_adc(nes, ct2_nes_read(nes, nes->pc++)); break;
    case 0x65: AM_ZP();  cpu_adc(nes, ct2_nes_read(nes, addr)); cyc = 3; break;
    case 0x75: AM_ZPX(); cpu_adc(nes, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0x6D: AM_ABS(); cpu_adc(nes, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0x7D: AM_ABX(); cpu_adc(nes, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0x79: AM_ABY(); cpu_adc(nes, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0x61: AM_IZX(); cpu_adc(nes, ct2_nes_read(nes, addr)); cyc = 6; break;
    case 0x71: AM_IZY(); cpu_adc(nes, ct2_nes_read(nes, addr)); cyc = 5; break;
    case 0xE9: case 0xEB: cpu_adc(nes, (uint8_t)(~ct2_nes_read(nes, nes->pc++))); break;
    case 0xE5: AM_ZP();  cpu_adc(nes, (uint8_t)(~ct2_nes_read(nes, addr))); cyc = 3; break;
    case 0xF5: AM_ZPX(); cpu_adc(nes, (uint8_t)(~ct2_nes_read(nes, addr))); cyc = 4; break;
    case 0xED: AM_ABS(); cpu_adc(nes, (uint8_t)(~ct2_nes_read(nes, addr))); cyc = 4; break;
    case 0xFD: AM_ABX(); cpu_adc(nes, (uint8_t)(~ct2_nes_read(nes, addr))); cyc = 4; break;
    case 0xF9: AM_ABY(); cpu_adc(nes, (uint8_t)(~ct2_nes_read(nes, addr))); cyc = 4; break;
    case 0xE1: AM_IZX(); cpu_adc(nes, (uint8_t)(~ct2_nes_read(nes, addr))); cyc = 6; break;
    case 0xF1: AM_IZY(); cpu_adc(nes, (uint8_t)(~ct2_nes_read(nes, addr))); cyc = 5; break;
    /* CMP / CPX / CPY */
    case 0xC9: cpu_cmp(nes, nes->a, ct2_nes_read(nes, nes->pc++)); break;
    case 0xC5: AM_ZP();  cpu_cmp(nes, nes->a, ct2_nes_read(nes, addr)); cyc = 3; break;
    case 0xD5: AM_ZPX(); cpu_cmp(nes, nes->a, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0xCD: AM_ABS(); cpu_cmp(nes, nes->a, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0xDD: AM_ABX(); cpu_cmp(nes, nes->a, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0xD9: AM_ABY(); cpu_cmp(nes, nes->a, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0xC1: AM_IZX(); cpu_cmp(nes, nes->a, ct2_nes_read(nes, addr)); cyc = 6; break;
    case 0xD1: AM_IZY(); cpu_cmp(nes, nes->a, ct2_nes_read(nes, addr)); cyc = 5; break;
    case 0xE0: cpu_cmp(nes, nes->x, ct2_nes_read(nes, nes->pc++)); break;
    case 0xE4: AM_ZP();  cpu_cmp(nes, nes->x, ct2_nes_read(nes, addr)); cyc = 3; break;
    case 0xEC: AM_ABS(); cpu_cmp(nes, nes->x, ct2_nes_read(nes, addr)); cyc = 4; break;
    case 0xC0: cpu_cmp(nes, nes->y, ct2_nes_read(nes, nes->pc++)); break;
    case 0xC4: AM_ZP();  cpu_cmp(nes, nes->y, ct2_nes_read(nes, addr)); cyc = 3; break;
    case 0xCC: AM_ABS(); cpu_cmp(nes, nes->y, ct2_nes_read(nes, addr)); cyc = 4; break;
    /* INC / DEC */
    case 0xE8: nes->x++; ct2_nes_set_zn(nes, nes->x); break;
    case 0xC8: nes->y++; ct2_nes_set_zn(nes, nes->y); break;
    case 0xCA: nes->x--; ct2_nes_set_zn(nes, nes->x); break;
    case 0x88: nes->y--; ct2_nes_set_zn(nes, nes->y); break;
    case 0xE6: { AM_ZP();  uint8_t v = (uint8_t)(ct2_nes_read(nes, addr) + 1u); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 5; break; }
    case 0xF6: { AM_ZPX(); uint8_t v = (uint8_t)(ct2_nes_read(nes, addr) + 1u); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0xEE: { AM_ABS(); uint8_t v = (uint8_t)(ct2_nes_read(nes, addr) + 1u); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0xFE: { AM_ABX(); uint8_t v = (uint8_t)(ct2_nes_read(nes, addr) + 1u); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 7; break; }
    case 0xC6: { AM_ZP();  uint8_t v = (uint8_t)(ct2_nes_read(nes, addr) - 1u); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 5; break; }
    case 0xD6: { AM_ZPX(); uint8_t v = (uint8_t)(ct2_nes_read(nes, addr) - 1u); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0xCE: { AM_ABS(); uint8_t v = (uint8_t)(ct2_nes_read(nes, addr) - 1u); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0xDE: { AM_ABX(); uint8_t v = (uint8_t)(ct2_nes_read(nes, addr) - 1u); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 7; break; }
    /* Shifts & Rotates */
    case 0x0A: nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((nes->a >> 7) & 1u)); nes->a <<= 1; ct2_nes_set_zn(nes, nes->a); break;
    case 0x06: { AM_ZP();  uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v <<= 1; ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 5; break; }
    case 0x16: { AM_ZPX(); uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v <<= 1; ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0x0E: { AM_ABS(); uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v <<= 1; ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0x1E: { AM_ABX(); uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v <<= 1; ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 7; break; }
    case 0x4A: nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (nes->a & 1u)); nes->a >>= 1; ct2_nes_set_zn(nes, nes->a); break;
    case 0x46: { AM_ZP();  uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v >>= 1; ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 5; break; }
    case 0x56: { AM_ZPX(); uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v >>= 1; ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0x4E: { AM_ABS(); uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v >>= 1; ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0x5E: { AM_ABX(); uint8_t v = ct2_nes_read(nes, addr); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v >>= 1; ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 7; break; }
    case 0x2A: { uint8_t c = nes->p & CT2_FLAG_C; nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((nes->a >> 7) & 1u)); nes->a = (uint8_t)((nes->a << 1) | c); ct2_nes_set_zn(nes, nes->a); break; }
    case 0x26: { AM_ZP();  uint8_t v = ct2_nes_read(nes, addr); uint8_t c = nes->p & CT2_FLAG_C; nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v = (uint8_t)((v << 1) | c); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 5; break; }
    case 0x36: { AM_ZPX(); uint8_t v = ct2_nes_read(nes, addr); uint8_t c = nes->p & CT2_FLAG_C; nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v = (uint8_t)((v << 1) | c); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0x2E: { AM_ABS(); uint8_t v = ct2_nes_read(nes, addr); uint8_t c = nes->p & CT2_FLAG_C; nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v = (uint8_t)((v << 1) | c); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0x3E: { AM_ABX(); uint8_t v = ct2_nes_read(nes, addr); uint8_t c = nes->p & CT2_FLAG_C; nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v = (uint8_t)((v << 1) | c); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 7; break; }
    case 0x6A: { uint8_t c = (uint8_t)((nes->p & CT2_FLAG_C) << 7); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (nes->a & 1u)); nes->a = (uint8_t)((nes->a >> 1) | c); ct2_nes_set_zn(nes, nes->a); break; }
    case 0x66: { AM_ZP();  uint8_t v = ct2_nes_read(nes, addr); uint8_t c = (uint8_t)((nes->p & CT2_FLAG_C) << 7); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v = (uint8_t)((v >> 1) | c); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 5; break; }
    case 0x76: { AM_ZPX(); uint8_t v = ct2_nes_read(nes, addr); uint8_t c = (uint8_t)((nes->p & CT2_FLAG_C) << 7); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v = (uint8_t)((v >> 1) | c); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0x6E: { AM_ABS(); uint8_t v = ct2_nes_read(nes, addr); uint8_t c = (uint8_t)((nes->p & CT2_FLAG_C) << 7); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v = (uint8_t)((v >> 1) | c); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 6; break; }
    case 0x7E: { AM_ABX(); uint8_t v = ct2_nes_read(nes, addr); uint8_t c = (uint8_t)((nes->p & CT2_FLAG_C) << 7); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v = (uint8_t)((v >> 1) | c); ct2_nes_write(nes, addr, v); ct2_nes_set_zn(nes, v); cyc = 7; break; }
    /* Branches */
    case 0x10: cyc = cpu_branch(nes, (nes->p & CT2_FLAG_N) == 0); break;
    case 0x30: cyc = cpu_branch(nes, (nes->p & CT2_FLAG_N) != 0); break;
    case 0x50: cyc = cpu_branch(nes, (nes->p & CT2_FLAG_V) == 0); break;
    case 0x70: cyc = cpu_branch(nes, (nes->p & CT2_FLAG_V) != 0); break;
    case 0x90: cyc = cpu_branch(nes, (nes->p & CT2_FLAG_C) == 0); break;
    case 0xB0: cyc = cpu_branch(nes, (nes->p & CT2_FLAG_C) != 0); break;
    case 0xD0: cyc = cpu_branch(nes, (nes->p & CT2_FLAG_Z) == 0); break;
    case 0xF0: cyc = cpu_branch(nes, (nes->p & CT2_FLAG_Z) != 0); break;
    /* Jumps & Subroutines */
    case 0x4C: nes->pc = read16(nes, nes->pc); cyc = 3; break;
    case 0x6C: {
        uint16_t ptr = read16(nes, nes->pc);
        uint16_t hi = (uint16_t)((ptr & 0xFF00u) | ((ptr + 1u) & 0x00FFu));
        nes->pc = (uint16_t)(ct2_nes_read(nes, ptr) | ((uint16_t)ct2_nes_read(nes, hi) << 8));
        cyc = 5;
        break;
    }
    case 0x20: {
        uint16_t target = read16(nes, nes->pc);
        uint16_t ret = (uint16_t)(nes->pc + 1u);
        ct2_nes_push(nes, (uint8_t)(ret >> 8));
        ct2_nes_push(nes, (uint8_t)(ret & 0xFFu));
        nes->pc = target;
        cyc = 6;
        break;
    }
    case 0x60: {
        uint8_t lo = ct2_nes_pop(nes);
        uint8_t hi = ct2_nes_pop(nes);
        nes->pc = (uint16_t)(((hi << 8) | lo) + 1u);
        cyc = 6;
        break;
    }
    case 0x40: {
        nes->p = (uint8_t)((ct2_nes_pop(nes) & ~CT2_FLAG_B) | CT2_FLAG_U);
        uint8_t lo = ct2_nes_pop(nes);
        uint8_t hi = ct2_nes_pop(nes);
        nes->pc = (uint16_t)((hi << 8) | lo);
        cyc = 6;
        break;
    }
    case 0x00: {
        nes->pc++;
        ct2_nes_push(nes, (uint8_t)(nes->pc >> 8));
        ct2_nes_push(nes, (uint8_t)(nes->pc & 0xFFu));
        ct2_nes_push(nes, (uint8_t)(nes->p | CT2_FLAG_B | CT2_FLAG_U));
        nes->p |= CT2_FLAG_I;
        nes->pc = read16(nes, 0xFFFEu);
        cyc = 7;
        break;
    }
    /* Flags */
    case 0x18: nes->p &= ~CT2_FLAG_C; break;
    case 0x38: nes->p |= CT2_FLAG_C; break;
    case 0x58: nes->p &= ~CT2_FLAG_I; break;
    case 0x78: nes->p |= CT2_FLAG_I; break;
    case 0xB8: nes->p &= ~CT2_FLAG_V; break;
    case 0xD8: nes->p &= ~CT2_FLAG_D; break;
    case 0xF8: nes->p |= CT2_FLAG_D; break;
    /* NOPs (official + common unofficial) */
    case 0xEA: case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA: cyc = 2; break;
    case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: nes->pc++; cyc = 2; break;
    case 0x04: case 0x44: case 0x64: nes->pc++; cyc = 3; break;
    case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: nes->pc++; cyc = 4; break;
    case 0x0C: case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC: nes->pc += 2; cyc = 4; break;
    default: cyc = 2; break;
    }

#undef AM_ZP
#undef AM_ZPX
#undef AM_ZPY
#undef AM_ABS
#undef AM_ABX
#undef AM_ABY
#undef AM_IZX
#undef AM_IZY

    nes->total_cycles += (uint64_t)cyc;
    return cyc;
}

/* ---------- Public Runtime API ---------- */

void ct2_nes_init(ct2_nes_t *nes) {
    memset(nes, 0, sizeof(*nes));
    nes->noise.lfsr = 1;
}

bool ct2_nes_load_rom(ct2_nes_t *nes, const ct2_rom_t *rom) {
    if (!nes || !rom || !rom->prg_rom || rom->prg_size == 0) return false;
    ct2_ines_free(&nes->rom);
    nes->rom = *rom;
    nes->rom.prg_rom = (uint8_t *)malloc(rom->prg_size);
    nes->rom.chr_rom = (uint8_t *)malloc(rom->chr_size);
    if (!nes->rom.prg_rom || !nes->rom.chr_rom) {
        ct2_ines_free(&nes->rom);
        nes->rom_loaded = false;
        return false;
    }
    memcpy(nes->rom.prg_rom, rom->prg_rom, rom->prg_size);
    memcpy(nes->rom.chr_rom, rom->chr_rom, rom->chr_size);
    nes->rom_loaded = true;
    nes->recomp_active = (nes->recomp_fn != NULL && nes->recomp_expected_prg_crc32 == rom->prg_crc32);
    ct2_nes_reset(nes);
    return true;
}

void ct2_nes_destroy(ct2_nes_t *nes) {
    if (!nes) return;
    ct2_ines_free(&nes->rom);
    nes->rom_loaded = false;
}

void ct2_nes_set_recomp(ct2_nes_t *nes, ct2_recomp_fn_t fn, uint32_t expected_prg_crc32) {
    if (!nes) return;
    nes->recomp_fn = fn;
    nes->recomp_expected_prg_crc32 = expected_prg_crc32;
    nes->recomp_active = (nes->rom_loaded && fn != NULL && nes->rom.prg_crc32 == expected_prg_crc32);
}

void ct2_nes_reset(ct2_nes_t *nes) {
    memset(nes->ram, 0, sizeof(nes->ram));
    memset(nes->vram, 0, sizeof(nes->vram));
    memset(nes->oam, 0, sizeof(nes->oam));
    memset(nes->palette, 0, sizeof(nes->palette));
    memset(nes->mmc3_regs, 0, sizeof(nes->mmc3_regs));
    nes->mmc3_regs[6] = 0;
    nes->mmc3_regs[7] = 1;
    nes->mmc3_bank_select = 0;
    nes->mmc3_prg_mode = 0;
    nes->mmc3_chr_mode = 0;
    nes->mmc3_irq_latch = 0;
    nes->mmc3_irq_counter = 0;
    nes->mmc3_irq_reload = false;
    nes->mmc3_irq_enabled = false;
    nes->mmc3_irq_pending = false;
    nes->mirroring = nes->rom.mirroring;

    nes->ppu_ctrl = 0;
    nes->ppu_mask = 0;
    nes->ppu_status = 0;
    nes->oam_addr = 0;
    nes->ppu_v = 0;
    nes->ppu_t = 0;
    nes->ppu_fine_x = 0;
    nes->ppu_w = 0;
    nes->ppu_read_buf = 0;

    nes->a = nes->x = nes->y = 0;
    nes->sp = 0xFDu;
    nes->p = CT2_FLAG_I | CT2_FLAG_U;
    nes->nmi_pending = false;
    nes->irq_pending = false;
    nes->stall_cycles = 0;
    nes->total_cycles = 0;
    nes->noise.lfsr = 1;
    nes->pc = nes->rom_loaded ? read16(nes, 0xFFFCu) : 0x8000u;
}

void ct2_nes_set_input(ct2_nes_t *nes, int player, uint8_t buttons) {
    if (!nes || player < 0 || player > 1) return;
    nes->pad_state[player] = buttons;
}

void ct2_nes_set_palette(ct2_nes_t *nes, ct2_palette_mode_t mode) {
    if (!nes) return;
    nes->palette_mode = mode;
}

size_t ct2_nes_run_frames_audio(ct2_nes_t *nes, int num_frames, int16_t *audio_out, size_t max_samples) {
    if (!nes || !nes->rom_loaded || num_frames <= 0) return 0;
    if (num_frames == 1) {
        ct2_nes_run_frame(nes);
        size_t n = nes->audio_samples;
        if (n > max_samples) n = max_samples;
        if (audio_out && n > 0) {
            memcpy(audio_out, nes->audio_buf, n * sizeof(int16_t));
        }
        return n;
    }

    /* Run multiple frames and downsample/average audio cleanly to 1 frame's duration (~735 samples) */
    int16_t combined[CT2_AUDIO_BUF_CAP];
    size_t total = 0;
    for (int f = 0; f < num_frames; ++f) {
        ct2_nes_run_frame(nes);
        for (size_t i = 0; i < nes->audio_samples && total < CT2_AUDIO_BUF_CAP; ++i) {
            combined[total++] = nes->audio_buf[i];
        }
    }
    if (!audio_out || max_samples == 0 || total == 0) return 0;

    size_t out_n = total / (size_t)num_frames;
    if (out_n > max_samples) out_n = max_samples;
    for (size_t i = 0; i < out_n; ++i) {
        int32_t acc = 0;
        size_t base = i * (size_t)num_frames;
        for (int k = 0; k < num_frames; ++k) {
            acc += combined[base + (size_t)k];
        }
        audio_out[i] = (int16_t)(acc / num_frames);
    }
    return out_n;
}

static void run_scanline_cpu(ct2_nes_t *nes, int target_cycles) {
    int ran = 0;
    while (ran < target_cycles) {
        int c = cpu_step_one(nes);
        apu_step_cycles(nes, c);
        ran += c;
    }
}

void ct2_nes_run_frame(ct2_nes_t *nes) {
    if (!nes || !nes->rom_loaded) return;
    nes->audio_samples = 0;

    /* Pre-render scanline (-1 / 261): clear VBlank, Sprite-0, Overflow */
    nes->ppu_status &= ~(0x80u | 0x40u | 0x20u);
    if (nes->ppu_mask & 0x18u) {
        nes->ppu_v = nes->ppu_t;
    }
    run_scanline_cpu(nes, 114);

    /* 240 visible scanlines (0..239) */
    for (int y = 0; y < CT2_SCREEN_H; ++y) {
        bool rendering = (nes->ppu_mask & 0x18u) != 0;
        if (rendering) {
            /* Copy horizontal scroll bits from t to v */
            nes->ppu_v = (uint16_t)((nes->ppu_v & ~0x041Fu) | (nes->ppu_t & 0x041Fu));
        }
        ppu_render_scanline(nes, y);
        run_scanline_cpu(nes, 85);
        if (rendering) {
            ppu_inc_y(nes);
            mmc3_clock_irq(nes);
        }
        run_scanline_cpu(nes, 29);
    }

    /* Post-render scanline (240) */
    run_scanline_cpu(nes, 114);

    /* VBlank scanlines (241..260) */
    nes->ppu_status |= 0x80u;
    if (nes->ppu_ctrl & 0x80u) {
        nes->nmi_pending = true;
    }
    for (int y = 241; y <= 260; ++y) {
        run_scanline_cpu(nes, 114);
    }

    nes->frame_count++;
}

/* ---------- Save State & SRAM ---------- */

#define CT2_STATE_MAGIC 0x32544353u /* 'SCT2' */

bool ct2_nes_save_state_file(const ct2_nes_t *nes, const char *path) {
    if (!nes || !nes->rom_loaded || !path) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    uint32_t magic = CT2_STATE_MAGIC;
    uint32_t crc = nes->rom.prg_crc32;
    fwrite(&magic, sizeof(magic), 1, f);
    fwrite(&crc, sizeof(crc), 1, f);
    /* Save raw state fields (excluding pointers) */
    fwrite(&nes->a, 1, offsetof(ct2_nes_t, framebuffer) - offsetof(ct2_nes_t, a), f);
    if (nes->rom.chr_is_ram && nes->rom.chr_rom) {
        fwrite(nes->rom.chr_rom, 1, nes->rom.chr_size, f);
    }
    fclose(f);
    return true;
}

bool ct2_nes_load_state_file(ct2_nes_t *nes, const char *path) {
    if (!nes || !nes->rom_loaded || !path) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint32_t magic = 0, crc = 0;
    if (fread(&magic, sizeof(magic), 1, f) != 1 || magic != CT2_STATE_MAGIC) { fclose(f); return false; }
    if (fread(&crc, sizeof(crc), 1, f) != 1 || crc != nes->rom.prg_crc32) { fclose(f); return false; }
    size_t state_sz = offsetof(ct2_nes_t, framebuffer) - offsetof(ct2_nes_t, a);
    if (fread(&nes->a, 1, state_sz, f) != state_sz) { fclose(f); return false; }
    if (nes->rom.chr_is_ram && nes->rom.chr_rom) {
        (void)fread(nes->rom.chr_rom, 1, nes->rom.chr_size, f);
    }
    fclose(f);
    return true;
}

bool ct2_nes_save_sram_file(const ct2_nes_t *nes, const char *path) {
    if (!nes || !path) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fwrite(nes->sram, 1, sizeof(nes->sram), f);
    fclose(f);
    return true;
}

bool ct2_nes_load_sram_file(ct2_nes_t *nes, const char *path) {
    if (!nes || !path) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    (void)fread(nes->sram, 1, sizeof(nes->sram), f);
    fclose(f);
    return true;
}
