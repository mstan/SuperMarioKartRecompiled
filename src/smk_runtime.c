#include "smk_runtime.h"

#include "common_rtl.h"
#include "cpu_state.h"
#include "snes/dma.h"
#include "snes/interp_bridge.h"
#include "snes/ppu.h"
#include "snes/ppu_legacy.h"
#include "snes/saveload.h"
#include "snes/snes.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

enum {
  kMaximumSlicesPerFrame = 8192,
  kMaximumIrqEventsPerFrame = 8,
  kRaceHudLayer = 1,
  kRaceHudTopEnd = 4,
  kRaceUpperHudBottom = 64,
  kRaceLowerHudTop = 112,
  kRaceLowerHudBottom = 176,
  kRaceItemBoxRight = 175,
  kRaceTimerLeft = 176,
  kRaceLowerHudRightStart = 255,
};

typedef struct SmkIrqPpuEvent {
  uint16_t line;
  uint8_t after[PPU_SAVESTATE_REGS_SIZE];
  uint8_t changed[PPU_SAVESTATE_REGS_SIZE];
  uint16_t oam[0x100];
  uint8_t high_oam[0x20];
} SmkIrqPpuEvent;

static bool s_initialized;
static uint32_t s_resume_pc;
static unsigned s_host_frames;
static int s_last_lle_result = 1;
static uint8_t s_frame_hdmaen;
static DmaChannel s_frame_dma_channels[8];
static uint8_t s_frame_ppu_start[PPU_SAVESTATE_REGS_SIZE];
static uint16_t s_frame_oam_start[0x100];
static uint8_t s_frame_high_oam_start[0x20];
static SmkIrqPpuEvent s_irq_events[kMaximumIrqEventsPerFrame];
static uint8_t s_irq_event_count;
static bool s_widescreen_enabled;
static uint8_t s_widescreen_extra;
static uint32_t s_load_generation;

#include "smk_presentation_objects.h"

/* An elective presentation owns a detached PPU picture. The normal raster,
 * OAM admission/status, HDMA and guest state continue to run exactly once.
 * Only this private picture uses the shared overlay extraction renderer. */
typedef struct SmkPipPicture {
  Ppu ppu;
  uint32_t world[kSmkMaximumWidth * kSmkFrameHeight];
  uint32_t bg_hud[kSmkMaximumWidth * kSmkFrameHeight];
  uint32_t obj_hud[kSmkMaximumWidth * kSmkFrameHeight];
  uint32_t rank[kSmkNativeWidth * kSmkViewportHeight];
  uint32_t image[kSmkMaximumWidth * kSmkPipMaximumHeight];
  int16_t matrix[kSmkViewportHeight][8];
  uint8_t mode[kSmkViewportHeight];
  uint8_t last_registers[PPU_SAVESTATE_REGS_SIZE];
  uint8_t sky_registers[PPU_SAVESTATE_REGS_SIZE];
  uint8_t field_live[2][kSmkViewportHeight];
  SmkDisplayRect mirror;
  PpuExtraObject objects[2][kSmkExtraTiles];
  uint16_t object_pixels[2][kSmkExtraTiles][256];
  unsigned object_count[2];
  uint8_t object_hide[2][16];
  uint8_t object_map_ready[2];
  uint16_t primary_oam[256];
  uint8_t primary_high_oam[32];
  uint8_t hidden_effect_objects[16];
  int lower, ready, last_ground, have_sky, rear_view;
} SmkPipPicture;
static SmkPipPicture *s_pip;

/* SMK draws the large place number with two HDMA colour windows that add a
 * fixed colour, not with sprites. True when this line has a part of it. */
static bool rank_line(int line) {
  return line >= 1 && line <= kSmkFrameHeight &&
      GET_WINDOW_FLAGS(g_ppu, 5) == 0x0a &&
      !(g_ppu->wbgobjlog & (3u << 10)) &&
      g_ppu->cgwsel == 0x10 && (g_ppu->cgadsub & 1) &&
      !(g_ppu->cgadsub & 0xc0) &&
      SmkDisplayRankRow((line - 1) % kSmkViewportHeight,
                        g_ppu->window1left, g_ppu->window1right,
                        g_ppu->window2left, g_ppu->window2right);
}

static bool rank_pixel(int x) {
  return (x >= g_ppu->window1left && x <= g_ppu->window1right) ||
         (x >= g_ppu->window2left && x <= g_ppu->window2right);
}

/* The windows end at native column 255. Draw the line without them, then add
 * the place number's colour to the same layers at the wide picture's edge. */
static void draw_line_with_rank_right(int line) {
  const uint8_t math = g_ppu->cgadsub;
  g_ppu->cgadsub = 0;
  ppu_runLine(g_ppu, line);
  g_ppu->cgadsub = math;
  if (PPU_forcedBlank(g_ppu)) return;
  const int shift = g_ppu->extraRightCur;
  uint32_t *row = (uint32_t *)&g_ppu->renderBuffer[(line - 1) * g_ppu->renderPitch];
  const uint8_t *level = g_ppu->brightnessMult;
  for (int x = kSmkRankLeft; x < kSmkNativeWidth; ++x) {
    if (!rank_pixel(x)) continue;
    const uint16_t pixel =
        g_ppu->bgBuffers[0].data[x + shift + kPpuLineBorder];
    if (!(math & (1u << ((pixel >> 8) & 15)))) continue;
    const uint16_t color = g_ppu->cgram[pixel & 255];
    row[x + shift + g_ppu->extraFrameLeft] =
        (uint32_t)level[(color & 31) + PPU_fixedColorR(g_ppu)] << 16 |
        (uint32_t)level[((color >> 5) & 31) + PPU_fixedColorG(g_ppu)] << 8 |
        level[((color >> 10) & 31) + PPU_fixedColorB(g_ppu)];
  }
}

/* Lives and coins are the sprites 16..23. The renderer moves this slot range
 * alone, so no kart, item, shadow or Lakitu goes with it. */
static void anchor_counters(bool anchored) {
  const bool move = anchored &&
      SmkDisplayCountersShown(g_ppu->oam, g_ppu->highOam);
  PpuSetWsHudOamShiftRange(g_ppu, kSmkCounterFirstSlot,
                           move ? kSmkCounterSlots : 0);
  PpuSetWsHudOamBand(g_ppu, move ? kSmkFrameHeight : 0, 1, kSmkRankLeft);
}

