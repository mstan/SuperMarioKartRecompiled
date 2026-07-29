#!/usr/bin/env python3
"""Compare qualification-length native SMK HLE and LLE soak reports."""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import sys


FULL_ATTRACT_FRAMES = 36000
EXPECTED_COMMANDS = {"00", "02", "04", "06", "0a", "0c", "28", "80"}
REQUIRED_PAIR_METRICS = {
    "frames",
    "strict",
    "dsp1_writes",
    "logic_changes",
}


def bounded_delta(
    left: int,
    right: int,
    *,
    relative_tolerance: float,
    absolute_tolerance: int,
) -> bool:
    limit = max(
        absolute_tolerance,
        math.ceil(max(abs(left), abs(right)) * relative_tolerance),
    )
    return abs(left - right) <= limit


def comparison_failures(
    hle: dict[str, object],
    lle: dict[str, object],
) -> list[str]:
    failures: list[str] = []

    def require(condition: bool, message: str) -> None:
        if not condition:
            failures.append(message)

    reports = (("hle", hle), ("lle", lle))
    for expected_backend, report in reports:
        metrics = report.get("metrics")
        commands = report.get("commands")
        require(
            report.get("actual_backend") == expected_backend,
            f"{expected_backend.upper()} report used the wrong backend",
        )
        require(
            report.get("functional_passed") is True,
            f"{expected_backend.upper()} functional soak did not pass",
        )
        require(
            report.get("full_attract_coverage") is True,
            f"{expected_backend.upper()} report lacks full attract coverage",
        )
        require(
            isinstance(metrics, dict)
            and REQUIRED_PAIR_METRICS.issubset(metrics)
            and metrics.get("frames") == FULL_ATTRACT_FRAMES
            and metrics.get("strict") == 1,
            f"{expected_backend.upper()} strict 36,000-frame metrics are absent",
        )
        require(
            isinstance(commands, dict) and set(commands) == EXPECTED_COMMANDS,
            f"{expected_backend.upper()} command set is incomplete or unexpected",
        )

    hle_metrics = hle.get("metrics")
    lle_metrics = lle.get("metrics")
    hle_commands = hle.get("commands")
    lle_commands = lle.get("commands")
    if not all(
        isinstance(item, dict)
        for item in (hle_metrics, lle_metrics, hle_commands, lle_commands)
    ):
        return failures
    assert isinstance(hle_metrics, dict)
    assert isinstance(lle_metrics, dict)
    assert isinstance(hle_commands, dict)
    assert isinstance(lle_commands, dict)
    if (
        not REQUIRED_PAIR_METRICS.issubset(hle_metrics)
        or not REQUIRED_PAIR_METRICS.issubset(lle_metrics)
        or not EXPECTED_COMMANDS.issubset(hle_commands)
        or not EXPECTED_COMMANDS.issubset(lle_commands)
    ):
        return failures

    require(
        hle.get("rom_sha256") == lle.get("rom_sha256"),
        "HLE and LLE reports used different ROM images",
    )
    require(
        hle.get("rom_verified") == lle.get("rom_verified"),
        "HLE and LLE ROM verification states differ",
    )
    for command in sorted(EXPECTED_COMMANDS):
        if command not in hle_commands or command not in lle_commands:
            continue
        require(
            bounded_delta(
                int(hle_commands[command]),
                int(lle_commands[command]),
                relative_tolerance=0.02,
                absolute_tolerance=2,
            ),
            f"DSP-1 command {command} traffic differs by more than 2%",
        )
    require(
        bounded_delta(
            int(hle_metrics["dsp1_writes"]),
            int(lle_metrics["dsp1_writes"]),
            relative_tolerance=0.01,
            absolute_tolerance=16,
        ),
        "DSP-1 host write traffic differs by more than 1%",
    )
    require(
        bounded_delta(
            int(hle_metrics["logic_changes"]),
            int(lle_metrics["logic_changes"]),
            relative_tolerance=0.01,
            absolute_tolerance=10,
        ),
        "HLE and LLE logic progress differs by more than 1%",
    )
    return failures


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("hle_report", type=Path)
    parser.add_argument("lle_report", type=Path)
    parser.add_argument("--out", type=Path)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        hle = json.loads(args.hle_report.read_text(encoding="utf-8"))
        lle = json.loads(args.lle_report.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        print(f"compare_native_soaks: unable to read report: {exc}", file=sys.stderr)
        return 2
    failures = comparison_failures(hle, lle)
    functional_passed = not failures
    qualification_passed = (
        functional_passed
        and hle.get("qualification_passed") is True
        and lle.get("qualification_passed") is True
    )
    comparison = {
        "hle_report": str(args.hle_report.resolve()),
        "lle_report": str(args.lle_report.resolve()),
        "rom_sha256": hle.get("rom_sha256"),
        "rom_verified": hle.get("rom_verified"),
        "failures": failures,
        "functional_passed": functional_passed,
        "qualification_passed": qualification_passed,
        "passed": qualification_passed,
    }
    if args.out is not None:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(
            json.dumps(comparison, indent=2) + "\n",
            encoding="utf-8",
        )
    if failures:
        print("compare_native_soaks: FAIL", file=sys.stderr)
        for failure in failures:
            print(f"  {failure}", file=sys.stderr)
        return 1
    if qualification_passed:
        print("compare_native_soaks: PASS")
    else:
        print(
            "compare_native_soaks: DEVELOPMENT PASS "
            "(clean-ROM qualification remains false)"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
