#include "smk_runtime.h"

#include "common_rtl.h"
#include "cpu_state.h"
#include "snes/dma.h"
#include "snes/interp_bridge.h"
#include "snes/ppu.h"
#include "snes/saveload.h"
#include "snes/snes.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  kMasterClocksPerFrame = 1364u * 262u,
  kMaximumSlicesPerFrame = 8192,
  kMaximumIrqEventsPerFrame = 8,
  kRaceHudLayer = 1,
  kRaceUpperHudBottom = 64,
  kRaceLowerHudTop = 112,
  kRaceLowerHudBottom = 176,
  kRaceItemBoxRight = 175,
  kRaceTimerLeft = 176,
  kRaceLowerHudRightStart = 255,
};

typedef struct SmkIrqPpuEvent {
  uint16_t line;
  uint8_t after[PPU_SAVESTATE_REGS_SIZE];
  uint8_t changed[PPU_SAVESTATE_REGS_SIZE];
  uint16_t oam[0x100];
  uint8_t high_oam[0x20];
} SmkIrqPpuEvent;

static bool s_initialized;
static uint32_t s_resume_pc;
static uint64_t s_next_frame_master;
static unsigned s_host_frames;
static int s_last_lle_result = 1;
static uint8_t s_frame_hdmaen;
static DmaChannel s_frame_dma_channels[8];
static uint8_t s_frame_ppu_start[PPU_SAVESTATE_REGS_SIZE];
static uint16_t s_frame_oam_start[0x100];
static uint8_t s_frame_high_oam_start[0x20];
static SmkIrqPpuEvent s_irq_events[kMaximumIrqEventsPerFrame];
static uint8_t s_irq_event_count;
static SmkIrqPpuEvent s_race_irq_events[4];
static uint8_t s_race_irq_valid;
static bool s_widescreen_enabled;
static uint8_t s_widescreen_extra;
static uint32_t s_load_generation;

static bool raster_trace_enabled(void) {
  static bool initialized;
  static bool enabled;
  if (!initialized) {
    const char *value = getenv("SNESRECOMP_RASTER_TRACE");
    enabled = value && value[0] == '1';
    initialized = true;
  }
  return enabled;
}

typedef struct SmkHostSnapshot {
  CpuState cpu;
  uint32_t resume_pc;
  uint64_t next_frame_master;
  uint64_t main_cpu_cycles_estimate;
  uint64_t apu_pace_cycles_estimate;
  uint64_t apu_last_sync_cycles;
  uint64_t apu_last_sync_master;
  uint32_t host_frames;
  int last_lle_result;
  int frame_counter;
  uint8_t initialized;
  uint8_t last_hdmaen;
  uint8_t frame_hdmaen;
  uint8_t memsel;
  uint8_t irq_event_count;
  uint8_t race_irq_valid;
  DmaChannel frame_dma_channels[8];
  uint8_t frame_ppu_start[PPU_SAVESTATE_REGS_SIZE];
  uint16_t frame_oam_start[0x100];
  uint8_t frame_high_oam_start[0x20];
  SmkIrqPpuEvent irq_events[kMaximumIrqEventsPerFrame];
  SmkIrqPpuEvent race_irq_events[4];
} SmkHostSnapshot;

static uint32_t read_vector(uint16_t address) {
  uint8_t low = cpu_read8(&g_cpu, 0x00, address);
  uint8_t high = cpu_read8(&g_cpu, 0x00, (uint16_t)(address + 1u));
  return ((uint32_t)high << 8) | low;
}

static uint16_t nmi_vector(void) {
  return g_cpu.emulation ? 0xfffau : 0xffeau;
}

static uint16_t irq_vector(void) {
  return g_cpu.emulation ? 0xfffeu : 0xffeeu;
}

static int run_interrupt(uint16_t vector, uint64_t deadline) {
  cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
  interp_bridge_set_master_deadline(deadline);
  int result = interp_bridge_run_interrupt(&g_cpu, read_vector(vector));
  interp_bridge_set_master_deadline(0);
  return result;
}

