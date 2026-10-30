#include "smk_runtime.h"

#include "common_rtl.h"
#include "cpu_state.h"
#include "host_report.h"
#include "host_paths.h"
#include "host_args.h"
#include "mod_runtime.h"
#include "recomp_launcher.h"
#include "launcher_profile.h"
#include "sha256.h"
#include "snes/snes.h"
#include "snes/cart.h"
#include "snes/dsp1.h"
#include "smk_display.h"
#include "spc_player.h"
#include "types.h"

#include "desktop/sdl_compat.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  kBytesPerPixel = 4,
};

static const uint8_t kSmkSha256[32] = {
    0x2a, 0xda, 0x89, 0x19, 0x68, 0x80, 0x87, 0xbe,
    0x60, 0xa6, 0xa4, 0x8c, 0xac, 0xe8, 0xf8, 0x77,
    0xad, 0xd6, 0x0c, 0x45, 0xd2, 0xe5, 0xd0, 0x9e,
    0x24, 0x42, 0xfa, 0xa5, 0x5b, 0xe6, 0x2a, 0x49,
};

bool g_new_ppu = true;
extern uint8_t g_ram[0x20000];
static SDL_mutex *g_audio_mutex;
static FILE *g_input_record;

static void spc_initialize(SpcPlayer *player) { (void)player; }
static void spc_upload(SpcPlayer *player, const uint8_t *data) {
  (void)player;
  (void)data;
}
static SpcPlayer g_sdl_spc_player = {
    .initialize = spc_initialize,
    .upload = spc_upload,
};
SpcPlayer *g_spc_player = &g_sdl_spc_player;

void NORETURN Die(const char *error) {
  if (g_input_record) fflush(g_input_record);
  fprintf(stderr, "fatal: %s\n", error ? error : "unknown error");
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Super Mario Kart",
                           error ? error : "Unknown error", NULL);
  exit(EXIT_FAILURE);
}

void RtlApuLock(void) {
  if (g_audio_mutex) SDL_LockMutex(g_audio_mutex);
}

void RtlApuUnlock(void) {
  if (g_audio_mutex) SDL_UnlockMutex(g_audio_mutex);
}

/* host_report_* now comes from the engine's runner/src/host_report.c (see
 * CMakeLists.txt) rather than local no-op stubs, so SMK gets the same
 * breadcrumb ring, minidump capture and version stamping as the other games.
 *
 * Baked in by -DSNESRECOMP_BUILD_VERSION=<ver>; local builds report "dev".
 * tools/make_release.ps1 verifies the stamp by scanning the packaged binary. */
#ifndef SNESRECOMP_BUILD_VERSION
#define SNESRECOMP_BUILD_VERSION "dev"
#endif
static const char kBuildVersion[] = SNESRECOMP_BUILD_VERSION;

static uint8_t *read_rom(const char *path, size_t *size_out) {
  FILE *stream = fopen(path, "rb");
  if (!stream) return NULL;
  if (fseek(stream, 0, SEEK_END) != 0) {
    fclose(stream);
    return NULL;
  }
  long length = ftell(stream);
  if (length <= 0 || fseek(stream, 0, SEEK_SET) != 0) {
    fclose(stream);
    return NULL;
  }
  uint8_t *rom = (uint8_t *)malloc((size_t)length);
  if (!rom || fread(rom, 1, (size_t)length, stream) != (size_t)length) {
    free(rom);
    fclose(stream);
    return NULL;
  }
  fclose(stream);

  size_t skip = (size_t)length % 1024u == 512u ? 512u : 0u;
  *size_out = (size_t)length - skip;
  if (skip) memmove(rom, rom + skip, *size_out);
  return rom;
}

static int verify_rom(const uint8_t *rom, size_t size) {
  uint8_t actual[32];
  if (size != 0x80000u) return 0;
  sha256_compute(rom, size, actual);
  return memcmp(actual, kSmkSha256, sizeof(actual)) == 0;
}

static void trim_line(char *text) {
  size_t length = text ? strlen(text) : 0;
  while (length && (text[length - 1] == '\r' || text[length - 1] == '\n'))
    text[--length] = '\0';
}

static void read_cached_rom(char *path, size_t path_size) {
  if (!path || path_size == 0) return;
  path[0] = '\0';
  FILE *stream = fopen("rom.cfg", "r");
  if (!stream) return;
  if (fgets(path, (int)path_size, stream)) trim_line(path);
  fclose(stream);
}

static void write_cached_rom(const char *path) {
  if (!path || !path[0]) return;
  FILE *stream = fopen("rom.cfg", "w");
  if (!stream) return;
  fprintf(stream, "%s\n", path);
  fclose(stream);
}

