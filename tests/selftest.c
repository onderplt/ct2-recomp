#include "ines.h"
#include "patcher.h"
#include "ct2_mod.h"
#include "ct2_campaign.h"
#include "nes_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define EXPECT(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        fflush(stderr); \
        g_failures++; \
    } else { \
        printf("[PASS] %s\n", msg); \
        fflush(stdout); \
    } \
} while (0)

static void test_ips_patcher(void) {
    uint8_t src[16] = "Hello, World!!!";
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

static void test_mmc3_and_campaign(void) {
    size_t total = 16 + 32768 + 8192;
    uint8_t *buf = (uint8_t *)calloc(1, total);
    buf[0] = 'N'; buf[1] = 'E'; buf[2] = 'S'; buf[3] = 0x1A;
    buf[4] = 2;
    buf[5] = 1;
    buf[6] = 0x41;
    buf[7] = 0x00;

    size_t last_bank = 16 + 24576;
    buf[last_bank + 0] = 0xA9; buf[last_bank + 1] = 0x42;
    buf[last_bank + 2] = 0x85; buf[last_bank + 3] = 0x00;
    buf[last_bank + 4] = 0xE8;
    buf[last_bank + 5] = 0x4C; buf[last_bank + 6] = 0x00; buf[last_bank + 7] = 0xE0;
    buf[last_bank + 0x1FFC] = 0x00;
    buf[last_bank + 0x1FFD] = 0xE0;

    ct2_rom_t rom;
    char err[128] = {0};
    bool loaded = ct2_ines_load_memory(buf, total, &rom, err, sizeof(err));
    EXPECT(loaded && rom.mapper == 4 && rom.prg_size == 32768, "iNES Mapper 4 loader parses synthetic MMC3 ROM");

    ct2_nes_t *nes = (ct2_nes_t *)calloc(1, sizeof(ct2_nes_t));
    ct2_nes_init(nes);
    EXPECT(ct2_nes_load_rom(nes, &rom), "NES runtime loads synthetic MMC3 ROM");

    /* Test JSON Roster/Mod loader + RAM override */
    const char *sample_json =
        "{\"name\":\"Test Roster\",\"players\":[{\"id\":1,\"name\":\"Captain\",\"guts\":999,\"shot\":45}],"
        "\"ram_overrides\":[{\"addr\":\"0x0010\",\"value\":77,\"freeze\":true}]}";
    ct2_mod_t *mod = (ct2_mod_t *)calloc(1, sizeof(ct2_mod_t));
    bool mok = ct2_mod_load_json(sample_json, strlen(sample_json), mod, err, sizeof(err));
    if (!mok) fprintf(stderr, "  mod_err=%s\n", err);
    EXPECT(mok && mod->loaded && mod->player_count == 1 && mod->ram_patch_count == 1,
           "JSON roster/mod parser loads players and RAM overrides");
    ct2_mod_tick_ram(mod, nes);
    EXPECT(nes->ram[0x10] == 77, "Roster RAM override applies cleanly");
    free(mod);

    /* Test Custom Campaign JSON + Exhibition & Stage hooks */
    const char *camp_json =
        "{\"title\":\"Custom Cup\",\"stages\":[{\"title\":\"Final\",\"home_team_id\":7,\"away_team_id\":14,"
        "\"home_name\":\"Japan\",\"away_name\":\"Brazil\",\"rom_stage_id\":32,"
        "\"pre_cutscene\":[{\"speaker\":\"Coach\",\"text\":\"Kick off!\"}]}]}";
    ct2_session_t *sess = (ct2_session_t *)calloc(1, sizeof(ct2_session_t));
    ct2_session_init(sess);
    bool cok = ct2_campaign_load_json(camp_json, strlen(camp_json), &sess->campaign, err, sizeof(err));
    if (!cok) fprintf(stderr, "  camp_err=%s\n", err);
    EXPECT(cok && sess->campaign.stage_count == 1 && sess->campaign.stages[0].pre_count == 1,
           "Custom Campaign JSON loads stages and cutscenes");
    ct2_session_set_campaign_stage(sess, 0);
    ct2_session_tick_hooks(sess, nes);
    EXPECT(nes->ram[sess->campaign.addr_stage_id & 0x7FFu] == 32 &&
           nes->ram[sess->campaign.addr_away_team & 0x7FFu] == 14,
           "Custom Campaign stage hook writes match/team IDs");
    free(sess);

    ct2_nes_run_frame(nes);
    EXPECT(nes->ram[0x00] == 0x42 && nes->frame_count == 1 && nes->audio_samples > 0,
           "6502 CPU + PPU + APU execute a full frame cleanly");

    ct2_nes_destroy(nes);
    free(nes);
    ct2_ines_free(&rom);
    free(buf);
}

int main(void) {
    test_ips_patcher();
    test_mmc3_and_campaign();
    if (g_failures == 0) {
        printf("\nALL SELFTESTS PASSED!\n");
        return 0;
    }
    fprintf(stderr, "\n%d TEST(S) FAILED!\n", g_failures);
    return 1;
}
