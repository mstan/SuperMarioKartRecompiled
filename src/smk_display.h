#pragma once

#include <stdint.h>

typedef enum SmkViewportMode {
  kSmkViewportOriginal = 0,
  kSmkViewportDriver,
  kSmkViewportPip,
  kSmkViewportModeCount,
  kSmkViewportDual,
} SmkViewportMode;

typedef enum SmkAspectMode {
  kSmkAspectNative = 0,
  kSmkAspect16x9,
  kSmkAspect21x9,
  kSmkAspectFit,
  kSmkAspect32x9,
  kSmkAspectModeCount,
} SmkAspectMode;

enum {
  kSmkNativeWidth = 256,
  kSmk16x9Width = 342,
  kSmk21x9Width = 448,
  kSmk32x9Width = 682,
  kSmkMaximumWidth = kSmk32x9Width,
  kSmkNativeColumn = (kSmkMaximumWidth - kSmkNativeWidth) / 2,
  kSmkFrameHeight = 224,
  kSmkViewportHeight = 112,
  kSmkPipMaximumHeight = 512,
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

/* Decoded from the game's own current race/camera state, never controller count. */
typedef struct SmkRacePresentation {
  int gameplay;
  int single_player;
  int driver_lower;
  int rear_view;
  int can_toggle;
  uint32_t load_generation;
} SmkRacePresentation;

typedef struct SmkPipControls {
  uint32_t load_generation;
  int active;
  int x_down;
  int suppress_hold;
  int hidden;
  int driver_lower;
} SmkPipControls;

/* Rows (bits 0..3) of the race finishers list the game itself shows in this
 * field. OAM slots 0..7 are four face/number pairs; until a driver finishes,
 * a row waits right of the 256-pixel picture with a filler face tile. */
unsigned SmkDisplayFinisherRows(const uint16_t oam[256],
                                const uint8_t high_oam[32]);
/* Move the other rows below the picture, so widescreen margins do not show
 * what the game parks beyond its own right edge. */
void SmkDisplayHideParkedRows(uint16_t oam[256], const uint8_t high_oam[32]);

enum {
  kSmkCounterFirstSlot = 16,  /* lives and coins, two rows of four */
  kSmkCounterSlots = 8,
  kSmkRankLeft = 176,         /* the place number's corner of a field, */
  kSmkRankTop = 36,           /* large enough for its enlarged digits */
};
/* True when OAM slots 16..23 hold the race's lives and coin counters and
 * nothing else, so they can move to a wide picture's right edge. */
int SmkDisplayCountersShown(const uint16_t oam[256], const uint8_t high_oam[32]);
/* The race draws the place number with the two colour windows. True when the
 * open windows of field row `y` (0..111) lie in its corner. An empty window
 * has left > right; at least one must be open. */
int SmkDisplayRankRow(int y, int left1, int right1, int left2, int right2);

uint32_t SmkPipMapInput(SmkPipControls *controls,
                        const SmkRacePresentation *race, uint32_t input);
SmkViewportMode SmkDisplayRaceMode(const SmkRacePresentation *race);
int SmkDisplayBuildPipViews(const SmkRacePresentation *race, int hidden,
                           SmkAspectMode aspect, int width, int height,
                           SmkDisplayView views[2]);

void SmkDisplaySetMode(SmkViewportMode mode);
SmkViewportMode SmkDisplayGetMode(void);
SmkViewportMode SmkDisplayEffectiveMode(int race_active);
void SmkDisplaySetAspect(SmkAspectMode aspect);
SmkAspectMode SmkDisplayGetAspect(void);
int SmkDisplayFrameWidth(void);
void SmkDisplaySetFitWidth(int width);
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
