#include "ct2_campaign.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Clean Exhibition team presets (mapped to CT2's internal stage/team IDs 0..15) */
static const char *k_builtin_teams[] = {
    "01 - Sao Paulo Club",
    "02 - Rio Youth",
    "03 - Nankatsu SC",
    "04 - Toho Academy",
    "05 - Furano FC",
    "06 - Musashi FC",
    "07 - Otomo / Kunimi",
    "08 - Japan Youth",
    "09 - Italy Youth",
    "10 - France Youth",
    "11 - Netherlands Youth",
    "12 - Argentina Youth",
    "13 - Uruguay Youth",
    "14 - Germany Youth",
    "15 - Brazil Youth",
    "16 - World All-Stars"
};

size_t ct2_builtin_team_count(void) {
    return sizeof(k_builtin_teams) / sizeof(k_builtin_teams[0]);
}

const char *ct2_builtin_team_name(size_t idx) {
    size_t n = ct2_builtin_team_count();
    return (idx < n) ? k_builtin_teams[idx] : "Unknown Team";
}

static void init_campaign_defaults(ct2_campaign_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->title, sizeof(c->title), "Default Custom Cup");
    snprintf(c->author, sizeof(c->author), "CT2-Recomp");
    snprintf(c->description, sizeof(c->description), "3-Match Custom Tournament (editable via JSON)");

    /* Default CT2 JP RAM hook addresses (overrideable in campaign JSON "ram_map") */
    c->addr_stage_id      = 0x0028u;
    c->addr_home_team     = 0x0029u;
    c->addr_away_team     = 0x002Au;
    c->addr_cutscene_flag = 0x002Bu;

    /* Built-in 3-stage example campaign so Custom Campaign works out of the box */
    c->stage_count = 3;

    c->stages[0].id = 1;
    snprintf(c->stages[0].title, sizeof(c->stages[0].title), "Quarterfinal: Opening Clash");
    c->stages[0].home_team_id = 7; /* Japan Youth */
    c->stages[0].away_team_id = 8; /* Italy Youth */
    snprintf(c->stages[0].home_name, sizeof(c->stages[0].home_name), "Japan Youth");
    snprintf(c->stages[0].away_name, sizeof(c->stages[0].away_name), "Italy Youth");
    c->stages[0].rom_stage_id = 18;
    c->stages[0].default_anim_speed = 0;
    c->stages[0].pre_count = 2;
    snprintf(c->stages[0].pre_cutscene[0].speaker, CT2_MAX_SPEAKER_LEN, "Coach");
    snprintf(c->stages[0].pre_cutscene[0].text, CT2_MAX_LINE_LEN, "Welcome to the Custom Cup! Watch out for their counter-attacks.");
    snprintf(c->stages[0].pre_cutscene[1].speaker, CT2_MAX_SPEAKER_LEN, "Captain #10");
    snprintf(c->stages[0].pre_cutscene[1].text, CT2_MAX_LINE_LEN, "We won't lose here. Let's win the opening match!");

    c->stages[1].id = 2;
    snprintf(c->stages[1].title, sizeof(c->stages[1].title), "Semifinal: European Wall");
    c->stages[1].home_team_id = 7;
    c->stages[1].away_team_id = 13; /* Germany Youth */
    snprintf(c->stages[1].home_name, sizeof(c->stages[1].home_name), "Japan Youth");
    snprintf(c->stages[1].away_name, sizeof(c->stages[1].away_name), "Germany Youth");
    c->stages[1].rom_stage_id = 26;
    c->stages[1].default_anim_speed = 0;
    c->stages[1].pre_count = 1;
    snprintf(c->stages[1].pre_cutscene[0].speaker, CT2_MAX_SPEAKER_LEN, "Rival Captain");
    snprintf(c->stages[1].pre_cutscene[0].text, CT2_MAX_LINE_LEN, "Show me if your shots can break through our defense!");

    c->stages[2].id = 3;
    snprintf(c->stages[2].title, sizeof(c->stages[2].title), "Grand Final: World Summit");
    c->stages[2].home_team_id = 7;
    c->stages[2].away_team_id = 14; /* Brazil Youth */
    snprintf(c->stages[2].home_name, sizeof(c->stages[2].home_name), "Japan Youth");
    snprintf(c->stages[2].away_name, sizeof(c->stages[2].away_name), "Brazil Youth");
    c->stages[2].rom_stage_id = 32;
    c->stages[2].default_anim_speed = 0;
    c->stages[2].pre_count = 2;
    snprintf(c->stages[2].pre_cutscene[0].speaker, CT2_MAX_SPEAKER_LEN, "Final Ace");
    snprintf(c->stages[2].pre_cutscene[0].text, CT2_MAX_LINE_LEN, "At last we meet in the Final. Give it everything you have!");
    snprintf(c->stages[2].pre_cutscene[1].speaker, CT2_MAX_SPEAKER_LEN, "Captain #10");
    snprintf(c->stages[2].pre_cutscene[1].text, CT2_MAX_LINE_LEN, "This is the match we trained for. Kick off!");

    c->loaded = true;
}