static void pip_picture_begin(void) {
  SmkRacePresentation race = SmkRacePresentationState();
  if (s_pip) s_pip->ready = 0;
  if (SmkDisplayGetMode() != kSmkViewportPip || !race.gameplay ||
      !race.single_player) return;
  if (!s_pip) s_pip = (SmkPipPicture *)calloc(1, sizeof(*s_pip));
  if (!s_pip) return;
  SmkPipPicture *p = s_pip;
  memcpy(&p->ppu, g_ppu, sizeof(p->ppu));
  PpuSetHdFrameCapture(&p->ppu, NULL);
  PpuClearOverlayBindings(&p->ppu);
  PpuSetExtraObjects(&p->ppu, NULL, 0);
  /* The compositor places the counters itself. */
  PpuSetWsHudOamShiftRange(&p->ppu, 0, 0);
  PpuSetExtraSpace(&p->ppu, (kSmkMaximumWidth - kSmkNativeWidth) / 2);
  /* SMK's trees are BG3. The shared renderer's ordinary BG3 HUD guard
   * would otherwise cut that scenery at the original 256-column edges. */
  PpuSetWidescreenBg3Widen(&p->ppu, 1);
  PpuBeginDrawing(&p->ppu, (uint8_t *)p->world,
                  kSmkMaximumWidth * 4, kPpuRenderFlags_NewRenderer |
                      kPpuRenderFlags_NoSpriteLimits);
  PpuBindOverlaySurface(&p->ppu, kPpuOverlaySource_Bg2,
                        (uint8_t *)p->bg_hud, kSmkMaximumWidth * 4);
  PpuBindOverlaySurface(&p->ppu, kPpuOverlaySource_Obj,
                        (uint8_t *)p->obj_hud, kSmkMaximumWidth * 4);
  PpuSetOverlayCapture(&p->ppu, kPpuOverlaySource_Bg2, -kSmkNativeColumn, 0,
                       kSmkMaximumWidth, kSmkFrameHeight,
                       kPpuOverlayFlag_RemoveFromGame);
  PpuSetOverlayCapture(&p->ppu, kPpuOverlaySource_Obj, -kSmkNativeColumn, 0,
                       kSmkMaximumWidth, kSmkFrameHeight,
                       kPpuOverlayFlag_RemoveFromGame);
  /* Race OAM 0..7 holds the finishers list, 8..15 is Lakitu/the start cloud,
   * 16..23 holds counters, 24..27 carries transient race/menu text, and
   * 124..127 is the cursor reserve. The detached raster swaps the Lakitu and
   * counter groups so the shared contiguous overlay captures all persistent
   * HUD slots in one pass. Dialog/cursors and racers keep their native layout.
   * Hidden HUD X values with bit 8 set must remain negative, rather than
   * becoming a spurious rank column in the widened right margin. */
  PpuSetOverlayOamRange(&p->ppu, 0, 16);
  uint8_t right_hints[16];
  memset(right_hints, 255, sizeof(right_hints));
  memset(right_hints, 0, 3);
  right_hints[3] = 0xf0;
  right_hints[15] = 0x0f;
  PpuWsSetOamRightHints(&p->ppu, right_hints);
  p->lower = race.driver_lower;
  p->last_ground = -1;
  p->have_sky = 0;
  p->rear_view = race.rear_view;
  p->mirror = (SmkDisplayRect){0};
  memset(p->field_live, 0, sizeof(p->field_live));
  memset(p->rank, 0, sizeof(p->rank));
  memset(p->mode, 0, sizeof(p->mode));
  memset(p->object_hide, 0, sizeof(p->object_hide));
  memset(p->object_map_ready, 0, sizeof(p->object_map_ready));
  for (int field = 0; field < 2; ++field) {
    p->object_count[field] = 0;
    for (unsigned i = 0; i < s_projected_count[field]; ++i) {
      const SmkProjectedTile *t = &s_projected[field][i];
      if (t->native_slot < 128)
        p->object_hide[field][t->native_slot / 8] |= 1u << (t->native_slot & 7);
      if (!t->size) continue;
      unsigned n = p->object_count[field]++;
      smk_projected_pixels(&p->ppu, t, p->object_pixels[field][n]);
      p->objects[field][n] = (PpuExtraObject){
          t->x, t->y, t->size, t->size, 16,
          (t->tile >> 12) & 3, !!(t->tile & 0x800), t->slot,
          i + 1, p->object_pixels[field][n]};
    }
  }
  p->ready = 1;
}

static void pip_picture_bind_map(SmkPipPicture *p, int field) {
  if (p->object_map_ready[field] || (p->ppu.inidisp & 0x80)) return;
  p->object_map_ready[field] = 1;
  unsigned n = 0;
  for (unsigned i = 0; i < s_projected_count[field]; ++i) {
    const SmkProjectedTile *t = &s_projected[field][i];
    if (!t->size) continue;
    if (t->native_slot < 128) {
      /* The map's high-OAM size postpass runs after its graphics programs.
       * Resolve that final size from this field's uploaded OAM, rather than
       * the cleared high bytes present when the clamp observer ran. */
      SmkProjectedTile actual = *t;
      unsigned pair = p->ppu.highOam[t->native_slot / 4] >>
          ((t->native_slot & 3) * 2);
      actual.size = (pair & 2) ? 16 : 8;
      p->objects[field][n].width = p->objects[field][n].height = actual.size;
      smk_projected_pixels(&p->ppu, &actual, p->object_pixels[field][n]);
    }
    ++n;
  }
}

