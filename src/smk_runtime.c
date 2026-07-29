#include "smk_runtime.h"

#include "common_rtl.h"
#include "cpu_state.h"
#include "snes/dma.h"
#include "snes/interp_bridge.h"
#include "snes/ppu.h"
#include "snes/saveload.h"
#include "snes/snes.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum {
  kMasterClocksPerFrame = 1364u * 262u,
  kMaximumSlicesPerFrame = 8192,
};

static bool s_initialized;
static uint32_t s_resume_pc;
static uint64_t s_next_frame_master;
static unsigned s_host_frames;
static int s_last_lle_result = 1;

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
  uint8_t memsel;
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

  if (s_host_frames > 0 && g_snes->nmiEnabled) {
    g_snes->inNmi = true;
    s_last_lle_result = run_interrupt(nmi_vector(), deadline);
  }

  int slices = 0;
  while (s_last_lle_result && g_cpu.master_cycles < deadline &&
         slices < kMaximumSlicesPerFrame) {
    slices++;
    interp_bridge_set_master_deadline(deadline);
    s_last_lle_result =
        interp_bridge_run_until_quiescent(&g_cpu, s_resume_pc);
    interp_bridge_set_master_deadline(0);
    s_resume_pc = interp_bridge_lle_resume_pc();

    if (g_snes->inIrq && !g_cpu._flag_I) {
      s_last_lle_result = run_interrupt(irq_vector(), deadline);
      continue;
    }
    if (interp_bridge_lle_took_wai()) break;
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

void SmkDrawPpuFrame(void) {
  SimpleHdma channels[8];
  bool active[8] = {false};

  dma_startDma(g_dma, g_snesrecomp_last_hdmaen, true);
  for (int channel = 0; channel < 8; channel++) {
    active[channel] = g_dma->channel[channel].hdmaActive;
    if (active[channel])
      SimpleHdma_Init(&channels[channel], &g_dma->channel[channel]);
  }

  for (int line = 0; line <= 224; line++) {
    ppu_runLine(g_ppu, line);
    for (int channel = 0; channel < 8; channel++) {
      if (active[channel]) SimpleHdma_DoLine(&channels[channel]);
    }
  }
  (void)ppu_checkOverscan(g_ppu);
  ppu_handleVblank(g_ppu);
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
  snapshot.memsel = g_memsel;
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
  g_memsel = snapshot.memsel;
}

static void state_loaded(uint32_t version) {
  (void)version;
  g_cpu.ram = g_ram;
  g_apu_last_sync_master = g_cpu.master_cycles;
  g_snes->beamMasterLast = g_cpu.master_cycles;
  interp_bridge_set_master_deadline(0);
}

static void session_reset(void) {
  s_initialized = false;
  s_resume_pc = 0;
  s_next_frame_master = 0;
  s_host_frames = 0;
  s_last_lle_result = 1;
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
