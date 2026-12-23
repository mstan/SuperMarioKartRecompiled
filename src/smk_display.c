#include "smk_display.h"
#include "desktop/display_aspect.h"

static SmkViewportMode g_mode = kSmkViewportOriginal;
static SmkAspectMode g_aspect = kSmkAspectNative;
static int g_secondary_detached;
static int g_fit_width = kSmk16x9Width;

static SmkDisplayRect fit_source(int output_width, int output_height,
                                int source_width, int source_height) {
  SnesDisplayViewport viewport;
  /* A race surface has half the scanlines of the full SNES picture. Preserve
   * the shared 4:3 pixel aspect instead of stretching that half to full height. */
  SnesDisplayAspect_ComputeViewport(
      source_width, source_height, output_width, output_height,
      kSnesDisplayAspect_Crt4x3, false, false, &viewport);
  return (SmkDisplayRect){viewport.x, viewport.y,
                          viewport.width, viewport.height};
}

void SmkDisplaySetMode(SmkViewportMode mode) {
  if (mode >= kSmkViewportOriginal && mode < kSmkViewportModeCount)
    g_mode = mode;
}

SmkViewportMode SmkDisplayGetMode(void) {
  return g_mode;
}

SmkViewportMode SmkDisplayEffectiveMode(int race_active) {
  if (!race_active)
    return kSmkViewportOriginal;
  return g_mode;
}

void SmkDisplaySetAspect(SmkAspectMode aspect) {
  if (aspect >= kSmkAspectNative && aspect < kSmkAspectModeCount)
    g_aspect = aspect;
}

SmkAspectMode SmkDisplayGetAspect(void) {
  return g_aspect;
}

static int width_for_aspect(SmkAspectMode aspect) {
  switch (aspect) {
    case kSmkAspect16x9: return kSmk16x9Width;
    case kSmkAspect21x9: return kSmk21x9Width;
    case kSmkAspect32x9: return kSmk32x9Width;
    case kSmkAspectFit: return g_fit_width;
    default: return kSmkNativeWidth;
  }
}

int SmkDisplayFrameWidth(void) { return width_for_aspect(g_aspect); }

void SmkDisplaySetFitWidth(int width) {
  if (width >= kSmkNativeWidth && width <= kSmkMaximumWidth)
    g_fit_width = width;
}

void SmkDisplaySetSecondaryDetached(int detached) {
  g_secondary_detached = detached != 0;
}

int SmkDisplaySecondaryDetached(void) {
  return g_secondary_detached;
}

const char *SmkDisplayModeName(SmkViewportMode mode) {
  switch (mode) {
    case kSmkViewportOriginal: return "Original";
    case kSmkViewportDriver: return "Driver";
    case kSmkViewportDual: return "Dual";
    case kSmkViewportPip: return "Picture in picture";
    default: return "Unknown";
  }
}

SmkViewportMode SmkDisplayRaceMode(const SmkRacePresentation *race) {
  SmkViewportMode mode = SmkDisplayEffectiveMode(race->gameplay);
  /* A real second racer always keeps a full-sized view in this layout. */
  if (mode == kSmkViewportPip && !race->single_player)
    return kSmkViewportDual;
  return mode;
}

unsigned SmkDisplayFinisherRows(const uint16_t oam[256],
                                const uint8_t high_oam[32]) {
  unsigned rows = 0;
  for (int slot = 0; slot < 8; ++slot) {
    int y = oam[slot * 2] >> 8;
    int x = oam[slot * 2] & 255;
    if ((high_oam[slot / 4] >> ((slot & 3) * 2)) & 1) x -= 256;
    if (y != 0xe0 && x > -16) rows |= 1u << (slot / 2);
  }
  return rows;
}

void SmkDisplayHideParkedRows(uint16_t oam[256], const uint8_t high_oam[32]) {
  unsigned rows = SmkDisplayFinisherRows(oam, high_oam);
  for (int slot = 0; slot < 8; ++slot)
    if (!(rows & (1u << (slot / 2))))
      oam[slot * 2] = (uint16_t)((oam[slot * 2] & 255) | 0xe000);
}

