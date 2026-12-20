# Super Mario Kart Recompiled

> [!WARNING]
> **Early preview — playtesters wanted**
>
> This game boots and appears to run well, but hasn’t been fully tested from start to finish.
>
> Build from source or [join RAID](https://discord.gg/Ad9BwSzctP) to request a playtest build.

Race with the track filling your window. Keep a small map in the corner, check behind your kart or give a second driver their own window.

| Starting grid | Widescreen race |
|:---:|:---:|
| ![Starting grid](docs/screenshots/starting-grid.png) | ![Widescreen race](docs/screenshots/race.png) |

| Automatic dual view | Original stacked view |
|:---:|:---:|
| ![Automatic dual view](docs/screenshots/dual.png) | ![Original stacked view](docs/screenshots/stacked.png) |

## Features

| Available | Feature | What it adds |
|:---:|---|---|
| ☑ | **Picture in picture** | Cycle through map, rear view and a clear track view. |
| ☑ | **Local two-player** | Keep both drivers together or detach the second view into another window. |
| ☑ | **Widescreen** | Fit the track to your screen or choose 16:9, 21:9 or 32:9. |

## Getting started

Build from source with your own game image. Use Git, Python 3.11 or later, CMake, Ninja and MinGW-w64 GCC/G++ on Windows. Install Rust with Cargo. Keep the checkout, build and cache on a non-system drive.

Clone with submodules, then replace the example paths with your own.

```sh
git clone --recurse-submodules https://github.com/mstan/SuperMarioKartRecompiled.git
cd SuperMarioKartRecompiled
python snesrecomp/tools/build_game.py --title . --rom "../smk.sfc" --build-dir ../build-smk --cache ../snes-cache --profile release
```

Open the built application, choose the same cartridge image in the launcher and select **Play**.

### Which ROM?

US Super Mario Kart (`.sfc`). Check the expected SHA-256 in [rom_identity.txt](rom_identity.txt).

## Controls

Set keyboard or controller bindings for each driver in the launcher. Steer with the D-pad, hold **B** to accelerate, press **A** to use an item and **L** or **R** to hop. In picture-in-picture mode, press **SNES X** to switch between the map, rear view and no inset.

## Reporting problems

[Open an issue](https://github.com/mstan/SuperMarioKartRecompiled/issues) with the commit you built, operating system, active mods and steps to reproduce the problem. Include where you were in the game, what you expected and what happened. Please leave game images and firmware out of attachments.

<details>
<summary>Build details and references</summary>

The [title configuration](title.json) targets **SuperMarioKartSNESRecomp**. See the [pinned build guide](https://github.com/mstan/snesrecomp/blob/8a77d899de1240e008fc7bc53a9e0bfbf98b727b/docs/TITLE_BUILD.md) for cache and packaging options.

</details>

## License

The [PolyForm Noncommercial License](LICENSE) covers this project’s code. [Additional permissions](PERMISSIONS.md) allow voluntary donations, sponsorships and advertising. Payment must never buy access to the software, games, updates, features, content or early access.

Third-party components retain their own licenses. Game images and game data belong to their respective rights holders and are excluded from the source distribution.

---

<p align="center">
  <sub><b>R.A.I.D. — Retro AI Development</b> · a Discord for AI-assisted retro reverse-engineering, decomp &amp; recomp</sub>
</p>

<p align="center">
  <a href="https://discord.gg/Ad9BwSzctP"><img src=".github/raid-discord.png" alt="Join the Retro AI Development (R.A.I.D.) Discord" width="200"></a>
</p>
