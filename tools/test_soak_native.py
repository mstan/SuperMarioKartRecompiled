#!/usr/bin/env python3
"""Unit tests for the native SMK soak result contract."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import unittest


SCRIPT = Path(str(__file__).replace("\\", "/")).resolve().with_name("soak_native.py")
SPEC = importlib.util.spec_from_file_location("soak_native", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
SOAK_NATIVE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SOAK_NATIVE)
metric_failures = SOAK_NATIVE.metric_failures
parse_commands = SOAK_NATIVE.parse_commands
parse_result = SOAK_NATIVE.parse_result

COMMAND_LINE = (
    "smk_native: dsp1_commands="
    "00:16875,02:33389,04:81795,06:188362,0a:129,0c:872,28:6576,80:128"
)
PASS_LINE = (
    "smk_native: DEVELOPMENT PASS frames=36000 backend=hle resume=80805e "
    "master=12865248004 video_hash=1783d26f3d1b0b6c dsp1_reads=2550946 "
    "dsp1_writes=2366402 aot_hits=318838 interp_hits=149120 verified=0 "
    "logic_changes=35916 logic_frozen_max=46 audio_samples=19224445 "
    "audio_active_frames=35836 audio_underruns=0 audio_silent_max=86 "
    "audio_peak=24745 video_active_frames=33265 video_changes=30375 "
    "video_blank_max=471 video_frozen_max=470 strict=1"
)


class NativeSoakContractTest(unittest.TestCase):
    def test_complete_result_and_histogram_parse(self) -> None:
        parsed = parse_result(PASS_LINE)
        self.assertIsNotNone(parsed)
        assert parsed is not None
        label, backend, metrics = parsed
        commands = parse_commands(COMMAND_LINE)
        self.assertEqual(label, "DEVELOPMENT PASS")
        self.assertEqual(backend, "hle")
        self.assertEqual(metrics["resume"], 0x80805E)
        self.assertEqual(metrics["video_hash"], 0x1783D26F3D1B0B6C)
        self.assertEqual(commands, {
            0x00: 16875,
            0x02: 33389,
            0x04: 81795,
            0x06: 188362,
            0x0A: 129,
            0x0C: 872,
            0x28: 6576,
            0x80: 128,
        })
        assert commands is not None
        self.assertEqual(metric_failures(metrics, commands, 36000), [])

    def test_missing_metric_is_rejected(self) -> None:
        self.assertIsNone(parse_result(PASS_LINE.replace(" strict=1", "")))
        self.assertIsNone(parse_result("smk_native: PASS frames=36000 backend=hle"))

    def test_malformed_histogram_is_rejected(self) -> None:
        self.assertIsNone(parse_commands("smk_native: dsp1_commands=0a:nope"))
        self.assertIsNone(parse_commands("smk_native: dsp1_commands=100:1"))
        self.assertIsNone(parse_commands("smk_native: dsp1_commands=0a:0"))

    def test_full_attract_requires_exact_command_set(self) -> None:
        parsed = parse_result(PASS_LINE)
        commands = parse_commands(COMMAND_LINE)
        assert parsed is not None and commands is not None
        _, _, metrics = parsed
        del commands[0x0C]
        commands[0x08] = 1
        failures = metric_failures(metrics, commands, 36000)
        self.assertTrue(any("missing 0c" in failure for failure in failures))
        self.assertTrue(any("unexpected command(s) 08" in failure for failure in failures))

    def test_short_smoke_does_not_require_full_command_set(self) -> None:
        parsed = parse_result(PASS_LINE)
        assert parsed is not None
        _, _, metrics = parsed
        metrics["frames"] = 600
        metrics["audio_samples"] = 320000
        self.assertEqual(metric_failures(metrics, {0x00: 1}, 600), [])

    def test_strict_logic_audio_and_video_failures_are_rejected(self) -> None:
        parsed = parse_result(PASS_LINE)
        commands = parse_commands(COMMAND_LINE)
        assert parsed is not None and commands is not None
        _, _, metrics = parsed
        metrics["strict"] = 0
        metrics["audio_underruns"] = 1
        metrics["video_frozen_max"] = 1201
        failures = metric_failures(metrics, commands, 36000)
        self.assertTrue(any("strict gate" in failure for failure in failures))
        self.assertTrue(any("underrun" in failure for failure in failures))
        self.assertTrue(any("rendered output froze" in failure for failure in failures))


if __name__ == "__main__":
    unittest.main()