int SmkDisplayCountersShown(const uint16_t oam[256], const uint8_t high_oam[32]) {
  int shown = 0;
  for (int i = 0; i < kSmkCounterSlots; ++i) {
    const int slot = kSmkCounterFirstSlot + i;
    const int x = oam[slot * 2] & 255;
    const int y = oam[slot * 2] >> 8;
    if (y == 0xe0 || ((high_oam[slot / 4] >> ((slot & 3) * 2)) & 1)) continue;
    const int row = y % kSmkViewportHeight - 84;
    /* Small tiles of the HUD's own palette and priority, at their place. */
    if (((high_oam[slot / 4] >> ((slot & 3) * 2)) & 2) ||
        (oam[slot * 2 + 1] >> 8) != 0x28 || (row != 0 && row != 8) ||
        x < 182 || x > 214 || ((x - 182) & 7))
      return 0;
    shown = 1;
  }
  return shown;
}

static int rank_window(int left, int right) {
  return left > right || left >= kSmkRankLeft;
}

int SmkDisplayRankRow(int y, int left1, int right1, int left2, int right2) {
  return y >= kSmkRankTop && y < kSmkViewportHeight &&
         (left1 <= right1 || left2 <= right2) &&
         rank_window(left1, right1) && rank_window(left2, right2);
}

uint32_t SmkPipMapInput(SmkPipControls *c,
                        const SmkRacePresentation *race, uint32_t input) {
  const uint32_t x = 0x0200u << (race->driver_lower ? 12 : 0);
  int down = (input & x) != 0;
  int active = g_mode == kSmkViewportPip && race->gameplay &&
               race->single_player;
  if (!active) {
    *c = (SmkPipControls){.x_down = 1};
    return input;
  }
  if (!c->active || c->load_generation != race->load_generation ||
      c->driver_lower != race->driver_lower) {
    *c = (SmkPipControls){.active = 1, .x_down = 1,
                          .suppress_hold = down,
                          .load_generation = race->load_generation,
                          .driver_lower = race->driver_lower};
  }
  if (!down) {
    c->x_down = 0;
    c->suppress_hold = 0;
    return input;
  }
  if (!race->can_toggle) {
    /* X retains its ordinary role in pause/results menus. An existing
     * consumed hold must not leak a fresh press into the guest, however. */
    c->x_down = 1;
    return c->suppress_hold ? input & ~x : input;
  }
  if (!c->x_down) {
    if (c->hidden) {
      c->hidden = 0;
      /* Select can still change the native camera while hidden. Only send
       * X when the restored/current guest camera actually needs toggling. */
      c->suppress_hold = !race->rear_view;
    } else if (race->rear_view) {
      c->hidden = 1;
      c->suppress_hold = 1;
    }
  }
  c->x_down = 1;
  return c->suppress_hold ? input & ~x : input;
}

int SmkDisplayBuildPipViews(const SmkRacePresentation *race, int hidden,
                           SmkAspectMode aspect, int width, int height,
                           SmkDisplayView views[2]) {
  if (!race->gameplay || !race->single_player)
    return SmkDisplayBuildViews(race->gameplay ? kSmkViewportDual
                                              : kSmkViewportOriginal,
                                race->gameplay, aspect, width, height, views);
  if (!SmkDisplayBuildSurfaceView(race->driver_lower, 1, aspect,
                                  width, height, &views[0]))
    return 0;
  /* The primary is a separately reconstructed camera, not a stretched copy
   * of the native half-screen. Its picture is built for this drawable aspect. */
  views[0].destination = (SmkDisplayRect){0, 0, width, height};
  if (hidden) return 1;
  SmkDisplayRect main = views[0].destination;
  int inset_width = main.w * 24 / 100;
  int inset_height = main.h * 24 / 100;
  if (inset_width < 1 || inset_height < 1) return 1;
  SmkDisplayBuildSurfaceView(!race->driver_lower, 1, aspect,
                             inset_width, inset_height, &views[1]);
  /* The map/rear camera projects into a half-height raster. Present it at
   * the full-picture aspect, reversing that vertical compression rather
   * than fitting the very wide 112-row strip into another short strip. */
  views[1].destination = fit_source(inset_width, inset_height,
                                    views[1].source.w, kSmkFrameHeight);
  int margin = main.w / 100;
  if (margin < 1) margin = 1;
  views[1].destination.x = main.x + margin;
  views[1].destination.y = main.y + margin;
  return 2;
}