static int resolve_rom_and_mods(int argc, char **argv, char *rom_path,
                                size_t rom_path_size,
                                RecompLauncherCSettings *settings) {
  char initial_rom[1024] = {0};
  if (argc > 1 && argv[1] && argv[1][0])
    (void)snesrecomp_abspath(argv[1], initial_rom, sizeof(initial_rom));

  (void)snesrecomp_anchor_to_exe_dir();
  if (!initial_rom[0]) read_cached_rom(initial_rom, sizeof(initial_rom));

  int mods_ready = snes_mod_runtime_initialize_c(
      SNES_MOD_CATALOG_ROOT, "super-mario-kart-us",
      "2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49");
  if (!mods_ready)
    fprintf(stderr, "SNES mods unavailable: %s\n",
            snes_mod_runtime_last_error_c());

  memset(settings, 0, sizeof(*settings));
  settings->window_scale = 3;
  settings->enable_audio = 1;
  settings->audio_freq = 32040;
  settings->volume = 100;
  settings->player_src[0] = 2;
  settings->player_src[1] = 2;
  settings->deadzone[0] = 37;
  settings->deadzone[1] = 37;

  RecompLauncherCGameInfo game;
  memset(&game, 0, sizeof(game));
  launcher_profile_apply("snes", &game);
  game.name = "Super Mario Kart";
  game.region = "USA";
  game.expected_crc = 0xcd80db86u;
  game.has_expected_crc = 1;
  game.known_sha256 = &kSmkSha256;
  game.num_known_sha256 = 1;
  game.widescreen_supported = 0;
  game.num_players = 2;
  game.msu1_supported = 0;
  game.sram_path = "saves/smk.srm";
  game.mods = mods_ready ? snes_mod_runtime_launcher_provider_c() : NULL;

  const char *skip_launcher = getenv("SNESRECOMP_NO_LAUNCHER");
  int action = 2;
  if (!skip_launcher || !skip_launcher[0] || skip_launcher[0] == '0') {
    action = recomp_launcher_run_window(
        "Super Mario Kart Recompiled", settings, &game, ".",
        initial_rom, rom_path, rom_path_size);
    if (action == 1) return 0;
  }

  if (action != 0) {
    if (!initial_rom[0])
      snprintf(initial_rom, sizeof(initial_rom), "%s", "smk.sfc");
    snprintf(rom_path, rom_path_size, "%s", initial_rom);
  } else {
    write_cached_rom(rom_path);
  }

  if (mods_ready) {
    if (!snes_mod_runtime_commit_c(rom_path)) {
      fprintf(stderr, "SNES mod plan rejected: %s\n",
              snes_mod_runtime_last_error_c());
      return 0;
    }
    snes_mod_runtime_activate_plugins_c();
  }
  return rom_path[0] != '\0';
}

static int write_ppm(const char *path, const uint8_t *pixels,
                     int width, int height) {
  if (!path || !path[0]) return 1;
  FILE *stream = fopen(path, "wb");
  if (!stream) return 0;
  int ok = fprintf(stream, "P6\n%d %d\n255\n", width, height) > 0;
  for (size_t i = 0; ok && i < (size_t)width * height; i++) {
    uint8_t rgb[3] = {
        pixels[i * 4u + 2u],
        pixels[i * 4u + 1u],
        pixels[i * 4u],
    };
    ok = fwrite(rgb, 1, sizeof(rgb), stream) == sizeof(rgb);
  }
  if (fclose(stream) != 0) ok = 0;
  return ok;
}

static uint32_t keyboard_input(void) {
  const uint8_t *keys = snesrecomp_sdl_get_keyboard_state();
  uint32_t input = 0;
  if (keys[SDL_SCANCODE_Z]) input |= 0x0001u;
  if (keys[SDL_SCANCODE_A]) input |= 0x0002u;
  if (keys[SDL_SCANCODE_RSHIFT]) input |= 0x0004u;
  if (keys[SDL_SCANCODE_RETURN]) input |= 0x0008u;
  if (keys[SDL_SCANCODE_UP]) input |= 0x0010u;
  if (keys[SDL_SCANCODE_DOWN]) input |= 0x0020u;
  if (keys[SDL_SCANCODE_LEFT]) input |= 0x0040u;
  if (keys[SDL_SCANCODE_RIGHT]) input |= 0x0080u;
  if (keys[SDL_SCANCODE_X]) input |= 0x0100u;
  if (keys[SDL_SCANCODE_S]) input |= 0x0200u;
  if (keys[SDL_SCANCODE_Q]) input |= 0x0400u;
  if (keys[SDL_SCANCODE_W]) input |= 0x0800u;
  return input;
}

static uint32_t controller_input(SDL_GameController *pad) {
  if (!pad) return 0;
  uint32_t input = 0;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A))
    input |= 0x0001u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_X))
    input |= 0x0002u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK))
    input |= 0x0004u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START))
    input |= 0x0008u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP))
    input |= 0x0010u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN))
    input |= 0x0020u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT))
    input |= 0x0040u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT))
    input |= 0x0080u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B))
    input |= 0x0100u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_Y))
    input |= 0x0200u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))
    input |= 0x0400u;
  if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER))
    input |= 0x0800u;
  const Sint16 x = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
  const Sint16 y = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
  if (x < -12000) input |= 0x0040u;
  if (x > 12000) input |= 0x0080u;
  if (y < -12000) input |= 0x0010u;
  if (y > 12000) input |= 0x0020u;
  return input;
}