static int run_irq(uint64_t deadline) {
  uint16_t irq_line = g_snes->vTimer;
  uint8_t before[PPU_SAVESTATE_REGS_SIZE];
  memcpy(before, g_ppu, sizeof(before));
  int result = run_interrupt(irq_vector(), deadline);
  if (s_irq_event_count < kMaximumIrqEventsPerFrame) {
    SmkIrqPpuEvent *event = &s_irq_events[s_irq_event_count++];
    event->line = irq_line;
    memcpy(event->after, g_ppu, sizeof(event->after));
    memcpy(event->oam, g_ppu->oam, sizeof(event->oam));
    memcpy(event->high_oam, g_ppu->highOam, sizeof(event->high_oam));
    for (size_t i = 0; i < sizeof(event->changed); i++)
      event->changed[i] = (uint8_t)(before[i] != event->after[i]);
    static const uint16_t race_lines[4] = {107, 114, 211, 219};
    for (uint8_t i = 0; i < 4; i++) {
      if (irq_line == race_lines[i]) {
        s_race_irq_events[i] = *event;
        s_race_irq_valid |= (uint8_t)(1u << i);
        break;
      }
    }
  }
  return result;
}

static void run_one_frame(void) {
  if (!s_initialized) {
    cpu_state_init(&g_cpu, g_ram);
    s_resume_pc = read_vector(0xfffcu);
    s_next_frame_master =
        g_cpu.master_cycles + (uint64_t)kMasterClocksPerFrame;
    s_host_frames = 0;
    s_last_lle_result = 1;
    s_initialized = true;
    fprintf(stderr, "[smk] native boot from RESET vector $%06x\n",
            (unsigned)s_resume_pc);
  }

  while (s_next_frame_master <= g_cpu.master_cycles)
    s_next_frame_master += (uint64_t)kMasterClocksPerFrame;
  uint64_t deadline = s_next_frame_master;
  s_irq_event_count = 0;

  if (s_host_frames > 0 && g_snes->nmiEnabled) {
    g_snes->inNmi = true;
    s_last_lle_result = run_interrupt(nmi_vector(), deadline);
    s_frame_hdmaen = g_snesrecomp_last_hdmaen;
  }
  memcpy(s_frame_ppu_start, g_ppu, sizeof(s_frame_ppu_start));
  memcpy(s_frame_dma_channels, g_dma->channel,
         sizeof(s_frame_dma_channels));
  memcpy(s_frame_oam_start, g_ppu->oam, sizeof(s_frame_oam_start));
  memcpy(s_frame_high_oam_start, g_ppu->highOam,
         sizeof(s_frame_high_oam_start));

  int slices = 0;
  bool irq_serviced = false;
  while (s_last_lle_result && g_cpu.master_cycles < deadline &&
         slices < kMaximumSlicesPerFrame) {
    slices++;
    interp_bridge_set_master_deadline(deadline);
    s_last_lle_result =
        interp_bridge_run_until_quiescent(&g_cpu, s_resume_pc);
    interp_bridge_set_master_deadline(0);
    s_resume_pc = interp_bridge_lle_resume_pc();
    snes_sync_master_clock(g_snes, g_cpu.master_cycles);
    if (g_snes->inIrq && !g_cpu._flag_I) {
      s_last_lle_result = run_irq(deadline);
      irq_serviced = true;
      continue;
    }
    if (!irq_serviced && (g_snes->hIrqEnabled || g_snes->vIrqEnabled) &&
        !g_cpu._flag_I) {
      g_snes->inIrq = true;
      s_last_lle_result = run_irq(deadline);
      irq_serviced = true;
      continue;
    }
    if (interp_bridge_lle_took_wai()) break;
  }

  /* Generated CPU cycle estimates are conservative enough that the host
   * deadline can land just before an enabled H/V comparator. The deferred PPU
   * renderer still needs that frame's scanline IRQ state (SMK installs its
   * lower-screen Mode 7 camera there), so deliver the one pending comparator
   * event if the live clock did not reach it naturally. */
  if (s_last_lle_result && !irq_serviced &&
      (g_snes->hIrqEnabled || g_snes->vIrqEnabled) && !g_cpu._flag_I) {
    g_snes->inIrq = true;
    s_last_lle_result = run_irq(deadline);
  }

  if (slices >= kMaximumSlicesPerFrame) {
    fprintf(stderr, "[smk] slice cap hit at resume=$%06x master=%llu\n",
            (unsigned)s_resume_pc,
            (unsigned long long)g_cpu.master_cycles);
    s_last_lle_result = 0;
  }

  if (g_cpu.master_cycles < deadline) {
    g_cpu.master_cycles = deadline;
    snes_sync_master_clock(g_snes, deadline);
  }
  s_next_frame_master += (uint64_t)kMasterClocksPerFrame;
  s_host_frames++;
}