const char *SmkDisplayAspectName(SmkAspectMode aspect) {
  switch (aspect) {
    case kSmkAspect16x9: return "16:9";
    case kSmkAspect21x9: return "21:9";
    case kSmkAspect32x9: return "32:9";
    case kSmkAspectFit: return "Fit to screen";
    default: return "4:3";
  }
}

int SmkDisplayBuildViews(SmkViewportMode mode, int gameplay_active,
                         SmkAspectMode aspect,
                         int output_width, int output_height,
                         SmkDisplayView views[2]) {
  if (!views || output_width <= 0 || output_height <= 0)
    return 0;

  SmkViewportMode effective =
      !gameplay_active ? kSmkViewportOriginal
                      : mode;
  int wide_gameplay = aspect != kSmkAspectNative && gameplay_active;
  int frame_width = width_for_aspect(aspect);
  int source_width = wide_gameplay ? frame_width : kSmkNativeWidth;
  int source_x =
      wide_gameplay ? 0 : (frame_width - kSmkNativeWidth) / 2;

  if (effective == kSmkViewportDual) {
    SmkDisplayRect canvas =
        fit_source(output_width, output_height,
                   source_width * 2, kSmkViewportHeight);
    int left_width = canvas.w / 2;
    views[0].source =
        (SmkDisplayRect){source_x, 0, source_width, kSmkViewportHeight};
    views[0].destination =
        (SmkDisplayRect){canvas.x, canvas.y, left_width, canvas.h};
    views[1].source =
        (SmkDisplayRect){source_x, kSmkViewportHeight,
                         source_width, kSmkViewportHeight};
    views[1].destination =
        (SmkDisplayRect){canvas.x + left_width, canvas.y,
                         canvas.w - left_width, canvas.h};
    return 2;
  }

  if (effective == kSmkViewportDriver) {
    views[0].source =
        (SmkDisplayRect){source_x, 0, source_width, kSmkViewportHeight};
  } else {
    int original_x = (frame_width - kSmkNativeWidth) / 2;
    views[0].source =
        (SmkDisplayRect){original_x, 0, kSmkNativeWidth, kSmkFrameHeight};
  }
  views[0].destination =
      fit_source(output_width, output_height,
                 views[0].source.w, views[0].source.h);
  return 1;
}

int SmkDisplayBuildSurfaceView(int lower_surface, int gameplay_active,
                               SmkAspectMode aspect,
                               int output_width, int output_height,
                               SmkDisplayView *view) {
  if (!view || output_width <= 0 || output_height <= 0)
    return 0;

  int wide_gameplay = gameplay_active && aspect != kSmkAspectNative;
  int source_width = wide_gameplay ? width_for_aspect(aspect) : kSmkNativeWidth;
  int frame_width = width_for_aspect(aspect);
  view->source =
      (SmkDisplayRect){wide_gameplay ? 0
                                    : (frame_width - kSmkNativeWidth) / 2,
                       gameplay_active && lower_surface ? kSmkViewportHeight : 0,
                       source_width,
                       gameplay_active ? kSmkViewportHeight : kSmkFrameHeight};
  view->destination =
      fit_source(output_width, output_height,
                 view->source.w, view->source.h);
  return 1;
}