/* SDL_WINDOW_ALLOW_HIGHDPI is one of the few old names SDL3 does NOT alias in
 * SDL_oldnames.h; it became SDL_WINDOW_HIGH_PIXEL_DENSITY. */
#if SNESRECOMP_SDL3
#define kSmkHighDpiFlag SDL_WINDOW_HIGH_PIXEL_DENSITY
#else
#define kSmkHighDpiFlag SDL_WINDOW_ALLOW_HIGHDPI
#endif

static void fill_audio(Uint8 *stream, int len) {
  if (!g_snes || len < 4) {
    SDL_memset(stream, 0, (size_t)len);
    return;
  }
  RtlRenderAudio((int16_t *)stream, len / 4, 2);
}

#if SNESRECOMP_SDL3
/* SDL3 replaced the pull callback with an SDL_AudioStream the app pushes into.
 * The stream sizes each pull itself, so render into a scratch buffer grown on
 * demand and hand the whole block over. */
static SDL_AudioStream *g_audio_stream;
static Uint8 *g_audio_scratch;
static size_t g_audio_scratch_size;

static void SDLCALL audio_stream_callback(void *userdata,
                                          SDL_AudioStream *stream,
                                          int additional_amount,
                                          int total_amount) {
  (void)userdata;
  (void)total_amount;
  if (additional_amount <= 0) return;

  /* Keep a cushion queued rather than feeding exactly what was asked for.
   *
   * SDL2's pull callback wrote straight into a fixed 1024-frame device buffer,
   * so the emulator always had ~32 ms of slack to produce the next block. SDL3
   * pulls from the stream in whatever chunk the backend wants - measured here
   * at ~320 frames (10 ms), varying call to call - and if we only ever push
   * `additional_amount` the stream holds no reserve at all, so any hitch in the
   * APU underruns immediately and is audible as static.
   *
   * Top the queue back up to the historical 1024-frame depth. Surplus is not
   * lost: the stream keeps it for the next pull. */
  const int frame_bytes = 2 * (int)sizeof(int16_t);   /* stereo S16 */
  const int target_queued = 1024 * frame_bytes;       /* 32 ms @ 32040 Hz */
  int queued = SDL_GetAudioStreamQueued(stream);
  if (queued < 0) queued = 0;
  int want_bytes = additional_amount;
  if (target_queued - queued > want_bytes) want_bytes = target_queued - queued;
  /* The docs warn byte counts "might be slightly overestimated"; nothing
   * promises frame alignment, and a partial frame would permanently swap L/R. */
  want_bytes = ((want_bytes + frame_bytes - 1) / frame_bytes) * frame_bytes;

  if ((size_t)want_bytes > g_audio_scratch_size) {
    Uint8 *resized = (Uint8 *)realloc(g_audio_scratch, (size_t)want_bytes);
    if (!resized) return;
    g_audio_scratch = resized;
    g_audio_scratch_size = (size_t)want_bytes;
  }
  fill_audio(g_audio_scratch, want_bytes);
  SDL_PutAudioStreamData(stream, g_audio_scratch, want_bytes);
}
#else
static void SDLCALL audio_callback(void *userdata, Uint8 *stream, int len) {
  (void)userdata;
  fill_audio(stream, len);
}
#endif

