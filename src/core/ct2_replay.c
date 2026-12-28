#include "ct2_replay.h"

#include <string.h>

static size_t capture_state(const ct2_nes_t *nes, uint8_t *dst, size_t cap) {
    size_t sz = offsetof(ct2_nes_t, framebuffer) - offsetof(ct2_nes_t, a);
    if (sz > cap) return 0;
    memcpy(dst, &nes->a, sz);
    return sz;
}

static void restore_state(ct2_nes_t *nes, const uint8_t *src, size_t len) {
    size_t sz = offsetof(ct2_nes_t, framebuffer) - offsetof(ct2_nes_t, a);
    if (len != sz) return;
    memcpy(&nes->a, src, sz);
}

void ct2_replay_init(ct2_replay_t *rp) {
    memset(rp, 0, sizeof(*rp));
}

void ct2_replay_reset(ct2_replay_t *rp) {
    memset(rp, 0, sizeof(*rp));
}

void ct2_replay_record(ct2_replay_t *rp, const ct2_nes_t *nes, uint8_t p1_input) {
    if (!rp || !nes || !nes->rom_loaded || rp->replaying) return;

    ct2_replay_seg_t *s = &rp->seg[rp->cur_seg];
    if (!s->valid || s->frame_count >= CT2_REPLAY_SEG_FRAMES) {
        if (s->valid && s->frame_count >= CT2_REPLAY_SEG_FRAMES) {
            rp->cur_seg ^= 1;
            s = &rp->seg[rp->cur_seg];
        }
        s->state_len = capture_state(nes, s->state_blob, sizeof(s->state_blob));
        s->frame_count = 0;
        s->valid = (s->state_len > 0);
    }

    if (s->valid && s->frame_count < CT2_REPLAY_SEG_FRAMES) {
        s->inputs[s->frame_count++] = p1_input;
    }
}

bool ct2_replay_start(ct2_replay_t *rp, ct2_nes_t *nes) {
    if (!rp || !nes || !nes->rom_loaded || rp->replaying) return false;

    int prev = rp->cur_seg ^ 1;
    int start_seg = rp->seg[prev].valid ? prev : rp->cur_seg;
    if (!rp->seg[start_seg].valid || rp->seg[start_seg].frame_count == 0) {
        return false;
    }

    rp->saved_live_len = capture_state(nes, rp->saved_live_blob, sizeof(rp->saved_live_blob));
    rp->play_seg = start_seg;
    rp->play_idx = 0;
    rp->play_has_second = (start_seg == prev && rp->seg[rp->cur_seg].valid && rp->seg[rp->cur_seg].frame_count > 0);
    rp->replaying = true;

    restore_state(nes, rp->seg[start_seg].state_blob, rp->seg[start_seg].state_len);
    return true;
}

void ct2_replay_stop(ct2_replay_t *rp, ct2_nes_t *nes) {
    if (!rp || !nes || !rp->replaying) return;
    restore_state(nes, rp->saved_live_blob, rp->saved_live_len);
    rp->replaying = false;
}

bool ct2_replay_step_input(ct2_replay_t *rp, ct2_nes_t *nes, uint8_t *out_input) {
    if (!rp || !nes || !rp->replaying) return false;

    ct2_replay_seg_t *s = &rp->seg[rp->play_seg];
    if (rp->play_idx >= s->frame_count) {
        if (rp->play_has_second) {
            rp->play_has_second = false;
            rp->play_seg = rp->cur_seg;
            rp->play_idx = 0;
            s = &rp->seg[rp->play_seg];
        } else {
            ct2_replay_stop(rp, nes);
            return false;
        }
    }

    *out_input = s->inputs[rp->play_idx++];
    return true;
}
