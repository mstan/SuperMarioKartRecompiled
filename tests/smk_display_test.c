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

static void test_dual_menu_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportDual, 0, kSmkAspectNative,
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
             kSmkViewportDual, 1, kSmkAspectNative,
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
      kSmkViewportPip, kSmkViewportDriver};
  for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
    SmkDisplaySetMode(modes[i]);
    assert(SmkDisplayEffectiveMode(0) == kSmkViewportOriginal);
    assert(SmkDisplayBuildViews(modes[i], 0, kSmkAspect16x9,
                               1536, 432, views) == 1);
    assert(views[0].source.x == 43 && views[0].source.w == 256);
    assert(views[0].source.y == 0 && views[0].source.h == 224);
    assert(SmkDisplayEffectiveMode(1) == modes[i]);
  }
  assert(SmkDisplayBuildViews(kSmkViewportDual, 0, kSmkAspect16x9,
                             1536, 432, views) == 1);
  assert(views[0].source.h == 224);
  SmkDisplaySetMode(kSmkViewportOriginal);
}

static void test_widescreen_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportDual, 1, kSmkAspect16x9,
             1536, 432, views) == 2);
  assert(views[0].source.x == 0 && views[0].source.w == 342);
  assert(views[1].source.x == 0 && views[1].source.w == 342);
  assert(views[0].destination.w == 768);
  assert(views[0].destination.h == 216);
  assert(views[0].destination.y == 108);
  assert(views[1].destination.x == 768);

  assert(SmkDisplayBuildViews(
             kSmkViewportDual, 0, kSmkAspect16x9,
             768, 576, views) == 1);
  assert(views[0].source.x == 43 && views[0].source.w == 256);
  assert(views[0].source.h == 224);
}

