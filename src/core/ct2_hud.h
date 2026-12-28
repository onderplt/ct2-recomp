#ifndef CT2_HUD_H
#define CT2_HUD_H

#include "ct2_mod.h"
#include "nes_runtime.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Draw a crisp, non-intrusive Tactical / Hidden-Stats HUD strip at the top
 * of the upscaled 512x(448/480) framebuffer.
 * Shows: Guts, Player vs Enemy Power comparison, Win-Chance estimate,
 * Replay indicator, and active Roster/Mod badge. */
void ct2_hud_draw(const ct2_nes_t *nes,
                  const ct2_mod_t *mod,
                  bool is_replaying,
                  uint32_t *fb, int width, int height, int stride,
                  bool to_abgr);

#ifdef __cplusplus
}
#endif

#endif /* CT2_HUD_H */
