#include "smk_runtime.h"

#include "common_rtl.h"
#include "cpu_state.h"
#include "host_report.h"
#include "host_paths.h"
#include "mod_runtime.h"
#include "recomp_launcher.h"
#include "launcher_profile.h"
#include "sha256.h"
#include "snes/snes.h"
#include "smk_display.h"
#include "spc_player.h"
#include "types.h"

#include <SDL.h>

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

void host_report_init(const char *game_name, const char *build_version) {
  (void)game_name;
  (void)build_version;
}
void host_report_breadcrumb(const char *format, ...) { (void)format; }
void host_report_fatal(const char *message) {
  if (message) fprintf(stderr, "fatal: %s\n", message);
}
int host_report_has_fatal(void) { return 0; }
void host_report_dump_json(FILE *stream) { (void)stream; }
const char *host_report_write_minidump(void *info) {
  (void)info;
  return NULL;
}
const char *host_report_preserve_crash_copy(const char *path) {
  (void)path;
  return NULL;
}
void host_report_crash_test_tick(void) {}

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
      "mods", "super-mario-kart-us",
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
  const Uint8 *keys = SDL_GetKeyboardState(NULL);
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

static void SDLCALL audio_callback(void *userdata, Uint8 *stream, int len) {
  (void)userdata;
  if (!g_snes || len < 4) {
    SDL_memset(stream, 0, (size_t)len);
    return;
  }
  RtlRenderAudio((int16_t *)stream, len / 4, 2);
}

static void present_views(SDL_Renderer *renderer, SDL_Texture *texture,
                          int gameplay_active) {
  int width = 0;
  int height = 0;
  SDL_GetRendererOutputSize(renderer, &width, &height);
  SmkDisplayView views[2];
  int count = SmkDisplayBuildViews(
      SmkDisplayGetMode(), gameplay_active,
      SmkDisplayGetAspect(), width, height, views);
  for (int i = 0; i < count; i++) {
    SDL_Rect source = {
        views[i].source.x, views[i].source.y,
        views[i].source.w, views[i].source.h,
    };
    SDL_Rect destination = {
        views[i].destination.x, views[i].destination.y,
        views[i].destination.w, views[i].destination.h,
    };
    SDL_RenderCopy(renderer, texture, &source, &destination);
  }
}

static void present_surface(SDL_Renderer *renderer, SDL_Texture *texture,
                            int lower_surface, int gameplay_active) {
  int width = 0;
  int height = 0;
  SDL_GetRendererOutputSize(renderer, &width, &height);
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
  SDL_RenderCopy(renderer, texture, &source, &destination);
}

static void single_window_size(SmkAspectMode aspect,
                               int *width, int *height) {
  if (aspect == kSmkAspect21x9) {
    *width = 1260;
    *height = 540;
  } else if (aspect == kSmkAspect16x9) {
    *width = 960;
    *height = 540;
  } else {
    *width = 768;
    *height = 576;
  }
}