void SmkBeginDrawing(uint8_t *pixels, size_t pitch) {
  PpuBeginDrawing(g_ppu, pixels, pitch, 0);
}

void SmkConfigureWidescreen(int enabled, int extra_per_side) {
  if (extra_per_side < 0) extra_per_side = 0;
  if (extra_per_side > kPpuExtraLeftRight)
    extra_per_side = kPpuExtraLeftRight;
  s_widescreen_enabled = enabled != 0;
  s_widescreen_extra = (uint8_t)extra_per_side;
}

int SmkGameplayActive(void) {
  /* The current race raster uses HDMA channels 1..7. Lap counters survive
   * leaving an attract race, including on character select, so they cannot
   * identify the picture being presented. Use this frame's captured hardware
   * setup; it is also restored with the current-build host snapshot. */
  return s_frame_hdmaen == 0xfe;
}

static uint16_t race_word(unsigned address) {
  return (uint16_t)(g_ram[address] | ((uint16_t)g_ram[address + 1] << 8));
}

SmkRacePresentation SmkRacePresentationState(void) {
  /* US ROM $809EC8's dispatch: $2E=0 both racers, 2 P1 only, 4 P2 only.
   * $808AE9 commits $174 to $A4+($2E&2) at the camera transition midpoint.
   * $809F1A/$809F39 accept X ($0040 native) or Select ($2000): secondary
   * type 6 is the course map; type 2 is the native rear-view camera.
   * These addresses are title data, not shared-engine presentation policy. */
  uint16_t players = race_word(0x2e);
  unsigned secondary = 0xa4 + (players & 2);
  uint16_t camera = race_word(secondary);
  unsigned driver = players == 4 ? 2 : 0;
  SmkRacePresentation race = {
      .gameplay = SmkGameplayActive(),
      .single_player = players == 2 || players == 4,
      .driver_lower = players == 4,
      .rear_view = camera == 2,
      .load_generation = s_load_generation,
  };
  /* Match the guest's guards. Never turn an X press into a delayed command
   * when an attract sequence, pause, results or camera transition ends. */
  race.can_toggle = race.gameplay && race.single_player &&
      (camera == 2 || camera == 6) && race_word(0xe32) == 0 &&
      race_word(0x32) == 0 && race_word(0x144) == 0 &&
      race_word(0x172) == 0 && !(race_word(0x162) & 0x8000) &&
      !(race_word(0x1f24) & 0x8000) &&
      !(race_word(0xac + driver) & 0x0040);
  return race;
}