static void present_views(SDL_Renderer *renderer, SDL_Texture *texture,
                          SDL_Texture **pip_texture, SDL_Texture **inset_texture,
                          const SmkRacePresentation *race, int pip_hidden) {
  int width = 0;
  int height = 0;
  snesrecomp_sdl_get_render_output_size(renderer, &width, &height);
  SmkDisplayView views[2];
  int pip = SmkDisplayGetMode() == kSmkViewportPip;
  int count = pip
      ? SmkDisplayBuildPipViews(race, pip_hidden, SmkDisplayGetAspect(),
                                width, height, views)
      : SmkDisplayBuildViews(SmkDisplayGetMode(), race->gameplay,
                              SmkDisplayGetAspect(), width, height, views);
  int picture_width = 0, picture_height = 0;
  const uint32_t *picture = pip && race->gameplay && race->single_player
      ? SmkComposePipPicture(width, height, &picture_width, &picture_height)
      : NULL;
  if (picture && !*pip_texture) {
    *pip_texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, kSmkMaximumWidth, kSmkPipMaximumHeight);
    if (*pip_texture) {
      snesrecomp_sdl_set_texture_opaque(*pip_texture);
      snesrecomp_sdl_set_texture_linear(*pip_texture, false);
    }
  }
  if (picture && *pip_texture) {
    SDL_Rect source = {0, 0, picture_width, picture_height};
    SDL_Rect destination = {0, 0, width, height};
    SDL_UpdateTexture(*pip_texture, &source, picture, picture_width * 4);
    snesrecomp_sdl_render_texture(renderer, *pip_texture, &source, &destination);
  } else {
    picture = NULL;
    /* Unsupported extreme/tall canvas or allocation failure keeps the
     * proportional native view, rather than stretching it to fill. */
    if (pip && race->gameplay && race->single_player)
      SmkDisplayBuildSurfaceView(race->driver_lower, 1, SmkDisplayGetAspect(),
                                 width, height, &views[0]);
  }
  const uint32_t *inset = picture ? SmkPipSurfacePixels() : NULL;
  if (inset && !*inset_texture) {
    *inset_texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, kSmkMaximumWidth, kSmkFrameHeight);
    if (*inset_texture) {
      snesrecomp_sdl_set_texture_opaque(*inset_texture);
      snesrecomp_sdl_set_texture_linear(*inset_texture, false);
    }
  }
  if (inset && *inset_texture)
    SDL_UpdateTexture(*inset_texture, NULL, inset, kSmkMaximumWidth * 4);
  for (int i = 0; i < count; i++) {
    if (i == 0 && picture) continue;
    SDL_Rect source = {
        views[i].source.x, views[i].source.y,
        views[i].source.w, views[i].source.h,
    };
    SDL_Rect destination = {
        views[i].destination.x, views[i].destination.y,
        views[i].destination.w, views[i].destination.h,
    };
    SDL_Texture *view_texture = texture;
    if (inset && *inset_texture && i == 1) {
      view_texture = *inset_texture;
      SmkDisplayRect crop;
      if (SmkPipSurfaceCrop(!race->driver_lower, &crop)) {
        source = (SDL_Rect){crop.x, crop.y, crop.w, crop.h};
        int h = destination.w * crop.h * 12 / (crop.w * 7);
        if (h <= destination.h) destination.h = h > 0 ? h : 1;
        else {
          int w = destination.h * crop.w * 7 / (crop.h * 12);
          destination.w = w > 0 ? w : 1;
        }
      }
    }
    snesrecomp_sdl_render_texture(renderer, view_texture, &source, &destination);
  }
}

static void present_surface(SDL_Renderer *renderer, SDL_Texture *texture,
                            int lower_surface, int gameplay_active) {
  int width = 0;
  int height = 0;
  snesrecomp_sdl_get_render_output_size(renderer, &width, &height);
  SmkDisplayView view;
  if (!SmkDisplayBuildSurfaceView(
          lower_surface, gameplay_active, SmkDisplayGetAspect(),
          width, height, &view))
    return;
  SDL_Rect source = {
      view.source.x, view.source.y, view.source.w, view.source.h,
  };
  SDL_Rect destination = {
      view.destination.x, view.destination.y,
      view.destination.w, view.destination.h,
  };
  snesrecomp_sdl_render_texture(renderer, texture, &source, &destination);
}

static void single_window_size(SmkAspectMode aspect,
                               int *width, int *height) {
  if (aspect == kSmkAspect21x9) {
    *width = 1260;
    *height = 270;
  } else if (aspect == kSmkAspect16x9) {
    *width = 960;
    *height = 270;
  } else {
    *width = 768;
    *height = 288;
  }
}

static void resize_for_mode(SDL_Window *window, SmkViewportMode mode,
                            int gameplay_active) {
  if (!window || (SDL_GetWindowFlags(window) & SNESRECOMP_SDL_WINDOW_FULLSCREEN_DESKTOP))
    return;
  SmkAspectMode aspect =
      gameplay_active ? SmkDisplayGetAspect() : kSmkAspectNative;
  if (mode == kSmkViewportDual) {
    if (aspect == kSmkAspect21x9)
      SDL_SetWindowSize(window, 1792, 192);
    else if (aspect == kSmkAspect16x9)
      SDL_SetWindowSize(window, 1536, 216);
    else
      SDL_SetWindowSize(window, 1280, 240);
  } else if ((mode == kSmkViewportDriver || mode == kSmkViewportPip) &&
             gameplay_active) {
    int width;
    int height;
    single_window_size(aspect, &width, &height);
    if (mode == kSmkViewportPip) height *= 2;
    SDL_SetWindowSize(window, width, height);
  } else {
    SDL_SetWindowSize(window, 768, 576);
  }
  SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
}

