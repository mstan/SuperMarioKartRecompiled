# DSP-1 build qualification

Current candidate selection is build-fixed: `SNESRECOMP_DSP1_IMPL=LLE|HLE`.
LLE remains the default until current correctness, gameplay and performance
gates pass. Existing firmware discovery is only an LLE input. The HLE binary
ignores firmware. Use separate build directories and verify benchmark JSON's
`dsp1.build_implementation` and `dsp1.backend` before comparing results.

The local canonical game and firmware match the hashes recorded in
[`SOAK_RESULTS.md`](../SOAK_RESULTS.md). Private ROMs, generated code,
snapshots, audio and frame captures remain uncommitted.

## Existing evidence and its scope

The July 2026 evidence passed 36,000-frame native attract soaks on both DSP-1
backends, full observed command set `00,02,04,06,0a,0c,28,80`, sustained logic
and video progress and zero audio underruns. This is historical attract
evidence, not current candidate qualification or race-completion evidence.

`tools/smk-one-player-race.txt` selects a one-player Mushroom Cup race and
advances its start sequence. Its final pulse is frame 2400. It contains no
driving controls and does not establish lap completion, results or the next
race. A full driving/transition route must be observed and recorded before
default-on promotion. `src/smk_runtime.c` reads WRAM `0x10c1` and `0x10f9` to
recognize racing presentation; those heuristics alone are not finish assertions.

## Snapshot integration gate

Create separate existing output directories, then invoke each freshly built
headless binary after a representative finite route with:

```text
<headless.exe> <smk.sfc> 3501 --input-file tools/smk-one-player-race.txt --snapshot-self-test-dir <output>
```

The diagnostic writes `same-build.sav` and explicitly invalid negative fixtures.
It exercises disk and memory save/load, deliberately alters CPU and WRAM state,
checks same-build restoration of CPU/WRAM/resume state, and requires opposite
and legacy headers to reject before changing a different live sentinel state.
It reports `SMK_SNAPSHOT_CHECK` and fails the process on an assertion failure.

After both builds have created their actual snapshots, repeat each check with
`--snapshot-reject <other-build-output>/same-build.sav`. The supplied external
file must be readable, have the opposite build magic, the same supported
version and full payload size. Both public loaders must reject it without
mutating live state. A missing file cannot satisfy this gate.

## Performance setup

Use native-width Release binaries with phase timing and diagnostic capture
variables disabled. Keep real guest/device/audio synthesis work enabled. Use
the same generated sources, compiler, ROM and replay on both arms. Warm both,
then run balanced pairs via the shared `tools/run_benchmark_pairs.py`:

```text
<python> <framework>/tools/run_benchmark_pairs.py --frames 6000 --pairs 5 --a-name LLE --a-exe <lle.exe> --a-rom <smk.sfc> --b-name HLE --b-exe <hle.exe> --b-rom <smk.sfc> --a-arg=--input-file --a-arg=<route> --b-arg=--input-file --b-arg=<route> --json-out <private-report.json>
```

The helper preserves each repeated argument as one argv element and records
commands. It does not pin CPUs or enforce a noise threshold; use fixed affinity
and an A/A control before interpreting small differences. Record executable
identity, compiler/cache selection, raw paired deltas and code size. A measured
win on this Windows host qualifies only this host scope.

## Candidate results (2026-10-06, Windows host)

Owning title issue: `beads-sity`; related framework work: `beads-qhnd`.
Framework candidate `6372ca3` is based on recorded main `88a9f7f`.
MinGW GCC 15.2.0 Release, native 256x224 presentation, phase timing off.

Current main requires a six-argument interpreter dispatch ABI, so older private
generated sources could not compile. Full regeneration used the current native
analyzer and the verified canonical profile, producing 587 roots, 1865 exact
variants, 1630 AOT-eligible and 235 LLE-only variants. Both arms used the same
isolated regenerated output. The legacy committed default profile is bound to
the already verified canonical ROM hash by `tools/regen.sh`; custom manifests
are not silently assigned that identity.

Both headless arms build. Desktop `sdl_main.c` compiles with each arm's actual
CMake flags; a full desktop link/run was not performed. The desktop host now
uses its existing fatal dialog for missing LLE firmware or failed HLE commands.
Title Python validators pass 17 tests; the shared benchmark helper passes 13.
The reference-build PowerShell script parses without errors and the regeneration
shell script passes syntax checking.

The current LLE 3501-frame race-start snapshot check passes. Both implementations
pass real driving/pause/give-up-to-RETRY/END progression through frame 5001, strict
logic/video checks, continuous active audio and zero audio underruns. The route
is `tools/smk-one-player-drive-pause.txt`: B acceleration from frame 2600 for
1800 frames, Start at 4400, Up to select give-up at 4501, B confirm at 4550.
It does **not** complete a lap/race or exercise a results/next-race transition.