void SmkDrawPpuFrame(void) {
  SimpleHdma channels[8];
  bool active[8] = {false};
  SmkIrqPpuEvent assembled_events[4];
  const SmkIrqPpuEvent *irq_events = s_irq_events;
  uint8_t irq_event_count = s_irq_event_count;
  uint8_t cpu_ppu_registers[PPU_SAVESTATE_REGS_SIZE];
  uint16_t cpu_oam[0x100];
  uint8_t cpu_high_oam[0x20];
  DmaChannel cpu_dma_channels[8];
  uint8_t post_wrap_event = 0;
  bool crossed_vblank = false;

  memcpy(cpu_ppu_registers, g_ppu, sizeof(cpu_ppu_registers));
  memcpy(cpu_oam, g_ppu->oam, sizeof(cpu_oam));
  memcpy(cpu_high_oam, g_ppu->highOam, sizeof(cpu_high_oam));
  memcpy(cpu_dma_channels, g_dma->channel, sizeof(cpu_dma_channels));
  if (raster_trace_enabled()) {
    fprintf(stderr, "[smk-raster] frame=%u hdma=%02x events=%u layout=%s",
            s_host_frames ? s_host_frames - 1u : 0u, s_frame_hdmaen,
            s_irq_event_count, SmkGameplayActive() ? "race" : "menu");
    for (uint8_t i = 0; i < s_irq_event_count; i++) {
      unsigned changed = 0;
      for (size_t j = 0; j < sizeof(s_irq_events[i].changed); j++)
        changed += s_irq_events[i].changed[j] != 0;
      const SmkIrqPpuEvent *event = &s_irq_events[i];
      int16_t matrix[8];
      memcpy(matrix, event->after + offsetof(Ppu, m7matrix),
             sizeof(matrix));
      fprintf(stderr,
              " line%u=%u/%u/i%02x/m%02x"
              "/m7=%04x,%04x,%04x,%04x,%04x,%04x,%04x,%04x",
              i, event->line, changed, event->after[offsetof(Ppu, inidisp)],
              event->after[offsetof(Ppu, bgmode)],
              (uint16_t)matrix[0], (uint16_t)matrix[1],
              (uint16_t)matrix[2], (uint16_t)matrix[3],
              (uint16_t)matrix[4], (uint16_t)matrix[5],
              (uint16_t)matrix[6], (uint16_t)matrix[7]);
    }
    fputc('\n', stderr);
  }
  bool have_line_107 = false;
  bool have_line_114 = false;
  for (uint8_t i = 0; i < irq_event_count; i++) {
    have_line_107 |= irq_events[i].line == 107;
    have_line_114 |= irq_events[i].line == 114;
  }
  if (s_frame_hdmaen == 0xfe && (!have_line_107 || !have_line_114) &&
      s_race_irq_valid == 0x0f) {
    static const uint8_t order[4] = {2, 3, 0, 1};
    for (uint8_t i = 0; i < 4; i++)
      assembled_events[i] = s_race_irq_events[order[i]];
    assembled_events[3].changed[offsetof(Ppu, inidisp)] = 1;
    irq_events = assembled_events;
    irq_event_count = 4;
  }
  memcpy(g_ppu, s_frame_ppu_start, sizeof(s_frame_ppu_start));
  memcpy(g_ppu->oam, s_frame_oam_start, sizeof(s_frame_oam_start));
  memcpy(g_ppu->highOam, s_frame_high_oam_start,
         sizeof(s_frame_high_oam_start));
  memcpy(g_dma->channel, s_frame_dma_channels,
         sizeof(s_frame_dma_channels));
  if (s_widescreen_enabled) {
    if (SmkGameplayActive()) {
      PpuSetExtraSpace(g_ppu, s_widescreen_extra);
      /* BG2 contains the item boxes and timers. The upper timer has room to
       * move right; the lower timer stays clear of player two's rank column. */
      PpuSetWidescreenLayerAnchorBand(
          g_ppu, kRaceHudLayer, 0, kRaceUpperHudBottom,
          kRaceItemBoxRight, kRaceTimerLeft);
      PpuSetWidescreenLayerAnchorBandSlot(
          g_ppu, 1, kRaceHudLayer, kRaceLowerHudTop, kRaceLowerHudBottom,
          kRaceItemBoxRight, kRaceLowerHudRightStart);
    } else {
      PpuSetExtraSpaceCentered(g_ppu, s_widescreen_extra);
    }
  } else {
    PpuSetExtraSpace(g_ppu, 0);
  }
  /* The CPU interval begins late in the frame and wraps through VBlank.
   * SMK's final pre-wrap IRQ uploads the race OAM used from scanline zero. */
  for (uint8_t i = 1; i < irq_event_count; i++) {
    if (irq_events[i].line < irq_events[i - 1].line) {
      post_wrap_event = i;
      crossed_vblank = true;
      memcpy(g_ppu->oam, irq_events[i - 1].oam,
             sizeof(irq_events[i - 1].oam));
      memcpy(g_ppu->highOam, irq_events[i - 1].high_oam,
             sizeof(irq_events[i - 1].high_oam));
      break;
    }
  }
  dma_startDma(g_dma, s_frame_hdmaen, true);
  for (int channel = 0; channel < 8; channel++) {
    active[channel] = g_dma->channel[channel].hdmaActive;
    if (active[channel])
      SimpleHdma_Init(&channels[channel], &g_dma->channel[channel]);
  }

  for (int line = 0; line <= 224; line++) {
    for (uint8_t event_index = 0; event_index < irq_event_count;
         event_index++) {
      const SmkIrqPpuEvent *event = &irq_events[event_index];
      const size_t inidisp_offset = offsetof(Ppu, inidisp);
      uint16_t replay_line = (uint16_t)(event->line + 1u);
      /* Forced blank affects the active line; unblank resumes rendering on
       * the following line. ppu_runLine(N) writes output row N-1. */
      if (event->changed[inidisp_offset] &&
          !(event->after[inidisp_offset] & 0x80))
        replay_line++;
      if (replay_line == line) {
        uint8_t *registers = (uint8_t *)g_ppu;
        if (crossed_vblank && event_index == post_wrap_event) {
          /* Rebase the first visible IRQ against the post-NMI frame state,
           * rather than the pre-wrap IRQ that preceded it in CPU time. */
          memcpy(registers, event->after, sizeof(event->after));
        } else {
          for (size_t i = 0; i < sizeof(event->changed); i++) {
            if (event->changed[i]) registers[i] = event->after[i];
          }
        }
        if (!crossed_vblank || event_index >= post_wrap_event) {
          memcpy(g_ppu->oam, event->oam, sizeof(event->oam));
          memcpy(g_ppu->highOam, event->high_oam, sizeof(event->high_oam));
        }
      }
    }
    ppu_runLine(g_ppu, line);
    for (int channel = 0; channel < 8; channel++) {
      if (active[channel]) SimpleHdma_DoLine(&channels[channel]);
    }
  }
  (void)ppu_checkOverscan(g_ppu);
  ppu_handleVblank(g_ppu);
  memcpy(g_ppu, cpu_ppu_registers, sizeof(cpu_ppu_registers));
  memcpy(g_ppu->oam, cpu_oam, sizeof(cpu_oam));
  memcpy(g_ppu->highOam, cpu_high_oam, sizeof(cpu_high_oam));
  memcpy(g_dma->channel, cpu_dma_channels, sizeof(cpu_dma_channels));
}

