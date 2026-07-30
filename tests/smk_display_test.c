#include "smk_display.h"

#include <assert.h>
#include <string.h>

static void test_dual_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportDual, 1, 0, 1280, 480, views) == 2);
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
             kSmkViewportAutoDual, 0, 0, 800, 600, views) == 1);
  assert(views[0].source.h == 224);
  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 1, 0, 800, 600, views) == 2);
  assert(views[0].destination.y == 150);
  assert(views[0].destination.h == 300);
}

static void test_single_half_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportDriver, 1, 0, 800, 600, views) == 1);
  assert(views[0].source.y == 0 && views[0].source.h == 112);
  assert(SmkDisplayBuildViews(
             kSmkViewportLower, 1, 0, 800, 600, views) == 1);
  assert(views[0].source.y == 112 && views[0].source.h == 112);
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
             kSmkViewportAutoDual, 1, 1, 1536, 432, views) == 2);
  assert(views[0].source.x == 0 && views[0].source.w == 342);
  assert(views[1].source.x == 0 && views[1].source.w == 342);
  assert(views[0].destination.w == 768);
  assert(views[0].destination.h == 432);
  assert(views[1].destination.x == 768);

  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 0, 1, 768, 576, views) == 1);
  assert(views[0].source.x == 43 && views[0].source.w == 256);
  assert(views[0].source.h == 224);
}

int main(void) {
  test_dual_geometry();
  test_auto_geometry();
  test_single_half_geometry();
  test_widescreen_geometry();
  test_race_marker();
  return 0;
}
