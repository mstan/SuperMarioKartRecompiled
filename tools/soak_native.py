#!/usr/bin/env python3
"""Run and validate the native SMK attract-mode soak."""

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
FULL_ATTRACT_FRAMES = 36000
FULL_ATTRACT_COMMANDS = {0x00, 0x02, 0x04, 0x06, 0x0A, 0x0C, 0x28, 0x80}
COMMANDS_RE = re.compile(r"^smk_native: dsp1_commands=(?P<commands>.*)$", re.MULTILINE)
RESULT_RE = re.compile(
    r"^smk_native: (?P<label>DEVELOPMENT PASS|PASS) (?P<fields>.+)$",
    re.MULTILINE,
)
REQUIRED_METRICS = {
    "frames",
    "resume",
    "master",
    "video_hash",
    "dsp1_reads",
    "dsp1_writes",
    "aot_hits",
    "interp_hits",
    "verified",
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
    "strict",
}
HEX_METRICS = {"resume", "video_hash"}
ERROR_MARKERS = (
    "fatal:",
    "runtime failure",
    "backend failed",
    "strict soak failed",
    "hle stopped",
    "unsupported",
    "slice cap hit",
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


def parse_commands(output: str) -> dict[int, int] | None:
    match = COMMANDS_RE.search(output)
    if not match:
        return None
    commands: dict[int, int] = {}
    fields = match.group("commands")
    if not fields:
        return commands
    for field in fields.split(","):
        try:
            command_text, count_text = field.split(":", 1)
            command = int(command_text, 16)
            count = int(count_text, 10)
        except ValueError:
            return None
        if command > 0xFF or count <= 0 or command in commands:
            return None
        commands[command] = count
    return commands


def parse_result(output: str) -> tuple[str, str, dict[str, int]] | None:
    match = RESULT_RE.search(output)
    if not match:
        return None
    backend: str | None = None
    metrics: dict[str, int] = {}
    for field in match.group("fields").split():
        if "=" not in field:
            continue
        key, value = field.split("=", 1)
        if key == "backend":
            backend = value
            continue
        try:
            metrics[key] = int(value, 16 if key in HEX_METRICS else 10)
        except ValueError:
            return None
    if backend not in {"hle", "lle"} or not REQUIRED_METRICS.issubset(metrics):
        return None
    return match.group("label"), backend, metrics


def metric_failures(
    metrics: dict[str, int],
    commands: dict[int, int],
    requested_frames: int,
) -> list[str]:
    failures: list[str] = []

    def require(condition: bool, message: str) -> None:
        if not condition:
            failures.append(message)

    frames = metrics["frames"]
    require(frames == requested_frames, "runner did not complete the requested frames")
    require(metrics["resume"] > 0, "native continuation PC was zero")
    require(metrics["master"] > frames, "master clock did not advance")
    require(metrics["video_hash"] > 0, "final video hash was zero")
    require(metrics["dsp1_reads"] > 0, "game performed zero DSP-1 host reads")
    require(metrics["dsp1_writes"] > 0, "game performed zero DSP-1 host writes")
    require(metrics["aot_hits"] > 0, "generated/AOT dispatch executed zero entries")
    require(metrics["strict"] == 1, "native strict gate did not pass")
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
    if requested_frames >= FULL_ATTRACT_FRAMES:
        actual_commands = set(commands)
        missing = FULL_ATTRACT_COMMANDS - actual_commands
        unexpected = actual_commands - FULL_ATTRACT_COMMANDS
        require(
            not missing,
            "full attract command set is missing "
            + ",".join(f"{command:02x}" for command in sorted(missing)),
        )
        require(
            not unexpected,
            "full attract run used unexpected command(s) "
            + ",".join(f"{command:02x}" for command in sorted(unexpected)),
        )
    return failures


def parse_args() -> argparse.Namespace:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom", type=Path, default=root / "smk.sfc")
    parser.add_argument(
        "--runner",
        type=Path,
        default=root / "build" / "SuperMarioKartSNESRecompHeadless.exe",
    )
    parser.add_argument("--backend", choices=("hle", "lle"), default="hle")
    parser.add_argument("--firmware", type=Path)
    parser.add_argument("--frames", type=int, default=FULL_ATTRACT_FRAMES)
    parser.add_argument("--timeout", type=int, default=1800)
    parser.add_argument("--out", type=Path)
    parser.add_argument(
        "--input",
        action="append",
        default=[],
        metavar="START:DURATION:HEXMASK",
    )
    parser.add_argument("--input-file", type=Path)
    parser.add_argument(
        "--allow-unverified-rom",
        action="store_true",
        help="run a development derivative without qualifying it as the clean ROM",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    root = Path(__file__).resolve().parents[1]
    if args.out is None:
        args.out = root / "soak-results" / f"native-{args.backend}"
    paths = [(args.rom, "SMK ROM"), (args.runner, "native runner")]
    if args.input_file is not None:
        paths.append((args.input_file, "input script"))
    if args.backend == "lle":
        if args.firmware is None:
            print("soak_native: --firmware is required for LLE", file=sys.stderr)
            return 2
        paths.append((args.firmware, "DSP-1 firmware"))
    elif args.firmware is not None:
        print("soak_native: --firmware cannot be used with HLE", file=sys.stderr)
        return 2
    for path, label in paths:
        if not path.is_file():
            print(f"soak_native: {label} not found: {path}", file=sys.stderr)
            return 2
    if args.frames <= 0:
        print("soak_native: --frames must be positive", file=sys.stderr)
        return 2

    rom_hash = sha256(args.rom)
    firmware_hash = sha256(args.firmware) if args.firmware else None
    rom_verified = rom_hash == SMK_SHA256
    if not rom_verified and not args.allow_unverified_rom:
        print(
            f"soak_native: SMK SHA-256 mismatch\n"
            f"  expected: {SMK_SHA256}\n  actual:   {rom_hash}",
            file=sys.stderr,
        )
        return 2
    if args.firmware and (
        args.firmware.stat().st_size != 8192 or firmware_hash not in FIRMWARE_SHA256
    ):
        print(
            "soak_native: firmware is not either supplied 8192-byte DSP-1 image",
            file=sys.stderr,
        )
        return 2

    args.out.mkdir(parents=True, exist_ok=True)
    frame_dump = (args.out / "final.ppm").resolve()
    frame_dump.unlink(missing_ok=True)
    environment = os.environ.copy()
    if args.firmware:
        environment["SNESRECOMP_DSP1_ROM"] = str(args.firmware.resolve())
    else:
        environment.pop("SNESRECOMP_DSP1_ROM", None)
    if rom_verified:
        environment.pop("SNESRECOMP_ALLOW_UNVERIFIED_ROM", None)
    else:
        environment["SNESRECOMP_ALLOW_UNVERIFIED_ROM"] = "1"
    environment["SNESRECOMP_FRAME_DUMP"] = str(frame_dump)
    command = [
        str(args.runner.resolve()),
        str(args.rom.resolve()),
        str(args.frames),
    ]
    for event in args.input:
        command.extend(("--input", event))
    if args.input_file is not None:
        command.extend(("--input-file", str(args.input_file.resolve())))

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
        print(f"soak_native: timed out after {args.timeout}s", file=sys.stderr)
        return 1

    elapsed = time.monotonic() - started
    (args.out / "stdout.log").write_text(result.stdout, encoding="utf-8")
    (args.out / "stderr.log").write_text(result.stderr, encoding="utf-8")
    combined = f"{result.stdout}\n{result.stderr}"
    lowered = combined.lower()
    markers = [marker for marker in ERROR_MARKERS if marker in lowered]
    commands = parse_commands(combined)
    parsed_result = parse_result(combined)

    report: dict[str, object] = {
        "command": command,
        "elapsed_seconds": round(elapsed, 3),
        "exit_code": result.returncode,
        "rom_sha256": rom_hash,
        "rom_verified": rom_verified,
        "firmware_sha256": firmware_hash,
        "requested_backend": args.backend,
        "requested_frames": args.frames,
        "error_markers": markers,
        "final_frame": str(frame_dump),
    }
    failures: list[str] = []
    if result.returncode != 0:
        failures.append(f"runner exited with code {result.returncode}")
    if markers:
        failures.append("fatal marker(s) found in runner output")
    if commands is None:
        failures.append("DSP-1 command histogram was absent or malformed")
    else:
        report["commands"] = {
            f"{command:02x}": count for command, count in sorted(commands.items())
        }
    if parsed_result is None:
        failures.append("native PASS metrics were absent or incomplete")
    else:
        label, actual_backend, metrics = parsed_result
        report["result_label"] = label
        report["actual_backend"] = actual_backend
        report["metrics"] = metrics
        if actual_backend != args.backend:
            failures.append(
                f"runner used DSP-1 backend {actual_backend!r}, "
                f"expected {args.backend!r}"
            )
        expected_verified = 1 if rom_verified else 0
        if metrics["verified"] != expected_verified:
            failures.append("runner ROM verification result disagrees with validator")
        expected_label = "PASS" if rom_verified else "DEVELOPMENT PASS"
        if label != expected_label:
            failures.append(
                f"runner reported {label!r}, expected {expected_label!r}"
            )
        if commands is not None:
            failures.extend(metric_failures(metrics, commands, args.frames))
    if not frame_dump.is_file() or frame_dump.stat().st_size <= 32:
        failures.append("final rendered frame was not written")

    full_attract_coverage = (
        args.frames >= FULL_ATTRACT_FRAMES
        and commands is not None
        and set(commands) == FULL_ATTRACT_COMMANDS
    )
    functional_passed = not failures
    qualification_passed = functional_passed and rom_verified and full_attract_coverage
    report["full_attract_coverage"] = full_attract_coverage
    report["failures"] = failures
    report["functional_passed"] = functional_passed
    report["qualification_passed"] = qualification_passed
    report["passed"] = qualification_passed
    (args.out / "report.json").write_text(
        json.dumps(report, indent=2) + "\n", encoding="utf-8"
    )

    if not functional_passed:
        print(f"soak_native: FAIL; see {args.out / 'report.json'}", file=sys.stderr)
        return 1
    assert parsed_result is not None
    _, _, metrics = parsed_result
    if qualification_passed:
        print(
            f"soak_native: PASS backend={args.backend} frames={metrics['frames']} "
            f"elapsed={elapsed:.1f}s"
        )
    elif rom_verified:
        print(
            f"soak_native: SMOKE PASS backend={args.backend} "
            f"frames={metrics['frames']} (full attract qualification remains false)"
        )
    else:
        print(
            f"soak_native: DEVELOPMENT PASS backend={args.backend} "
            f"frames={metrics['frames']} "
            f"(clean-ROM qualification remains false)"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