static void pip_picture_line(int line) {
  SmkPipPicture *p = s_pip;
  if (!p || !p->ready || !line) return;
  if (line <= kSmkFrameHeight)
    p->field_live[(line - 1) / kSmkViewportHeight]
                 [(line - 1) % kSmkViewportHeight] = !PPU_forcedBlank(g_ppu);
  /* The native rear-view mirror has its own small aperture. Its inverted
   * colour windows subtract the surround to black; forced-blank trimming
   * alone cannot remove that matte. Use the aperture, never image colours. */
  if (line <= kSmkFrameHeight &&
      (line - 1) / kSmkViewportHeight != p->lower &&
      !PPU_forcedBlank(g_ppu) && GET_WINDOW_FLAGS(g_ppu, 5) == 0x0f &&
      (g_ppu->cgadsub & 0x80) && (g_ppu->cgwsel & 0x30) == 0x10 &&
      g_ppu->window1left <= g_ppu->window1right &&
      g_ppu->window1left == g_ppu->window2left &&
      g_ppu->window1right == g_ppu->window2right) {
    int left = g_ppu->window1left, right = g_ppu->window1right;
    if (!p->mirror.h) {
      p->mirror = (SmkDisplayRect){left, line - 1, right - left + 1, 1};
    } else {
      int old_right = p->mirror.x + p->mirror.w - 1;
      if (left < p->mirror.x) left = p->mirror.x;
      if (right > old_right) right = old_right;
      p->mirror.x = left;
      p->mirror.w = right - left + 1;
      p->mirror.h = line - p->mirror.y;
    }
  }
  if (line > kSmkFrameHeight) return;
  int primary = (line - 1) / kSmkViewportHeight == p->lower;
  int field = (line - 1) / kSmkViewportHeight;
  int y = line - 1 - p->lower * kSmkViewportHeight;
  memcpy(&p->ppu, g_ppu, PPU_SAVESTATE_REGS_SIZE);
  memcpy(p->ppu.oam, g_ppu->oam, sizeof(p->ppu.oam));
  memcpy(p->ppu.highOam, g_ppu->highOam, sizeof(p->ppu.highOam));
  pip_picture_bind_map(p, field);
  for (int slot = 28; slot < 124; ++slot)
    if (p->object_hide[field][slot / 8] & (1u << (slot & 7)))
      p->ppu.oam[slot * 2] = (p->ppu.oam[slot * 2] & 255) | 0xe000;
  PpuSetExtraObjects(&p->ppu, p->objects[field], p->object_count[field]);
  const unsigned finishers =
      SmkDisplayFinisherRows(p->ppu.oam, p->ppu.highOam);
  for (int slot = 0; slot < 8; ++slot) {
    if (!(finishers & (1u << (slot / 2)))) {
      p->ppu.oam[slot * 2] = 0xe000;
    } else {
      /* Move the row below the timer at fixed pair/row spacing. */
      p->ppu.oam[slot * 2] = (slot & 1 ? 224 : 240) |
          (field * 112 + 32 + (slot / 2) * 17) << 8;
      p->ppu.highOam[slot / 4] &= ~(1u << ((slot & 3) * 2));
      /* Numerals are8x16 strips in a16x16 sprite. Keep their full height;
       * the compositor crops the adjacent font-sheet digit explicitly. */
    }
    unsigned a = slot + 8, b = slot + 16;
    uint16_t lo = p->ppu.oam[a * 2], hi = p->ppu.oam[a * 2 + 1];
    p->ppu.oam[a * 2] = p->ppu.oam[b * 2];
    p->ppu.oam[a * 2 + 1] = p->ppu.oam[b * 2 + 1];
    p->ppu.oam[b * 2] = lo; p->ppu.oam[b * 2 + 1] = hi;
    unsigned shift = (slot & 3) * 2;
    unsigned bits_a = (p->ppu.highOam[a / 4] >> shift) & 3;
    unsigned bits_b = (p->ppu.highOam[b / 4] >> shift) & 3;
    p->ppu.highOam[a / 4] = (p->ppu.highOam[a / 4] & ~(3u << shift)) | bits_b << shift;
    p->ppu.highOam[b / 4] = (p->ppu.highOam[b / 4] & ~(3u << shift)) | bits_a << shift;
  }
  if (!primary) { PpuDrawDetachedLine(&p->ppu, line); return; }
  p->mode[y] = PPU_forcedBlank(g_ppu) ? 0xff : PPU_mode(g_ppu);
  if (!p->have_sky && p->mode[y] == 0) {
    memcpy(p->sky_registers, g_ppu, sizeof(p->sky_registers));
    p->have_sky = 1;
  }
  memcpy(p->matrix[y], g_ppu->m7matrix, sizeof(p->matrix[y]));
  if (p->mode[y] == 7) {
    p->last_ground = y;
    memcpy(p->last_registers, g_ppu, sizeof(p->last_registers));
    memcpy(p->primary_oam, g_ppu->oam, sizeof(p->primary_oam));
    memcpy(p->primary_high_oam, g_ppu->highOam,
           sizeof(p->primary_high_oam));
    /* Export the place number's native mask as an additive HUD plane, then
     * omit its color addition from the independent world picture. */
    if (rank_line(line)) {
      unsigned brightness = PPU_brightness(g_ppu);
      unsigned r = PPU_fixedColorR(g_ppu) * 255u * brightness / (31u * 15u);
      unsigned g = PPU_fixedColorG(g_ppu) * 255u * brightness / (31u * 15u);
      unsigned b = PPU_fixedColorB(g_ppu) * 255u * brightness / (31u * 15u);
      for (int x = 0; x < kSmkNativeWidth; ++x) {
        if (rank_pixel(x))
          p->rank[y * kSmkNativeWidth + x] =
              0xff000000u | (r << 16) | (g << 8) | b;
      }
      p->ppu.cgadsub = 0;
    }
  }
  PpuDrawDetachedLine(&p->ppu, line);
}

const uint32_t *SmkPipSurfacePixels(void) {
  return s_pip && s_pip->ready ? s_pip->world : NULL;
}

int SmkPipSurfaceCrop(int lower, SmkDisplayRect *crop) {
  if (!s_pip || !s_pip->ready || lower < 0 || lower > 1) return 0;
  /* Camera RAM changes before the next raster has necessarily switched.
   * Follow this picture's actual colour-window aperture, including the
   * transition frame, rather than cropping an old mirror as a new map. */
  if (lower != s_pip->lower &&
      s_pip->mirror.w > 0 && s_pip->mirror.h > 0) {
    *crop = s_pip->mirror;
    crop->x += (kSmkMaximumWidth - kSmkNativeWidth) / 2;
    return 1;
  }
  /* The race IRQ program blanks at107/219 and resumes the lower field
   * after114 ($808B37/$808B73/$808B9C). Its picture aperture is fixed.
   * A deferred blank event can leave the final five raster rows live for
   * one frame; fitting those as extra picture rows makes the PiP breathe.
   * Keep geometry tied to that authored aperture, independently of pixel
   * colours and of whether the last blank event was delivered this frame. */
  int first = lower ? 3 : 0, last = 106;
  int live = 0;
  for (int y = first; y <= last; ++y)
    live |= s_pip->field_live[lower][y];
  if (!live) return 0;
  *crop = (SmkDisplayRect){0, lower * kSmkViewportHeight + first,
                          kSmkMaximumWidth, last - first + 1};
  return 1;
}

static void pip_picture_select_effects(SmkPipPicture *p) {
  memset(p->hidden_effect_objects, 0, sizeof(p->hidden_effect_objects));
  const uint8_t *tables = cart_getRomPtr(g_snes->cart, 0x80, 0xd602);
  if (!tables) return;
  /* The native $D580 effect emits three large tiles and parks a fourth.
   * Its terminal poses disable components with a packed $8000 offset.
   * Match the complete authored output against captured OAM: the two hidden
   * components must not wrap into the added sky. No generic Y/visibility
   * cutoff applies to course sprites, Lakitu or signed recovered objects. */
  for (unsigned slot = 28; slot < 124; slot += 4) {
    if (p->primary_high_oam[slot / 4] != 0xaa ||
        p->primary_oam[(slot + 3) * 2] != 0xe0e0) continue;
    for (unsigned phase = 0; phase < 8; ++phase) {
      unsigned row = phase * 2;
      uint16_t second = smk_object_word(tables, 0x10 + row);
      uint16_t third = smk_object_word(tables, 0x20 + row);
      if (second != 0x8000 && third != 0x8000) continue;
      uint16_t first_attr = smk_object_word(tables, 0x30 + row);
      uint16_t other_attr = smk_object_word(tables, 0x40 + row);
      if (p->primary_oam[slot * 2 + 1] != first_attr ||
          p->primary_oam[(slot + 1) * 2 + 1] != other_attr ||
          p->primary_oam[(slot + 2) * 2 + 1] != other_attr) continue;
      uint16_t anchor = p->primary_oam[slot * 2] -
          smk_object_word(tables, row);
      if (p->primary_oam[(slot + 1) * 2] != (uint16_t)(anchor + second) ||
          p->primary_oam[(slot + 2) * 2] != (uint16_t)(anchor + third)) continue;
      if (second == 0x8000)
        p->hidden_effect_objects[(slot + 1) / 8] |= 1u << ((slot + 1) & 7);
      if (third == 0x8000)
        p->hidden_effect_objects[(slot + 2) / 8] |= 1u << ((slot + 2) & 7);
      break;
    }
  }
}

