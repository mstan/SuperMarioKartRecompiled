#pragma once

typedef enum SmkViewportMode {
  kSmkViewportOriginal = 0,
  kSmkViewportAutoDual,
  kSmkViewportDual,
  kSmkViewportDriver,
  kSmkViewportLower,
  kSmkViewportModeCount,
} SmkViewportMode;

enum {
  kSmkNativeWidth = 256,
  kSmkWideWidth = 342,
  kSmkFrameHeight = 224,
  kSmkViewportHeight = 112,
};

typedef struct SmkDisplayRect {
  int x;
  int y;
  int w;
  int h;
} SmkDisplayRect;

typedef struct SmkDisplayView {
  SmkDisplayRect source;
  SmkDisplayRect destination;
} SmkDisplayView;

void SmkDisplaySetMode(SmkViewportMode mode);
SmkViewportMode SmkDisplayGetMode(void);
SmkViewportMode SmkDisplayEffectiveMode(int race_active);
void SmkDisplaySetWidescreen(int enabled);
int SmkDisplayWidescreenEnabled(void);
int SmkDisplayFrameWidth(void);
const char *SmkDisplayModeName(SmkViewportMode mode);
int SmkDisplayBuildViews(SmkViewportMode mode, int gameplay_active,
                         int widescreen,
                         int output_width, int output_height,
                         SmkDisplayView views[2]);
int SmkDisplayRaceActive(const unsigned char *wram, int wram_size);
