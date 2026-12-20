#include "mod_runtime.h"
#include "recomp_launcher.h"
#include "smk_display.h"
#include "smk_runtime.h"
#include "smk_viewport_plugin.h"

#include <string.h>

static SmkPipControls s_pip_controls;
int SmkViewportPipHidden(void) { return s_pip_controls.hidden; }
static uint16_t smk_pip_input(uint16_t input,const SnesModInputContext *ctx) {
  if (!ctx) return input;
  SmkRacePresentation race = SmkRacePresentationState();
  int seat = race.driver_lower ? 1 : 0;
  if (ctx->player != seat) return input;
  uint32_t mapped = SmkPipMapInput(&s_pip_controls,&race,(uint32_t)input << (seat*12));
  return (uint16_t)((mapped >> (seat*12)) & 0xfff);
}
static void smk_viewport_reset(void) {
  s_pip_controls = (SmkPipControls){.x_down=1};
  SmkDisplaySetMode(kSmkViewportOriginal);
  SmkDisplaySetAspect(kSmkAspectNative);
  SmkDisplaySetSecondaryDetached(0);
}

static void smk_viewport_activate(void) {
  /* Use the same layout as the launcher when no option is available. */
  SmkDisplaySetMode(kSmkViewportPip);
  (void)snes_mod_register_input_transform(smk_pip_input);
  const RecompLauncherCModProvider *provider =
      snes_mod_runtime_launcher_provider_c();
  if (!provider || !provider->feature_option_get)
    return;

  RecompLauncherCModOption option;
  for (int i = 0; i < 16; i++) {
    memset(&option, 0, sizeof(option));
    if (!provider->feature_option_get(
            provider->ctx, "super-mario-kart.enhancement.viewports",
            "viewports", i, &option))
      break;
    if (strcmp(option.id, "layout") == 0) {
      /* Retired "auto" selections follow the new single-player default. */
      if (strcmp(option.value, "driver") == 0)
        SmkDisplaySetMode(kSmkViewportDriver);
      else if (strcmp(option.value, "original") == 0)
        SmkDisplaySetMode(kSmkViewportOriginal);
      else
        SmkDisplaySetMode(kSmkViewportPip);
    } else if (strcmp(option.id, "secondary") == 0) {
      SmkDisplaySetSecondaryDetached(
          strcmp(option.value, "detached") == 0);
    }
  }
}

static void smk_widescreen_activate(void) {
  const RecompLauncherCModProvider *provider =
      snes_mod_runtime_launcher_provider_c();
  SmkDisplaySetAspect(kSmkAspectFit);
  if (!provider || !provider->feature_option_get)
    return;

  RecompLauncherCModOption option;
  for (int i = 0; i < 16; i++) {
    memset(&option, 0, sizeof(option));
    if (!provider->feature_option_get(
            provider->ctx, "super-mario-kart.enhancement.viewports",
            "widescreen", i, &option))
      break;
    if (strcmp(option.id, "aspect") == 0) {
      SmkDisplaySetAspect(
          strcmp(option.value, "21_9") == 0
              ? kSmkAspect21x9
              : strcmp(option.value, "16_9") == 0 ? kSmkAspect16x9
              : strcmp(option.value, "32_9") == 0 ? kSmkAspect32x9
              : kSmkAspectFit);
    }
  }
}

SNES_MOD_CONSTRUCTOR(smk_register_viewport_plugin) {
  (void)snes_mod_register_reset_callback(smk_viewport_reset);
  (void)snes_mod_register_activation_plugin(
      "super-mario-kart.viewports", smk_viewport_activate);
  (void)snes_mod_register_activation_plugin(
      "super-mario-kart.widescreen", smk_widescreen_activate);
}