static void pip_picture_rebase_objects(SmkPipPicture *p, int native_y) {
  int base = p->lower * kSmkViewportHeight;
  PpuClearOverlayBindings(&p->ppu);
  memcpy(p->ppu.oam, p->primary_oam, sizeof(p->primary_oam));
  memcpy(p->ppu.highOam, p->primary_high_oam,
         sizeof(p->primary_high_oam));
  for (int slot = 0; slot < 128; ++slot) {
    int oy = p->primary_oam[slot * 2] >> 8;
    int hidden = oy == 0xe0 || slot < 8 ||
        (slot >= 16 && slot < 28) || slot >= 124;
    hidden |= !!(p->hidden_effect_objects[slot / 8] & (1u << (slot & 7)));
    hidden |= !!(p->object_hide[p->lower][slot / 8] & (1u << (slot & 7)));
    p->ppu.oam[slot * 2] = (p->primary_oam[slot * 2] & 255) |
        (uint16_t)(hidden ? 0xe0 : (oy - base - native_y) & 255) << 8;
  }
  /* Keep the native high-OAM bits: inactive Lakitu poses use X=256 to
   * hide their tiles, independently of the parked Y=$e0 sentinel. */
  unsigned count = p->object_count[p->lower];
  for (unsigned i = 0; i < count; ++i)
    p->objects[p->lower][i].y -= base + native_y;
  PpuSetExtraObjects(&p->ppu, p->objects[p->lower], count);
}

static void pip_picture_restore_object_y(SmkPipPicture *p, int native_y) {
  int delta = p->lower * kSmkViewportHeight + native_y;
  for (unsigned i = 0; i < p->object_count[p->lower]; ++i)
    p->objects[p->lower][i].y += delta;
}

static void pip_blit(SmkPipPicture *p, int width, int height,
                      const uint32_t *source, int pitch,
                      int sx, int sy, int sw, int sh,
                      int dx, int dy, int dw, int dh, int additive) {
  if (dw <= 0 || dh <= 0) return;
  for (int y = 0; y < dh; ++y) {
    if (y + dy < 0 || y + dy >= height) continue;
    const uint32_t *row = source + (sy + y * sh / dh) * pitch;
    for (int x = 0; x < dw; ++x) {
      if (x + dx < 0 || x + dx >= width) continue;
      uint32_t color = row[sx + x * sw / dw];
      if (!(color >> 24)) continue;
      uint32_t *dst = &p->image[(y + dy) * width + x + dx];
      if (!additive) { *dst = color; continue; }
      uint32_t out = 0;
      for (unsigned shift = 0; shift < 24; shift += 8) {
        unsigned c = ((*dst >> shift) & 255) + ((color >> shift) & 255);
        out |= (c > 255 ? 255 : c) << shift;
      }
      *dst = out;
    }
  }
}

