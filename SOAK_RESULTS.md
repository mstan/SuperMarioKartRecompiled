# Native Attract Soak Results

Clean-ROM qualification recorded on 2026-07-29:

- Frames per backend: `36000`
- SNESRecomp commit: `9b52008361ff95eeb3865887834dcec4bdc8c6c7`
- SuperMarioKartRecomp commit:
  `caa766e62a8574d7980801a8c84e6f0b2d2a9f97`
- Attract profile roots: `578`
- Generated variants: `1630` AOT, `245` LLE-only
- Canonical ROM SHA-256:
  `2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49`
- LLE firmware SHA-256:
  `91e87d11e1c30d172556bed2211cce2efa94ba595f58c5d264809ef4d363a97b`

Both backends exited successfully with `strict=1` and exercised the same
complete command set:

```text
00,02,04,06,0a,0c,28,80
```

## HLE

```text
dsp1_commands=00:16875,02:33389,04:81795,06:188380,0a:129,0c:872,28:6571,80:128
PASS frames=36000 backend=hle resume=00805c
master=12865248014 video_hash=99d8583f90336d5d
dsp1_reads=2551070 dsp1_writes=2366493
aot_hits=2487117 interp_hits=182415 verified=1
logic_changes=35913 logic_frozen_max=47
audio_samples=19224009 audio_active_frames=35836
audio_underruns=0 audio_silent_max=87 audio_peak=23800
video_active_frames=33052 video_changes=30200
video_blank_max=325 video_frozen_max=335 strict=1
```

## LLE

```text
dsp1_commands=00:16875,02:33389,04:81795,06:188362,0a:129,0c:872,28:6576,80:128
PASS frames=36000 backend=lle resume=00805e
master=12865248014 video_hash=42c504ead8d60ab4
dsp1_reads=4981616 dsp1_writes=2366402
aot_hits=2479094 interp_hits=182375 verified=1
logic_changes=35913 logic_frozen_max=47
audio_samples=19224009 audio_active_frames=35828
audio_underruns=0 audio_silent_max=87 audio_peak=22664
video_active_frames=34563 video_changes=31174
video_blank_max=156 video_frozen_max=335 strict=1
```

The paired validator passed. Per-command traffic differed by at most `0.08%`,
DSP-1 host writes by `0.004%`, and logic changes were identical. Backend video
phase can differ because HLE completes commands at the command boundary while
LLE executes uPD7725 instructions.

The generated build uses `recomp/attract_profile.json`. Generated functions
yield at architectural basic-block boundaries when the host frame deadline is
reached. Analyzer-truncated call continuations remain LLE-only rather than
publishing a false non-returning ABI.

Both reports have `qualification_passed=true`, full attract coverage, no error
markers, zero audio underruns, sustained logic progress, and changing nonblank
video. The paired canonical-ROM release gate is satisfied.
