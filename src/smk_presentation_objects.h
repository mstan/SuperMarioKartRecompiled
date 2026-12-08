/* Presentation-only recovery of projected sprites rejected at the native
 * viewport. The guest's collision, OAM admission and devices are never run a
 * second time. A bounded graphics tail reads immutable ROM and an 8KiB RAM
 * copy; its bus cannot reach the live machine. This deliberately reuses the
 * game's animation/metasprite programs instead of inventing obstacle rules.
 * Included by smk_runtime.c so it shares the title's private picture lifetime. */
#include "snes/interp816.h"
#include "snes/cart.h"

enum { kSmkExtraTiles = 256 };
typedef struct SmkProjectedTile {
  int16_t x, y;
  uint16_t tile;
  uint8_t size, slot;
  /* 255 adds a rejected tile; otherwise replace this native map-icon slot.
   * Size zero is a hide-only record for a hidden tile in that native group. */
  uint8_t native_slot, reserved;
} SmkProjectedTile;
typedef struct SmkGraphicsTail {
  uint8_t ram[8192], multiply[5];
  unsigned written, read;
  uint16_t result;
  int failed;
} SmkGraphicsTail;
static SmkProjectedTile s_projected[2][kSmkExtraTiles];
static unsigned s_projected_count[2];
static SmkGraphicsTail s_graphics_tail;

static uint16_t smk_object_word(const uint8_t *ram, unsigned a) {
  return (uint16_t)(ram[a] | ram[a + 1] << 8);
}
static int smk_graphics_ram(uint32_t a) {
  return (a & 0xffff) < 8192 &&
      (((a >> 16) & 0x7f) < 0x40 || (a >> 16) == 0x7e);
}
static uint8_t smk_graphics_read(void *context, uint32_t a) {
  SmkGraphicsTail *s = (SmkGraphicsTail *)context;
  if (smk_graphics_ram(a)) return s->ram[a & 0x1fff];
  if (cart_is_dsp1_window(g_snes->cart, (uint8_t)(a >> 16), (uint16_t)a)) {
    if (cart_dsp1_register(g_snes->cart, (uint16_t)a)) return 0x80;
    if (s->written != 5 || s->read >= 2) { s->failed = 1; return 0; }
    return (uint8_t)(s->result >> (8 * s->read++));
  }
  /* All table/program reads must be cartridge ROM, never hardware or SRAM. */
  const uint8_t *p = cart_getRomPtr(g_snes->cart, (uint8_t)(a >> 16), (uint16_t)a);
  if (p) return *p;
  s->failed = 1;
  return 0;
}
static void smk_graphics_write(void *context, uint32_t a, uint8_t value) {
  SmkGraphicsTail *s = (SmkGraphicsTail *)context;
  if (smk_graphics_ram(a)) { s->ram[a & 0x1fff] = value; return; }
  if (cart_is_dsp1_window(g_snes->cart, (uint8_t)(a >> 16), (uint16_t)a) &&
      !cart_dsp1_register(g_snes->cart, (uint16_t)a)) {
    if (s->written == 5) { s->written = s->read = 0; }
    if ((!s->written && value != 0) || s->written >= 5) {
      s->failed = 1; return;
    }
    s->multiply[s->written++] = value;
    if (s->written == 5) {
      int32_t a16 = (int16_t)smk_object_word(s->multiply, 1);
      int32_t b16 = (int16_t)smk_object_word(s->multiply, 3);
      /* DSP-1 command00: signed product, arithmetic shift15. Avoid a
       * compiler-dependent negative shift in this portable presentation bus. */
      int32_t product = a16 * b16;
      s->result = (uint16_t)(product >= 0 ? product / 32768 :
          -(int32_t)(((uint32_t)(-(int64_t)product) + 32767) / 32768));
    }
    return;
  }
  s->failed = 1;
}

static void smk_graphics_start(Interp816 *in, CpuState *cpu, uint16_t pc) {
  SmkGraphicsTail *s = &s_graphics_tail;
  memcpy(s->ram, g_ram, sizeof(s->ram));
  s->failed = 0; s->written = s->read = 0;
  memset(in, 0, sizeof(*in));
  in->mem = s; in->read = smk_graphics_read; in->write = smk_graphics_write;
  in->a = cpu->A; in->x = cpu->X; in->y = cpu->Y;
  in->sp = cpu->S; in->dp = cpu->D; in->k = cpu->PB; in->db = cpu->DB;
  in->pc = pc; in->e = cpu->emulation;
  CpuState flags = *cpu;
  cpu_mirrors_to_p(&flags);
  interp816_setFlags(in, flags.P);
}