const uint32_t *SmkComposePipPicture(int output_width, int output_height,
                                    int *width, int *height) {
  SmkPipPicture *p = s_pip;
  if (!p || !p->ready || p->last_ground < 64 ||
      output_width <= 0 || output_height <= 0) return NULL;
  /* A roughly 192-row camera keeps a stable world scale as the window widens.
   * Preserve all 256 native columns within the full widescreen side budget.
   * Beyond that budget a wider window reveals less vertical field instead of
   * cropping native columns or changing sprite/pixel proportions. */
  int64_t requested_width =
      (int64_t)output_width * 192 * 6 / (output_height * 7LL);
  int w = requested_width > kSmkMaximumWidth ? kSmkMaximumWidth
                                            : (int)requested_width;
  w = (w + 1) & ~1;
  if (w < kSmkNativeWidth) w = kSmkNativeWidth;
  if (w > kSmkMaximumWidth) w = kSmkMaximumWidth;
  int h = (int)(((int64_t)w * 7 * output_height + output_width * 3LL) /
                 (output_width * 6LL));
  if (h < kSmkViewportHeight || h > kSmkPipMaximumHeight) return NULL;
  int offset = (h - kSmkViewportHeight) * 3 / 4;
  int left = (kSmkMaximumWidth - w) / 2;
  int base = p->lower * kSmkViewportHeight;
  int last = p->last_ground;
  pip_picture_select_effects(p);
  /* The affine coefficients emitted by DSP-1 raster projection are K/(y-H).
   * Fit inverse norm on the existing contiguous lower ground rows. Only the
   * new field uses this continuation; every native world row stays untouched. */
  double n = 0, sy = 0, sz = 0, syy = 0, syz = 0;
  for (int y = 48; y <= last; ++y) {
    if (p->mode[y] != 7) continue;
    double norm2 = 0;
    for (int i = 0; i < 4; ++i)
      norm2 += (double)p->matrix[y][i] * p->matrix[y][i];
    if (norm2 < 1) continue;
    double z = 1.0 / sqrt(norm2);
    n++; sy += y; sz += z; syy += y * y; syz += y * z;
  }
  double denominator = n * syy - sy * sy;
  double slope = denominator > 0 ? (n * syz - sy * sz) / denominator : 0;
  double intercept = n > 0 ? (sz - slope * sy) / n : 0;
  double reference = slope * last + intercept;
  if (n < 16 || slope <= 0 || reference <= 0) return NULL;
  /* Native camera state for the last real ground row was preserved before
   * the guest's forced-blank screen separator. No replay/guest state changes. */
  memcpy(&p->ppu, p->last_registers, sizeof(p->last_registers));
  p->ppu.bgmode = 7;
  p->ppu.screenEnabled[0] = 1;
  p->ppu.screenEnabled[1] = 0;
  p->ppu.cgadsub = 0;
  p->ppu.cgwsel = 0x30;
  /* This buffer row is scratch for pure legacy composition, without sprite
   * evaluation, status updates, raster callbacks or HDMA advancement. */
  uint8_t *saved_buffer = p->ppu.renderBuffer;
  uint32_t scratch[kSmkMaximumWidth];
  uint32_t sky = p->world[base * kSmkMaximumWidth + kSmkNativeColumn];
  unsigned best = 0;
  for (int x = kSmkNativeColumn; x < kSmkNativeColumn + kSmkNativeWidth; ++x) {
    unsigned count = 0;
    uint32_t color = p->world[base * kSmkMaximumWidth + x];
    for (int q = kSmkNativeColumn; q < kSmkNativeColumn + kSmkNativeWidth; ++q)
      count += p->world[base * kSmkMaximumWidth + q] == color;
    if (count > best) { best = count; sky = color; }
  }
  int sky_top = 0;
  if (p->have_sky) {
    memcpy(&p->ppu, p->sky_registers, sizeof(p->sky_registers));
    /* Mode0's two scenery layers use separate 128-row tilemap bands.
     * Continue the clipped cloud tops within those bands; above their top
     * use the sky colour rather than wrapping into unrelated tile graphics. */
    sky_top = 128;
    for (int layer = 2; layer < 4; ++layer) {
      int available = (p->ppu.vScroll[layer] + base + 1) & 127;
      if (available < sky_top) sky_top = available;
    }
  }
  for (int y = 0; y < h; ++y) {
    int native_y = y - offset;
    uint32_t *row = p->image + y * w;
    if (native_y < 0) {
      if (p->have_sky && native_y >= -sky_top) {
        memcpy(&p->ppu, p->sky_registers, sizeof(p->sky_registers));
        /* Continue Lakitu and other admitted world sprites through the old
         * upper edge, alongside BG3/4 scenery. BG2 remains a separate HUD. */
        p->ppu.screenEnabled[0] = (p->ppu.screenEnabled[0] & 0x0c) | 0x10;
        p->ppu.screenEnabled[1] &= 0x0c;
        for (int layer = 2; layer < 4; ++layer)
          p->ppu.vScroll[layer] += base + native_y;
        p->ppu.renderBuffer = (uint8_t *)scratch;
        pip_picture_rebase_objects(p, native_y);
        PpuDrawDetachedLine(&p->ppu, 1);
        pip_picture_restore_object_y(p, native_y);
        memcpy(row, scratch + left, w * sizeof(uint32_t));
      } else {
        /* Above the scenery's tilemap band, retain a flat sky but still
         * draw sprites. The final OBJ depth preserves native/recovered
         * object ordering and opacity, including opaque black pixels. */
        memcpy(&p->ppu, p->have_sky ? p->sky_registers : p->last_registers,
               sizeof(p->last_registers));
        p->ppu.screenEnabled[0] = 0x10;
        p->ppu.screenEnabled[1] = 0;
        p->ppu.cgadsub = 0;
        p->ppu.cgwsel = 0x30;
        p->ppu.renderBuffer = (uint8_t *)scratch;
        pip_picture_rebase_objects(p, native_y);
        PpuDrawDetachedLine(&p->ppu, 1);
        pip_picture_restore_object_y(p, native_y);
        for (int x = 0; x < w; ++x) {
          int screen_x = left + x - kSmkNativeColumn;
          unsigned pixel = p->ppu.bgBuffers[0].data[
              screen_x + kPpuExtraLeftRight] & 255;
          row[x] = pixel ? scratch[left + x] : sky;
        }
      }
    } else if (native_y <= last) {
      memcpy(row, p->world + (base + native_y) * kSmkMaximumWidth + left,
             w * sizeof(uint32_t));
    } else {
      memcpy(&p->ppu, p->last_registers, sizeof(p->last_registers));
      p->ppu.bgmode = 7;
      p->ppu.screenEnabled[0] = 1;
      p->ppu.screenEnabled[1] = 0;
      p->ppu.cgadsub = 0;
      p->ppu.cgwsel = 0x30;
      double divisor = slope * native_y + intercept;
      double scale = slope > 0 && divisor > 0 ? reference / divisor : 1;
      for (int i = 0; i < 4; ++i)
        p->ppu.m7matrix[i] = (int16_t)lround(p->matrix[last][i] * scale);
      /* Run at line 1 and compensate the Mode7 vertical scroll, so the pure
       * renderer writes one bounded scratch row and samples native_y+1. */
      p->ppu.m7matrix[7] = (int16_t)(p->matrix[last][7] + base + native_y);
      p->ppu.renderBuffer = (uint8_t *)scratch;
      /* Continue world objects across the old half-screen bottom as well.
       * Rebase only this detached raster; parked OAM and HUD stay hidden. */
      pip_picture_rebase_objects(p, native_y);
      p->ppu.screenEnabled[0] |= 0x10;
      PpuDrawDetachedLine(&p->ppu, 1);
      pip_picture_restore_object_y(p, native_y);
      memcpy(row, scratch + left, w * sizeof(uint32_t));
    }
  }
  p->ppu.renderBuffer = saved_buffer;
  int margin = h * 6 / 224 + 1;
  int unit = h;
#define HUD_SIZE(n) (((n) * unit + 112) / 224)
  int source_y = base;
  /* Only actual graphics rectangles are promoted: no opaque blank BG2 tiles
   * from the native top edge can become an uneven black bar. */
  pip_blit(p,w,h,p->bg_hud,kSmkMaximumWidth,kSmkNativeColumn+144,source_y+4,32,24,
            (w-HUD_SIZE(32))/2,margin,HUD_SIZE(32),HUD_SIZE(24),0);
  pip_blit(p,w,h,p->bg_hud,kSmkMaximumWidth,kSmkNativeColumn+176,source_y+4,80,24,
            w-margin-HUD_SIZE(80),margin,HUD_SIZE(80),HUD_SIZE(24),0);
  pip_blit(p,w,h,p->obj_hud,kSmkMaximumWidth,kSmkNativeColumn+176,source_y+80,48,24,
            w-margin-HUD_SIZE(88),h-margin-HUD_SIZE(24),
            HUD_SIZE(48),HUD_SIZE(24),0);
  pip_blit(p,w,h,p->rank,kSmkNativeWidth,kSmkRankLeft,kSmkRankTop,80,72,
            w-margin-HUD_SIZE(80),h-margin-HUD_SIZE(72),
            HUD_SIZE(80),HUD_SIZE(72),1);
  /* Put both four-entry columns below the main timer. This keeps all eight
   * entries readable without occupying the full height of the driving view. */
  for (int field = 0; field < 2; ++field) {
    int dx = w-margin-HUD_SIZE(field ? 24 : 56);
    int dy = margin+HUD_SIZE(28), sy = field*kSmkViewportHeight+32;
    pip_blit(p,w,h,p->obj_hud,kSmkMaximumWidth,kSmkNativeColumn+224,sy,8,68,
              dx,dy,HUD_SIZE(8),HUD_SIZE(68),0);
    pip_blit(p,w,h,p->obj_hud,kSmkMaximumWidth,kSmkNativeColumn+240,sy,16,68,
              dx+HUD_SIZE(8),dy,HUD_SIZE(16),HUD_SIZE(68),0);
  }
#undef HUD_SIZE
  *width = w; *height = h;
  return p->image;
}

static bool raster_trace_enabled(void) {
  static bool initialized;
  static bool enabled;
  if (!initialized) {
    const char *value = getenv("SNESRECOMP_RASTER_TRACE");
    enabled = value && value[0] == '1';
    initialized = true;
  }
  return enabled;
}

typedef struct SmkHostSnapshot {
  CpuState cpu;
  uint32_t resume_pc;
  uint64_t main_cpu_cycles_estimate;
  uint64_t apu_pace_cycles_estimate;
  uint64_t apu_last_sync_cycles;
  uint64_t apu_last_sync_master;
  uint32_t host_frames;
  int last_lle_result;
  int frame_counter;
  uint8_t initialized;
  uint8_t last_hdmaen;
  uint8_t frame_hdmaen;
  uint8_t memsel;
  uint8_t irq_event_count;
  DmaChannel frame_dma_channels[8];
  uint8_t frame_ppu_start[PPU_SAVESTATE_REGS_SIZE];
  uint16_t frame_oam_start[0x100];
  uint8_t frame_high_oam_start[0x20];
  SmkIrqPpuEvent irq_events[kMaximumIrqEventsPerFrame];
  /* Pointer-free, independent of the local viewport choice. Retain these
   * small display records so current-build rewind redraws the same picture. */
  SmkProjectedTile projected[2][kSmkExtraTiles];
  uint16_t projected_count[2];
} SmkHostSnapshot;