Both public snapshot API pairs restore deliberately modified WRAM and CPU
registers and preserve the resume cursor. Wrong-build and legacy headers reject
without changing a different live sentinel state. Each build also rejects the
other build's actual saved file through disk and memory APIs; the external file
is checked for readability, matching current version and complete payload size.
Missing-firmware checks from a clean environment and empty build cwd fail LLE
early with exit 3 for both unset and invalid firmware paths, while HLE starts
successfully in those same conditions.

Visual equivalence is **unqualified**. Frame 3500 is pixel-identical. At frames
4000/4500/5000, 369/1495/1487 pixels differ respectively (0.64%/2.61%/2.59%).
Frame 4000's differences are entirely in the lower map; later checkpoints also
have differences in the top plane. The player reaches the same GIVE UP and
RETRY/END menus, with matching displayed timer `25'11`, while lower-map NPC
placements visibly differ. This does not establish internal AI-state divergence
or establish that the visible differences are acceptable.

The 40..70-second driving audio comparison has equal captured sample counts,
zero detected lag/drift, envelope correlation 0.9803 and spectral correlations
0.9430/0.9421. Stereo waveform correlations are 0.8562/0.8518 and normalized
RMSE 0.5363/0.5444. Waveforms differ; audibility was not judged.

Five order-balanced 5001-frame pairs, one warmup per arm, fixed logical CPU 2
(affinity mask 4), measured these HLE throughput deltas:

| Pair | Delta |
|---|---:|
| 1 | +13.4189% |
| 2 | +9.6344% |
| 3 | +6.0923% |
| 4 | +10.9536% |
| 5 | +15.2779% |

Median paired delta is +10.9536%; per-arm medians are 199.670 FPS LLE and
221.541 FPS HLE. The 9.1856-point spread and recorded foreign compiler overlap
make the precise performance effect inconclusive. Two-second observations
cover the tail of pair 2 and pairs 3..5; only the final pair had no foreign
compilers in all its observed samples. Earlier measured legs lack complete
per-leg coverage. No universal numerical SNES noise threshold is asserted.

LLE/HLE executable sizes are 7,431,229/7,429,121 bytes (-2108 bytes for HLE).
The private `build-lle/qualification-metadata.json` records full executable,
ROM, firmware, replay and generated-tree SHA-256 identities. The generated
tree identity is `aabdef3ab0cef112518acb49a9b483e583cd6977e0c38fd1b75e12f09e07b9f8`.

Private evidence locations under this title worktree:

- `build-lle/paired-performance/five-pairs.json`: all measured records and raw commands.
- `build-lle/paired-performance/process-{start,end}.json` and `process-observations.jsonl`.
- `build-lle/firmware-readiness-checks.json`: four missing-firmware cases.
- `build-{lle,hle}/route-audiovisual/`: checkpoint planes, WAVs and process results.
- `build-lle/route-audiovisual/audio-comparison.json`: measured waveform differences.
- `build-{lle,hle}/drive5001/final.png`: independently reviewable RETRY/END images.
- `build-lle/old-baseline3501/final.png`: older qualified LLE comparison. It shows
  the same race scene with a six-tick timer phase difference, not exact state parity.

**Disposition: keep HLE opt-in and LLE default.** Current builds and focused
state/readiness/progression checks pass, but accepted visual/audio behavior,
race completion coverage and a performance benefit outside host noise remain
unproven. No repeat benchmark or open-ended difference investigation was run.

## 2026-10-21 follow-up

Fresh LLE/HLE builds against framework `38dab07b1db3b78533907e948c75e792254e5509`
(PR #150 plus main `e92e19e`) pass the 5,001-frame route twice each. RAM, final
video and complete WAV captures match exactly between repeats within each
backend. Both produce 2,668,912 native audio samples with zero underruns.
Public disk/memory round trips pass, as does rejection of actual opposite-
backend snapshots in both directions. Real-firmware and protocol suites pass
all 6 LLE / 5 HLE tests. No commercial ROM is included in this evidence.

The headless target now omits desktop-only SDL trace/replay writers introduced
by newer engine sources. SMK explicitly defaults to HLE to retain its existing
firmware-free behavior; `-DSNESRECOMP_DSP1_IMPL=LLE` still builds the reference.
Removing the explicit backend cache setting selects HLE; rebuilding changes no
compiled objects. With no firmware present, HLE starts and LLE refuses with
exit 3. Adding firmware to an HLE build never changes its backend.

At frames 3500/4000/4500/5000 the backend pairs differ by
0/369/1495/1487 pixels. All differences are below row 111 in these 256x224
captures (map racers); the upper race view and pause/retry menus agree. This
corrects the earlier top/bottom attribution above for the same native frames.
The 40-70 second audio comparison has zero alignment lag/drift and spectral
correlation 0.943/0.942; it is not a listening test or proof of exact audio.

Lap completion, results/next-race progression and a clean-host performance
measurement remain unverified. Another compiler job was active during these
correctness runs, so no new speedup is claimed. Build-time selection does not
change the pre-existing DSP math; this is still a draft qualification.