static void test_ultrawide_geometry(void) {
  SmkDisplayView views[2];
  assert(SmkDisplayBuildViews(
             kSmkViewportDual, 1, kSmkAspect21x9,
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
             kSmkViewportDual, 0, kSmkAspect21x9,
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

static void test_pip_geometry(void) {
  SmkRacePresentation race = {.gameplay = 1, .single_player = 1};
  SmkDisplayView v[2];
  SmkDisplaySetMode(kSmkViewportPip);
  const int sizes[][2] = {{960, 270}, {1280, 720}, {2048, 818},
                         {800, 600}, {1792, 384}, {37, 19}};
  for (int aspect = 0; aspect < kSmkAspectModeCount; aspect++) {
    for (unsigned n = 0; n < sizeof(sizes) / sizeof(sizes[0]); n++) {
      int w = sizes[n][0], h = sizes[n][1];
      assert(SmkDisplayBuildPipViews(&race, 0, aspect, w, h, v) == 2);
      assert(v[0].source.y == 0 && v[1].source.y == 112);
      assert(v[0].source.h == 112 && v[1].source.h == 112);
      assert(v[0].source.w == v[1].source.w);
      assert(v[0].destination.x == 0 && v[0].destination.y == 0);
      assert(v[0].destination.w == w && v[0].destination.h == h);
      assert(v[1].destination.x >= 0 && v[1].destination.x < w / 4);
      assert(v[1].destination.y >= v[0].destination.y);
      assert(v[1].destination.x + v[1].destination.w <=
             v[0].destination.x + v[0].destination.w);
      assert(v[1].destination.y + v[1].destination.h <=
             v[0].destination.y + v[0].destination.h);
      /* Secondary projection is expanded back to the full-picture aspect. */
      int error = v[1].destination.w * 224 * 6 -
                  v[1].destination.h * v[1].source.w * 7;
      assert(error >= -v[1].source.w * 7 && error <= v[1].source.w * 7);
      assert(SmkDisplayBuildPipViews(&race, 1, aspect, w, h, v) == 1);
    }
  }
  race.driver_lower = 1;
  assert(SmkDisplayBuildPipViews(&race, 0, kSmkAspect16x9, 960, 270, v) == 2);
  assert(v[0].source.y == 112 && v[1].source.y == 0);
  race.single_player = 0;
  assert(SmkDisplayRaceMode(&race) == kSmkViewportDual);
  assert(SmkDisplayBuildPipViews(&race, 1, kSmkAspect16x9, 1536, 432, v) == 2);
  assert(v[0].destination.w == v[1].destination.w);
  race.gameplay = 0;
  assert(SmkDisplayRaceMode(&race) == kSmkViewportOriginal);
  assert(SmkDisplayBuildPipViews(&race, 0, kSmkAspect16x9, 768, 576, v) == 1);
  assert(v[0].source.w == 256 && v[0].source.h == 224);
}

static void test_pip_input(void) {
  const uint32_t x = 0x200, select = 4, other = 0xc0000101u;
  SmkRacePresentation race = {.gameplay = 1, .single_player = 1, .can_toggle = 1};
  SmkPipControls c = {0};
  SmkDisplaySetMode(kSmkViewportPip);
  assert(SmkPipMapInput(&c, &race, x) == 0); /* Entry requires release. */
  assert(SmkPipMapInput(&c, &race, 0) == 0);
  assert(SmkPipMapInput(&c, &race, x | other) == (x | other));
  race.rear_view = 1; /* Guest committed its ordinary X transition. */
  for (int n = 0; n < 120; n++) {
    assert(SmkPipMapInput(&c, &race, x) == x);
    assert(!c.hidden);
  }
  SmkPipMapInput(&c, &race, 0);
  assert(SmkPipMapInput(&c, &race, x | other) == other);
  assert(c.hidden);
  for (int n = 0; n < 120; n++)
    assert(SmkPipMapInput(&c, &race, x) == 0);
  SmkPipMapInput(&c, &race, 0);
  assert(SmkPipMapInput(&c, &race, x) == x);
  assert(!c.hidden);
  race.rear_view = 0;
  SmkPipMapInput(&c, &race, 0);
  assert(SmkPipMapInput(&c, &race, select) == select);
  race.rear_view = 1;
  assert(SmkPipMapInput(&c, &race, x) == 0 && c.hidden);
  SmkPipMapInput(&c, &race, 0);
  SmkPipMapInput(&c, &race, select); /* Native Select while Off. */
  race.rear_view = 0;
  assert(SmkPipMapInput(&c, &race, x) == 0 && !c.hidden);
  race.load_generation++;
  assert(SmkPipMapInput(&c, &race, x) == 0 && !c.hidden);
  SmkPipMapInput(&c, &race, 0);
  race.can_toggle = 0;
  assert(SmkPipMapInput(&c, &race, x | select) == (x | select));
  race.can_toggle = 1;
  assert(SmkPipMapInput(&c, &race, x) == x && !c.hidden);
  race.single_player = 0;
  assert(SmkPipMapInput(&c, &race, x | select) == (x | select));
  race.single_player = 1;
  race.driver_lower = 1;
  SmkPipMapInput(&c, &race, 0);
  assert(SmkPipMapInput(&c, &race, (x << 12) | x) == ((x << 12) | x));
  race.rear_view = 1;
  SmkPipMapInput(&c, &race, 0);
  assert(SmkPipMapInput(&c, &race, (x << 12) | x) == x && c.hidden);
  race.gameplay = 0;
  assert(SmkPipMapInput(&c, &race, x | select) == (x | select));
  assert(!c.hidden);
  race.gameplay = 1;
  for (int mode = 0; mode < kSmkViewportPip; mode++) {
    SmkDisplaySetMode(mode);
    assert(SmkPipMapInput(&c, &race, x | select) == (x | select));
  }
  SmkDisplaySetMode(kSmkViewportOriginal);
}

/* OAM values recorded from a 50cc Mushroom Cup race. */
static void test_finisher_rows(void) {
  uint16_t oam[256] = {0};
  uint8_t high[32] = {0};
  for (int row = 0; row < 4; ++row) {
    unsigned y = 39 + row * 17;
    oam[row * 4] = (uint16_t)(y << 8 | (272 & 255));
    oam[row * 4 + 1] = 0xe080;
    oam[row * 4 + 2] = (uint16_t)(y << 8 | (264 & 255));
  }
  high[0] = high[1] = 0xff;
  assert(SmkDisplayFinisherRows(oam, high) == 0);
  /* The first driver has finished: its pair is on screen. */
  oam[0] = 39 << 8 | 16;
  oam[2] = 39 << 8 | 8;
  high[0] = 0xfa;
  assert(SmkDisplayFinisherRows(oam, high) == 1);
  uint16_t shown[256];
  memcpy(shown, oam, sizeof(shown));
  shown[16] = 0x1234;
  SmkDisplayHideParkedRows(shown, high);
  assert(shown[0] == oam[0] && shown[2] == oam[2] && shown[1] == oam[1]);
  for (int slot = 2; slot < 8; ++slot)
    assert(shown[slot * 2] >> 8 == 0xe0 &&
           (shown[slot * 2] & 255) == (oam[slot * 2] & 255) &&
           shown[slot * 2 + 1] == oam[slot * 2 + 1]);
  assert(shown[16] == 0x1234);
  /* All four; only the ninth X bit tells them from parked rows. */
  high[0] = high[1] = 0xaa;
  assert(SmkDisplayFinisherRows(oam, high) == 15);
  /* A row parked below the picture is hidden whatever its X says. */
  oam[0] = 0xe010;
  oam[2] = 0xe008;
  assert(SmkDisplayFinisherRows(oam, high) == 14);
}

/* Slots 16..23 as the race sets them, in player one's field. */
static void set_counters(uint16_t oam[256], int field) {
  static const uint8_t x[8] = {182, 190, 198, 206, 190, 198, 206, 214};
  static const uint16_t tile[8] = {0x285e, 0x285f, 0x284e, 0x28aa,
                                   0x284f, 0x284e, 0x28a7, 0x28b7};
  for (int i = 0; i < 8; ++i) {
    oam[(16 + i) * 2] = (uint16_t)(x[i] | (field * 112 + (i < 4 ? 84 : 92)) << 8);
    oam[(16 + i) * 2 + 1] = tile[i];
  }
}

static void test_counters(void) {
  uint16_t oam[256];
  uint8_t high[32] = {0};
  for (int slot = 0; slot < 128; ++slot) oam[slot * 2] = 0xe000, oam[slot * 2 + 1] = 0;
  assert(!SmkDisplayCountersShown(oam, high));
  for (int field = 0; field < 2; ++field) {
    set_counters(oam, field);
    assert(SmkDisplayCountersShown(oam, high));
  }
  /* A hidden digit does not matter; other sprites elsewhere do not either. */
  oam[20 * 2] = 0xe0be;
  oam[8 * 2] = 0x5478;
  oam[24 * 2] = 0x3064;
  oam[40 * 2] = 0x5cc8;
  assert(SmkDisplayCountersShown(oam, high));
  /* Anything else in these slots keeps all of them where the game put them:
   * another place, another palette, a large tile. */
  oam[21 * 2] = 0x3078;
  assert(!SmkDisplayCountersShown(oam, high));
  set_counters(oam, 0);
  oam[17 * 2 + 1] = 0x3900;
  assert(!SmkDisplayCountersShown(oam, high));
  set_counters(oam, 0);
  high[4] = 0x02;
  assert(!SmkDisplayCountersShown(oam, high));
  /* Parked left of the picture: not shown. */
  high[4] = high[5] = 0x55;
  assert(!SmkDisplayCountersShown(oam, high));
}

static void test_rank_row(void) {
  /* The usual digit, the enlarged one after a change, one window only. */
  assert(SmkDisplayRankRow(80, 224, 230, 233, 239));
  assert(SmkDisplayRankRow(41, 192, 241, 255, 0));
  assert(SmkDisplayRankRow(97, 255, 0, 200, 210));
  /* No window open, a window elsewhere, the upper part of the field. */
  assert(!SmkDisplayRankRow(80, 255, 0, 255, 0));
  assert(!SmkDisplayRankRow(80, 224, 239, 0, 40));
  assert(!SmkDisplayRankRow(80, 100, 239, 255, 0));
  assert(!SmkDisplayRankRow(10, 224, 239, 255, 0));
  assert(!SmkDisplayRankRow(112, 224, 239, 255, 0));
}

int main(void) {
  test_dual_geometry();
  test_dual_menu_geometry();
  test_single_half_geometry();
  test_widescreen_geometry();
  test_ultrawide_geometry();
  test_display_configuration();
  test_return_to_menu();
  test_pip_geometry();
  test_pip_input();
  test_finisher_rows();
  test_counters();
  test_rank_row();
  return 0;
}