static uint32_t read_vector(uint16_t address) {
  uint8_t low = cpu_read8(&g_cpu, 0x00, address);
  uint8_t high = cpu_read8(&g_cpu, 0x00, (uint16_t)(address + 1u));
  return ((uint32_t)high << 8) | low;
}

static uint16_t nmi_vector(void) {
  return g_cpu.emulation ? 0xfffau : 0xffeau;
}

static uint16_t irq_vector(void) {
  return g_cpu.emulation ? 0xfffeu : 0xffeeu;
}

static int run_interrupt(uint16_t vector, uint64_t deadline) {
  cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
  interp_bridge_set_master_deadline(deadline);
  int result = interp_bridge_run_interrupt(&g_cpu, read_vector(vector));
  interp_bridge_set_master_deadline(0);
  return result;
}

static int run_irq(uint64_t deadline) {
  uint16_t irq_line = g_snes->vTimer;
  uint8_t before[PPU_SAVESTATE_REGS_SIZE];
  memcpy(before, g_ppu, sizeof(before));
  int result = run_interrupt(irq_vector(), deadline);
  if (s_irq_event_count < kMaximumIrqEventsPerFrame) {
    SmkIrqPpuEvent *event = &s_irq_events[s_irq_event_count++];
    event->line = irq_line;
    memcpy(event->after, g_ppu, sizeof(event->after));
    memcpy(event->oam, g_ppu->oam, sizeof(event->oam));
    memcpy(event->high_oam, g_ppu->highOam, sizeof(event->high_oam));
    for (size_t i = 0; i < sizeof(event->changed); i++)
      event->changed[i] = (uint8_t)(before[i] != event->after[i]);
  }
  return result;
}

static void run_one_frame(void) {
  smk_projected_register();
  smk_projected_begin();
  /* ReadRegOpenBus synchronizes the beam to the CPU clock. A second
   * synthetic tick on each HVBJOY poll moves the split-screen IRQs. */
  const bool old_clocked = snes_set_cpu_read_clocked(g_snes, true);
  if (!s_initialized) {
    cpu_state_init(&g_cpu, g_ram);
    s_resume_pc = read_vector(0xfffcu);
    s_host_frames = 0;
    s_last_lle_result = 1;
    s_initialized = true;
    fprintf(stderr, "[smk] native boot from RESET vector $%06x\n",
            (unsigned)s_resume_pc);
  }

  /* Start the following NMI at VBlank. Use the live beam so the short
   * scanline on alternating fields cannot accumulate into raster drift. */
  uint32_t until_blank = snes_master_clocks_until_line(g_snes, 225);
  if (!until_blank)
    until_blank = snes_master_clocks_until_line(g_snes, 224) + 1364u;
  uint64_t deadline = g_snes->beamMasterLast + until_blank;
  s_irq_event_count = 0;

  if (s_host_frames > 0 && g_snes->nmiEnabled) {
    g_snes->inNmi = true;
    s_last_lle_result = run_interrupt(nmi_vector(), deadline);
    s_frame_hdmaen = g_snesrecomp_last_hdmaen;
  }
  memcpy(s_frame_ppu_start, g_ppu, sizeof(s_frame_ppu_start));
  memcpy(s_frame_dma_channels, g_dma->channel,
         sizeof(s_frame_dma_channels));
  memcpy(s_frame_oam_start, g_ppu->oam, sizeof(s_frame_oam_start));
  memcpy(s_frame_high_oam_start, g_ppu->highOam,
         sizeof(s_frame_high_oam_start));

  int slices = 0;
  while (s_last_lle_result && g_cpu.master_cycles < deadline &&
         slices < kMaximumSlicesPerFrame) {
    slices++;
    /* Return from compiled blocks at the next comparator, before a long
     * stretch of guest work can run past the next split-screen update. */
    uint64_t stop = deadline;
    uint32_t clocks = snes_master_clocks_until_irq(g_snes);
    bool match = snes_irq_match_at_beam(g_snes);
    if (clocks || match) {
      uint64_t latch = g_snes->beamMasterLast +
          (match ? 0u : clocks) + 1u;
      if (latch > g_cpu.master_cycles && latch < stop) stop = latch;
    }
    interp_bridge_set_master_deadline(stop);
    s_last_lle_result =
        interp_bridge_run_until_quiescent(&g_cpu, s_resume_pc);
    interp_bridge_set_master_deadline(0);
    s_resume_pc = interp_bridge_lle_resume_pc();
    snes_sync_master_clock(g_snes, g_cpu.master_cycles);
    if (g_snes->inIrq && !g_cpu._flag_I) {
      s_last_lle_result = run_irq(deadline);
      continue;
    }
    if (interp_bridge_lle_took_wai()) break;
  }

  if (slices >= kMaximumSlicesPerFrame) {
    fprintf(stderr, "[smk] slice cap hit at resume=$%06x master=%llu\n",
            (unsigned)s_resume_pc,
            (unsigned long long)g_cpu.master_cycles);
    s_last_lle_result = 0;
  }

  if (g_cpu.master_cycles < deadline) {
    g_cpu.master_cycles = deadline;
    snes_sync_master_clock(g_snes, deadline);
  }
  snes_set_cpu_read_clocked(g_snes, old_clocked);
  s_host_frames++;
}

void SmkConfigureWidescreen(int enabled, int extra_per_side) {
  if (extra_per_side < 0) extra_per_side = 0;
  if (extra_per_side > kPpuExtraLeftRight)
    extra_per_side = kPpuExtraLeftRight;
  s_widescreen_enabled = enabled != 0;
  s_widescreen_extra = (uint8_t)extra_per_side;
}

int SmkGameplayActive(void) {
  /* The current race raster uses HDMA channels 1..7. Lap counters survive
   * leaving an attract race, including on character select, so they cannot
   * identify the picture being presented. Use this frame's captured hardware
   * setup; it is also restored with the current-build host snapshot. */
  return s_frame_hdmaen == 0xfe;
}

static uint16_t race_word(unsigned address) {
  return (uint16_t)(g_ram[address] | ((uint16_t)g_ram[address + 1] << 8));
}

