#ifndef DISPLAY_EDGE_GLOW_H
#define DISPLAY_EDGE_GLOW_H

#include <Arduino.h>
#include <LovyanGFX.hpp>
#include "config.h"

// Edge glow: animated border light announcing print complete, print failed, or
// a printer error. The controller latches per-slot events from the edge
// handlers and only animates while the display loop reports that slot on an
// eligible screen - the finished screen, the printing screen kept up after
// finish / showing FAILED, and for an error episode also the idle and error
// screens (glowScreenEligible() in display_ui.cpp owns that set).
// Round displays draw a rim ring instead of a border band; the renderers are
// two whole-file #if branches in display_edge_glow.cpp, not no-ops.

enum GlowEvent : uint8_t {
  GLOW_EV_FINISH = 0,   // color from settings (single color / rainbow)
  GLOW_EV_FAILED = 1,   // always red, settings only pick style/duration
  GLOW_EV_ERROR  = 2,   // printer error; caller passes the severity colour
};

// Latch an event for a printer slot. No-op when the effect is disabled.
// `color` is only read for GLOW_EV_ERROR, whose hue is the error's severity
// rather than anything the user picked. A pending FINISH or FAILED is never
// downgraded to an error - those announce the outcome of a whole print and
// are the rarer, bigger news.
void glowNotifyEvent(uint8_t slot, GlowEvent ev, uint16_t color = 0);

// True while the armed or animating episode is a printer error. The eligible
// screen set is wider for those: an error can be raised on a printer that is
// merely idle, and opening the error screen must not cancel the very glow that
// announced it.
bool glowIsErrorEpisode();

// Drop a slot's latch (its printer left FINISH/FAILED); also stops the
// animation if that slot is the one on screen.
void glowClearSlot(uint8_t slot);

// Drop a slot's ERROR latch / episode only, leaving a pending or running
// FINISH / FAILED alone. Called when the slot's error badge goes inactive: the
// fault cleared, so the glow has nothing left to announce.
void glowClearError(uint8_t slot);

// Stop the animation and clear the on-screen slot's latch (user input,
// screen change, glow disabled live).
void glowDismiss();

// True while the band is being drawn - used to speed up the display tick and
// to suppress the top LED progress bar / shimmer that share the top edge.
bool glowIsActive();

// True while an episode is armed at all, including the dark pause between
// reminder pulses (PHASE_REMIND, nothing on screen). Dismissal triggers
// (button press, screen change) must check this one - glowIsActive() would
// let a reminder survive a dismissal that lands in the pause.
bool glowIsArmed();

// Advance + draw. Called every display-loop pass while `slot` is displayed on
// an eligible screen; paces itself internally (GLOW_ANIM_MS). `force` repaints
// the band immediately (after the base screen repainted over it). Returns true
// when pixels were pushed.
bool glowTick(lgfx::LovyanGFX& gfx, uint8_t slot, bool force);

// One-shot: true once after the animation stopped, so the display loop clears
// the band and forces a clean base-screen repaint.
bool glowConsumeCleanup();

// Web UI "Test" button: run one short preview episode (~5 s) of the configured
// effect on whatever screen is currently shown, then clean up as usual.
void glowStartTest(uint8_t slot);
bool glowTestRunning();

#if HAS_UI_LVGL
// What the LVGL frontend should draw right now; false = no glow.
bool glowState(uint8_t* style, bool* rainbow, uint16_t* color, uint8_t* fade);
#endif

#endif // DISPLAY_EDGE_GLOW_H
