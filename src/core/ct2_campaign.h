#ifndef CT2_CAMPAIGN_H
#define CT2_CAMPAIGN_H

#include "ct2_mod.h"
#include "nes_runtime.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CT2_MAX_STAGES        32
#define CT2_MAX_CUTSCENE_LINES 8
#define CT2_MAX_LINE_LEN      160
#define CT2_MAX_SPEAKER_LEN   32

typedef enum {
    CT2_MODE_STORY           = 0,
    CT2_MODE_EXHIBITION      = 1,
    CT2_MODE_CUSTOM_CAMPAIGN = 2
} ct2_game_mode_t;

typedef struct {
    char speaker[CT2_MAX_SPEAKER_LEN];
    char text[CT2_MAX_LINE_LEN];
} ct2_cutscene_line_t;

typedef struct {
    uint8_t id;
    char    title[48];
    uint8_t home_team_id;
    uint8_t away_team_id;
    char    home_name[32];
    char    away_name[32];
    uint8_t rom_stage_id;       /* CT2 story match index (0..32) to hook */
    uint8_t default_anim_speed; /* 0=1x, 1=1.5x, 2=2x, 3=3x */
    bool    skip_rom_cutscenes;

    ct2_cutscene_line_t pre_cutscene[CT2_MAX_CUTSCENE_LINES];
    size_t              pre_count;

    ct2_cutscene_line_t post_cutscene[CT2_MAX_CUTSCENE_LINES];
    size_t              post_count;
} ct2_campaign_stage_t;

typedef struct {
    bool    loaded;
    char    title[64];
    char    author[48];
    char    description[160];

    /* Configurable NES RAM hook addresses (defaults target CT2 JP) */
    uint16_t addr_stage_id;
    uint16_t addr_home_team;
    uint16_t addr_away_team;
    uint16_t addr_cutscene_flag;

    ct2_campaign_stage_t stages[CT2_MAX_STAGES];
    size_t               stage_count;
} ct2_campaign_t;

typedef struct {
    ct2_game_mode_t mode;
    uint8_t         exhibition_home_team;
    uint8_t         exhibition_away_team;
    bool            skip_rom_cutscenes;
    size_t          current_stage;
    ct2_campaign_t  campaign;
} ct2_session_t;

/* Built-in default team name lookup (generic/clean IDs 0..15 for Exhibition selector) */
size_t      ct2_builtin_team_count(void);
const char *ct2_builtin_team_name(size_t idx);

/* Lifecycle */
void ct2_session_init(ct2_session_t *sess);

/* Load a Custom Campaign JSON buffer or file */
bool ct2_campaign_load_json(const char *json_text, size_t len, ct2_campaign_t *out, char *err, size_t err_cap);
bool ct2_campaign_load_file(const char *path, ct2_campaign_t *out, char *err, size_t err_cap);

/* Configure Exhibition or Custom Campaign mode */
void ct2_session_set_story(ct2_session_t *sess);
void ct2_session_set_exhibition(ct2_session_t *sess, uint8_t home_team, uint8_t away_team, bool skip_cutscenes);
void ct2_session_set_campaign_stage(ct2_session_t *sess, size_t stage_idx);

/* Apply match/team/stage RAM hooks during gameplay */
void ct2_session_tick_hooks(const ct2_session_t *sess, ct2_nes_t *nes);

#ifdef __cplusplus
}
#endif

#endif /* CT2_CAMPAIGN_H */