SmkRacePresentation SmkRacePresentationState(void) {
  /* US ROM $809EC8's dispatch: $2E=0 both racers, 2 P1 only, 4 P2 only.
   * $808AE9 commits $174 to $A4+($2E&2) at the camera transition midpoint.
   * $809F1A/$809F39 accept X ($0040 native) or Select ($2000): secondary
   * type 6 is the course map; type 2 is the native rear-view camera.
   * These addresses are title data, not shared-engine presentation policy. */
  uint16_t players = race_word(0x2e);
  unsigned secondary = 0xa4 + (players & 2);
  uint16_t camera = race_word(secondary);
  unsigned driver = players == 4 ? 2 : 0;
  SmkRacePresentation race = {
      .gameplay = SmkGameplayActive(),
      .single_player = players == 2 || players == 4,
      .driver_lower = players == 4,
      .rear_view = camera == 2,
      .load_generation = s_load_generation,
  };
  /* Match the guest's guards. Never turn an X press into a delayed command
   * when an attract sequence, pause, results or camera transition ends. */
  race.can_toggle = race.gameplay && race.single_player &&
      (camera == 2 || camera == 6) && race_word(0xe32) == 0 &&
      race_word(0x32) == 0 && race_word(0x144) == 0 &&
      race_word(0x172) == 0 && !(race_word(0x162) & 0x8000) &&
      !(race_word(0x1f24) & 0x8000) &&
      !(race_word(0xac + driver) & 0x0040);
  return race;
}

void SmkDrawPpuFrame(void) {
  if (!PpuPixelsRequested()) return;
  SimpleHdma channels[8];
  bool active[8] = {false};
  /* One VBlank-to-VBlank interval supplies both views. Never mix sprite
   * lists from adjacent fields to fill a missing split. */
  const SmkIrqPpuEvent *irq_events = s_irq_events;
  uint8_t irq_event_count = s_irq_event_count;
  uint8_t cpu_ppu_registers[PPU_SAVESTATE_REGS_SIZE];
  uint16_t cpu_oam[0x100];
  uint8_t cpu_high_oam[0x20];
  DmaChannel cpu_dma_channels[8];

  memcpy(cpu_ppu_registers, g_ppu, sizeof(cpu_ppu_registers));
  memcpy(cpu_oam, g_ppu->oam, sizeof(cpu_oam));
  memcpy(cpu_high_oam, g_ppu->highOam, sizeof(cpu_high_oam));
  memcpy(cpu_dma_channels, g_dma->channel, sizeof(cpu_dma_channels));
  if (raster_trace_enabled()) {
    fprintf(stderr, "[smk-raster] frame=%u hdma=%02x events=%u layout=%s",
            s_host_frames ? s_host_frames - 1u : 0u, s_frame_hdmaen,
            s_irq_event_count, SmkGameplayActive() ? "race" : "menu");
    for (uint8_t i = 0; i < s_irq_event_count; i++) {
      unsigned changed = 0;
      for (size_t j = 0; j < sizeof(s_irq_events[i].changed); j++)
        changed += s_irq_events[i].changed[j] != 0;
      const SmkIrqPpuEvent *event = &s_irq_events[i];
      int16_t matrix[8];
      memcpy(matrix, event->after + offsetof(Ppu, m7matrix),
             sizeof(matrix));
      fprintf(stderr,
              " line%u=%u/%u/i%02x/m%02x"
              "/m7=%04x,%04x,%04x,%04x,%04x,%04x,%04x,%04x",
              i, event->line, changed, event->after[offsetof(Ppu, inidisp)],
              event->after[offsetof(Ppu, bgmode)],
              (uint16_t)matrix[0], (uint16_t)matrix[1],
              (uint16_t)matrix[2], (uint16_t)matrix[3],
              (uint16_t)matrix[4], (uint16_t)matrix[5],
              (uint16_t)matrix[6], (uint16_t)matrix[7]);
    }
    fputc('\n', stderr);
  }
  memcpy(g_ppu, s_frame_ppu_start, sizeof(s_frame_ppu_start));
  memcpy(g_ppu->oam, s_frame_oam_start, sizeof(s_frame_oam_start));
  memcpy(g_ppu->highOam, s_frame_high_oam_start,
         sizeof(s_frame_high_oam_start));
  memcpy(g_dma->channel, s_frame_dma_channels,
         sizeof(s_frame_dma_channels));
  const bool wide_race = s_widescreen_enabled && SmkGameplayActive();
  /* BG3 carries trees and hills in the race, not a fixed-width HUD. */
  PpuSetWidescreenBg3Widen(g_ppu, wide_race ? 1 : 0);
  /* The original layout shows only the native columns: move nothing. */
  const bool anchored =
      wide_race && SmkDisplayGetMode() != kSmkViewportOriginal;
  if (s_widescreen_enabled) {
    if (wide_race) {
      PpuSetExtraSpace(g_ppu, s_widescreen_extra);
      /* The first three scanlines form a solid BG2 strip. Extend only
       * that strip, leaving the graphics below it at native scale. */
      PpuSetWidescreenLayerStretchBand(g_ppu, kRaceHudLayer, 1, kRaceHudTopEnd);
      /* BG2 contains the item boxes and timers. The upper timer has room to
       * move right; the lower timer stays clear of player two's rank column. */
      PpuSetWidescreenLayerAnchorBand(
          g_ppu, kRaceHudLayer, kRaceHudTopEnd, kRaceUpperHudBottom,
          anchored ? kRaceItemBoxRight : 0, anchored ? kRaceTimerLeft : 0);
      PpuSetWidescreenLayerAnchorBandSlot(
          g_ppu, 1, kRaceHudLayer, kRaceLowerHudTop, kRaceLowerHudBottom,
          anchored ? kRaceItemBoxRight : 0,
          anchored ? kRaceLowerHudRightStart : 0);
    } else {
      PpuSetExtraSpaceCentered(g_ppu, s_widescreen_extra);
    }
  } else {
    PpuSetExtraSpace(g_ppu, 0);
  }
  if (wide_race) SmkDisplayHideParkedRows(g_ppu->oam, g_ppu->highOam);
  anchor_counters(anchored);
  dma_startDma(g_dma, s_frame_hdmaen, true);
  pip_picture_begin();
  for (int channel = 0; channel < 8; channel++) {
    active[channel] = g_dma->channel[channel].hdmaActive;
    if (active[channel])
      SimpleHdma_Init(&channels[channel], &g_dma->channel[channel]);
  }

  for (int line = 0; line <= 224; line++) {
    for (uint8_t event_index = 0; event_index < irq_event_count;
         event_index++) {
      const SmkIrqPpuEvent *event = &irq_events[event_index];
      const size_t inidisp_offset = offsetof(Ppu, inidisp);
      uint16_t replay_line = (uint16_t)(event->line + 1u);
      /* Forced blank affects the active line; unblank resumes rendering on
       * the following line. ppu_runLine(N) writes output row N-1. */
      if (event->changed[inidisp_offset] &&
          !(event->after[inidisp_offset] & 0x80))
        replay_line++;
      if (replay_line == line) {
        uint8_t *registers = (uint8_t *)g_ppu;
        for (size_t i = 0; i < sizeof(event->changed); i++) {
          if (event->changed[i]) registers[i] = event->after[i];
        }
        memcpy(g_ppu->oam, event->oam, sizeof(event->oam));
        memcpy(g_ppu->highOam, event->high_oam, sizeof(event->high_oam));
        if (wide_race) SmkDisplayHideParkedRows(g_ppu->oam, g_ppu->highOam);
        anchor_counters(anchored);
      }
    }
    if (anchored && rank_line(line) && g_ppu->renderBuffer &&
        (g_ppu->renderFlags & kPpuRenderFlags_NewRenderer))
      draw_line_with_rank_right(line);
    else
      ppu_runLine(g_ppu, line);
    pip_picture_line(line);
    for (int channel = 0; channel < 8; channel++) {
      if (active[channel]) SimpleHdma_DoLine(&channels[channel]);
    }
  }
  (void)ppu_checkOverscan(g_ppu);
  ppu_handleVblank(g_ppu);
  memcpy(g_ppu, cpu_ppu_registers, sizeof(cpu_ppu_registers));
  memcpy(g_ppu->oam, cpu_oam, sizeof(cpu_oam));
  memcpy(g_ppu->highOam, cpu_high_oam, sizeof(cpu_high_oam));
  memcpy(g_dma->channel, cpu_dma_channels, sizeof(cpu_dma_channels));
}