static void arrange_detached_windows(SDL_Window *primary,
                                     SDL_Window *secondary,
                                     SmkAspectMode aspect) {
  if (!primary || !secondary ||
      (SDL_GetWindowFlags(primary) & SNESRECOMP_SDL_WINDOW_FULLSCREEN_DESKTOP))
    return;

  SDL_Rect bounds;
  /* SDL3 has no display index and flipped this to true-on-success (it
   * inverts SILENTLY in the old `!= 0` form); the shim resolves the display
   * from the window and normalizes the return. */
  if (!snesrecomp_sdl_get_display_usable_bounds(primary, &bounds))
    return;

  int width;
  int height;
  single_window_size(aspect, &width, &height);
  int maximum_width = (bounds.w - 36) / 2;
  int maximum_height = bounds.h - 72;
  if (width > maximum_width) {
    height = height * maximum_width / width;
    width = maximum_width;
  }
  if (height > maximum_height) {
    width = width * maximum_height / height;
    height = maximum_height;
  }

  int y = bounds.y + (bounds.h - height) / 2;
  SDL_SetWindowSize(primary, width, height);
  SDL_SetWindowSize(secondary, width, height);
  SDL_SetWindowPosition(primary, bounds.x + 12, y);
  SDL_SetWindowPosition(
      secondary, bounds.x + bounds.w - width - 12, y);
}

static void pace_frame(double *next_counter, double frame_counters) {
  *next_counter += frame_counters;
  double now = (double)SDL_GetPerformanceCounter();
  if (now + frame_counters * 4.0 < *next_counter ||
      now > *next_counter + frame_counters * 4.0) {
    *next_counter = now;
    return;
  }
  const double frequency = (double)SDL_GetPerformanceFrequency();
  while (now < *next_counter) {
    double remaining_ms = (*next_counter - now) * 1000.0 / frequency;
    if (remaining_ms > 1.5)
      SDL_Delay((Uint32)(remaining_ms - 0.5));
    else
      SDL_Delay(0);
    now = (double)SDL_GetPerformanceCounter();
  }
}

