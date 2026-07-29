#!/usr/bin/env python3
"""Unit tests for paired native SMK soak comparison."""

from __future__ import annotations

import copy
import importlib.util
from pathlib import Path
import unittest


SCRIPT = Path(str(__file__).replace("\\", "/")).resolve().with_name(
    "compare_native_soaks.py"
)
SPEC = importlib.util.spec_from_file_location("compare_native_soaks", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
COMPARE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(COMPARE)


def report(backend: str) -> dict[str, object]:
    return {
        "actual_backend": backend,
        "functional_passed": True,
        "full_attract_coverage": True,
        "qualification_passed": False,
        "rom_sha256": "diagnostic",
        "rom_verified": False,
        "commands": {
            "00": 16873,
            "02": 33389,
            "04": 81825,
            "06": 188357,
            "0a": 129,
            "0c": 872,
            "28": 6566,
            "80": 128,
        },
        "metrics": {
            "frames": 36000,
            "strict": 1,
            "dsp1_writes": 2366437,
            "logic_changes": 35911,
        },
    }


class NativeSoakComparisonTest(unittest.TestCase):
    def test_close_hle_and_lle_reports_pass(self) -> None:
        hle = report("hle")
        lle = report("lle")
        assert isinstance(lle["commands"], dict)
        assert isinstance(lle["metrics"], dict)
        lle["commands"]["04"] = 81760
        lle["commands"]["06"] = 188332
        lle["metrics"]["dsp1_writes"] = 2365940
        lle["metrics"]["logic_changes"] = 35913
        self.assertEqual(COMPARE.comparison_failures(hle, lle), [])

    def test_missing_or_unexpected_command_fails(self) -> None:
        hle = report("hle")
        lle = report("lle")
        assert isinstance(lle["commands"], dict)
        del lle["commands"]["0c"]
        lle["commands"]["08"] = 1
        failures = COMPARE.comparison_failures(hle, lle)
        self.assertTrue(any("command set" in failure for failure in failures))

    def test_large_command_drift_fails(self) -> None:
        hle = report("hle")
        lle = report("lle")
        assert isinstance(lle["commands"], dict)
        lle["commands"]["06"] = 180000
        failures = COMPARE.comparison_failures(hle, lle)
        self.assertTrue(any("command 06" in failure for failure in failures))

    def test_missing_metric_is_a_controlled_failure(self) -> None:
        hle = report("hle")
        lle = report("lle")
        assert isinstance(lle["metrics"], dict)
        del lle["metrics"]["dsp1_writes"]
        failures = COMPARE.comparison_failures(hle, lle)
        self.assertTrue(any("metrics are absent" in failure for failure in failures))

    def test_backend_and_rom_mismatch_fail(self) -> None:
        hle = report("hle")
        lle = copy.deepcopy(report("lle"))
        lle["actual_backend"] = "hle"
        lle["rom_sha256"] = "other"
        failures = COMPARE.comparison_failures(hle, lle)
        self.assertTrue(any("wrong backend" in failure for failure in failures))
        self.assertTrue(any("different ROM" in failure for failure in failures))


if __name__ == "__main__":
    unittest.main()