void ct2_session_init(ct2_session_t *sess) {
    memset(sess, 0, sizeof(*sess));
    sess->mode = CT2_MODE_STORY;
    sess->exhibition_home_team = 7;
    sess->exhibition_away_team = 14;
    init_campaign_defaults(&sess->campaign);
}

void ct2_session_set_story(ct2_session_t *sess) {
    if (!sess) return;
    sess->mode = CT2_MODE_STORY;
}

void ct2_session_set_exhibition(ct2_session_t *sess, uint8_t home_team, uint8_t away_team, bool skip_cutscenes) {
    if (!sess) return;
    sess->mode = CT2_MODE_EXHIBITION;
    sess->exhibition_home_team = home_team;
    sess->exhibition_away_team = away_team;
    sess->skip_rom_cutscenes = skip_cutscenes;
}

void ct2_session_set_campaign_stage(ct2_session_t *sess, size_t stage_idx) {
    if (!sess) return;
    sess->mode = CT2_MODE_CUSTOM_CAMPAIGN;
    if (sess->campaign.stage_count > 0) {
        sess->current_stage = stage_idx % sess->campaign.stage_count;
        sess->skip_rom_cutscenes = sess->campaign.stages[sess->current_stage].skip_rom_cutscenes;
    } else {
        sess->current_stage = 0;
    }
}

void ct2_session_tick_hooks(const ct2_session_t *sess, ct2_nes_t *nes) {
    if (!sess || !nes || !nes->rom_loaded) return;
    if (sess->mode == CT2_MODE_STORY) return;

    const ct2_campaign_t *c = &sess->campaign;
    if (sess->mode == CT2_MODE_EXHIBITION) {
        if (c->addr_home_team < 0x2000u)
            nes->ram[c->addr_home_team & 0x07FFu] = sess->exhibition_home_team;
        if (c->addr_away_team < 0x2000u)
            nes->ram[c->addr_away_team & 0x07FFu] = sess->exhibition_away_team;
    } else if (sess->mode == CT2_MODE_CUSTOM_CAMPAIGN && sess->current_stage < c->stage_count) {
        const ct2_campaign_stage_t *st = &c->stages[sess->current_stage];
        if (c->addr_stage_id < 0x2000u)
            nes->ram[c->addr_stage_id & 0x07FFu] = st->rom_stage_id;
        if (c->addr_home_team < 0x2000u)
            nes->ram[c->addr_home_team & 0x07FFu] = st->home_team_id;
        if (c->addr_away_team < 0x2000u)
            nes->ram[c->addr_away_team & 0x07FFu] = st->away_team_id;
    }
}

/* ---------- Lightweight JSON Parser for Custom Campaign Files ---------- */