int main(int argc, char **argv) {
  SDL_SetMainReady();
  host_report_init("Super Mario Kart", kBuildVersion);
  char rom_path[1024] = {0};
  RecompLauncherCSettings launcher_settings;
  /* The command line is engine-owned; see snesrecomp/runner/src/host_args.h.
   * This host knew no flags at all and read the ROM straight out of argv[1],
   * so `--no-launcher` was taken to BE the ROM path and the game refused to
   * start. Parsing happens once, here; the resolver below still receives the
   * ROM as argv[1]. */
  const char *program_path = (argc >= 1) ? argv[0] : NULL;
  SnesrecompHostArgs host_args;
  if (!snesrecomp_host_args_parse(&argc, &argv, &host_args)) return 2;
  if (host_args.help) {
    snesrecomp_host_args_usage(program_path, NULL);
    return 0;
  }
  if (!snesrecomp_host_args_reject_unknown(argc, argv, program_path, NULL))
    return 2;
  static char *rom_argv[2];
  rom_argv[0] = (char *)(program_path ? program_path : "");
  rom_argv[1] = (char *)(host_args.rom ? host_args.rom : NULL);
  argv = rom_argv;
  argc = host_args.rom ? 2 : 1;
  if (!resolve_rom_and_mods(argc, argv, rom_path, sizeof(rom_path),
                            &launcher_settings))
    return 1;

  size_t rom_size = 0;
  uint8_t *rom = read_rom(rom_path, &rom_size);
  if (!rom || !verify_rom(rom, rom_size)) {
    fprintf(stderr, "A verified Super Mario Kart (USA) ROM is required: %s\n",
            rom_path);
    free(rom);
    return 2;
  }

  /* SDL_Init flipped to true-on-success in SDL3 and inverts SILENTLY in its
   * old `!= 0` form - it still compiles, and every successful init is then
   * treated as a failure. Always route through the shim. */
  if (!snesrecomp_sdl_init(SDL_INIT_VIDEO | SDL_INIT_AUDIO |
                           SDL_INIT_GAMECONTROLLER)) {
    fprintf(stderr, "SDL initialization failed: %s\n", SDL_GetError());
    free(rom);
    return 3;
  }

  g_audio_mutex = SDL_CreateMutex();
  if (!g_audio_mutex) Die("Unable to create the audio mutex");

  RtlRegisterGame(SmkGameInfo());
  if (!SnesInit(rom, (int)rom_size)) Die("SNESRecomp rejected the ROM");
  Dsp1 *initialized_dsp1 = g_snes->cart->dsp1;
  if (!initialized_dsp1 ||
      (!dsp1_firmware_loaded(initialized_dsp1) &&
       !dsp1_hle_active(initialized_dsp1)))
    Die("The LLE DSP-1 build requires firmware. Set SNESRECOMP_DSP1_ROM "
        "to your DSP-1 firmware file, or rebuild with SNESRECOMP_DSP1_IMPL=HLE.");
  RtlReadSram();

  SmkViewportMode initial_mode =
      SmkDisplayEffectiveMode(0);
  int initial_width = initial_mode == kSmkViewportDual ? 1280 : 768;
  int initial_height = initial_mode == kSmkViewportDual ? 480 : 576;
  SDL_Window *window =
      snesrecomp_sdl_create_window("Super Mario Kart", initial_width,
                                   initial_height,
                                   SDL_WINDOW_RESIZABLE | kSmkHighDpiFlag);
  if (!window) Die("Unable to create the game window");
  if (launcher_settings.fullscreen)
    snesrecomp_sdl_set_fullscreen(window, true);
  SDL_Renderer *renderer =
      snesrecomp_sdl_create_renderer(window, false, false);
  if (!renderer) renderer = snesrecomp_sdl_create_renderer(window, true, false);
  if (!renderer) Die("Unable to create the game renderer");
  SDL_Texture *texture =
      SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                        SDL_TEXTUREACCESS_STREAMING,
                        SmkDisplayFrameWidth(), kSmkFrameHeight);
  if (!texture) Die("Unable to create the game texture");
  SDL_Texture *pip_texture = NULL;
  SDL_Texture *inset_texture = NULL;
  /* Scale quality is per-texture in SDL3 (the SDL2 SDL_HINT_RENDER_SCALE_QUALITY
   * render hint is gone), so this must follow texture creation. And the SNES
   * framebuffer stores RGB in ARGB8888 with the alpha byte left at ZERO: without
   * the opaque blend mode SDL3 treats every pixel as fully transparent, blends
   * the whole frame away and presents only the renderer's black clear colour. */
  snesrecomp_sdl_set_texture_linear(texture, launcher_settings.linear_filter != 0);
  snesrecomp_sdl_set_texture_opaque(texture);

  SDL_Window *secondary_window = NULL;
  SDL_Renderer *secondary_renderer = NULL;
  SDL_Texture *secondary_texture = NULL;
  if (SmkDisplaySecondaryDetached()) {
    secondary_window =
        snesrecomp_sdl_create_window("Super Mario Kart - Secondary View",
                                     768, 576,
                                     SDL_WINDOW_RESIZABLE | kSmkHighDpiFlag |
                                         SDL_WINDOW_HIDDEN);
    if (!secondary_window) Die("Unable to create the secondary window");
    secondary_renderer =
        snesrecomp_sdl_create_renderer(secondary_window, false, false);
    if (!secondary_renderer)
      secondary_renderer =
          snesrecomp_sdl_create_renderer(secondary_window, true, false);
    if (!secondary_renderer)
      Die("Unable to create the secondary renderer");
    secondary_texture =
        SDL_CreateTexture(secondary_renderer, SDL_PIXELFORMAT_ARGB8888,
                          SDL_TEXTUREACCESS_STREAMING,
                          SmkDisplayFrameWidth(), kSmkFrameHeight);
    if (!secondary_texture) Die("Unable to create the secondary texture");
    snesrecomp_sdl_set_texture_linear(secondary_texture,
                                      launcher_settings.linear_filter != 0);
    snesrecomp_sdl_set_texture_opaque(secondary_texture);
  }

  static uint8_t
      pixels[kSmkMaximumWidth * kSmkFrameHeight * kBytesPerPixel];
  const int frame_width = SmkDisplayFrameWidth();
  const SmkAspectMode aspect = SmkDisplayGetAspect();
  SmkConfigureWidescreen(
      aspect != kSmkAspectNative,
      (frame_width - kSmkNativeWidth) / 2);
  SmkBeginDrawing(pixels, (size_t)frame_width * kBytesPerPixel);

  SDL_AudioSpec wanted = {0};
  SDL_AudioSpec obtained = {0};
  wanted.freq = 32040;
  /* Native rate, so the conversion is a no-op — but state it rather than
   * leaning on the consumer's default. */
  RtlSetAudioOutputRate(32040);
  wanted.format = AUDIO_S16SYS;
  wanted.channels = 2;
  SDL_AudioDeviceID audio = 0;
#if SNESRECOMP_SDL3
  /* SDL_AudioSpec has no `samples`/`callback` in SDL3: the device is opened as
   * a stream and the callback is supplied separately.
   *
   * SDL2's SDL_OpenAudioDevice(..., allowed_changes=0) forced the device to our
   * spec and delivered a FIXED 1024-frame callback. SDL3 picks its own device
   * buffer and resamples instead; measured here at ~320-frame pulls varying
   * call to call. SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES does NOT move that on
   * this backend (verified: pull size unchanged at 1280 bytes), so the cushion
   * is maintained in the callback instead - see audio_stream_callback. */
  (void)obtained;
  g_audio_stream = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &wanted, audio_stream_callback, NULL);
  if (g_audio_stream) audio = SDL_GetAudioStreamDevice(g_audio_stream);
#else
  wanted.samples = 1024;
  wanted.callback = audio_callback;
  audio = SDL_OpenAudioDevice(NULL, 0, &wanted, &obtained, 0);
