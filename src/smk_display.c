#include "smk_display.h"

static SmkViewportMode g_mode = kSmkViewportOriginal;
static SmkAspectMode g_aspect = kSmkAspectNative;
static int g_secondary_detached;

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

void SmkDisplaySetAspect(SmkAspectMode aspect) {
  if (aspect >= kSmkAspectNative && aspect < kSmkAspectModeCount)
    g_aspect = aspect;
}

SmkAspectMode SmkDisplayGetAspect(void) {
  return g_aspect;
}

int SmkDisplayFrameWidth(void) {
  switch (g_aspect) {
    case kSmkAspect16x9: return kSmk16x9Width;
    case kSmkAspect21x9: return kSmk21x9Width;
    default: return kSmkNativeWidth;
  }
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
    case kSmkViewportAutoDual: return "Automatic dual";
    case kSmkViewportDriver: return "Driver";
    case kSmkViewportDual: return "Dual";
    default: return "Unknown";
  }
}

const char *SmkDisplayAspectName(SmkAspectMode aspect) {
  switch (aspect) {
    case kSmkAspect16x9: return "16:9";
    case kSmkAspect21x9: return "21:9";
    default: return "4:3";
  }
}

static void aspect_ratio(SmkAspectMode aspect, int *width, int *height) {
  if (aspect == kSmkAspect16x9) {
    *width = 16;
    *height = 9;
  } else if (aspect == kSmkAspect21x9) {
    *width = 21;
    *height = 9;
  } else {
    *width = 4;
    *height = 3;
  }
}

int SmkDisplayBuildViews(SmkViewportMode mode, int gameplay_active,
                         SmkAspectMode aspect,
                         int output_width, int output_height,
                         SmkDisplayView views[2]) {
  if (!views || output_width <= 0 || output_height <= 0)
    return 0;

  SmkViewportMode effective =
      mode == kSmkViewportAutoDual
          ? (gameplay_active ? kSmkViewportDual : kSmkViewportOriginal)
          : mode;
  int wide_gameplay = aspect != kSmkAspectNative && gameplay_active;
  int frame_width =
      aspect == kSmkAspect21x9
          ? kSmk21x9Width
          : (aspect == kSmkAspect16x9 ? kSmk16x9Width : kSmkNativeWidth);
  int source_width = wide_gameplay ? frame_width : kSmkNativeWidth;
  int source_x =
      wide_gameplay ? 0 : (frame_width - kSmkNativeWidth) / 2;

  if (effective == kSmkViewportDual) {
    int aspect_width;
    int aspect_height;
    aspect_ratio(wide_gameplay ? aspect : kSmkAspectNative,
                 &aspect_width, &aspect_height);
    SmkDisplayRect canvas =
        fit_aspect(output_width, output_height,
                   aspect_width * 2, aspect_height);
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

  int aspect_width;
  int aspect_height;
  aspect_ratio(
      wide_gameplay && effective != kSmkViewportOriginal
          ? aspect
          : kSmkAspectNative,
      &aspect_width, &aspect_height);
  views[0].destination =
      fit_aspect(output_width, output_height, aspect_width, aspect_height);
  if (effective == kSmkViewportDriver) {
    views[0].source =
        (SmkDisplayRect){source_x, 0, source_width, kSmkViewportHeight};
  } else {
    int original_x = (frame_width - kSmkNativeWidth) / 2;
    views[0].source =
        (SmkDisplayRect){original_x, 0, kSmkNativeWidth, kSmkFrameHeight};
  }
  return 1;
}

int SmkDisplayBuildSurfaceView(int lower_surface, int gameplay_active,
                               SmkAspectMode aspect,
                               int output_width, int output_height,
                               SmkDisplayView *view) {
  if (!view || output_width <= 0 || output_height <= 0)
    return 0;

  int wide_gameplay = gameplay_active && aspect != kSmkAspectNative;
  int source_width =
      wide_gameplay
          ? (aspect == kSmkAspect21x9 ? kSmk21x9Width : kSmk16x9Width)
          : kSmkNativeWidth;
  int frame_width =
      aspect == kSmkAspect21x9
          ? kSmk21x9Width
          : (aspect == kSmkAspect16x9 ? kSmk16x9Width : kSmkNativeWidth);
  int aspect_width;
  int aspect_height;
  aspect_ratio(
      wide_gameplay ? aspect : kSmkAspectNative,
      &aspect_width, &aspect_height);
  view->source =
      (SmkDisplayRect){wide_gameplay ? 0
                                    : (frame_width - kSmkNativeWidth) / 2,
                       lower_surface ? kSmkViewportHeight : 0,
                       source_width, kSmkViewportHeight};
  view->destination =
      fit_aspect(output_width, output_height, aspect_width, aspect_height);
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