static void save_extra(SaveLoadInfo *sli) {
  SmkHostSnapshot snapshot;
  memset(&snapshot, 0, sizeof(snapshot));
  snapshot.cpu = g_cpu;
  snapshot.cpu.ram = NULL;
  snapshot.resume_pc = s_resume_pc;
  snapshot.main_cpu_cycles_estimate = g_main_cpu_cycles_estimate;
  snapshot.apu_pace_cycles_estimate = g_apu_pace_cycles_estimate;
  snapshot.apu_last_sync_cycles = g_apu_last_sync_cycles;
  snapshot.apu_last_sync_master = g_apu_last_sync_master;
  snapshot.host_frames = s_host_frames;
  snapshot.last_lle_result = s_last_lle_result;
  snapshot.frame_counter = snes_frame_counter;
  snapshot.initialized = s_initialized ? 1u : 0u;
  snapshot.last_hdmaen = g_snesrecomp_last_hdmaen;
  snapshot.frame_hdmaen = s_frame_hdmaen;
  snapshot.memsel = g_memsel;
  snapshot.irq_event_count = s_irq_event_count;
  memcpy(snapshot.frame_dma_channels, s_frame_dma_channels,
         sizeof(snapshot.frame_dma_channels));
  memcpy(snapshot.frame_ppu_start, s_frame_ppu_start,
         sizeof(snapshot.frame_ppu_start));
  memcpy(snapshot.frame_oam_start, s_frame_oam_start,
         sizeof(snapshot.frame_oam_start));
  memcpy(snapshot.frame_high_oam_start, s_frame_high_oam_start,
         sizeof(snapshot.frame_high_oam_start));
  memcpy(snapshot.irq_events, s_irq_events, sizeof(snapshot.irq_events));
  memcpy(snapshot.projected, s_projected, sizeof(snapshot.projected));
  snapshot.projected_count[0] = (uint16_t)s_projected_count[0];
  snapshot.projected_count[1] = (uint16_t)s_projected_count[1];
  sli->func(sli, &snapshot, sizeof(snapshot));
}

static void load_extra(SaveLoadInfo *sli, uint32_t version) {
  (void)version;
  SmkHostSnapshot snapshot;
  sli->func(sli, &snapshot, sizeof(snapshot));
  g_cpu = snapshot.cpu;
  g_cpu.ram = g_ram;
  s_resume_pc = snapshot.resume_pc & 0xffffffu;
  g_main_cpu_cycles_estimate = snapshot.main_cpu_cycles_estimate;
  g_apu_pace_cycles_estimate = snapshot.apu_pace_cycles_estimate;
  g_apu_last_sync_cycles = snapshot.apu_last_sync_cycles;
  g_apu_last_sync_master = snapshot.apu_last_sync_master;
  s_host_frames = snapshot.host_frames;
  s_last_lle_result = snapshot.last_lle_result;
  snes_frame_counter = snapshot.frame_counter;
  s_initialized = snapshot.initialized != 0;
  g_snesrecomp_last_hdmaen = snapshot.last_hdmaen;
  s_frame_hdmaen = snapshot.frame_hdmaen;
  g_memsel = snapshot.memsel;
  s_irq_event_count =
      snapshot.irq_event_count <= kMaximumIrqEventsPerFrame
          ? snapshot.irq_event_count
          : kMaximumIrqEventsPerFrame;
  memcpy(s_frame_dma_channels, snapshot.frame_dma_channels,
         sizeof(s_frame_dma_channels));
  memcpy(s_frame_ppu_start, snapshot.frame_ppu_start,
         sizeof(s_frame_ppu_start));
  memcpy(s_frame_oam_start, snapshot.frame_oam_start,
         sizeof(s_frame_oam_start));
  memcpy(s_frame_high_oam_start, snapshot.frame_high_oam_start,
         sizeof(s_frame_high_oam_start));
  memcpy(s_irq_events, snapshot.irq_events, sizeof(s_irq_events));
  memcpy(s_projected, snapshot.projected, sizeof(s_projected));
  for (int i = 0; i < 2; ++i) {
    s_projected_count[i] = snapshot.projected_count[i] <= kSmkExtraTiles
        ? snapshot.projected_count[i] : 0;
    for (unsigned n = 0; n < s_projected_count[i]; ++n)
      if ((s_projected[i][n].size != 8 && s_projected[i][n].size != 16 &&
           !(s_projected[i][n].size == 0 && s_projected[i][n].native_slot < 128)) ||
          s_projected[i][n].slot > 127 || s_projected[i][n].reserved ||
          (s_projected[i][n].native_slot != 255 &&
           (s_projected[i][n].native_slot < 28 || s_projected[i][n].native_slot >= 124))) {
        s_projected_count[i] = 0;
        break;
      }
  }
}

static void state_loaded(uint32_t version) {
  (void)version;
  g_cpu.ram = g_ram;
  g_apu_last_sync_master = g_cpu.master_cycles;
  g_snes->beamMasterLast = g_cpu.master_cycles;
  interp_bridge_set_master_deadline(0);
  s_load_generation++;
  if (s_pip) s_pip->ready = 0;
}

static void session_reset(void) {
  smk_projected_begin();
  s_load_generation++;
  if (s_pip) s_pip->ready = 0;
  s_initialized = false;
  s_resume_pc = 0;
  s_host_frames = 0;
  s_last_lle_result = 1;
  s_frame_hdmaen = 0;
  s_irq_event_count = 0;
  memset(s_frame_dma_channels, 0, sizeof(s_frame_dma_channels));
}

static const RtlGameInfo kSmkGameInfo = {
    .title = "super_mario_kart",
    .initialize = NULL,
    .run_frame = run_one_frame,
    /* Absolute field deadlines already account for elapsed time. Padding a
     * short catch-up field would discard the next field's CPU budget. */
    .owns_master_clock = true,
    .draw_ppu_frame = SmkDrawPpuFrame,
    .save_name_prefix = "smk",
    .state_save_extra = save_extra,
    .state_load_extra = load_extra,
    .on_state_loaded = state_loaded,
    .session_reset = session_reset,
};

const RtlGameInfo *SmkGameInfo(void) { return &kSmkGameInfo; }
uint32_t SmkResumePc(void) { return s_resume_pc; }
int SmkLastLleResult(void) { return s_last_lle_result; }
