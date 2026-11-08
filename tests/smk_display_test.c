#include "smk_display.h"

/* These checks must remain active in Release configurations. */
#ifdef NDEBUG
#undef NDEBUG
#endif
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
  assert(views[0].destination.h == 240);
  assert(views[0].destination.y == 120);
}

static void test_auto_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 0, kSmkAspectNative,
             800, 600, views) == 1);
  assert(views[0].source.h == 224);
  for (int lower = 0; lower < 2; lower++) {
    assert(SmkDisplayBuildSurfaceView(lower, 0, kSmkAspect21x9,
                                     768, 576, &views[0]) == 1);
    assert(views[0].source.x == 96 && views[0].source.y == 0);
    assert(views[0].source.w == 256 && views[0].source.h == 224);
    assert(views[0].destination.w == 768 && views[0].destination.h == 576);
  }
  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 1, kSmkAspectNative,
             800, 600, views) == 2);
  assert(views[0].destination.y == 225);
  assert(views[0].destination.h == 150);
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

static void test_return_to_menu(void) {
  SmkDisplayView views[2];
  const SmkViewportMode modes[] = {
      kSmkViewportAutoDual, kSmkViewportDriver};
  for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
    SmkDisplaySetMode(modes[i]);
    assert(SmkDisplayEffectiveMode(0) == kSmkViewportOriginal);
    assert(SmkDisplayBuildViews(modes[i], 0, kSmkAspect16x9,
                               1536, 432, views) == 1);
    assert(views[0].source.x == 43 && views[0].source.w == 256);
    assert(views[0].source.y == 0 && views[0].source.h == 224);
    assert(SmkDisplayEffectiveMode(1) ==
           (modes[i] == kSmkViewportAutoDual ? kSmkViewportDual : modes[i]));
  }
  assert(SmkDisplayBuildViews(kSmkViewportDual, 0, kSmkAspect16x9,
                             1536, 432, views) == 1);
  assert(views[0].source.h == 224);
  SmkDisplaySetMode(kSmkViewportOriginal);
}

static void test_widescreen_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportAutoDual, 1, kSmkAspect16x9,
             1536, 432, views) == 2);
  assert(views[0].source.x == 0 && views[0].source.w == 342);
  assert(views[1].source.x == 0 && views[1].source.w == 342);
  assert(views[0].destination.w == 768);
  assert(views[0].destination.h == 216);
  assert(views[0].destination.y == 108);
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
  assert(views[0].destination.h == 192);
  assert(views[0].destination.y == 96);
  assert(views[1].destination.x == 896);

  assert(SmkDisplayBuildSurfaceView(
             0, 1, kSmkAspect21x9, 1260, 540, &views[0]) == 1);
  assert(views[0].source.x == 0 && views[0].source.w == 448);
  assert(views[0].destination.w == 1260);
  assert(views[0].destination.h == 270);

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
  test_return_to_menu();
  return 0;
}
