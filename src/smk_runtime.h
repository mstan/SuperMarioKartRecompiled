#pragma once

#include <stddef.h>
#include <stdint.h>

#include "common_cpu_infra.h"
#include "smk_display.h"

const RtlGameInfo *SmkGameInfo(void);
void SmkBeginDrawing(uint8_t *pixels, size_t pitch);
void SmkConfigureWidescreen(int enabled, int extra_per_side);
int SmkGameplayActive(void);
SmkRacePresentation SmkRacePresentationState(void);
void SmkDrawPpuFrame(void);
/* Optional, host-only camera/HUD recomposition. The returned image lasts until
 * the next draw/compose call. It never replaces the authoritative SNES raster. */
const uint32_t *SmkComposePipPicture(int output_width, int output_height,
                                    int *width, int *height);
/* Exclude the guest's forced-blank split-screen separator from an inset. */
int SmkPipSurfaceCrop(int lower, SmkDisplayRect *crop);
const uint32_t *SmkPipSurfacePixels(void);
uint32_t SmkResumePc(void);
int SmkLastLleResult(void);
