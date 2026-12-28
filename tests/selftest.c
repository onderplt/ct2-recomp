#include "ines.h"
#include "patcher.h"
#include "ct2_mod.h"
#include "ct2_replay.h"
#include "nes_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define EXPECT(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        g_failures++; \
    } else { \
        printf("[PASS] %s\n", msg); \
    } \
} while (0)

static void test_ips_patcher(void) {
    uint8_t src[16] = "Hello, World!!!";
    /* IPS: "PATCH" + offset(0x000007) + size(5) + "Tsuba" + "EOF" */
    uint8_t ips[] = {
        'P','A','T','C','H',
        0x00, 0x00, 0x07,
        0x00, 0x05,
        'T','s','u','b','a',
        'E','O','F'
    };
    uint8_t *out = NULL;
    size_t out_len = 0;
    char err[128] = {0};
    bool ok = ct2_patch_apply(src, sizeof(src), ips, sizeof(ips), &out, &out_len, err, sizeof(err));
    EXPECT(ok && out_len == sizeof(src) && memcmp(out, "Hello, Tsuba!!!", 15) == 0,
           "IPS patcher applies hunk correctly");
    free(out);
}

static void test_mmc3_runtime_smoke(void) {
    /* Build a minimal valid synthetic iNES Mapper 4 (MMC3) ROM: 32KB PRG + 8KB CHR */
    size_t total = 16 + 32768 + 8192;
    uint8_t *buf = (uint8_t *)calloc(1, total);
    buf[0] = 'N'; buf[1] = 'E'; buf[2] = 'S'; buf[3] = 0x1A;
    buf[4] = 2;    /* 2 * 16KB = 32KB PRG (4 x 8KB banks) */
    buf[5] = 1;    /* 1 * 8KB CHR */
    buf[6] = 0x41; /* Mapper 4 (MMC3) + vertical mirroring */
    buf[7] = 0x00;

    /* Put a tiny 6502 loop in last 8KB bank ($E000 -> offset 16 + 24576):
       LDA #$42; STA $00; INX; JMP $E000 */
    size_t last_bank = 16 + 24576;
    buf[last_bank + 0] = 0xA9; buf[last_bank + 1] = 0x42; /* LDA #$42 */
    buf[last_bank + 2] = 0x85; buf[last_bank + 3] = 0x00; /* STA $00 */
    buf[last_bank + 4] = 0xE8;                            /* INX */
    buf[last_bank + 5] = 0x4C; buf[last_bank + 6] = 0x00; buf[last_bank + 7] = 0xE0; /* JMP $E000 */
    /* Reset vector at $FFFC -> $E000 */
    buf[last_bank + 0x1FFC] = 0x00;
    buf[last_bank + 0x1FFD] = 0xE0;

    ct2_rom_t rom;
    char err[128] = {0};
    bool loaded = ct2_ines_load_memory(buf, total, &rom, err, sizeof(err));
    EXPECT(loaded && rom.mapper == 4 && rom.prg_size == 32768, "iNES Mapper 4 loader parses synthetic MMC3 ROM");

    ct2_nes_t nes;
    ct2_nes_init(&nes);
    EXPECT(ct2_nes_load_rom(&nes, &rom), "NES runtime loads synthetic MMC3 ROM");

    /* Test JSON Roster/Mod loader + RAM override */
    const char *sample_json =
        "{\"name\":\"Test Roster\",\"players\":[{\"id\":1,\"name\":\"Tsubasa\",\"guts\":999,\"shot\":45}],"
        "\"ram_overrides\":[{\"addr\":\"0x0010\",\"value\":77,\"freeze\":true}]}";
    ct2_mod_t mod;
    bool mok = ct2_mod_load_json(sample_json, strlen(sample_json), &mod, err, sizeof(err));
    EXPECT(mok && mod.loaded && mod.player_count == 1 && mod.ram_patch_count == 1,
           "JSON roster/mod parser loads players and RAM overrides");
    ct2_mod_tick_ram(&mod, &nes);
    EXPECT(nes.ram[0x10] == 77, "Roster RAM override applies cleanly");

    /* Test Instant Replay record & start */
    ct2_replay_t rp;
    ct2_replay_init(&rp);
    ct2_replay_record(&rp, &nes, CT2_BTN_A);
    ct2_nes_run_frame(&nes);
    EXPECT(nes.ram[0x00] == 0x42 && nes.frame_count == 1 && nes.audio_samples > 0,
           "6502 CPU + PPU + APU execute a full frame cleanly");
    EXPECT(ct2_replay_start(&rp, &nes) && rp.replaying, "Instant Goal Replay starts cleanly");
    uint8_t r_in = 0;
    EXPECT(ct2_replay_step_input(&rp, &nes, &r_in) && r_in == CT2_BTN_A, "Replay feeds recorded input");
    ct2_replay_stop(&rp, &nes);
    EXPECT(!rp.replaying, "Instant Goal Replay stops and restores live state");

    ct2_nes_destroy(&nes);
    ct2_ines_free(&rom);
    free(buf);
}

int main(void) {
    test_ips_patcher();
    test_mmc3_runtime_smoke();
    if (g_failures == 0) {
        printf("\nALL SELFTESTS PASSED!\n");
        return 0;
    }
    fprintf(stderr, "\n%d TEST(S) FAILED!\n", g_failures);
    return 1;
}