#endif
  if (!audio) Die("Unable to open the audio device");
  snesrecomp_sdl_pause_audio_device(audio, launcher_settings.enable_audio == 0);

  SDL_GameController *pads[2] = {NULL, NULL};
#if SNESRECOMP_SDL3
  /* SDL3 enumerates by instance ID rather than by index. */
  int njs = 0;
  SDL_JoystickID *joysticks = SDL_GetJoysticks(&njs);
  for (int i = 0; i < njs; i++) {
    const SDL_JoystickID which = joysticks[i];
    if (SDL_IsGamepad(which)) {
#else
  for (int i = 0; i < SDL_NumJoysticks(); i++) {
    const int which = i;
    if (SDL_IsGameController(i)) {
#endif
      for (int slot = 0; slot < 2; slot++) {
        if (!pads[slot] && launcher_settings.player_src[slot] == 2) {
          pads[slot] = SDL_GameControllerOpen(which);
          break;
        }
      }
    }
  }

  long auto_close_frames = 0;
  const char *auto_close = getenv("SNESRECOMP_AUTOCLOSE_FRAMES");
  if (auto_close) auto_close_frames = strtol(auto_close, NULL, 10);
  const char *input_record_path = getenv("SNESRECOMP_INPUT_RECORD");
  if (input_record_path && input_record_path[0]) {
    g_input_record = fopen(input_record_path, "w");
    if (!g_input_record) Die("Unable to open the input recording");
  }
  long frames = 0;
  int paused = 0;
  int running = 1;
  const double frame_counters =
      (double)SDL_GetPerformanceFrequency() / 60.098811862;
  double next_frame_counter = (double)SDL_GetPerformanceCounter();
  SmkViewportMode previous_effective = initial_mode;
  int previous_gameplay_active = 0;
  int previous_detached_active = 0;
  int secondary_user_hidden = 0;
  SmkPipControls pip_controls = {0};
  while (running) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT) running = 0;
      /* SDL3 split SDL_WINDOWEVENT + a `.event` sub-code into discrete event
       * types, so the close request is its own top-level type. */
#if SNESRECOMP_SDL3
      if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
#else
      if (event.type == SDL_WINDOWEVENT &&
          event.window.event == SDL_WINDOWEVENT_CLOSE) {
#endif
        Uint32 secondary_id =
            secondary_window ? SDL_GetWindowID(secondary_window) : 0;
        if (secondary_id && event.window.windowID == secondary_id) {
          secondary_user_hidden = 1;
          SDL_HideWindow(secondary_window);
        } else {
          running = 0;
        }
      }
      if (event.type == SDL_KEYDOWN && !event.key.repeat) {
        switch (SNESRECOMP_SDL_EVENT_KEY(event)) {
          case SDLK_ESCAPE:
            running = 0;
            break;
          case SDLK_p:
            paused = !paused;
            break;
          case SDLK_F5:
            RtlSaveLoad(kSaveLoad_Save, 0);
            break;
          case SDLK_F9:
            RtlSaveLoad(kSaveLoad_Load, 0);
            break;
          case SDLK_F11: {
            Uint32 flags = SDL_GetWindowFlags(window);
            SDL_SetWindowFullscreen(
                window, (flags & SNESRECOMP_SDL_WINDOW_FULLSCREEN_DESKTOP)
                            ? 0
                            : SNESRECOMP_SDL_WINDOW_FULLSCREEN_DESKTOP);
            break;
          }
          case SDLK_F6: {
            SmkViewportMode mode =
                (SmkViewportMode)((SmkDisplayGetMode() + 1) %
                                  kSmkViewportModeCount);
            SmkDisplaySetMode(mode);
            fprintf(stderr, "SMK viewport mode: %s\n",
                    SmkDisplayModeName(mode));
            break;
          }
          default:
            break;
        }
      }
      if (event.type == SDL_CONTROLLERDEVICEADDED) {
        for (int slot = 0; slot < 2; slot++) {
          if (!pads[slot] && launcher_settings.player_src[slot] == 2) {
            pads[slot] = SDL_GameControllerOpen(SNESRECOMP_SDL_EVENT_DEVICE(event));
            break;
          }
        }
      }
      if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
        for (int slot = 0; slot < 2; slot++) {
          if (pads[slot] &&
              SNESRECOMP_SDL_EVENT_DEVICE(event) == SDL_JoystickInstanceID(
                                         SDL_GameControllerGetJoystick(
                                             pads[slot]))) {
            SDL_GameControllerClose(pads[slot]);
            pads[slot] = NULL;
          }
        }
      }
    }

    if (!paused) {
      uint32_t player1 =
          (launcher_settings.player_src[0] == 1 ? keyboard_input() : 0) |
          controller_input(pads[0]);
      uint32_t player2 = controller_input(pads[1]);
      SmkRacePresentation race = SmkRacePresentationState();
      uint32_t mapped = SmkPipMapInput(
          &pip_controls, &race, player1 | (player2 << 12));
      player1 = mapped & 0xfff;
      player2 = (mapped >> 12) & 0xfff;
      if (g_input_record && mapped) {
        /* The replay format is start:duration:packed mask. Keep both ports
         * in this one-frame sample, after presentation input mapping. */
        fprintf(g_input_record, "%ld:1:%06x\n", frames, mapped);
        fflush(g_input_record);
      }
      uint32_t active_controllers =
          ((pads[0] || launcher_settings.player_src[0] == 1) ? 1u : 0u) |
          (pads[1] ? 2u : 0u);
      uint32_t input = player1 | (player2 << 12) |
                       (active_controllers << 30);
      (void)RtlRunFrame(input);
      if (dsp1_hle_failed(g_snes->cart->dsp1))
        Die("The HLE DSP-1 build encountered an unsupported command. "
            "Use the LLE build with DSP-1 firmware for this route.");
      if (g_fail || !SmkLastLleResult()) {
        extern uint32_t g_interp816_cur_pc;
        fprintf(stderr,
                "smk_desktop: runtime failure frame=%ld resume=$%06x "
                "interp=$%06x S=$%04x master=%llu g_fail=%d lle=%d\n",
                frames, (unsigned)SmkResumePc(),
                (unsigned)g_interp816_cur_pc, g_cpu.S,
                (unsigned long long)g_cpu.master_cycles, g_fail,
                SmkLastLleResult());
        Die("SMK runtime execution failed");
      }
      SmkDrawPpuFrame();
      SDL_UpdateTexture(texture, NULL, pixels,
                        frame_width * kBytesPerPixel);
      if (secondary_texture) {
        SDL_UpdateTexture(secondary_texture, NULL, pixels,
                          frame_width * kBytesPerPixel);
      }
      frames++;
    }

    SmkRacePresentation race = SmkRacePresentationState();
    int gameplay_active = race.gameplay;
    SmkViewportMode effective =
        SmkDisplayRaceMode(&race);
    int detached_layout =
        secondary_window && gameplay_active &&
        effective == kSmkViewportDual;
    int detached_active =
        detached_layout && !secondary_user_hidden;
    if (effective != previous_effective ||
        gameplay_active != previous_gameplay_active ||
        detached_active != previous_detached_active) {
      resize_for_mode(
          window,
          detached_layout ? kSmkViewportDriver : effective,
          gameplay_active);
      if (secondary_window) {
        if (detached_active) {
          arrange_detached_windows(window, secondary_window, aspect);
          SDL_ShowWindow(secondary_window);
          SDL_RaiseWindow(window);
        } else {
          SDL_HideWindow(secondary_window);
        }
      }
      previous_effective = effective;
      previous_gameplay_active = gameplay_active;
      previous_detached_active = detached_active;
    }

    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if (detached_layout)
      present_surface(renderer, texture, 0, gameplay_active);
    else
      present_views(renderer, texture, &pip_texture, &inset_texture,
                    &race, pip_controls.hidden);
    SDL_RenderPresent(renderer);

    if (detached_active) {
      SDL_SetRenderDrawColor(secondary_renderer, 0, 0, 0, 255);
      SDL_RenderClear(secondary_renderer);
      present_surface(
          secondary_renderer, secondary_texture, 1, gameplay_active);
      SDL_RenderPresent(secondary_renderer);
    }
    pace_frame(&next_frame_counter, frame_counters);

    if (auto_close_frames > 0 && frames >= auto_close_frames) running = 0;
  }

  const char *frame_dump = getenv("SNESRECOMP_FRAME_DUMP");
  if (!write_ppm(frame_dump, pixels, frame_width, kSmkFrameHeight))
    fprintf(stderr, "Unable to write frame dump: %s\n", frame_dump);
  if (g_input_record) {
    fclose(g_input_record);
    g_input_record = NULL;
  }
  RtlWriteSram();
  snesrecomp_sdl_pause_audio_device(audio, true);
#if SNESRECOMP_SDL3
  /* Destroying the stream closes the device it was opened against. */
  SDL_DestroyAudioStream(g_audio_stream);
  g_audio_stream = NULL;
  free(g_audio_scratch);
  g_audio_scratch = NULL;
  g_audio_scratch_size = 0;
#else
  SDL_CloseAudioDevice(audio);
#endif
  for (int i = 0; i < 2; i++)
    if (pads[i]) SDL_GameControllerClose(pads[i]);
  SDL_DestroyTexture(secondary_texture);
  SDL_DestroyRenderer(secondary_renderer);
  SDL_DestroyWindow(secondary_window);
  SDL_DestroyTexture(texture);
  SDL_DestroyTexture(pip_texture);
  SDL_DestroyTexture(inset_texture);
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_DestroyMutex(g_audio_mutex);
  g_audio_mutex = NULL;
  SDL_Quit();
  free(rom);
  return 0;
}