static void resize_for_mode(SDL_Window *window, SmkViewportMode mode,
                            int gameplay_active) {
  if (!window || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP))
    return;
  SmkAspectMode aspect =
      gameplay_active ? SmkDisplayGetAspect() : kSmkAspectNative;
  if (mode == kSmkViewportDual) {
    if (aspect == kSmkAspect21x9)
      SDL_SetWindowSize(window, 1792, 384);
    else if (aspect == kSmkAspect16x9)
      SDL_SetWindowSize(window, 1536, 432);
    else
      SDL_SetWindowSize(window, 1280, 480);
  } else if (mode == kSmkViewportDriver && gameplay_active) {
    int width;
    int height;
    single_window_size(aspect, &width, &height);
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
      (SDL_GetWindowFlags(primary) & SDL_WINDOW_FULLSCREEN_DESKTOP))
    return;

  SDL_Rect bounds;
  int display = SDL_GetWindowDisplayIndex(primary);
  if (display < 0 || SDL_GetDisplayUsableBounds(display, &bounds) != 0)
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
  char rom_path[1024] = {0};
  RecompLauncherCSettings launcher_settings;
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

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
    fprintf(stderr, "SDL initialization failed: %s\n", SDL_GetError());
    free(rom);
    return 3;
  }
  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY,
              launcher_settings.linear_filter ? "linear" : "nearest");
  g_audio_mutex = SDL_CreateMutex();
  if (!g_audio_mutex) Die("Unable to create the audio mutex");

  RtlRegisterGame(SmkGameInfo());
  if (!SnesInit(rom, (int)rom_size)) Die("SNESRecomp rejected the ROM");
  RtlReadSram();

  SmkViewportMode initial_mode =
      SmkDisplayEffectiveMode(0);
  int initial_width = initial_mode == kSmkViewportDual ? 1280 : 768;
  int initial_height = initial_mode == kSmkViewportDual ? 480 : 576;
  SDL_Window *window =
      SDL_CreateWindow("Super Mario Kart", SDL_WINDOWPOS_CENTERED,
                       SDL_WINDOWPOS_CENTERED, initial_width, initial_height,
                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
  if (!window) Die("Unable to create the game window");
  if (launcher_settings.fullscreen)
    SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);
  SDL_Renderer *renderer =
      SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
  if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
  if (!renderer) Die("Unable to create the game renderer");
  SDL_Texture *texture =
      SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                        SDL_TEXTUREACCESS_STREAMING,
                        SmkDisplayFrameWidth(), kSmkFrameHeight);
  if (!texture) Die("Unable to create the game texture");

  SDL_Window *secondary_window = NULL;
  SDL_Renderer *secondary_renderer = NULL;
  SDL_Texture *secondary_texture = NULL;
  if (SmkDisplaySecondaryDetached()) {
    secondary_window =
        SDL_CreateWindow("Super Mario Kart - Secondary View",
                         SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                         768, 576,
                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                             SDL_WINDOW_HIDDEN);
    if (!secondary_window) Die("Unable to create the secondary window");
    secondary_renderer =
        SDL_CreateRenderer(secondary_window, -1, SDL_RENDERER_ACCELERATED);
    if (!secondary_renderer)
      secondary_renderer =
          SDL_CreateRenderer(secondary_window, -1, SDL_RENDERER_SOFTWARE);
    if (!secondary_renderer)
      Die("Unable to create the secondary renderer");
    secondary_texture =
        SDL_CreateTexture(secondary_renderer, SDL_PIXELFORMAT_ARGB8888,
                          SDL_TEXTUREACCESS_STREAMING,
                          SmkDisplayFrameWidth(), kSmkFrameHeight);
    if (!secondary_texture) Die("Unable to create the secondary texture");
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
  wanted.format = AUDIO_S16SYS;
  wanted.channels = 2;
  wanted.samples = 1024;
  wanted.callback = audio_callback;
  SDL_AudioDeviceID audio =
      SDL_OpenAudioDevice(NULL, 0, &wanted, &obtained, 0);
  if (!audio) Die("Unable to open the audio device");
  SDL_PauseAudioDevice(audio, launcher_settings.enable_audio ? 0 : 1);

  SDL_GameController *pads[2] = {NULL, NULL};
  for (int i = 0; i < SDL_NumJoysticks(); i++) {
    if (SDL_IsGameController(i)) {
      for (int slot = 0; slot < 2; slot++) {
        if (!pads[slot] && launcher_settings.player_src[slot] == 2) {
          pads[slot] = SDL_GameControllerOpen(i);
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
  while (running) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT) running = 0;
      if (event.type == SDL_WINDOWEVENT &&
          event.window.event == SDL_WINDOWEVENT_CLOSE) {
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
        switch (event.key.keysym.sym) {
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
                window, (flags & SDL_WINDOW_FULLSCREEN_DESKTOP)
                            ? 0
                            : SDL_WINDOW_FULLSCREEN_DESKTOP);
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
            pads[slot] = SDL_GameControllerOpen(event.cdevice.which);
            break;
          }
        }
      }
      if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
        for (int slot = 0; slot < 2; slot++) {
          if (pads[slot] &&
              event.cdevice.which == SDL_JoystickInstanceID(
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
      if (g_input_record && player1) {
        fprintf(g_input_record, "%ld:1:%03x\n", frames, player1);
        fflush(g_input_record);
      }
      if (g_input_record && player2) {
        fprintf(g_input_record, "%ld:2:%03x\n", frames, player2);
        fflush(g_input_record);
      }
      uint32_t active_controllers =
          ((pads[0] || launcher_settings.player_src[0] == 1) ? 1u : 0u) |
          (pads[1] ? 2u : 0u);
      uint32_t input = player1 | (player2 << 12) |
                       (active_controllers << 30);
      (void)RtlRunFrame(input);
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

    int gameplay_active = SmkGameplayActive();
    SmkViewportMode effective =
        SmkDisplayEffectiveMode(gameplay_active);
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
      present_views(renderer, texture, gameplay_active);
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
  SDL_PauseAudioDevice(audio, 1);
  SDL_CloseAudioDevice(audio);
  for (int i = 0; i < 2; i++)
    if (pads[i]) SDL_GameControllerClose(pads[i]);
  SDL_DestroyTexture(secondary_texture);
  SDL_DestroyRenderer(secondary_renderer);
  SDL_DestroyWindow(secondary_window);
  SDL_DestroyTexture(texture);
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_DestroyMutex(g_audio_mutex);
  g_audio_mutex = NULL;
  SDL_Quit();
  free(rom);
  return 0;
}
