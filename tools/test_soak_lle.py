#!/usr/bin/env python3
"""Unit tests for the SMK LLE soak result contract."""

from __future__ import annotations

import unittest
import importlib.util
from pathlib import Path

SCRIPT = Path(str(__file__).replace("\\", "/")).resolve().with_name("soak_lle.py")
SPEC = importlib.util.spec_from_file_location("soak_lle", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
SOAK_LLE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SOAK_LLE)
metric_failures = SOAK_LLE.metric_failures
parse_backend = SOAK_LLE.parse_backend
parse_pass_metrics = SOAK_LLE.parse_pass_metrics

EXPECTED_SMK_SHA256 = (
    "2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49"
)

PASS_LINE = (
    "ref: PASS frames=3600 master=1286524800 cpu_insns=40000000 "
    "logic_changes=3200 logic_frozen_max=90 "
    "audio_samples=1922400 audio_active_frames=3100 audio_underruns=0 "
    "audio_silent_max=120 audio_peak=24000 "
    "video_active_frames=3500 video_changes=800 video_blank_max=30 "
    "video_frozen_max=240 video_hash=0123456789abcdef "
    "dsp1_insns=455000000 dsp1_reads=12000 dsp1_writes=8000"
)


class SoakContractTest(unittest.TestCase):
    def test_clean_rom_identity_is_canonical_usa_dump(self) -> None:
        self.assertEqual(SOAK_LLE.SMK_SHA256, EXPECTED_SMK_SHA256)

    def test_complete_pass_line_parses(self) -> None:
        metrics = parse_pass_metrics(PASS_LINE)
        self.assertIsNotNone(metrics)
        assert metrics is not None
        self.assertEqual(metrics["frames"], 3600)
        self.assertEqual(metrics["video_hash"], 0x0123456789ABCDEF)
        self.assertEqual(metric_failures(metrics, 3600), [])
        self.assertEqual(parse_backend("ref: dsp1_backend=lle\n" + PASS_LINE), "lle")

    def test_hle_requires_zero_firmware_instructions(self) -> None:
        metrics = parse_pass_metrics(PASS_LINE)
        assert metrics is not None
        metrics["dsp1_insns"] = 0
        self.assertEqual(metric_failures(metrics, 3600, "hle"), [])
        metrics["dsp1_insns"] = 1
        failures = metric_failures(metrics, 3600, "hle")
        self.assertTrue(
            any("unexpectedly executed" in failure for failure in failures)
        )

    def test_missing_metric_is_rejected(self) -> None:
        self.assertIsNone(parse_pass_metrics("ref: PASS frames=3600 master=1"))
        self.assertIsNone(
            parse_pass_metrics(PASS_LINE.replace(" dsp1_reads=12000", ""))
        )

    def test_sparse_audio_fails_continuity_gate(self) -> None:
        metrics = parse_pass_metrics(PASS_LINE)
        assert metrics is not None
        metrics["audio_active_frames"] = 46
        metrics["audio_silent_max"] = 3200
        failures = metric_failures(metrics, 3600)
        self.assertTrue(any("25%" in failure for failure in failures))
        self.assertTrue(any("1200" in failure for failure in failures))

    def test_logic_and_video_freezes_are_rejected(self) -> None:
        metrics = parse_pass_metrics(PASS_LINE)
        assert metrics is not None
        metrics["logic_frozen_max"] = 601
        metrics["video_frozen_max"] = 1201
        failures = metric_failures(metrics, 3600)
        self.assertTrue(any("WRAM" in failure for failure in failures))
        self.assertTrue(any("rendered output froze" in failure for failure in failures))


if __name__ == "__main__":
    unittest.main()