static void save_extra(SaveLoadInfo *sli) {
  SmkHostSnapshot snapshot;
  memset(&snapshot, 0, sizeof(snapshot));
  snapshot.cpu = g_cpu;
  snapshot.cpu.ram = NULL;
  snapshot.resume_pc = s_resume_pc;
  snapshot.next_frame_master = s_next_frame_master;
  snapshot.main_cpu_cycles_estimate = g_main_cpu_cycles_estimate;
  snapshot.apu_pace_cycles_estimate = g_apu_pace_cycles_estimate;
  snapshot.apu_last_sync_cycles = g_apu_last_sync_cycles;
  snapshot.apu_last_sync_master = g_apu_last_sync_master;
  snapshot.host_frames = s_host_frames;
  snapshot.last_lle_result = s_last_lle_result;
  snapshot.frame_counter = snes_frame_counter;
  snapshot.initialized = s_initialized ? 1u : 0u;
  snapshot.last_hdmaen = g_snesrecomp_last_hdmaen;
  snapshot.frame_hdmaen = s_frame_hdmaen;
  snapshot.memsel = g_memsel;
  snapshot.irq_event_count = s_irq_event_count;
  snapshot.race_irq_valid = s_race_irq_valid;
  memcpy(snapshot.frame_dma_channels, s_frame_dma_channels,
         sizeof(snapshot.frame_dma_channels));
  memcpy(snapshot.frame_ppu_start, s_frame_ppu_start,
         sizeof(snapshot.frame_ppu_start));
  memcpy(snapshot.frame_oam_start, s_frame_oam_start,
         sizeof(snapshot.frame_oam_start));
  memcpy(snapshot.frame_high_oam_start, s_frame_high_oam_start,
         sizeof(snapshot.frame_high_oam_start));
  memcpy(snapshot.irq_events, s_irq_events, sizeof(snapshot.irq_events));
  memcpy(snapshot.race_irq_events, s_race_irq_events,
         sizeof(snapshot.race_irq_events));
  sli->func(sli, &snapshot, sizeof(snapshot));
}

