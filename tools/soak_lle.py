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


SMK_SHA256 = "2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49"
FIRMWARE_SHA256 = {
    "91e87d11e1c30d172556bed2211cce2efa94ba595f58c5d264809ef4d363a97b",
    "5f2e5ed06b362be023b978b5978813ecb9a07c76592454b45c2a1ed17a0de349",
}
PASS_RE = re.compile(r"^ref: PASS (?P<fields>.+)$", re.MULTILINE)
BACKEND_RE = re.compile(
    r"^ref: dsp1_backend=(?P<backend>lle|hle)$", re.MULTILINE
)
REQUIRED_METRICS = {
    "frames",
    "master",
    "cpu_insns",
    "logic_changes",
    "logic_frozen_max",
    "audio_samples",
    "audio_active_frames",
    "audio_underruns",
    "audio_silent_max",
    "audio_peak",
    "video_active_frames",
    "video_changes",
    "video_blank_max",
    "video_frozen_max",
    "video_hash",
    "dsp1_insns",
    "dsp1_reads",
    "dsp1_writes",
}
ERROR_MARKERS = (
    "opcode guard tripped",
    "dsp-1 firmware missing",
    "ran without firmware",
    "executed zero instructions",
    "dsp-1 hle failed",
    "hle stopped on unsupported",
    "ref fatal:",
    "[off-rails",
    "assertion failed",
    "logic did not progress",
    "audio did not produce",
    "rendered video stayed",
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


def parse_pass_metrics(output: str) -> dict[str, int] | None:
    match = PASS_RE.search(output)
    if not match:
        return None
    metrics: dict[str, int] = {}
    for field in match.group("fields").split():
        if "=" not in field:
            continue
        key, value = field.split("=", 1)
        try:
            metrics[key] = int(value, 16 if key == "video_hash" else 10)
        except ValueError:
            return None
    if not REQUIRED_METRICS.issubset(metrics):
        return None
    return metrics


def parse_backend(output: str) -> str | None:
    match = BACKEND_RE.search(output)
    return match.group("backend") if match else None


def metric_failures(
    metrics: dict[str, int], requested_frames: int, backend: str = "lle"
) -> list[str]:
    failures: list[str] = []

    def require(condition: bool, message: str) -> None:
        if not condition:
            failures.append(message)

    frames = metrics["frames"]
    require(frames == requested_frames, "runner did not complete the requested frames")
    require(metrics["master"] > frames, "master clock did not advance")
    require(metrics["cpu_insns"] > frames, "CPU instruction count did not advance")
    require(
        metrics["logic_changes"] >= max(1, frames // 10),
        "WRAM logic state changed on fewer than 10% of frames",
    )
    require(
        metrics["logic_frozen_max"] <= 600,
        "WRAM logic state froze for more than 600 consecutive frames",
    )
    require(
        metrics["audio_samples"] >= frames * 500,
        "native audio production fell below 500 samples per frame",
    )
    require(
        metrics["audio_active_frames"] >= max(1, frames // 4),
        "non-silent audio occurred on fewer than 25% of frames",
    )
    require(metrics["audio_underruns"] == 0, "audio output ring underrun detected")
    require(metrics["audio_peak"] > 0, "audio output remained silent")
    require(
        metrics["audio_silent_max"] <= 1200,
        "audio remained silent for more than 1200 consecutive frames",
    )
    require(
        metrics["video_active_frames"] >= max(1, frames // 2),
        "rendered video was non-uniform on fewer than 50% of frames",
    )
    require(
        metrics["video_changes"] >= max(1, frames // 600),
        "rendered output did not change often enough for attract coverage",
    )
    require(
        metrics["video_blank_max"] <= 600,
        "rendered output stayed blank for more than 600 consecutive frames",
    )
    require(
        metrics["video_frozen_max"] <= 1200,
        "rendered output froze for more than 1200 consecutive frames",
    )
    if backend == "lle":
        require(
            metrics["dsp1_insns"] > 0,
            "DSP-1 firmware executed zero instructions",
        )
    else:
        require(
            metrics["dsp1_insns"] == 0,
            "firmware-free DSP-1 HLE unexpectedly executed firmware instructions",
        )
    require(metrics["dsp1_reads"] > 0, "game performed zero DSP-1 host reads")
    require(metrics["dsp1_writes"] > 0, "game performed zero DSP-1 host writes")
    return failures


def parse_args(default_backend: str = "lle") -> argparse.Namespace:
    root = Path(__file__).resolve().parents[1]
    core = Path(r"F:\Projects\snesrecomp\_wt_smk_dsp1_snesrecomp")
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom", type=Path, default=root / "smk.sfc")
    parser.add_argument("--firmware", type=Path)
    parser.add_argument(
        "--backend", choices=("lle", "hle"), default=default_backend
    )
    parser.add_argument(
        "--runner",
        type=Path,
        default=core / "build" / "cosim-dsp1-ref" / "smw_cosim_ref.exe",
    )
    parser.add_argument("--frames", type=int, default=36000)
    parser.add_argument("--timeout", type=int, default=1800)
    parser.add_argument("--out", type=Path)
    parser.add_argument(
        "--allow-unverified-rom",
        action="store_true",
        help="run a development derivative without qualifying it as the clean ROM",
    )
    parser.add_argument(
        "--input",
        action="append",
        default=[],
        metavar="START:DURATION:HEXMASK",
        help="apply a deterministic controller-1 pulse; may be repeated",
    )
    return parser.parse_args()


def main(default_backend: str = "lle") -> int:
    args = parse_args(default_backend)
    if args.out is None:
        args.out = (
            Path(__file__).resolve().parents[1] / "soak-results" / args.backend
        )
    paths = [(args.rom, "SMK ROM"), (args.runner, "headless runner")]
    if args.backend == "lle":
        if args.firmware is None:
            print("soak_dsp1: --firmware is required for LLE", file=sys.stderr)
            return 2
        paths.append((args.firmware, "DSP-1 firmware"))
    elif args.firmware is not None:
        print("soak_dsp1: --firmware cannot be used with HLE", file=sys.stderr)
        return 2
    for path, label in paths:
        if not path.is_file():
            print(f"soak_dsp1: {label} not found: {path}", file=sys.stderr)
            return 2
    if args.frames <= 0:
        print("soak_dsp1: --frames must be positive", file=sys.stderr)
        return 2

    rom_hash = sha256(args.rom)
    firmware_hash = sha256(args.firmware) if args.firmware else None
    rom_verified = rom_hash == SMK_SHA256
    if not rom_verified and not args.allow_unverified_rom:
        print(
            f"soak_dsp1: SMK SHA-256 mismatch\n"
            f"  expected: {SMK_SHA256}\n  actual:   {rom_hash}",
            file=sys.stderr,
        )
        return 2
    if not rom_verified:
        print(
            "soak_dsp1: WARNING: development run with an unverified ROM; "
            "this cannot qualify the clean-SMK gate",
            file=sys.stderr,
        )
    if args.firmware and (
        args.firmware.stat().st_size != 8192 or firmware_hash not in FIRMWARE_SHA256
    ):
        print(
            "soak_dsp1: firmware is not either supplied 8192-byte DSP-1 image",
            file=sys.stderr,
        )
        return 2

    args.out.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    if args.firmware:
        environment["SNESRECOMP_DSP1_ROM"] = str(args.firmware.resolve())
    else:
        environment.pop("SNESRECOMP_DSP1_ROM", None)
    frame_dump = (args.out / "representative.ppm").resolve()
    final_frame_dump = (args.out / "final.ppm").resolve()
    for dump in (frame_dump, final_frame_dump):
        dump.unlink(missing_ok=True)
    command = [
        str(args.runner.resolve()),
        str(args.rom.resolve()),
        "--frames",
        str(args.frames),
        "--frame-dump",
        str(frame_dump),
        "--final-frame-dump",
        str(final_frame_dump),
    ]
    for input_event in args.input:
        command.extend(("--input", input_event))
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
        print(f"soak_dsp1: timed out after {args.timeout}s", file=sys.stderr)
        return 1

    elapsed = time.monotonic() - started
    (args.out / "stdout.log").write_text(result.stdout, encoding="utf-8")
    (args.out / "stderr.log").write_text(result.stderr, encoding="utf-8")
    combined = f"{result.stdout}\n{result.stderr}"
    lowered = combined.lower()
    markers = [marker for marker in ERROR_MARKERS if marker in lowered]
    metrics = parse_pass_metrics(combined)
    actual_backend = parse_backend(combined)

    report: dict[str, object] = {
        "command": command,
        "elapsed_seconds": round(elapsed, 3),
        "exit_code": result.returncode,
        "rom_sha256": rom_hash,
        "rom_verified": rom_verified,
        "firmware_sha256": firmware_hash,
        "requested_backend": args.backend,
        "actual_backend": actual_backend,
        "error_markers": markers,
        "representative_frame": str(frame_dump),
        "final_frame": str(final_frame_dump),
    }
    failures: list[str] = []
    if result.returncode != 0:
        failures.append(f"runner exited with code {result.returncode}")
    if markers:
        failures.append("fatal marker(s) found in runner output")
    if actual_backend != args.backend:
        failures.append(
            f"runner used DSP-1 backend {actual_backend!r}, expected {args.backend!r}"
        )
    if metrics is None:
        failures.append("runner PASS metrics were absent or incomplete")
    else:
        report["metrics"] = metrics
        failures.extend(metric_failures(metrics, args.frames, args.backend))
    if not frame_dump.is_file() or frame_dump.stat().st_size <= 32:
        failures.append("representative rendered frame was not written")
    if not final_frame_dump.is_file() or final_frame_dump.stat().st_size <= 32:
        failures.append("final rendered frame was not written")

    functional_passed = not failures
    qualification_passed = functional_passed and rom_verified
    report["failures"] = failures
    report["functional_passed"] = functional_passed
    report["qualification_passed"] = qualification_passed
    report["passed"] = qualification_passed
    (args.out / "report.json").write_text(
        json.dumps(report, indent=2) + "\n", encoding="utf-8"
    )
    if not functional_passed:
        print(f"soak_dsp1: FAIL; see {args.out / 'report.json'}", file=sys.stderr)
        return 1
    if not rom_verified:
        assert metrics is not None
        print(
            f"soak_dsp1: DEVELOPMENT PASS backend={args.backend} "
            f"frames={metrics['frames']} "
            f"(clean-ROM qualification remains false)"
        )
        return 0
    assert metrics is not None
    print(
        f"soak_dsp1: PASS backend={args.backend} frames={metrics['frames']} "
        f"audio_samples={metrics['audio_samples']} "
        f"dsp1_insns={metrics['dsp1_insns']} elapsed={elapsed:.1f}s"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
