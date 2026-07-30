#include "smk_runtime.h"

#include "common_rtl.h"
#include "cpu_state.h"
#include "host_report.h"
#include "sha256.h"
#include "snes/snes.h"
#include "spc_player.h"
#include "types.h"

#include <SDL.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  kWidth = 256,
  kHeight = 224,
  kBytesPerPixel = 4,
};

static const uint8_t kSmkSha256[32] = {
    0x2a, 0xda, 0x89, 0x19, 0x68, 0x80, 0x87, 0xbe,
    0x60, 0xa6, 0xa4, 0x8c, 0xac, 0xe8, 0xf8, 0x77,
    0xad, 0xd6, 0x0c, 0x45, 0xd2, 0xe5, 0xd0, 0x9e,
    0x24, 0x42, 0xfa, 0xa5, 0x5b, 0xe6, 0x2a, 0x49,
};

bool g_new_ppu = true;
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

static int write_ppm(const char *path, const uint8_t *pixels) {
  if (!path || !path[0]) return 1;
  FILE *stream = fopen(path, "wb");
  if (!stream) return 0;
  int ok = fprintf(stream, "P6\n%d %d\n255\n", kWidth, kHeight) > 0;
  for (size_t i = 0; ok && i < (size_t)kWidth * kHeight; i++) {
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

static SDL_Rect output_rect(SDL_Renderer *renderer) {
  int width = 0;
  int height = 0;
  SDL_GetRendererOutputSize(renderer, &width, &height);
  const double source_aspect = (double)kWidth / (double)kHeight;
  int draw_width = width;
  int draw_height = (int)((double)draw_width / source_aspect);
  if (draw_height > height) {
    draw_height = height;
    draw_width = (int)((double)draw_height * source_aspect);
  }
  SDL_Rect rect = {
      (width - draw_width) / 2,
      (height - draw_height) / 2,
      draw_width,
      draw_height,
  };
  return rect;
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
  const char *rom_path = argc > 1 ? argv[1] : "smk.sfc";
  size_t rom_size = 0;
  uint8_t *rom = read_rom(rom_path, &rom_size);
  if (!rom || !verify_rom(rom, rom_size)) {
    fprintf(stderr, "A verified Super Mario Kart (USA) ROM is required: %s\n",
            rom_path);
    free(rom);
    return 2;
  }

  SDL_SetMainReady();
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
    fprintf(stderr, "SDL initialization failed: %s\n", SDL_GetError());
    free(rom);
    return 3;
  }
  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
  g_audio_mutex = SDL_CreateMutex();
  if (!g_audio_mutex) Die("Unable to create the audio mutex");

  RtlRegisterGame(SmkGameInfo());
  if (!SnesInit(rom, (int)rom_size)) Die("SNESRecomp rejected the ROM");
  RtlReadSram();

  SDL_Window *window =
      SDL_CreateWindow("Super Mario Kart", SDL_WINDOWPOS_CENTERED,
                       SDL_WINDOWPOS_CENTERED, kWidth * 3, kHeight * 3,
                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
  if (!window) Die("Unable to create the game window");
  SDL_Renderer *renderer =
      SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
  if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
  if (!renderer) Die("Unable to create the game renderer");
  SDL_Texture *texture =
      SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                        SDL_TEXTUREACCESS_STREAMING, kWidth, kHeight);
  if (!texture) Die("Unable to create the game texture");

  static uint8_t pixels[kWidth * kHeight * kBytesPerPixel];
  SmkBeginDrawing(pixels, kWidth * kBytesPerPixel);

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
  SDL_PauseAudioDevice(audio, 0);

  SDL_GameController *pad = NULL;
  for (int i = 0; i < SDL_NumJoysticks(); i++) {
    if (SDL_IsGameController(i)) {
      pad = SDL_GameControllerOpen(i);
      if (pad) break;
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
  while (running) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT) running = 0;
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
          default:
            break;
        }
      }
      if (event.type == SDL_CONTROLLERDEVICEADDED && !pad)
        pad = SDL_GameControllerOpen(event.cdevice.which);
      if (event.type == SDL_CONTROLLERDEVICEREMOVED && pad &&
          event.cdevice.which == SDL_JoystickInstanceID(
                                     SDL_GameControllerGetJoystick(pad))) {
        SDL_GameControllerClose(pad);
        pad = NULL;
      }
    }

    if (!paused) {
      uint32_t input = keyboard_input() | controller_input(pad);
      if (g_input_record && input) {
        fprintf(g_input_record, "%ld:1:%03x\n", frames, input);
        fflush(g_input_record);
      }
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
      SDL_UpdateTexture(texture, NULL, pixels, kWidth * kBytesPerPixel);
      frames++;
    }

    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    SDL_Rect destination = output_rect(renderer);
    SDL_RenderCopy(renderer, texture, NULL, &destination);
    SDL_RenderPresent(renderer);
    pace_frame(&next_frame_counter, frame_counters);

    if (auto_close_frames > 0 && frames >= auto_close_frames) running = 0;
  }

  const char *frame_dump = getenv("SNESRECOMP_FRAME_DUMP");
  if (!write_ppm(frame_dump, pixels))
    fprintf(stderr, "Unable to write frame dump: %s\n", frame_dump);
  if (g_input_record) {
    fclose(g_input_record);
    g_input_record = NULL;
  }
  RtlWriteSram();
  SDL_PauseAudioDevice(audio, 1);
  SDL_CloseAudioDevice(audio);
  if (pad) SDL_GameControllerClose(pad);
  SDL_DestroyTexture(texture);
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_DestroyMutex(g_audio_mutex);
  g_audio_mutex = NULL;
  SDL_Quit();
  free(rom);
  return 0;
}
