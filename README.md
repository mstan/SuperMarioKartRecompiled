# SuperMarioKartRecomp

ROM-free Super Mario Kart bring-up scaffold for SNESRecomp.

Target ROM:

- Title: Super Mario Kart
- Region/revision: `SNS-MK-USA`, `SNS-MK-0`
- Board: `SHVC-1K1X-10`
- Cartridge hardware: LoROM + 2 KiB SRAM + Nintendo DSP-1B / NEC uPD7725
- Expected CRC32: `cd80db86`
- Expected MD5: `7f25ce5a283d902694c52fb1152fa61a`
- Expected SHA-1: `47e103d8398cf5b7cbb42b95df3a3c270691163b`
- Expected SHA-256: `2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49`

This project expects the DSP-1-enabled framework worktree at:

```text
F:\Projects\snesrecomp\_wt_smk_dsp1_snesrecomp
```

Game-side work is developed in:

```text
F:\Projects\snesrecomp\_wt_smk_game
```

## Regenerate

Stage a verified ROM as `smk.sfc` in this directory, then run:

```powershell
bash tools/regen.sh
```

DSP-1 firmware is not committed. The runner searches
`SNESRECOMP_DSP1_ROM`, `dsp1b.rom`, `dsp1.rom`, `dsp1.bin`, and the same names
under `firmware/`. A found image always selects the instruction-level LLE
backend. Without one, the firmware-free HLE backend handles SMK's
firmware-verified command set and stops loudly on any unverified command.

## Build

After regeneration creates `src/gen/*.c`:

```powershell
.\build.ps1
```

Generated C is derived from copyrighted ROM data and is ignored by git.

## DSP-1 preflight

Build the finite, headless interpreter runner:

```powershell
.\tools\build_lle_ref.ps1
```

After staging the verified game ROM, run the firmware-free DSP-1 soak:

```powershell
py -3 .\tools\soak_hle.py
```

Run the LLE floor with either supplied firmware layout:

```powershell
py -3 .\tools\soak_lle.py --firmware E:\Downloads\dsp1.rom
```

The default is 36,000 frames. Reports under `soak-results/hle/` or
`soak-results/lle/` require a
clean process exit, exact requested frame count, sustained WRAM/CPU progress,
continuous non-silent audio without ring underruns, nonzero DSP-1 host traffic,
backend-specific execution checks, changing nonblank rendered frames, and no
fatal/off-rails markers. A
representative rendered frame is written as `representative.ppm`.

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
py -3 .\tools\test_soak_lle.py
```

Native-recomp attract coverage remains a separate gate after generated game
code and a host executable exist.