static void load_extra(SaveLoadInfo *sli, uint32_t version) {
  (void)version;
  SmkHostSnapshot snapshot;
  sli->func(sli, &snapshot, sizeof(snapshot));
  g_cpu = snapshot.cpu;
  g_cpu.ram = g_ram;
  s_resume_pc = snapshot.resume_pc & 0xffffffu;
  s_next_frame_master = snapshot.next_frame_master;
  g_main_cpu_cycles_estimate = snapshot.main_cpu_cycles_estimate;
  g_apu_pace_cycles_estimate = snapshot.apu_pace_cycles_estimate;
  g_apu_last_sync_cycles = snapshot.apu_last_sync_cycles;
  g_apu_last_sync_master = snapshot.apu_last_sync_master;
  s_host_frames = snapshot.host_frames;
  s_last_lle_result = snapshot.last_lle_result;
  snes_frame_counter = snapshot.frame_counter;
  s_initialized = snapshot.initialized != 0;
  g_snesrecomp_last_hdmaen = snapshot.last_hdmaen;
  s_frame_hdmaen = snapshot.frame_hdmaen;
  g_memsel = snapshot.memsel;
  s_irq_event_count =
      snapshot.irq_event_count <= kMaximumIrqEventsPerFrame
          ? snapshot.irq_event_count
          : kMaximumIrqEventsPerFrame;
  s_race_irq_valid = snapshot.race_irq_valid & 0x0f;
  memcpy(s_frame_dma_channels, snapshot.frame_dma_channels,
         sizeof(s_frame_dma_channels));
  memcpy(s_frame_ppu_start, snapshot.frame_ppu_start,
         sizeof(s_frame_ppu_start));
  memcpy(s_frame_oam_start, snapshot.frame_oam_start,
         sizeof(s_frame_oam_start));
  memcpy(s_frame_high_oam_start, snapshot.frame_high_oam_start,
         sizeof(s_frame_high_oam_start));
  memcpy(s_irq_events, snapshot.irq_events, sizeof(s_irq_events));
  memcpy(s_race_irq_events, snapshot.race_irq_events,
         sizeof(s_race_irq_events));
}

static void state_loaded(uint32_t version) {
  (void)version;
  g_cpu.ram = g_ram;
  g_apu_last_sync_master = g_cpu.master_cycles;
  g_snes->beamMasterLast = g_cpu.master_cycles;
  interp_bridge_set_master_deadline(0);
  s_load_generation++;
}

static void session_reset(void) {
  s_load_generation++;
  s_initialized = false;
  s_resume_pc = 0;
  s_next_frame_master = 0;
  s_host_frames = 0;
  s_last_lle_result = 1;
  s_frame_hdmaen = 0;
  s_irq_event_count = 0;
  s_race_irq_valid = 0;
  memset(s_frame_dma_channels, 0, sizeof(s_frame_dma_channels));
  memset(s_race_irq_events, 0, sizeof(s_race_irq_events));
}

static const RtlGameInfo kSmkGameInfo = {
    .title = "super_mario_kart",
    .initialize = NULL,
    .run_frame = run_one_frame,
    .draw_ppu_frame = SmkDrawPpuFrame,
    .save_name_prefix = "smk",
    .state_save_extra = save_extra,
    .state_load_extra = load_extra,
    .on_state_loaded = state_loaded,
    .session_reset = session_reset,
};

const RtlGameInfo *SmkGameInfo(void) { return &kSmkGameInfo; }
uint32_t SmkResumePc(void) { return s_resume_pc; }
int SmkLastLleResult(void) { return s_last_lle_result; }