static void smk_projected_collect(unsigned start, int field, int replace) {
  const uint8_t *ram = s_graphics_tail.ram;
  unsigned base = field ? 0x420 : 0x200;
  unsigned high_base = field ? 0x620 : 0x400;
  int x = (int16_t)smk_object_word(ram, 0x1c) + 256;
  int y = (int16_t)smk_object_word(ram, 0x1e) + 256;
  /* A replacement group must be admitted atomically, including hidden tiles,
   * so exhaustion never leaves one of the old clamped tiles visible. */
  if (replace && s_projected_count[field] > kSmkExtraTiles - 4) return;
  for (unsigned a = start; a < start + 16; a += 4) {
    int hidden = ram[a + 1] == 0xe0;
    if ((!replace && hidden) || s_projected_count[field] == kSmkExtraTiles) continue;
    unsigned slot = (a - base) / 4;
    unsigned pair = ram[high_base + slot / 4] >> ((slot & 3) * 2);
    SmkProjectedTile *t = &s_projected[field][s_projected_count[field]++];
    t->x = (int16_t)(x + (int8_t)(ram[a] - x));
    t->y = (int16_t)(y + (int8_t)(ram[a + 1] - y));
    t->tile = smk_object_word(ram, a + 2);
    t->size = hidden ? 0 : (pair & 2) ? 16 : 8;
    /* Insert the recovered group before the next real native group. Map
     * replacements occupy the same ordering interval as their hidden slots. */
    t->slot = (uint8_t)((start - base) / 4 - 1);
    t->native_slot = replace ? slot : 255;
    t->reserved = 0;
  }
}

static void smk_projected_hook(CpuState *cpu, uint32_t pc) {
  /* These are the six BCS instructions for HORIZONTAL rejection, after
   * distance/vertical/gameplay gates passed. Shared RTS destinations also
   * receive early hidden-object returns and must never be used as hooks. */
  if (!cpu->_flag_C || !SmkGameplayActive() || cpu->D || cpu->emulation ||
      cpu->x_flag || cpu->m_flag) return;
  int shadow = pc == 0x80ed92 || pc == 0x80edbc;
  /* Airborne course shadows preserve their command-stream X with PHX and
   * use Y for the projected coordinate. Native 16-bit PHX leaves low/high
   * bytes at S+1/S+2; the private continuation executes the matching PLX. */
  if (shadow && cpu->S > sizeof(s_graphics_tail.ram) - 3) return;
  unsigned script = shadow ? smk_object_word(g_ram, cpu->S + 1) : cpu->Y;
  if (script < 0x8000 || script == 0xffff) return;
  const uint8_t *program = cart_getRomPtr(g_snes->cart, cpu->DB, script);
  if (!program) return;
  unsigned command = program[0] | program[1] << 8;
  if ((pc & 0xffff) == 0xc897 ? command != 0xc836 :
      (pc & 0xffff) == 0xc9aa ? command != 0xc973 :
      (pc & 0xffff) == 0xc9d4 ? command != 0xc9b2 :
      (pc & 0xffff) == 0xca1f ? command != 0xc9e8 :
      !shadow || command != 0xed65) return;
  int x = (int16_t)smk_object_word(g_ram, 0x1c) + 256;
  int y = (int16_t)smk_object_word(g_ram, 0x1e) + 256;
  unsigned size = smk_object_word(g_ram, 0x18);
  /* Only replace the horizontal native-view rejection. Distance, behind-
   * camera, gameplay visibility and vertical rejection remain authoritative. */
  if ((x >= -16 && x < 272) || x < -128 || x > 384 ||
      size >= 0x300 || y < -32 || y > 256) return;
  unsigned start = smk_object_word(g_ram, 0x3c);
  int field = start >= 0x420;
  unsigned base = field ? 0x420 : 0x200;
  if (start < base + 28 * 4 || start >= base + 124 * 4) return;
  SmkGraphicsTail *s = &s_graphics_tail;
  Interp816 in;
  /* Resume immediately after just the horizontal BCS. The original tail
   * performs its own counter admission, stack restoration and dispatch on
   * the private RAM, preserving flags rather than guessing their values. */
  smk_graphics_start(&in, cpu, (uint16_t)(pc + 2));
  in.c = false; /* the skipped horizontal comparison would have passed */
  unsigned return_sp = cpu->S + (shadow ? 2 : 0);
  int returned = 0;
  for (unsigned steps = 0; steps < 2048 && !s->failed; ++steps) {
    if (in.k != cpu->PB || in.pc < 0x8000 || in.waiting || in.stopped) break;
    uint8_t opcode = smk_graphics_read(s, ((uint32_t)in.k << 16) | in.pc);
    if (opcode == 0x60 && in.sp == return_sp) { returned = 1; break; }
    if (opcode == 0x00 || opcode == 0x02 || opcode == 0x40) break;
    interp816_runOpcode(&in);
  }
  unsigned end = smk_object_word(s->ram, 0x3c);
  if (!returned || s->failed || end != start + 16) return;
  smk_projected_collect(start, field, 0);
}