static void skip_ws(const char **p, const char *end) {
    while (*p < end && (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n')) (*p)++;
}

static bool parse_str(const char **p, const char *end, char *out, size_t cap) {
    skip_ws(p, end);
    if (*p >= end || **p != '"') return false;
    (*p)++;
    size_t i = 0;
    while (*p < end && **p != '"') {
        char ch = *(*p)++;
        if (ch == '\\' && *p < end) ch = *(*p)++;
        if (out && i + 1 < cap) out[i++] = ch;
    }
    if (out && cap > 0) out[i] = '\0';
    if (*p < end && **p == '"') { (*p)++; return true; }
    return false;
}

static bool parse_num(const char **p, const char *end, int64_t *out) {
    skip_ws(p, end);
    if (*p >= end) return false;
    bool q = (**p == '"');
    if (q) (*p)++;
    const char *s = *p;
    char *after = NULL;
    long long v = strtoll(s, &after, 0);
    if (after == s) return false;
    *p = after;
    if (q && *p < end && **p == '"') (*p)++;
    *out = (int64_t)v;
    return true;
}

static bool parse_bool_val(const char **p, const char *end, bool *out) {
    skip_ws(p, end);
    if (*p + 4 <= end && strncmp(*p, "true", 4) == 0)  { *p += 4; *out = true; return true; }
    if (*p + 5 <= end && strncmp(*p, "false", 5) == 0) { *p += 5; *out = false; return true; }
    return false;
}

static void skip_val(const char **p, const char *end);

static void skip_obj(const char **p, const char *end) {
    if (*p >= end || **p != '{') return;
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == '}') { (*p)++; return; }
        char d[8];
        if (!parse_str(p, end, d, sizeof(d))) { (*p)++; continue; }
        skip_ws(p, end);
        if (*p < end && **p == ':') (*p)++;
        skip_val(p, end);
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

static void skip_arr(const char **p, const char *end) {
    if (*p >= end || **p != '[') return;
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == ']') { (*p)++; return; }
        skip_val(p, end);
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

static void skip_val(const char **p, const char *end) {
    skip_ws(p, end);
    if (*p >= end) return;
    if (**p == '"') parse_str(p, end, NULL, 0);
    else if (**p == '{') skip_obj(p, end);
    else if (**p == '[') skip_arr(p, end);
    else while (*p < end && **p != ',' && **p != '}' && **p != ']' && !isspace((unsigned char)**p)) (*p)++;
}

static size_t parse_cutscene_arr(const char **p, const char *end, ct2_cutscene_line_t *lines, size_t max_lines) {
    size_t count = 0;
    skip_ws(p, end);
    if (*p >= end || **p != '[') { skip_val(p, end); return 0; }
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == ']') { (*p)++; return count; }
        if (*p < end && **p == '{') {
            ct2_cutscene_line_t ln;
            memset(&ln, 0, sizeof(ln));
            (*p)++;
            while (*p < end) {
                skip_ws(p, end);
                if (*p < end && **p == '}') { (*p)++; break; }
                char key[24] = {0};
                if (!parse_str(p, end, key, sizeof(key))) break;
                skip_ws(p, end);
                if (*p < end && **p == ':') (*p)++;
                if (strcmp(key, "speaker") == 0) parse_str(p, end, ln.speaker, sizeof(ln.speaker));
                else if (strcmp(key, "text") == 0) parse_str(p, end, ln.text, sizeof(ln.text));
                else skip_val(p, end);
                skip_ws(p, end);
                if (*p < end && **p == ',') (*p)++;
            }
            if (count < max_lines) lines[count++] = ln;
        } else {
            skip_val(p, end);
        }
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
    return count;
}

static void parse_stages(const char **p, const char *end, ct2_campaign_t *out) {
    out->stage_count = 0;
    skip_ws(p, end);
    if (*p >= end || **p != '[') { skip_val(p, end); return; }
    (*p)++;
    while (*p < end) {
        skip_ws(p, end);
        if (*p < end && **p == ']') { (*p)++; return; }
        if (*p < end && **p == '{') {
            ct2_campaign_stage_t st;
            memset(&st, 0, sizeof(st));
            st.id = (uint8_t)(out->stage_count + 1);
            (*p)++;
            while (*p < end) {
                skip_ws(p, end);
                if (*p < end && **p == '}') { (*p)++; break; }
                char key[32] = {0};
                if (!parse_str(p, end, key, sizeof(key))) break;
                skip_ws(p, end);
                if (*p < end && **p == ':') (*p)++;
                int64_t iv = 0;
                bool bv = false;
                if (strcmp(key, "title") == 0)            parse_str(p, end, st.title, sizeof(st.title));
                else if (strcmp(key, "home_name") == 0)   parse_str(p, end, st.home_name, sizeof(st.home_name));
                else if (strcmp(key, "away_name") == 0)   parse_str(p, end, st.away_name, sizeof(st.away_name));
                else if (strcmp(key, "pre_cutscene") == 0)  st.pre_count = parse_cutscene_arr(p, end, st.pre_cutscene, CT2_MAX_CUTSCENE_LINES);
                else if (strcmp(key, "post_cutscene") == 0) st.post_count = parse_cutscene_arr(p, end, st.post_cutscene, CT2_MAX_CUTSCENE_LINES);
                else if (strcmp(key, "skip_rom_cutscenes") == 0 && parse_bool_val(p, end, &bv)) st.skip_rom_cutscenes = bv;
                else if (parse_num(p, end, &iv)) {
                    if (strcmp(key, "home_team_id") == 0)       st.home_team_id = (uint8_t)iv;
                    else if (strcmp(key, "away_team_id") == 0)  st.away_team_id = (uint8_t)iv;
                    else if (strcmp(key, "rom_stage_id") == 0)  st.rom_stage_id = (uint8_t)iv;
                    else if (strcmp(key, "anim_speed") == 0)    st.default_anim_speed = (uint8_t)(iv & 3);
                } else {
                    skip_val(p, end);
                }
                skip_ws(p, end);
                if (*p < end && **p == ',') (*p)++;
            }
            if (out->stage_count < CT2_MAX_STAGES) {
                out->stages[out->stage_count++] = st;
            }
        } else {
            skip_val(p, end);
        }
        skip_ws(p, end);
        if (*p < end && **p == ',') (*p)++;
    }
}

bool ct2_campaign_load_json(const char *json_text, size_t len, ct2_campaign_t *out, char *err, size_t err_cap) {
    init_campaign_defaults(out);
    if (!json_text || len == 0) {
        if (err && err_cap) snprintf(err, err_cap, "Empty campaign JSON");
        return false;
    }
    const char *p = json_text;
    const char *end = json_text + len;
    skip_ws(&p, end);
    if (p >= end || *p != '{') {
        if (err && err_cap) snprintf(err, err_cap, "Invalid campaign JSON");
        return false;
    }
    p++;
    while (p < end) {
        skip_ws(&p, end);
        if (p < end && *p == '}') {
            out->loaded = (out->stage_count > 0);
            return out->loaded;
        }
        char key[32] = {0};
        if (!parse_str(&p, end, key, sizeof(key))) break;
        skip_ws(&p, end);
        if (p < end && *p == ':') p++;
        if (strcmp(key, "title") == 0)            parse_str(&p, end, out->title, sizeof(out->title));
        else if (strcmp(key, "author") == 0)      parse_str(&p, end, out->author, sizeof(out->author));
        else if (strcmp(key, "description") == 0) parse_str(&p, end, out->description, sizeof(out->description));
        else if (strcmp(key, "stages") == 0)      parse_stages(&p, end, out);
        else skip_val(&p, end);
        skip_ws(&p, end);
        if (p < end && *p == ',') p++;
    }
    if (err && err_cap) snprintf(err, err_cap, "Malformed campaign JSON");
    return false;
}

bool ct2_campaign_load_file(const char *path, ct2_campaign_t *out, char *err, size_t err_cap) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err && err_cap) snprintf(err, err_cap, "Cannot open campaign file");
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0 || sz > 2 * 1024 * 1024) { fclose(f); return false; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return false; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[got] = '\0';
    bool ok = ct2_campaign_load_json(buf, got, out, err, err_cap);
    free(buf);
    return ok;
}
