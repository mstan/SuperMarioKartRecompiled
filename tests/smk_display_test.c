#include "smk_display.h"

#include <assert.h>
#include <string.h>

static void test_dual_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportDual, 1, kSmkAspectNative,
             1280, 480, views) == 2);
  assert(views[0].source.x == 0 && views[0].source.y == 0);
  assert(views[0].source.w == 256 && views[0].source.h == 112);
  assert(views[1].source.y == 112 && views[1].source.h == 112);
  assert(views[0].destination.x == 0 && views[0].destination.w == 640);
  assert(views[1].destination.x == 640 && views[1].destination.w == 640);
  assert(views[0].destination.h == 480);
}

static void test_auto_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 0, kSmkAspectNative,
             800, 600, views) == 1);
  assert(views[0].source.h == 224);
  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 1, kSmkAspectNative,
             800, 600, views) == 2);
  assert(views[0].destination.y == 150);
  assert(views[0].destination.h == 300);
}

static void test_single_half_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportDriver, 1, kSmkAspectNative,
             800, 600, views) == 1);
  assert(views[0].source.y == 0 && views[0].source.h == 112);

  assert(SmkDisplayBuildSurfaceView(
             1, 1, kSmkAspectNative, 800, 600, &views[0]) == 1);
  assert(views[0].source.y == 112);
  assert(views[0].source.w == 256 && views[0].source.h == 112);
}

static void test_race_marker(void) {
  unsigned char wram[0x1100];
  memset(wram, 0, sizeof(wram));
  assert(!SmkDisplayRaceActive(wram, sizeof(wram)));
  wram[0x10c1] = 0x7f;
  wram[0x10f9] = 0x80;
  assert(SmkDisplayRaceActive(wram, sizeof(wram)));
}

static void test_widescreen_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 1, kSmkAspect16x9,
             1536, 432, views) == 2);
  assert(views[0].source.x == 0 && views[0].source.w == 342);
  assert(views[1].source.x == 0 && views[1].source.w == 342);
  assert(views[0].destination.w == 768);
  assert(views[0].destination.h == 432);
  assert(views[1].destination.x == 768);

  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 0, kSmkAspect16x9,
             768, 576, views) == 1);
  assert(views[0].source.x == 43 && views[0].source.w == 256);
  assert(views[0].source.h == 224);
}

static void test_ultrawide_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 1, kSmkAspect21x9,
             1792, 384, views) == 2);
  assert(views[0].source.x == 0 && views[0].source.w == 448);
  assert(views[1].source.x == 0 && views[1].source.w == 448);
  assert(views[0].destination.w == 896);
  assert(views[0].destination.h == 384);
  assert(views[1].destination.x == 896);

  assert(SmkDisplayBuildSurfaceView(
             0, 1, kSmkAspect21x9, 1260, 540, &views[0]) == 1);
  assert(views[0].source.x == 0 && views[0].source.w == 448);
  assert(views[0].destination.w == 1260);
  assert(views[0].destination.h == 540);

  assert(SmkDisplayBuildSurfaceView(
             1, 1, kSmkAspect21x9, 1260, 540, &views[0]) == 1);
  assert(views[0].source.y == 112 && views[0].source.w == 448);

  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 0, kSmkAspect21x9,
             768, 576, views) == 1);
  assert(views[0].source.x == 96 && views[0].source.w == 256);
}

static void test_display_configuration(void) {
  SmkDisplaySetAspect(kSmkAspect21x9);
  assert(SmkDisplayGetAspect() == kSmkAspect21x9);
  assert(SmkDisplayFrameWidth() == 448);
  SmkDisplaySetSecondaryDetached(1);
  assert(SmkDisplaySecondaryDetached());
  SmkDisplaySetSecondaryDetached(0);
  SmkDisplaySetAspect(kSmkAspectNative);
}

int main(void) {
  test_dual_geometry();
  test_auto_geometry();
  test_single_half_geometry();
  test_widescreen_geometry();
  test_ultrawide_geometry();
  test_display_configuration();
  test_race_marker();
  return 0;
}
