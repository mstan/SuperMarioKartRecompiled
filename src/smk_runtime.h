#pragma once

#include <stddef.h>
#include <stdint.h>

#include "common_cpu_infra.h"

const RtlGameInfo *SmkGameInfo(void);
void SmkBeginDrawing(uint8_t *pixels, size_t pitch);
void SmkConfigureWidescreen(int enabled, int extra_per_side);
int SmkGameplayActive(void);
void SmkDrawPpuFrame(void);
uint32_t SmkResumePc(void);
int SmkLastLleResult(void);
