# SuperMarioKartRecomp

ROM-free Super Mario Kart bring-up scaffold for SNESRecomp.

Target ROM:

- Title: Super Mario Kart
- Region/revision: `SNS-MK-USA`, `SNS-MK-0`
- Board: `SHVC-1K1X-10`
- Cartridge hardware: LoROM + 2 KiB SRAM + Nintendo DSP-1 / DSP-1B
- Expected CRC32: `cd80db86`
- Expected MD5: `7f25ce5a283d902694c52fb1152fa61a`
- Expected SHA-1: `47e103d8398cf5b7cbb42b95df3a3c270691163b`
- Expected SHA-256: `2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49`

Initialize the pinned framework and launcher dependencies after cloning:

```powershell
git submodule update --init --recursive
```

## Regenerate

Stage a verified ROM as `smk.sfc` in this directory, then run:

```powershell
bash tools/regen.sh
```

Regeneration consumes the ROM-free 36,000-frame call-root profile at
`recomp/attract_profile.json` by default. It promotes observed callable entries
to AOT while retaining interpreter fallback for unproven or unsafe variants.
Set `SNESRECOMP_PROFILE_MANIFEST` to another manifest, or to an empty string to
disable profile roots.

DSP-1 firmware is not committed. The runner searches
`SNESRECOMP_DSP1_ROM`, `dsp1b.rom`, `dsp1.rom`, `dsp1.bin`, and the same names
under `firmware/` in the LLE build. Select the implementation at configure time
with `-DSNESRECOMP_DSP1_IMPL=LLE` or
`-DSNESRECOMP_DSP1_IMPL=HLE` (this title's default), using separate build
directories. The title explicitly keeps its established firmware-free HLE
behavior; the shared engine's default remains LLE. Adding a firmware file no
longer changes implementations: select LLE when configuring a reference build.
LLE requires
firmware; missing firmware fails the headless preflight. HLE ignores external
firmware and the firmware-free backend handles SMK's
firmware-verified command set (`00`, `02`, `04`, `06`, `08`, `0a`, `0c`,
`10`, `18`, `20`, `28`, and `80`) and stops loudly on any unverified command.

## Build

After regeneration creates `src/gen/*.c`:

```powershell
.\build.ps1
.\build\SuperMarioKartSNESRecomp.exe
.\build\SuperMarioKartSNESRecompHeadless.exe .\smk.sfc 600
```

The desktop build opens the shared recomp-ui launcher, verifies the selected
ROM, and exposes the preloaded Mods catalog. The viewport feature can preserve
the original stacked screen, automatically switch to two side-by-side gameplay
views, show only the driver view, or put the secondary screen in a small
top-left picture in picture. In picture in picture, press SNES X (keyboard S)
to cycle Map, Rear view, and Off once per press. Select keeps its native behavior.
Real two-player races keep both full-sized views; menus keep the full picture.
The Driver and Dual layouts keep the original pixel proportions throughout
each half-height surface, producing wider, shorter windows. Picture in picture
instead fills the current window with an adaptive primary camera and a smaller,
separately placed HUD. It retains every native camera row, adds ambient sky
above and continues the projected track and world sprites below. Objects that
the game rejects specifically at the original horizontal viewport are recovered
through their original graphics programs on a bounded private bus, then drawn
through the shared engine's extra-object compositor. Collision, native OAM and
device execution stay unchanged. The small deterministic picture records are
included in current-build snapshots, independent of local viewport settings.
The same continuation covers airborne course-object shadows. Map racer icons
use their true projected positions instead of the original edge clamps; their
final size comes from each camera field's completed OAM upload. Both changes
affect the private picture only. Terrain-effect selection remains native.
All eight standings move below the main timer, and the inset contains just its
world view. Sprites keep
their original pixel proportions. The main camera adapts on resize up to the
shared 96-column margin budget; beyond that it reduces vertical field. Extreme
windows requiring fewer than 112 or more than 512 logical rows safely return
to the proportional native view. Menus always return to one full-height view,
including after an attract race. Its secondary-surface option can keep the
second view attached or place it in a separate movable window. The independent
Expanded widescreen feature renders real additional PPU columns for 16:9 or
21:9; it does not stretch the native picture. Menus and the Original stacked
layout remain at their native 4:3 width. In one-player races the lower view
remains SMK's map/rear-view surface; press the SNES X button to switch between
them. In two-player races both independent cameras use the selected aspect
ratio.

The SDL desktop build accepts two game controllers. Arrow keys move player 1;
`Z`/`X` are B/A; `A`/`S` are Y/X; `Q`/`W` are L/R; `Enter` is Start; right
Shift is Select. `F6` cycles presentation modes at runtime, `P` pauses,
`F5`/`F9` save and load slot zero, `F11` toggles fullscreen, and Escape exits.
Set `SNESRECOMP_NO_LAUNCHER=1` to bypass recomp-ui for automated desktop runs.

The headless native host uses the exact generated/AOT dispatch table with
interpreter fallback for uncovered entries. It verifies the clean ROM hash,
drives NMI/IRQ and PPU/HDMA at finite frame boundaries, preserves its
continuation in savestates, and uses the DSP-1 implementation selected when
built. Benchmark JSON records both `dsp1.build_implementation` and the active
`dsp1.backend`. Set `SNESRECOMP_FRAME_DUMP` to write the final PPM. The default
is 256x224; set `SNESRECOMP_WIDESCREEN=1` for a 342x224 16:9 capture or
`SNESRECOMP_WIDESCREEN=21:9` for a 448x224 capture. Generated C is derived from
copyrighted ROM data and is ignored by git.

Deterministic input uses the same `start:duration:hex-mask` format as snesref:

```powershell
.\build\SuperMarioKartSNESRecompHeadless.exe .\smk.sfc 2801 `
    --input-file .\tools\smk-one-player-race.txt
```

Input masks use the low 12 bits for player one and the next 12 bits for player
two. The two-player race replay exercises both expanded gameplay cameras:

```powershell
$env:SNESRECOMP_WIDESCREEN = '1'
.\build\SuperMarioKartSNESRecompHeadless.exe .\smk.sfc 12000 `
    --input-file .\tools\smk-two-player-race.txt
```

For differential debugging, `SNESRECOMP_WRAM_TRACE_FILE` records low-WRAM
changes as JSONL, `SNESRECOMP_WRAM_DUMP` writes final full WRAM, and the
`SNESRECOMP_FRAME_DUMP_DIR`, `SNESRECOMP_FRAME_DUMP_FROM`,
`SNESRECOMP_FRAME_DUMP_TO`, and `SNESRECOMP_FRAME_DUMP_STEP` variables select
raw 256x224 BGRX frame captures.

`SNESRECOMP_WAV` records the exact stereo 16-bit, 32,040 Hz stream consumed by
the headless frontend, including startup silence. Compare deterministic native
captures with:

```powershell
py -3 .\tools\compare_audio_waveforms.py native-hle.wav native-lle.wav `
  --json audio-comparison.json
```

Captured native frames can be compared with matching snesref raw frame dumps.
The comparator searches a small reference-frame neighborhood to accommodate
known frontend phase differences and can write a labeled contact sheet:

```powershell
py -3 .\tools\compare_video_frames.py hle-frames lle-frames snesref-frames `
  --frames 2800 3000 3200 3400 3500 `
  --json video-comparison.json --contact-sheet video-contact.png
```

`SNESRECOMP_ALLOW_UNVERIFIED_ROM=1` exists only for private diagnostics against
a derivative generated from that same image. Such a run always reports
`verified=0` and cannot satisfy the clean-ROM gate.

## DSP-1 preflight

Build the finite, headless interpreter runner:

```powershell
.\tools\build_lle_ref.ps1 -Dsp1Impl LLE
.\tools\build_lle_ref.ps1 -Dsp1Impl HLE
```

After staging the verified game ROM, run the firmware-free DSP-1 soak:

```powershell
py -3 .\tools\soak_hle.py `
  --runner .\snesrecomp\build\cosim-dsp1-ref-hle\smw_cosim_ref.exe
```

Run the LLE floor with either supplied firmware layout:

```powershell
py -3 .\tools\soak_lle.py --firmware .\dsp1.rom `
  --runner .\snesrecomp\build\cosim-dsp1-ref-lle\smw_cosim_ref.exe
```

The default is 36,000 frames. Reports under `soak-results/hle/` or
`soak-results/lle/` require a
clean process exit, exact requested frame count, sustained WRAM/CPU progress,
continuous non-silent audio without ring underruns, nonzero DSP-1 host traffic,
backend-specific execution checks, changing nonblank rendered frames, and no
fatal/off-rails markers. A
representative rendered frame is written as `representative.ppm`.

The native headless executable reports the same WRAM, audio, and video progress
metrics. Those thresholds are enforced for the canonical ROM; an explicitly
enabled derivative is labeled `DEVELOPMENT PASS` and can never qualify.

Run the complete native attract soak against each DSP-1 backend:

```powershell
py -3 .\tools\soak_native.py --backend hle `
  --runner .\build-hle\SuperMarioKartSNESRecompHeadless.exe
py -3 .\tools\soak_native.py --backend lle `
  --runner .\build-lle\SuperMarioKartSNESRecompHeadless.exe `
  --firmware .\dsp1.rom
```

The validator independently checks the native strict metrics and requires the
complete 36,000-frame command set. It writes logs, the final frame, and a JSON
report under `soak-results/native-hle/` or `soak-results/native-lle/`.

Compare the two completed reports:

```powershell
py -3 .\tools\compare_native_soaks.py `
  .\soak-results\native-hle\report.json `
  .\soak-results\native-lle\report.json `
  --out .\soak-results\native-pair.json
```

The paired gate requires the same ROM, the complete command set on both
backends, close command and DSP host traffic, and matching logic progress.

For diagnostics only, `--allow-unverified-rom` permits a patched derivative to
exercise the runtime while keeping `qualification_passed` false. It never
substitutes for the exact clean-ROM hash required by the normal gate.
Deterministic controller pulses use `--input START:DURATION:HEXMASK`; the mask
is the runner's 12-bit pad layout (`0001` B, `0008` Start, `0100` A).
`representative.ppm` captures the brightest active frame and `final.ppm`
captures the exact final frame.

Run the soak contract tests without ROM data:

```powershell
$env:PYTHONDONTWRITEBYTECODE = '1'
py -3 -m unittest discover -s tools -p 'test_*.py' -v
```

Canonical-ROM HLE and LLE soaks pass the full observed 36,000-frame attract
command set, including later command `0c` traffic. The qualifying metrics are
recorded in [SOAK_RESULTS.md](SOAK_RESULTS.md).

## License

For this project's code covered by the [PolyForm Noncommercial License](LICENSE),
[PERMISSIONS.md](PERMISSIONS.md) grants standing permission for voluntary
donations, sponsorships, and advertising revenue, including support for broader
development initiatives. Payment must not buy access to the software, games
built with it, or their updates, features, or game content, including early access.

Matthew Stanley has authority from the relevant copyright holders to grant
these permissions for the project's PolyForm-covered code. Third-party
components and code explicitly licensed under other terms retain those terms.

PolyForm Noncommercial 1.0.0. See `LICENSE`. Code in this repo is original;
vendored dependencies under `third_party/` retain their own licenses.

The game ROM and any data extracted from it are **not** in this repo and are
not licensed for redistribution.
