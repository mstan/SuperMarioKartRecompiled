# Native Attract Soak Results

Development evidence recorded on 2026-07-29:

- Frames per backend: `36000`
- SNESRecomp commit: `9b52008361ff95eeb3865887834dcec4bdc8c6c7`
- SuperMarioKartRecomp commit:
  `580207ea719b9cff4a7c0890815da17915e99ae9`
- Attract profile roots: `578`
- Generated variants: `1266` AOT, `262` LLE-only
- Diagnostic derivative SHA-256:
  `089bdde6cd398dfe8408109bff290faaa39983be240e22ad73a7e91cdcdb1576`
- LLE firmware SHA-256:
  `91e87d11e1c30d172556bed2211cce2efa94ba595f58c5d264809ef4d363a97b`

Both backends exited successfully with `strict=1` and exercised the same
complete command set:

```text
00,02,04,06,0a,0c,28,80
```

## HLE

```text
dsp1_commands=00:16875,02:33389,04:81806,06:188358,0a:129,0c:872,28:6570,80:128
DEVELOPMENT PASS frames=36000 backend=hle resume=00805c
master=12865248016 video_hash=1da362488ce75810
dsp1_reads=2550956 dsp1_writes=2366387
aot_hits=2549349 interp_hits=182245 verified=0
logic_changes=35911 logic_frozen_max=47
audio_samples=19224017 audio_active_frames=35828
audio_underruns=0 audio_silent_max=87 audio_peak=25398
video_active_frames=31622 video_changes=29664
video_blank_max=437 video_frozen_max=436 strict=1
```

## LLE

```text
dsp1_commands=00:16875,02:33389,04:81977,06:189443,0a:129,0c:872,28:6643,80:128
DEVELOPMENT PASS frames=36000 backend=lle resume=00805e
master=12865248018 video_hash=23cdda0047f92a9b
dsp1_reads=4964416 dsp1_writes=2375348
aot_hits=2536062 interp_hits=182210 verified=0
logic_changes=35913 logic_frozen_max=47
audio_samples=19224017 audio_active_frames=35820
audio_underruns=0 audio_silent_max=92 audio_peak=24785
video_active_frames=34229 video_changes=31231
video_blank_max=164 video_frozen_max=335 strict=1
```

The paired validator passed. Per-command traffic differed by at most `1.1%`,
DSP-1 host writes by `0.38%`, and logic changes by `0.006%`. Backend phase can
differ because HLE completes commands at the command boundary while LLE
executes uPD7725 instructions.

The generated build uses `recomp/attract_profile.json`. Generated functions
yield at architectural basic-block boundaries when the host frame deadline is
reached. Analyzer-truncated call continuations remain LLE-only rather than
publishing a false non-returning ABI.

These are development results from a patched derivative, not clean-ROM
qualification. The release gate remains false until both native backends pass
the same 36,000-frame contract with the canonical SMK SHA-256
`2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49`.
