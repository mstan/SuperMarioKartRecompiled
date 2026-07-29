#!/usr/bin/env python3
"""Run a finite interpreter/DSP-1 preflight against a verified SMK image."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time


SMK_SHA256 = "76d293e5a772eb2f326e173eac62ca323873b1f329f9b935a97ba86974e1fcd5"
FIRMWARE_SHA256 = {
    "91e87d11e1c30d172556bed2211cce2efa94ba595f58c5d264809ef4d363a97b",
    "5f2e5ed06b362be023b978b5978813ecb9a07c76592454b45c2a1ed17a0de349",
}
PASS_RE = re.compile(
    r"ref: PASS frames=(\d+) master=(\d+) audio_samples=(\d+) dsp1_insns=(\d+)"
)
ERROR_MARKERS = (
    "opcode guard tripped",
    "dsp-1 firmware missing",
    "ran without firmware",
    "executed zero instructions",
    "ref fatal:",
    "[off-rails",
    "assertion failed",
)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def timeout_output(value: str | bytes | None) -> str:
    if isinstance(value, bytes):
        return value.decode("utf-8", errors="replace")
    return value or ""


def parse_args() -> argparse.Namespace:
    root = Path(__file__).resolve().parents[1]
    core = Path(r"F:\Projects\snesrecomp\_wt_smk_dsp1_snesrecomp")
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom", type=Path, default=root / "smk.sfc")
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument(
        "--runner",
        type=Path,
        default=core / "build" / "cosim-dsp1-ref" / "smw_cosim_ref.exe",
    )
    parser.add_argument("--frames", type=int, default=36000)
    parser.add_argument("--timeout", type=int, default=1800)
    parser.add_argument("--out", type=Path, default=root / "soak-results" / "lle")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    for path, label in (
        (args.rom, "SMK ROM"),
        (args.firmware, "DSP-1 firmware"),
        (args.runner, "headless runner"),
    ):
        if not path.is_file():
            print(f"soak_lle: {label} not found: {path}", file=sys.stderr)
            return 2
    if args.frames <= 0:
        print("soak_lle: --frames must be positive", file=sys.stderr)
        return 2

    rom_hash = sha256(args.rom)
    firmware_hash = sha256(args.firmware)
    if rom_hash != SMK_SHA256:
        print(
            f"soak_lle: SMK SHA-256 mismatch\n"
            f"  expected: {SMK_SHA256}\n  actual:   {rom_hash}",
            file=sys.stderr,
        )
        return 2
    if args.firmware.stat().st_size != 8192 or firmware_hash not in FIRMWARE_SHA256:
        print(
            "soak_lle: firmware is not either supplied 8192-byte DSP-1 image",
            file=sys.stderr,
        )
        return 2

    args.out.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    environment["SNESRECOMP_DSP1_ROM"] = str(args.firmware.resolve())
    command = [
        str(args.runner.resolve()),
        str(args.rom.resolve()),
        "--frames",
        str(args.frames),
    ]
    started = time.monotonic()
    try:
        result = subprocess.run(
            command,
            cwd=args.out,
            env=environment,
            text=True,
            encoding="utf-8",
            errors="replace",
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=args.timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        (args.out / "stdout.log").write_text(
            timeout_output(exc.stdout), encoding="utf-8"
        )
        (args.out / "stderr.log").write_text(
            timeout_output(exc.stderr), encoding="utf-8"
        )
        print(f"soak_lle: timed out after {args.timeout}s", file=sys.stderr)
        return 1

    elapsed = time.monotonic() - started
    (args.out / "stdout.log").write_text(result.stdout, encoding="utf-8")
    (args.out / "stderr.log").write_text(result.stderr, encoding="utf-8")
    combined = f"{result.stdout}\n{result.stderr}"
    lowered = combined.lower()
    markers = [marker for marker in ERROR_MARKERS if marker in lowered]
    match = PASS_RE.search(combined)

    report: dict[str, object] = {
        "command": command,
        "elapsed_seconds": round(elapsed, 3),
        "exit_code": result.returncode,
        "rom_sha256": rom_hash,
        "firmware_sha256": firmware_hash,
        "error_markers": markers,
    }
    if match:
        frames, master, audio_samples, dsp1_insns = map(int, match.groups())
        report.update(
            frames=frames,
            master_cycles=master,
            audio_samples=audio_samples,
            dsp1_instructions=dsp1_insns,
        )
    else:
        frames = audio_samples = dsp1_insns = 0

    passed = (
        result.returncode == 0
        and not markers
        and match is not None
        and frames == args.frames
        and audio_samples >= frames * 500
        and dsp1_insns > 0
    )
    report["passed"] = passed
    (args.out / "report.json").write_text(
        json.dumps(report, indent=2) + "\n", encoding="utf-8"
    )
    if not passed:
        print(f"soak_lle: FAIL; see {args.out / 'report.json'}", file=sys.stderr)
        return 1
    print(
        f"soak_lle: PASS frames={frames} audio_samples={audio_samples} "
        f"dsp1_insns={dsp1_insns} elapsed={elapsed:.1f}s"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
