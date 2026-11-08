#include "mod_runtime.h"
#include "recomp_launcher.h"
#include "smk_display.h"

#include <string.h>

static void smk_viewport_reset(void) {
  SmkDisplaySetMode(kSmkViewportOriginal);
  SmkDisplaySetAspect(kSmkAspectNative);
  SmkDisplaySetSecondaryDetached(0);
}

static void smk_viewport_activate(void) {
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
      if (strcmp(option.value, "auto") == 0)
        SmkDisplaySetMode(kSmkViewportAutoDual);
      else if (strcmp(option.value, "driver") == 0)
        SmkDisplaySetMode(kSmkViewportDriver);
      else if (strcmp(option.value, "pip") == 0)
        SmkDisplaySetMode(kSmkViewportPip);
      else
        SmkDisplaySetMode(kSmkViewportOriginal);
    } else if (strcmp(option.id, "secondary") == 0) {
      SmkDisplaySetSecondaryDetached(
          strcmp(option.value, "detached") == 0);
    }
  }
}

static void smk_widescreen_activate(void) {
  const RecompLauncherCModProvider *provider =
      snes_mod_runtime_launcher_provider_c();
  SmkDisplaySetAspect(kSmkAspect16x9);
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
              : kSmkAspect16x9);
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
