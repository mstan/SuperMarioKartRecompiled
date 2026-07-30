#include "smk_display.h"

enum {
  kSnesWidth = 256,
  kSnesHeight = 224,
  kViewportHeight = 112,
};

static SmkViewportMode g_mode = kSmkViewportOriginal;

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

const char *SmkDisplayModeName(SmkViewportMode mode) {
  switch (mode) {
    case kSmkViewportOriginal: return "Original";
    case kSmkViewportAutoDual: return "Automatic dual 4:3";
    case kSmkViewportDual: return "Dual 4:3";
    case kSmkViewportDriver: return "Driver 4:3";
    case kSmkViewportLower: return "Lower view 4:3";
    default: return "Unknown";
  }
}

int SmkDisplayBuildViews(SmkViewportMode mode, int race_active,
                         int output_width, int output_height,
                         SmkDisplayView views[2]) {
  if (!views || output_width <= 0 || output_height <= 0)
    return 0;

  SmkViewportMode effective =
      mode == kSmkViewportAutoDual
          ? (race_active ? kSmkViewportDual : kSmkViewportOriginal)
          : mode;

  if (effective == kSmkViewportDual) {
    SmkDisplayRect canvas =
        fit_aspect(output_width, output_height, 8, 3);
    int left_width = canvas.w / 2;
    views[0].source = (SmkDisplayRect){0, 0, kSnesWidth, kViewportHeight};
    views[0].destination =
        (SmkDisplayRect){canvas.x, canvas.y, left_width, canvas.h};
    views[1].source =
        (SmkDisplayRect){0, kViewportHeight, kSnesWidth, kViewportHeight};
    views[1].destination =
        (SmkDisplayRect){canvas.x + left_width, canvas.y,
                         canvas.w - left_width, canvas.h};
    return 2;
  }

  views[0].destination = fit_aspect(output_width, output_height, 4, 3);
  if (effective == kSmkViewportDriver) {
    views[0].source =
        (SmkDisplayRect){0, 0, kSnesWidth, kViewportHeight};
  } else if (effective == kSmkViewportLower) {
    views[0].source =
        (SmkDisplayRect){0, kViewportHeight, kSnesWidth, kViewportHeight};
  } else {
    views[0].source = (SmkDisplayRect){0, 0, kSnesWidth, kSnesHeight};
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
