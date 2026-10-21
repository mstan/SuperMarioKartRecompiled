#include "smk_snapshot_check.h"
#include "common_rtl.h"
#include "common_cpu_infra.h"
#include "cpu_state.h"
#include "smk_runtime.h"
#include "snapshot_identity.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Diagnostic only: exercise the public APIs against the initialized machine.
 * Snapshot bytes remain private output artifacts. No gameplay result is
 * synthesized; the deliberate WRAM changes are restored before returning. */
int SmkSnapshotCheck(const char *directory, const char *rejected_file) {
  const size_t capacity = 16u * 1024u * 1024u;
  uint8_t *original = malloc(capacity), *after = malloc(capacity);
  uint8_t *invalid = malloc(capacity);
  uint8_t *expected = malloc(capacity);
  char saved_path[4096], invalid_path[4096];
  int passed = 0;
  size_t size = 0;
  const char *stage = "allocate";
  if (!original || !after || !invalid || !expected) goto done;
  stage = "save_memory";
  size = RtlSaveSnapshotToMemory(original, capacity);
  if (!size || size < 8) goto done;
  uint8_t saved_byte = g_ram[0];
  CpuState saved_cpu = g_cpu;
  uint32_t saved_resume = SmkResumePc();
  stage = "memory_roundtrip";
  g_ram[0] ^= 0x5a;
  g_cpu.A ^= 0x1234;
  if (!RtlLoadSnapshotFromMemory(original, size) || g_ram[0] != saved_byte ||
      memcmp(&g_cpu, &saved_cpu, sizeof(g_cpu)) || SmkResumePc() != saved_resume)
    goto done;
  if (RtlSaveSnapshotToMemory(after, capacity) != size) goto done;
  /* on_state_loaded synchronizes derived host/device clock anchors. The
   * restored WRAM byte, CPU state and resume cursor are round-trip observables.
   * Use a fresh
   * serialization as the baseline for rejection-before-mutation checks. */
  memcpy(original, after, size);
  stage = "file_roundtrip";
  if (snprintf(saved_path, sizeof(saved_path), "%s/same-build.sav", directory)
      >= sizeof(saved_path)) goto done;
  if (!RtlSaveSnapshot(saved_path)) goto done;
  g_ram[0] ^= 0xa5;
  g_cpu.A ^= 0x5678;
  if (!RtlLoadSnapshot(saved_path) || g_ram[0] != saved_byte ||
      memcmp(&g_cpu, &saved_cpu, sizeof(g_cpu)) || SmkResumePc() != saved_resume)
    goto done;
  if (RtlSaveSnapshotToMemory(after, capacity) != size) goto done;
  memcpy(original, after, size);
  const uint32_t bad_magic[2] = {
    SNESRECOMP_DSP1_HLE ? 0x31504c53u : 0x31504853u, 0x52544c53u
  };
  for (unsigned i = 0; i < 2; ++i) {
    stage = i ? "legacy_rejection" : "other_build_rejection";
    memcpy(invalid, original, size);
    memcpy(invalid, &bad_magic[i], sizeof(uint32_t));
    g_ram[0] ^= 0x33;
    if (RtlSaveSnapshotToMemory(expected, capacity) != size) goto done;
    if (RtlLoadSnapshotFromMemory(invalid, size)) goto done;
    if (RtlSaveSnapshotToMemory(after, capacity) != size ||
        memcmp(expected, after, size)) goto done;
    if (snprintf(invalid_path, sizeof(invalid_path), "%s/%s.sav", directory,
                 i ? "legacy-invalid" : "other-build-invalid")
        >= sizeof(invalid_path)) goto done;
    FILE *file = fopen(invalid_path, "wb");
    if (!file) goto done;
    int written = fwrite(invalid, 1, size, file) == size;
    int closed = fclose(file) == 0;
    if (!written || !closed || RtlLoadSnapshot(invalid_path)) goto done;
    if (RtlSaveSnapshotToMemory(after, capacity) != size ||
        memcmp(expected, after, size)) goto done;
    if (!RtlLoadSnapshotFromMemory(original, size)) goto done;
    if (RtlSaveSnapshotToMemory(original, capacity) != size) goto done;
  }
  if (rejected_file) {
    stage = "external_file_validation";
    FILE *file = fopen(rejected_file, "rb");
    if (!file) goto done;
    int valid = fseek(file, 0, SEEK_END) == 0;
    long external_size = valid ? ftell(file) : -1;
    valid = valid && external_size >= 8 && (size_t)external_size == size &&
            fseek(file, 0, SEEK_SET) == 0 &&
            fread(invalid, 1, size, file) == size;
    int closed = fclose(file) == 0;
    uint32_t header[2], own_header[2];
    if (!valid || !closed) goto done;
    memcpy(header, invalid, sizeof(header));
    memcpy(own_header, original, sizeof(own_header));
    if (header[0] != bad_magic[0] ||
        header[1] != own_header[1]) goto done;
    stage = "external_rejection";
    g_ram[0] ^= 0xcc;
    if (RtlSaveSnapshotToMemory(expected, capacity) != size) goto done;
    if (RtlLoadSnapshotFromMemory(invalid, size)) goto done;
    if (RtlSaveSnapshotToMemory(after, capacity) != size ||
        memcmp(expected, after, size)) goto done;
    if (RtlLoadSnapshot(rejected_file)) goto done;
    if (RtlSaveSnapshotToMemory(after, capacity) != size ||
        memcmp(expected, after, size)) goto done;
    if (!RtlLoadSnapshotFromMemory(original, size)) goto done;
  }
  passed = 1;
done:
  if (!passed && original && after && invalid) {
    /* Restore the initial test snapshot after a failed assertion when valid. */
    if (size >= 8 && size <= capacity)
      (void)RtlLoadSnapshotFromMemory(original, size);
  }
  printf("SMK_SNAPSHOT_CHECK {\"passed\":%s,\"build\":\"%s\","
         "\"stage\":\"%s\",\"external_rejection_checked\":%s}\n",
         passed ? "true" : "false", dsp1_build_implementation(), stage,
         passed && rejected_file ? "true" : "false");
  free(original); free(after); free(invalid); free(expected);
  return passed;
}
