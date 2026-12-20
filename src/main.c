/* Kart race/view policy; the engine owns all windows and presentation. */
#include "desktop/host_main.h"
#include "desktop/widescreen_mod.h"
#include "common_rtl.h"
#include "snesrecomp_rom_identity.h"
#include "smk_runtime.h"
#include "smk_display.h"
#include "mods/smk_viewport_plugin.h"
#include <string.h>

static SnesViewRect rect(SmkDisplayRect r) { return (SnesViewRect){r.x,r.y,r.w,r.h}; }
static int detached(const SmkRacePresentation *race) {
  return SmkDisplaySecondaryDetached() && race->gameplay &&
      SmkDisplayRaceMode(race) == kSmkViewportDual;
}
static void prepare_frame(int dw, int dh, int *width, int *height) {
  SnesWidescreenSettings settings = SNES_WIDESCREEN_DEFAULTS;
  SmkDisplaySetFitWidth(SnesWidescreenFrameWidth(&settings, dw, dh,
      kSmkNativeWidth, kSmkFrameHeight, kSmkMaximumWidth));
  *width = SmkDisplayFrameWidth(); *height = 224;
  SmkConfigureWidescreen(SmkDisplayGetAspect() != kSmkAspectNative, (*width - 256) / 2);
}
static void after_frame(const SnesDesktopHostFrameStats *stats) {
  (void)stats;
  if (!SmkLastLleResult()) Die("Super Mario Kart guest execution failed");
}
static void viewport(int fw,int fh,int dw,int dh,SnesDisplayViewport *out) {
  *out = SnesDisplayAspect_FitViewport((double)fw/fh,dw,dh);
}
static int present(const uint8_t *field,int fw,int fh,int dw,int dh,SnesDesktopPresentSurface *out) {
  if (dw <= 0 || dh <= 0) return 0;
  /* Keep the composition at the title's existing native canvas budget.
   * The shared SDL/GL presenter performs the final window scaling. */
  double scale = 1;
  if (dw > kSmkMaximumWidth) scale = (double)kSmkMaximumWidth / dw;
  if (dh * scale > kSmkPipMaximumHeight) scale = (double)kSmkPipMaximumHeight / dh;
  int w = (int)(dw * scale + .5), h = (int)(dh * scale + .5);
  if (w < 1) w = 1;
  if (h < 1) h = 1;
  SmkRacePresentation race = SmkRacePresentationState();
  SmkDisplayView layout[2];
  int pip = SmkDisplayGetMode() == kSmkViewportPip;
  int count;
  if (detached(&race)) {
    count = SmkDisplayBuildSurfaceView(0,race.gameplay,SmkDisplayGetAspect(),w,h,&layout[0]);
  } else count = pip ? SmkDisplayBuildPipViews(&race,SmkViewportPipHidden(),
      SmkDisplayGetAspect(),w,h,layout) : SmkDisplayBuildViews(SmkDisplayGetMode(),
      race.gameplay,SmkDisplayGetAspect(),w,h,layout);
  int pw = 0, ph = 0;
  const uint32_t *picture = pip && race.gameplay && race.single_player ?
      SmkComposePipPicture(w,h,&pw,&ph) : NULL;
  if (!picture && pip && race.gameplay && race.single_player)
    SmkDisplayBuildSurfaceView(race.driver_lower,1,SmkDisplayGetAspect(),w,h,&layout[0]);
  const uint32_t *inset = picture ? SmkPipSurfacePixels() : NULL;
  SnesSurfaceView views[2] = {0};
  for (int i=0;i<count;++i) {
    views[i] = (SnesSurfaceView){{(const uint32_t *)field,(size_t)fw*4,fw,fh},
        rect(layout[i].source),rect(layout[i].destination)};
    if (i==0 && picture) {
      views[i] = (SnesSurfaceView){{picture,(size_t)pw*4,pw,ph},{0,0,pw,ph},{0,0,w,h}};
    } else if (i==1 && inset) {
      views[i].surface = (SnesDesktopPresentSurface){inset,kSmkMaximumWidth*4,kSmkMaximumWidth,224};
      SmkDisplayRect crop;
      if (SmkPipSurfaceCrop(!race.driver_lower,&crop)) {
        views[i].source = rect(crop);
        int ch = views[i].destination.width * crop.h * 12 / (crop.w * 7);
        if (ch <= views[i].destination.height) views[i].destination.height = ch > 0 ? ch : 1;
        else {
          int cw = views[i].destination.height * crop.w * 7 / (crop.h * 12);
          views[i].destination.width = cw > 0 ? cw : 1;
        }
      }
    }
  }
  const uint32_t *pixels = SnesFrameViewsCompose(w,h,views,(unsigned)count);
  if (!pixels) Die("Unable to compose the Kart views");
  *out = (SnesDesktopPresentSurface){pixels,(size_t)w*4,w,h};
  return 1;
}
static int secondary(const uint8_t *field,int width,int height,unsigned index,
    int dw,int dh,SnesSecondaryView *out) {
  SmkRacePresentation race = SmkRacePresentationState();
  if (index || !detached(&race)) return 0;
  out->title = "Super Mario Kart - Player 2";
  out->initial_width = SmkDisplayGetAspect() == kSmkAspect21x9 ? 1260 :
      SmkDisplayGetAspect() == kSmkAspect16x9 ? 960 : 768;
  out->initial_height = SmkDisplayGetAspect() == kSmkAspectNative ? 288 : 270;
  if (dw>0 && dh>0) {
    SmkDisplayView view;
    if (!SmkDisplayBuildSurfaceView(1,race.gameplay,SmkDisplayGetAspect(),dw,dh,&view)) return 0;
    out->view = (SnesSurfaceView){{(const uint32_t *)field,(size_t)width*4,width,height},
        rect(view.source),rect(view.destination)};
  }
  return 1;
}
int main(int argc,char **argv) {
  const SnesDesktopHostGame game = {
      .display_name="Super Mario Kart",.window_title="Super Mario Kart",
      .launcher_title="Super Mario Kart",.region="USA",.rom_file=SNESRECOMP_ROM_FILE,
      .expected_sha256_hex=SNESRECOMP_ROM_EXPECTED_SHA256,
      .expected_crc32_hex=SNESRECOMP_ROM_EXPECTED_CRC32,
      .game_id="super-mario-kart-us",.build_version=SNESRECOMP_BUILD_VERSION,
      .game_info=SmkGameInfo(),.num_players=2,.debug_port=4384,
      .sram_path="saves/smk.srm",.state_menu_hotkeys=1,.rewind_settings=1,.in_game_launcher=1,
      .shader_supported=1,.widescreen_supported=1,.native_widescreen=1,
      /* Seed Auto with a wide window before Fit follows the drawable. */
      .frame_width=kSmk16x9Width,
      .prepare_frame=prepare_frame,.after_run_frame=after_frame,.present_frame=present,
      .compute_viewport=viewport,.secondary_view=secondary,
  };
  return snesrecomp_desktop_main(&game,argc,argv);
}