static void smk_map_racer_hook(CpuState *cpu, uint32_t pc) {
  if (!SmkGameplayActive() || cpu->D || cpu->emulation ||
      cpu->x_flag || cpu->m_flag || cpu->S > sizeof(s_graphics_tail.ram) - 3)
    return;
  unsigned script = smk_object_word(g_ram, cpu->S + 1);
  if (script < 0x8000 || script == 0xffff) return;
  const uint8_t *program = cart_getRomPtr(g_snes->cart, cpu->DB, script);
  if (!program || smk_object_word(program, 0) !=
      (pc == 0x80c0f5 ? 0xc0e2 : 0xc128)) return;
  unsigned object = cpu->X;
  if (object > sizeof(s_graphics_tail.ram) - 0x35) return;
  /* Fixed-size map icons clamp their left edge into native [0,224]. Recover
   * the same selected/animated icon at its true projected X minus32. The
   * native group still runs once, and only the detached picture replaces it. */
  int origin = (int16_t)smk_object_word(g_ram,
      object + (pc == 0x80c0f5 ? 0x2c : 0x32)) + 256 - 32;
  int clamped = (int16_t)cpu->A + 256;
  if (origin == clamped) return;
  unsigned start = smk_object_word(g_ram, 0x3c);
  int field = start >= 0x420;
  unsigned base = field ? 0x420 : 0x200;
  if (start < base + 28 * 4 || start >= base + 124 * 4) return;
  Interp816 in;
  smk_graphics_start(&in, cpu, (uint16_t)pc);
  in.a = (uint16_t)(origin - 256);
  SmkGraphicsTail *s = &s_graphics_tail;
  int complete = 0;
  for (unsigned steps = 0; steps < 256 && !s->failed; ++steps) {
    /* Stop before the native group's bookkeeping/next command, which may
     * run terrain services. The selected four tiles are complete here. */
    if (in.k != cpu->PB || in.waiting || in.stopped || in.pc < 0x8000) break;
    if (in.pc == 0xc1f8 && in.sp == cpu->S && in.x == start) {
      complete = 1; break;
    }
    interp816_runOpcode(&in);
  }
  if (complete && !s->failed) smk_projected_collect(start, field, 1);
}

static void smk_projected_begin(void) {
  s_projected_count[0] = s_projected_count[1] = 0;
  memset(s_projected, 0, sizeof(s_projected));
}
static void smk_projected_register(void) {
  static int registered;
  if (registered) return;
  registered = 1;
  interp_bridge_add_pre_opcode_hook(0x80c897, smk_projected_hook);
  interp_bridge_add_pre_opcode_hook(0x80c9aa, smk_projected_hook);
  interp_bridge_add_pre_opcode_hook(0x80c9d4, smk_projected_hook);
  interp_bridge_add_pre_opcode_hook(0x80ca1f, smk_projected_hook);
  interp_bridge_add_pre_opcode_hook(0x80ed92, smk_projected_hook);
  interp_bridge_add_pre_opcode_hook(0x80edbc, smk_projected_hook);
  interp_bridge_add_pre_opcode_hook(0x80c0f5, smk_map_racer_hook);
  interp_bridge_add_pre_opcode_hook(0x80c13b, smk_map_racer_hook);
}

static void smk_projected_pixels(const Ppu *ppu, const SmkProjectedTile *t,
                                  uint16_t pixels[256]) {
  memset(pixels, 0, 256 * sizeof(*pixels));
  if ((t->size != 8 && t->size != 16) || t->slot > 127) return;
  const uint16_t *vram = PpuRenderVram(ppu);
  unsigned address = (t->tile & 0x100) ? PPU_objTileAdr2(ppu) : PPU_objTileAdr1(ppu);
  unsigned palette = 128 + ((t->tile >> 9) & 7) * 16;
  for (int y = 0; y < t->size; ++y) for (int x = 0; x < t->size; ++x) {
    unsigned sx = (t->tile & 0x4000) ? t->size - 1 - x : x;
    unsigned sy = (t->tile & 0x8000) ? t->size - 1 - y : y;
    unsigned tile = ((((t->tile & 255) >> 4) + sy / 8) << 4) |
        (((t->tile & 15) + sx / 8) & 15);
    unsigned a = (address + tile * 16 + (sy & 7)) & 0x7fff;
    uint32_t planes = vram[a] | (uint32_t)vram[(a + 8) & 0x7fff] << 16;
    unsigned bits = planes >> (7 - (sx & 7));
    unsigned color = (bits & 1) | ((bits >> 7) & 2) |
        ((bits >> 14) & 4) | ((bits >> 21) & 8);
    if (color) pixels[y * 16 + x] = ppu->cgram[palette + color] | 0x8000;
  }
}
