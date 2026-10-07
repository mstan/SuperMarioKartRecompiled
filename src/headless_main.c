#include "smk_runtime.h"
#include "smk_display.h"
#include "smk_snapshot_check.h"

#include "audio_trace.h"
#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "cpu_state.h"
#include "sha256.h"
#include "snes/apu.h"
#include "snes/cart.h"
#include "snes/dsp.h"
#include "snes/dsp1.h"
#include "snes/snes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SNESRECOMP_HAS_BENCHMARK_HELPER
#define SNESRECOMP_HAS_BENCHMARK_HELPER 0
#endif

#if SNESRECOMP_HAS_BENCHMARK_HELPER
#include "benchmark.h"
#endif

static const uint8_t kSmkSha256[32] = {
    0x2a, 0xda, 0x89, 0x19, 0x68, 0x80, 0x87, 0xbe,
    0x60, 0xa6, 0xa4, 0x8c, 0xac, 0xe8, 0xf8, 0x77,
    0xad, 0xd6, 0x0c, 0x45, 0xd2, 0xe5, 0xd0, 0x9e,
    0x24, 0x42, 0xfa, 0xa5, 0x5b, 0xe6, 0x2a, 0x49,
};

typedef struct InputEvent {
  uint64_t start;
  uint64_t duration;
  uint32_t mask;
} InputEvent;

typedef struct WavWriter {
  FILE *stream;
  uint64_t data_bytes;
  int failed;
} WavWriter;

static InputEvent g_input_events[4096];
static size_t g_input_event_count;

static int wav_write_u16(FILE *stream, uint16_t value) {
  uint8_t bytes[2] = {
      (uint8_t)value,
      (uint8_t)(value >> 8),
  };
  return fwrite(bytes, 1, sizeof(bytes), stream) == sizeof(bytes);
}

static int wav_write_u32(FILE *stream, uint32_t value) {
  uint8_t bytes[4] = {
      (uint8_t)value,
      (uint8_t)(value >> 8),
      (uint8_t)(value >> 16),
      (uint8_t)(value >> 24),
  };
  return fwrite(bytes, 1, sizeof(bytes), stream) == sizeof(bytes);
}

static int wav_open(WavWriter *writer, const char *path) {
  memset(writer, 0, sizeof(*writer));
  if (!path || !path[0]) return 1;
  writer->stream = fopen(path, "wb");
  if (!writer->stream) return 0;
  FILE *stream = writer->stream;
  int ok = fwrite("RIFF", 1, 4, stream) == 4 &&
           wav_write_u32(stream, 0) &&
           fwrite("WAVEfmt ", 1, 8, stream) == 8 &&
           wav_write_u32(stream, 16) &&
           wav_write_u16(stream, 1) &&
           wav_write_u16(stream, 2) &&
           wav_write_u32(stream, 32040) &&
           wav_write_u32(stream, 32040 * 2 * 2) &&
           wav_write_u16(stream, 2 * 2) &&
           wav_write_u16(stream, 16) &&
           fwrite("data", 1, 4, stream) == 4 &&
           wav_write_u32(stream, 0);
  if (!ok) {
    fclose(stream);
    writer->stream = NULL;
  }
  return ok;
}

static int wav_write(WavWriter *writer, const int16_t *samples, int frames) {
  if (!writer->stream || writer->failed) return !writer->failed;
  size_t bytes = (size_t)frames * 2u * sizeof(samples[0]);
  if (fwrite(samples, 1, bytes, writer->stream) != bytes) {
    writer->failed = 1;
    return 0;
  }
  writer->data_bytes += bytes;
  return 1;
}

static int wav_close(WavWriter *writer) {
  if (!writer->stream) return !writer->failed;
  FILE *stream = writer->stream;
  int ok = !writer->failed && writer->data_bytes <= UINT32_MAX &&
           fseek(stream, 4, SEEK_SET) == 0 &&
           wav_write_u32(stream, (uint32_t)writer->data_bytes + 36u) &&
           fseek(stream, 40, SEEK_SET) == 0 &&
           wav_write_u32(stream, (uint32_t)writer->data_bytes);
  if (fclose(stream) != 0) ok = 0;
  writer->stream = NULL;
  writer->failed = !ok;
  return ok;
}

