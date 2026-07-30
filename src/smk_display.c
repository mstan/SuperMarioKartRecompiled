#include "smk_display.h"

static SmkViewportMode g_mode = kSmkViewportOriginal;
static int g_widescreen;

static SmkDisplayRect fit_aspect(int output_width, int output_height,
                                 int aspect_width, int aspect_height) {
  SmkDisplayRect result = {0, 0, output_width, output_height};
  if (output_width <= 0 || output_height <= 0)
    return result;

  if ((long long)output_width * aspect_height >
      (long long)output_height * aspect_width) {
    result.w = output_height * aspect_width / aspect_height;
    result.x = (output_width - result.w) / 2;
  } else {
    result.h = output_width * aspect_height / aspect_width;
    result.y = (output_height - result.h) / 2;
  }
  return result;
}

void SmkDisplaySetMode(SmkViewportMode mode) {
  if (mode >= kSmkViewportOriginal && mode < kSmkViewportModeCount)
    g_mode = mode;
}

SmkViewportMode SmkDisplayGetMode(void) {
  return g_mode;
}

SmkViewportMode SmkDisplayEffectiveMode(int race_active) {
  if (g_mode == kSmkViewportAutoDual)
    return race_active ? kSmkViewportDual : kSmkViewportOriginal;
  return g_mode;
}

void SmkDisplaySetWidescreen(int enabled) {
  g_widescreen = enabled != 0;
}

int SmkDisplayWidescreenEnabled(void) {
  return g_widescreen;
}

int SmkDisplayFrameWidth(void) {
  return g_widescreen ? kSmkWideWidth : kSmkNativeWidth;
}

const char *SmkDisplayModeName(SmkViewportMode mode) {
  switch (mode) {
    case kSmkViewportOriginal: return "Original";
    case kSmkViewportAutoDual: return "Automatic dual";
    case kSmkViewportDual: return "Dual";
    case kSmkViewportDriver: return "Driver";
    case kSmkViewportLower: return "Lower view";
    default: return "Unknown";
  }
}

int SmkDisplayBuildViews(SmkViewportMode mode, int gameplay_active,
                         int widescreen,
                         int output_width, int output_height,
                         SmkDisplayView views[2]) {
  if (!views || output_width <= 0 || output_height <= 0)
    return 0;

  SmkViewportMode effective =
      mode == kSmkViewportAutoDual
          ? (gameplay_active ? kSmkViewportDual : kSmkViewportOriginal)
          : mode;
  int wide_gameplay = widescreen && gameplay_active;
  int source_width = wide_gameplay ? kSmkWideWidth : kSmkNativeWidth;
  int source_x =
      wide_gameplay ? 0 : (widescreen ? (kSmkWideWidth - kSmkNativeWidth) / 2
                                     : 0);

  if (effective == kSmkViewportDual) {
    SmkDisplayRect canvas =
        fit_aspect(output_width, output_height,
                   wide_gameplay ? 32 : 8, wide_gameplay ? 9 : 3);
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

  views[0].destination =
      fit_aspect(output_width, output_height,
                 wide_gameplay && effective != kSmkViewportOriginal ? 16 : 4,
                 wide_gameplay && effective != kSmkViewportOriginal ? 9 : 3);
  if (effective == kSmkViewportDriver) {
    views[0].source =
        (SmkDisplayRect){source_x, 0, source_width, kSmkViewportHeight};
  } else if (effective == kSmkViewportLower) {
    views[0].source =
        (SmkDisplayRect){source_x, kSmkViewportHeight,
                         source_width, kSmkViewportHeight};
  } else {
    int original_x =
        widescreen ? (kSmkWideWidth - kSmkNativeWidth) / 2 : 0;
    views[0].source =
        (SmkDisplayRect){original_x, 0, kSmkNativeWidth, kSmkFrameHeight};
  }
  return 1;
}

int SmkDisplayRaceActive(const unsigned char *wram, int wram_size) {
  if (!wram || wram_size <= 0x10f9)
    return 0;

  /*
   * SMK encodes current/max lap as $7f..$85 while a GP or time-trial race
   * owns the two stacked Mode 7 surfaces. This stays present-only: no guest
   * state is changed, and F6 can force dual mode for battle/diagnostic cases.
   */
  const unsigned int lap = wram[0x10c1];
  const unsigned int max_lap = wram[0x10f9];
  return lap >= 0x7f && lap <= 0x85 &&
         max_lap >= 0x7f && max_lap <= 0x85;
}
