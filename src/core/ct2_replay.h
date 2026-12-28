#ifndef CT2_REPLAY_H
#define CT2_REPLAY_H

#include "nes_runtime.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 10-second rolling Instant Goal Replay (2 x 5-second segments = up to 600 frames) */
#define CT2_REPLAY_SEG_FRAMES 300

typedef struct {
    bool     valid;
    uint8_t  state_blob[sizeof(ct2_nes_t)];
    size_t   state_len;
    uint8_t  inputs[CT2_REPLAY_SEG_FRAMES];
    size_t   frame_count;
} ct2_replay_seg_t;

typedef struct {
    ct2_replay_seg_t seg[2];
    int              cur_seg;

    bool             replaying;
    int              play_seg;
    size_t           play_idx;
    bool             play_has_second;

    /* Live state saved before starting replay so gameplay resumes seamlessly */
    uint8_t          saved_live_blob[sizeof(ct2_nes_t)];
    size_t           saved_live_len;
} ct2_replay_t;

void ct2_replay_init(ct2_replay_t *rp);
void ct2_replay_reset(ct2_replay_t *rp);

/* Call once per live frame BEFORE ct2_nes_run_frame to record input + periodic keyframe */
void ct2_replay_record(ct2_replay_t *rp, const ct2_nes_t *nes, uint8_t p1_input);

/* Start replaying the last 5-10 seconds (e.g. after scoring a goal!). Returns false if no recording yet. */
bool ct2_replay_start(ct2_replay_t *rp, ct2_nes_t *nes);

/* Stop replay early and restore the exact live moment before replay started */
void ct2_replay_stop(ct2_replay_t *rp, ct2_nes_t *nes);

/* Fetch next recorded input during replay; automatically restores live state when finished */
bool ct2_replay_step_input(ct2_replay_t *rp, ct2_nes_t *nes, uint8_t *out_input);

#ifdef __cplusplus
}
#endif

#endif /* CT2_REPLAY_H */