static int add_input_event(const char *text) {
  unsigned long long start = 0;
  unsigned long long duration = 0;
  unsigned mask = 0;
  char trailing = '\0';
  if (g_input_event_count >=
          sizeof(g_input_events) / sizeof(g_input_events[0]) ||
      sscanf(text, "%llu:%llu:%x%c", &start, &duration, &mask, &trailing) !=
          3 ||
      !duration || mask > 0x00ffffffu)
    return 0;
  g_input_events[g_input_event_count++] =
      (InputEvent){(uint64_t)start, (uint64_t)duration, mask};
  return 1;
}

static int load_input_file(const char *path) {
  FILE *stream = fopen(path, "r");
  if (!stream) return 0;
  char line[256];
  unsigned line_number = 0;
  while (fgets(line, sizeof(line), stream)) {
    line_number++;
    char *comment = strchr(line, '#');
    if (comment) *comment = '\0';
    char *end = line + strlen(line);
    while (end > line &&
           (end[-1] == ' ' || end[-1] == '\t' ||
            end[-1] == '\r' || end[-1] == '\n'))
      *--end = '\0';
    char *start = line;
    while (*start == ' ' || *start == '\t') start++;
    if (!*start) continue;
    if (!add_input_event(start)) {
      fprintf(stderr, "invalid input event at %s:%u\n", path, line_number);
      fclose(stream);
      return 0;
    }
  }
  fclose(stream);
  return 1;
}

static uint32_t input_for_frame(uint64_t frame) {
  uint32_t input = 0;
  for (size_t i = 0; i < g_input_event_count; i++) {
    const InputEvent *event = &g_input_events[i];
    if (frame >= event->start && frame - event->start < event->duration)
      input |= event->mask;
  }
  return input;
}

static uint8_t *read_rom(const char *path, size_t *size_out,
                         uint8_t hash[32]) {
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
  sha256_compute(rom, *size_out, hash);
  return rom;
}

static void print_hash(const uint8_t hash[32]) {
  for (unsigned i = 0; i < 32; i++) fprintf(stderr, "%02x", hash[i]);
}

