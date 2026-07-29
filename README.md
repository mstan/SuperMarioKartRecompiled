# SuperMarioKartRecomp

ROM-free Super Mario Kart bring-up scaffold for SNESRecomp.

Target ROM:

- Title: Super Mario Kart
- Region/revision: `SNS-MK-USA`, `SNS-MK-0`
- Board: `SHVC-1K1X-10`
- Cartridge hardware: LoROM + 2 KiB SRAM + Nintendo DSP-1B / NEC uPD7725
- Expected SHA-256: `76d293e5a772eb2f326e173eac62ca323873b1f329f9b935a97ba86974e1fcd5`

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
under `firmware/`.

## Build

After regeneration creates `src/gen/*.c`:

```powershell
.\build.ps1
```

Generated C is derived from copyrighted ROM data and is ignored by git.

## LLE preflight

Build the finite, headless interpreter runner:

```powershell
.\tools\build_lle_ref.ps1
```

After staging the verified game ROM, run the DSP-1 logic/audio soak with either
supplied firmware layout:

```powershell
python .\tools\soak_lle.py --firmware E:\Downloads\dsp1.rom
```

The default is 36,000 frames. The report under `soak-results/lle/` requires a
clean process exit, exact requested frame count, continuous audio production,
nonzero DSP-1 instruction execution, and no fatal/off-rails markers. This is a
headless LLE gate; rendered-video and native-recomp attract coverage remain
separate gates after generated game code and a host executable exist.
