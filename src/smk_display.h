#pragma once

typedef enum SmkViewportMode {
  kSmkViewportOriginal = 0,
  kSmkViewportAutoDual,
  kSmkViewportDriver,
  kSmkViewportModeCount,
  kSmkViewportDual,
} SmkViewportMode;

typedef enum SmkAspectMode {
  kSmkAspectNative = 0,
  kSmkAspect16x9,
  kSmkAspect21x9,
  kSmkAspectModeCount,
} SmkAspectMode;

enum {
  kSmkNativeWidth = 256,
  kSmk16x9Width = 342,
  kSmk21x9Width = 448,
  kSmkMaximumWidth = kSmk21x9Width,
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
void SmkDisplaySetAspect(SmkAspectMode aspect);
SmkAspectMode SmkDisplayGetAspect(void);
int SmkDisplayFrameWidth(void);
void SmkDisplaySetSecondaryDetached(int detached);
int SmkDisplaySecondaryDetached(void);
const char *SmkDisplayModeName(SmkViewportMode mode);
const char *SmkDisplayAspectName(SmkAspectMode aspect);
int SmkDisplayBuildViews(SmkViewportMode mode, int gameplay_active,
                         SmkAspectMode aspect,
                         int output_width, int output_height,
                         SmkDisplayView views[2]);
int SmkDisplayBuildSurfaceView(int lower_surface, int gameplay_active,
                               SmkAspectMode aspect,
                               int output_width, int output_height,
                               SmkDisplayView *view);
int SmkDisplayRaceActive(const unsigned char *wram, int wram_size);