static uint64_t fnv1a(const uint8_t *data, size_t size) {
  uint64_t hash = UINT64_C(14695981039346656037);
  for (size_t i = 0; i < size; i++) {
    hash ^= data[i];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

typedef struct SoakStats {
  uint64_t logic_hash;
  uint64_t logic_changes;
  uint64_t logic_frozen_run;
  uint64_t logic_frozen_max;
  uint64_t video_hash;
  uint64_t video_changes;
  uint64_t video_active_frames;
  uint64_t video_blank_run;
  uint64_t video_blank_max;
  uint64_t video_frozen_run;
  uint64_t video_frozen_max;
  uint64_t audio_active_frames;
  uint64_t audio_silent_run;
  uint64_t audio_silent_max;
  uint64_t audio_underruns;
  uint32_t audio_peak;
} SoakStats;

static void update_max(uint64_t value, uint64_t *maximum) {
  if (value > *maximum) *maximum = value;
}

static void collect_logic(SoakStats *stats, long frame) {
  uint64_t hash = fnv1a(g_ram, sizeof(g_ram));
  if (frame > 0 && hash != stats->logic_hash) {
    stats->logic_changes++;
    stats->logic_frozen_run = 0;
  } else if (frame > 0) {
    stats->logic_frozen_run++;
    update_max(stats->logic_frozen_run, &stats->logic_frozen_max);
  }
  stats->logic_hash = hash;
}

static void collect_video(SoakStats *stats, const uint8_t *pixels,
                          long frame, int width) {
  const uint32_t *words = (const uint32_t *)pixels;
  const size_t count = (size_t)width * 224u;
  uint32_t first = words[0] & 0x00ffffffu;
  int active = 0;
  for (size_t i = 1; i < count; i++) {
    if ((words[i] & 0x00ffffffu) != first) {
      active = 1;
      break;
    }
  }

  uint64_t hash = fnv1a(pixels, count * 4u);
  if (frame > 0 && hash != stats->video_hash) {
    stats->video_changes++;
    stats->video_frozen_run = 0;
  } else if (frame > 0) {
    stats->video_frozen_run++;
    update_max(stats->video_frozen_run, &stats->video_frozen_max);
  }
  stats->video_hash = hash;

  if (active) {
    stats->video_active_frames++;
    stats->video_blank_run = 0;
  } else {
    stats->video_blank_run++;
    update_max(stats->video_blank_run, &stats->video_blank_max);
  }
}

static void collect_audio(SoakStats *stats, const int16_t *audio,
                          int frames) {
  int active = 0;
  for (int i = 0; i < frames * 2; i++) {
    int sample = audio[i];
    uint32_t magnitude =
        (uint32_t)(sample < 0 ? -(int64_t)sample : sample);
    if (magnitude) active = 1;
    if (magnitude > stats->audio_peak) stats->audio_peak = magnitude;
  }
  if (active) {
    stats->audio_active_frames++;
    stats->audio_silent_run = 0;
  } else {
    stats->audio_silent_run++;
    update_max(stats->audio_silent_run, &stats->audio_silent_max);
  }
}

static int strict_soak_passes(const SoakStats *stats, long frames,
                              uint32_t audio_samples) {
  return stats->logic_changes >= (uint64_t)(frames / 10) &&
         stats->logic_frozen_max <= 600 &&
         audio_samples >= (uint32_t)frames * 500u &&
         stats->audio_active_frames >= (uint64_t)(frames / 4) &&
         stats->audio_underruns == 0 && stats->audio_peak > 0 &&
         stats->audio_silent_max <= 1200 &&
         stats->video_active_frames >= (uint64_t)(frames / 2) &&
         stats->video_changes >= (uint64_t)(frames / 600) &&
         stats->video_blank_max <= 600 &&
         stats->video_frozen_max <= 1200;
}

#if SNESRECOMP_HAS_BENCHMARK_HELPER
static void print_benchmark_json(const SnesRecompBenchmark *benchmark,
                                 long frames, int verified, int strict_pass,
                                 int frame_width, const SoakStats *stats,
                                 uint32_t audio_samples,
                                 const AudioTraceStats *audio_stats,
                                 uint64_t aot_hits, uint64_t interp_hits,
                                 uint64_t interp_insns,
                                 uint64_t interp_cycles,
                                 Dsp1 *dsp1) {
  double seconds = SnesRecompBenchmarkElapsedSeconds(benchmark);
  double fps = seconds > 0.0 ? (double)frames / seconds : 0.0;
  fprintf(stdout,
          "SNESRECOMP_BENCHMARK {"
          "\"game\":\"smk\","
          "\"frames\":%ld,"
          "\"seconds\":%.9f,"
          "\"fps\":%.3f,",
          frames, seconds, fps);
  SnesRecompBenchmarkPrintPhaseJson(stdout, benchmark);
  fprintf(stdout,
          ",\"verified\":%s,"
          "\"strict\":%s,"
          "\"frame_width\":%d,"
          "\"state\":{"
          "\"resume\":\"%06x\","
          "\"master_cycles\":%llu,"
          "\"logic_hash\":\"%016llx\","
          "\"logic_changes\":%llu,"
          "\"logic_frozen_max\":%llu"
          "},"
          "\"video\":{"
          "\"hash\":\"%016llx\","
          "\"active_frames\":%llu,"
          "\"changes\":%llu,"
          "\"blank_max\":%llu,"
          "\"frozen_max\":%llu"
          "},"
          "\"audio\":{"
          "\"samples\":%u,"
          "\"active_frames\":%llu,"
          "\"peak\":%u,"
          "\"underruns\":%llu,"
          "\"silent_max\":%llu,"
          "\"produced\":%llu,"
          "\"consumed\":%llu,"
          "\"dropped\":%llu"
          "},"
          "\"dispatch\":{"
          "\"aot_hits\":%llu,"
          "\"interp_hits\":%llu"
          "},"
          "\"interpreter\":{"
          "\"insns\":%llu,"
          "\"cycles\":%llu"
          "},"
          "\"dsp1\":{"
          "\"build_implementation\":\"%s\","
          "\"backend\":\"%s\","
          "\"reads\":%llu,"
          "\"writes\":%llu"
          "}"
          "}\n",
          verified ? "true" : "false", strict_pass ? "true" : "false",
          frame_width, (unsigned)SmkResumePc(),
          (unsigned long long)g_cpu.master_cycles,
          (unsigned long long)stats->logic_hash,
          (unsigned long long)stats->logic_changes,
          (unsigned long long)stats->logic_frozen_max,
          (unsigned long long)stats->video_hash,
          (unsigned long long)stats->video_active_frames,
          (unsigned long long)stats->video_changes,
          (unsigned long long)stats->video_blank_max,
          (unsigned long long)stats->video_frozen_max, audio_samples,
          (unsigned long long)stats->audio_active_frames, stats->audio_peak,
          (unsigned long long)stats->audio_underruns,
          (unsigned long long)stats->audio_silent_max,
          (unsigned long long)audio_stats->produced,
          (unsigned long long)audio_stats->consumed,
          (unsigned long long)audio_stats->dropped,
          (unsigned long long)aot_hits,
          (unsigned long long)interp_hits,
          (unsigned long long)interp_insns,
          (unsigned long long)interp_cycles,
          dsp1_build_implementation(),
          dsp1_firmware_loaded(dsp1) ? "lle" : "hle",
          (unsigned long long)dsp1_host_reads(dsp1),
          (unsigned long long)dsp1_host_writes(dsp1));
  fflush(stdout);
}
#endif

static int write_ppm(const char *path, const uint8_t *pixels, int width) {
  if (!path || !path[0]) return 1;
  FILE *stream = fopen(path, "wb");
  if (!stream) return 0;
  int ok = fprintf(stream, "P6\n%d 224\n255\n", width) > 0;
  for (size_t i = 0; ok && i < (size_t)width * 224u; i++) {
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

static int maybe_write_raw_frame(long frame, const uint8_t *pixels,
                                 int width) {
  static int initialized;
  static const char *directory;
  static long from;
  static long to;
  static long step;
  if (!initialized) {
    initialized = 1;
    directory = getenv("SNESRECOMP_FRAME_DUMP_DIR");
    const char *value = getenv("SNESRECOMP_FRAME_DUMP_FROM");
    from = value && value[0] ? strtol(value, NULL, 10) : 0;
    value = getenv("SNESRECOMP_FRAME_DUMP_TO");
    to = value && value[0] ? strtol(value, NULL, 10) : -1;
    value = getenv("SNESRECOMP_FRAME_DUMP_STEP");
    step = value && value[0] ? strtol(value, NULL, 10) : 1;
    if (step < 1) step = 1;
  }
  if (!directory || !directory[0] || frame < from ||
      (to >= 0 && frame > to) || (frame - from) % step)
    return 1;
  char path[1024];
  if (snprintf(path, sizeof(path), "%s/frame_%06ld.raw", directory, frame) >=
      (int)sizeof(path))
    return 0;
  FILE *stream = fopen(path, "wb");
  if (!stream) return 0;
  size_t size = (size_t)width * 224u * 4u;
  int ok = fwrite(pixels, 1, size, stream) == size;
  if (fclose(stream) != 0) ok = 0;
  return ok;
}

static int trace_wram(uint64_t frame) {
  static int initialized;
  static FILE *stream;
  static uint8_t previous[0x2000];
  static int primed;
  if (!initialized) {
    initialized = 1;
    const char *path = getenv("SNESRECOMP_WRAM_TRACE_FILE");
    if (path && path[0]) stream = fopen(path, "w");
    if (path && path[0] && !stream) return 0;
  }
  if (!stream) return 1;
  for (uint32_t address = 0; address < sizeof(previous); address++) {
    uint8_t value = g_ram[address];
    if (!primed || value != previous[address]) {
      fprintf(stream,
              "{\"f\":%llu,\"adr\":\"0x%05x\",\"old\":\"0x%02x\","
              "\"val\":\"0x%02x\"}\n",
              (unsigned long long)frame, address,
              primed ? previous[address] : 0, value);
      previous[address] = value;
    }
  }
  primed = 1;
  if (frame % 30u == 0) fflush(stream);
  return ferror(stream) == 0;
}

static int dump_wram(void) {
  const char *path = getenv("SNESRECOMP_WRAM_DUMP");
  if (!path || !path[0]) return 1;
  FILE *stream = fopen(path, "wb");
  if (!stream) return 0;
  int ok = fwrite(g_ram, 1, sizeof(g_ram), stream) == sizeof(g_ram);
  if (fclose(stream) != 0) ok = 0;
  return ok;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr,
            "usage: SuperMarioKartSNESRecompHeadless <smk.sfc> [frames] "
            "[--input start:duration:hexmask] [--input-file path]\n"
            "       SuperMarioKartSNESRecompHeadless --benchmark <frames> "
            "<smk.sfc> [--input start:duration:hexmask] "
            "[--input-file path]\n");
    return 2;
  }
  const char *rom_path = argv[1];
  long frame_limit = 600;
  int have_frame_limit = 0;
  const char *snapshot_check_directory = NULL;
  const char *snapshot_rejected_file = NULL;
  int arg_start = 2;
  if (!strcmp(argv[1], "--benchmark") ||
      !strcmp(argv[1], "--benchmark-audio")) {
    if (argc < 4) {
      fprintf(stderr,
              "usage: SuperMarioKartSNESRecompHeadless --benchmark "
              "<frames> <smk.sfc> [--input start:duration:hexmask] "
              "[--input-file path]\n");
      return 2;
    }
    char *end = NULL;
    frame_limit = strtol(argv[2], &end, 10);
    if (!end || *end) {
      fprintf(stderr, "invalid frame count: %s\n", argv[2]);
      return 2;
    }
    have_frame_limit = 1;
    rom_path = argv[3];
    arg_start = 4;
  }
  for (int i = arg_start; i < argc; i++) {
    if (!strcmp(argv[i], "--input") && i + 1 < argc) {
      if (!add_input_event(argv[++i])) {
        fprintf(stderr, "invalid --input event\n");
        return 2;
      }
    } else if (!strcmp(argv[i], "--input-file") && i + 1 < argc) {
      const char *path = argv[++i];
      if (!load_input_file(path)) {
        fprintf(stderr, "unable to load input file: %s\n", path);
        return 2;
      }
    } else if (!strcmp(argv[i], "--snapshot-self-test-dir") && i + 1 < argc) {
      snapshot_check_directory = argv[++i];
    } else if (!strcmp(argv[i], "--snapshot-reject") && i + 1 < argc) {
      snapshot_rejected_file = argv[++i];
    } else if (!have_frame_limit) {
      char *end = NULL;
      frame_limit = strtol(argv[i], &end, 10);
      if (!end || *end) {
        fprintf(stderr, "invalid argument: %s\n", argv[i]);
        return 2;
      }
      have_frame_limit = 1;
    } else {
      fprintf(stderr, "unexpected argument: %s\n", argv[i]);
      return 2;
    }
  }
  if (frame_limit < 1 || frame_limit > 1000000) {
    fprintf(stderr, "frames must be between 1 and 1000000\n");
    return 2;
  }
  if (snapshot_rejected_file && !snapshot_check_directory) {
    fprintf(stderr, "--snapshot-reject requires --snapshot-self-test-dir\n");
    return 2;
  }

  size_t rom_size = 0;
  uint8_t rom_hash[32];
  uint8_t *rom = read_rom(rom_path, &rom_size, rom_hash);
  if (!rom) {
    fprintf(stderr, "unable to read ROM: %s\n", rom_path);
    return 2;
  }
  int verified =
      rom_size == 0x80000u &&
      memcmp(rom_hash, kSmkSha256, sizeof(kSmkSha256)) == 0;
  const char *allow_unverified = getenv("SNESRECOMP_ALLOW_UNVERIFIED_ROM");
  if (!verified && !(allow_unverified && allow_unverified[0] == '1')) {
    fprintf(stderr, "unsupported SMK ROM (size=%zu sha256=", rom_size);
    print_hash(rom_hash);
    fprintf(stderr,
            "); set SNESRECOMP_ALLOW_UNVERIFIED_ROM=1 only for diagnostics\n");
    free(rom);
    return 2;
  }
  if (!verified)
    fprintf(stderr,
            "[smk] unverified derivative enabled; results cannot qualify\n");

  RtlRegisterGame(SmkGameInfo());
  if (!SnesInit(rom, (int)rom_size)) {
    fprintf(stderr, "snesrecomp rejected the ROM\n");
    free(rom);
    return 3;
  }
  Dsp1 *initialized_dsp1 = g_snes->cart->dsp1;
  if (!initialized_dsp1 ||
      (!dsp1_firmware_loaded(initialized_dsp1) &&
       !dsp1_hle_active(initialized_dsp1))) {
    fprintf(stderr, "smk_native: selected DSP-1 build is not ready\n");
    free(rom);
    return 3;
  }

  enum {
    kHeight = 224,
    kBytesPerPixel = 4,
    kMaximumAudioFrames = 534,
  };
  const char *wide_env = getenv("SNESRECOMP_WIDESCREEN");
  SmkAspectMode aspect = kSmkAspectNative;
  if (wide_env && wide_env[0]) {
    aspect =
        strcmp(wide_env, "21:9") == 0 || strcmp(wide_env, "21_9") == 0
            ? kSmkAspect21x9
            : kSmkAspect16x9;
  }
  int frame_width =
      aspect == kSmkAspect21x9
          ? kSmk21x9Width
          : (aspect == kSmkAspect16x9 ? kSmk16x9Width : kSmkNativeWidth);
  static uint8_t
      pixels[kSmkMaximumWidth * kHeight * kBytesPerPixel];
  int16_t audio[kMaximumAudioFrames * 2];
  SmkConfigureWidescreen(
      aspect != kSmkAspectNative,
      (frame_width - kSmkNativeWidth) / 2);
  SmkBeginDrawing(pixels, (size_t)frame_width * kBytesPerPixel);
  double audio_accumulator = 0.0;
  int audio_primed = 0;
  WavWriter wav;
  const char *wav_path = getenv("SNESRECOMP_WAV");
  if (!wav_open(&wav, wav_path)) {
    fprintf(stderr, "smk_native: unable to open WAV capture: %s\n",
            wav_path);
    free(rom);
    return 11;
  }
  SoakStats stats = {0};
  uint32_t previous_input = 0;
#if SNESRECOMP_HAS_BENCHMARK_HELPER
  SnesRecompBenchmark benchmark;
  SnesRecompBenchmarkBegin(&benchmark);
#endif

  for (long frame = 0; frame < frame_limit; frame++) {
    uint32_t input = input_for_frame((uint64_t)frame);
    if (input != previous_input) {
      fprintf(stderr, "[input] frame=%ld mask=%06x\n", frame, input);
      previous_input = input;
    }
#if SNESRECOMP_HAS_BENCHMARK_HELPER
    uint64_t phase_start = SnesRecompBenchmarkPhaseBegin();
#endif
    (void)RtlRunFrame(input);
#if SNESRECOMP_HAS_BENCHMARK_HELPER
    SnesRecompBenchmarkPhaseEnd(&benchmark,
                                kSnesRecompBenchmarkPhase_GuestFrame,
                                phase_start);
#endif
    if (g_fail || !SmkLastLleResult()) {
      fprintf(stderr,
              "smk_native: runtime failure frame=%ld resume=$%06x\n",
              frame, (unsigned)SmkResumePc());
      wav_close(&wav);
      free(rom);
      return 4;
    }
    Dsp1 *frame_dsp1 = g_snes->cart->dsp1;
    if (frame_dsp1 && dsp1_hle_failed(frame_dsp1)) {
      fprintf(stderr,
              "smk_native: DSP-1 HLE failure frame=%ld command=%02x "
              "resume=$%06x\n",
              frame, dsp1_hle_failed_command(frame_dsp1),
              (unsigned)SmkResumePc());
      wav_close(&wav);
      free(rom);
      return 5;
    }
    collect_logic(&stats, frame);
#if SNESRECOMP_HAS_BENCHMARK_HELPER
    phase_start = SnesRecompBenchmarkPhaseBegin();
#endif
    SmkDrawPpuFrame();
#if SNESRECOMP_HAS_BENCHMARK_HELPER
    SnesRecompBenchmarkPhaseEnd(&benchmark,
                                kSnesRecompBenchmarkPhase_PpuDraw,
                                phase_start);
#endif
    collect_video(&stats, pixels, frame, frame_width);
    if (!trace_wram((uint64_t)frame + 1u)) {
      fprintf(stderr, "smk_native: unable to write WRAM trace\n");
      wav_close(&wav);
      free(rom);
      return 9;
    }
    if (!maybe_write_raw_frame(frame, pixels, frame_width)) {
      fprintf(stderr, "smk_native: unable to write raw frame %ld\n", frame);
      wav_close(&wav);
      free(rom);
      return 8;
    }
    audio_accumulator += 32040.0 / 60.098811862;
    int audio_frames = (int)audio_accumulator;
    audio_accumulator -= audio_frames;
    Dsp *audio_dsp = g_snes->apu->dsp;
    uint32_t available = audio_dsp->sampleWrite - audio_dsp->sampleRead;
    if (!audio_primed && available < (uint32_t)audio_frames) {
      memset(audio, 0, (size_t)audio_frames * 2u * sizeof(audio[0]));
    } else {
      audio_primed = 1;
#if SNESRECOMP_HAS_BENCHMARK_HELPER
      phase_start = SnesRecompBenchmarkPhaseBegin();
#endif
      RtlRenderAudio(audio, audio_frames, 2);
#if SNESRECOMP_HAS_BENCHMARK_HELPER
      SnesRecompBenchmarkPhaseEnd(&benchmark,
                                  kSnesRecompBenchmarkPhase_AudioRender,
                                  phase_start);
#endif
    }
    collect_audio(&stats, audio, audio_frames);
    if (!wav_write(&wav, audio, audio_frames)) {
      fprintf(stderr, "smk_native: unable to write WAV capture: %s\n",
              wav_path);
      wav_close(&wav);
      free(rom);
      return 12;
    }
  }
#if SNESRECOMP_HAS_BENCHMARK_HELPER
  SnesRecompBenchmarkEnd(&benchmark);
#endif

  if (!wav_close(&wav)) {
    fprintf(stderr, "smk_native: unable to finalize WAV capture: %s\n",
            wav_path);
    free(rom);
    return 13;
  }
  if (snapshot_check_directory &&
      !SmkSnapshotCheck(snapshot_check_directory, snapshot_rejected_file)) {
    free(rom);
    return 14;
  }
  Dsp1 *dsp1 = g_snes->cart->dsp1;
  if (!dsp1 || dsp1_hle_failed(dsp1) ||
      (!dsp1_firmware_loaded(dsp1) && !dsp1_hle_active(dsp1))) {
    fprintf(stderr, "smk_native: DSP-1 backend failed\n");
    free(rom);
    return 5;
  }
  const char *frame_dump = getenv("SNESRECOMP_FRAME_DUMP");
  if (!write_ppm(frame_dump, pixels, frame_width)) {
    fprintf(stderr, "smk_native: unable to write frame dump: %s\n",
            frame_dump);
    free(rom);
    return 6;
  }
  uint64_t aot_hits = 0;
  uint64_t interp_hits = 0;
  extern void cpu_dispatch_found_totals(uint64_t *, uint64_t *);
#if SNESRECOMP_HAS_BENCHMARK_HELPER
  extern uint64_t interp816_insns_total(void);
  extern uint64_t interp816_cycles_total(void);
#endif
  cpu_dispatch_found_totals(&aot_hits, &interp_hits);
  /* Authoritative underrun count: rtl_render_native's real shortfall
   * threshold is `frames * ratio + 2` (native samples needed to cover the
   * request plus one interpolation partner), not the naive `available <
   * audio_frames` this loop used to test -- that stale threshold both
   * mismatched the resampler's actual math and predates the resampler no
   * longer blanking a whole block on shortfall (it now fades only the
   * unfilled tail). audio_trace_get_stats()->output_underflows is
   * incremented by rtl_render_native itself at the moment it detects a
   * real shortfall, so read it directly instead of recomputing the
   * threshold here. */
  AudioTraceStats audio_stats;
  audio_trace_get_stats(&audio_stats);
  stats.audio_underruns = audio_stats.output_underflows;
  uint32_t audio_samples = g_snes->apu->dsp->sampleWrite;
  int strict_pass =
      frame_limit < 120 || strict_soak_passes(&stats, frame_limit,
                                               audio_samples);
  if (verified && !strict_pass) {
    fprintf(stderr,
            "smk_native: strict soak failed logic/audio/video thresholds "
            "logic_changes=%llu logic_frozen_max=%llu audio_samples=%u "
            "audio_active_frames=%llu audio_underruns=%llu "
            "audio_silent_max=%llu audio_peak=%u video_active_frames=%llu "
            "video_changes=%llu video_blank_max=%llu "
            "video_frozen_max=%llu\n",
            (unsigned long long)stats.logic_changes,
            (unsigned long long)stats.logic_frozen_max, audio_samples,
            (unsigned long long)stats.audio_active_frames,
            (unsigned long long)stats.audio_underruns,
            (unsigned long long)stats.audio_silent_max, stats.audio_peak,
            (unsigned long long)stats.video_active_frames,
            (unsigned long long)stats.video_changes,
            (unsigned long long)stats.video_blank_max,
            (unsigned long long)stats.video_frozen_max);
    free(rom);
    return 7;
  }
  fputs("smk_native: dsp1_commands=", stderr);
  int first_command = 1;
  for (unsigned command = 0; command < 256; command++) {
    uint64_t count = dsp1_command_count(dsp1, (uint8_t)command);
    if (!count) continue;
    fprintf(stderr, "%s%02x:%llu", first_command ? "" : ",", command,
            (unsigned long long)count);
    first_command = 0;
  }
  fputc('\n', stderr);
  fprintf(stderr,
          "smk_native: %s frames=%ld backend=%s resume=%06x "
          "master=%llu video_hash=%016llx dsp1_reads=%llu "
          "dsp1_writes=%llu aot_hits=%llu interp_hits=%llu verified=%d "
          "logic_changes=%llu logic_frozen_max=%llu "
          "audio_samples=%u audio_active_frames=%llu "
          "audio_underruns=%llu audio_silent_max=%llu audio_peak=%u "
          "video_active_frames=%llu video_changes=%llu "
          "video_blank_max=%llu video_frozen_max=%llu strict=%d\n",
          verified ? "PASS" : "DEVELOPMENT PASS", frame_limit,
          dsp1_firmware_loaded(dsp1) ? "lle" : "hle",
          (unsigned)SmkResumePc(),
          (unsigned long long)g_cpu.master_cycles,
          (unsigned long long)fnv1a(
              pixels, (size_t)frame_width * kHeight * kBytesPerPixel),
          (unsigned long long)dsp1_host_reads(dsp1),
          (unsigned long long)dsp1_host_writes(dsp1),
          (unsigned long long)aot_hits,
          (unsigned long long)interp_hits, verified,
          (unsigned long long)stats.logic_changes,
          (unsigned long long)stats.logic_frozen_max, audio_samples,
          (unsigned long long)stats.audio_active_frames,
          (unsigned long long)stats.audio_underruns,
          (unsigned long long)stats.audio_silent_max, stats.audio_peak,
          (unsigned long long)stats.video_active_frames,
          (unsigned long long)stats.video_changes,
          (unsigned long long)stats.video_blank_max,
          (unsigned long long)stats.video_frozen_max, strict_pass);
#if SNESRECOMP_HAS_BENCHMARK_HELPER
  print_benchmark_json(&benchmark, frame_limit, verified, strict_pass,
                       frame_width, &stats, audio_samples, &audio_stats,
                       aot_hits, interp_hits, interp816_insns_total(),
                       interp816_cycles_total(), dsp1);
#endif
  if (!dump_wram()) {
    fprintf(stderr, "smk_native: unable to write WRAM dump\n");
    free(rom);
    return 10;
  }
  free(rom);
  return 0;
}
