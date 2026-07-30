# Native Attract Soak Results

Clean-ROM qualification recorded on 2026-07-29:

- Frames per backend: `36000`
- SNESRecomp commit: `c0840b00b2a925bc4257eefabfbfa9a7ef118eaf`
- SuperMarioKartRecomp commit:
  `f65648920e7af7040d537d38bb5114deabac02fa`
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
dsp1_commands=00:16817,02:33389,04:81884,06:189803,0a:129,0c:872,28:6626,80:128
PASS frames=36000 backend=hle resume=00805c
master=12865248014 video_hash=42c504ead8d60ab4
dsp1_reads=4819096 dsp1_writes=2376994
aot_hits=2542589 interp_hits=182375 verified=1
logic_changes=35913 logic_frozen_max=47
audio_samples=19224008 audio_active_frames=35828
audio_underruns=0 audio_silent_max=87 audio_peak=22664
video_active_frames=34741 video_changes=33285
video_blank_max=87 video_frozen_max=128 strict=1
```

## LLE

```text
dsp1_commands=00:16873,02:33389,04:81816,06:189380,0a:129,0c:872,28:6630,80:128
PASS frames=36000 backend=lle resume=00805c
master=12865248004 video_hash=95b515a8b4e7f81f
dsp1_reads=4981624 dsp1_writes=2374001
aot_hits=2541978 interp_hits=182385 verified=1
logic_changes=35913 logic_frozen_max=47
audio_samples=19224008 audio_active_frames=35828
audio_underruns=0 audio_silent_max=87 audio_peak=22664
video_active_frames=34744 video_changes=33234
video_blank_max=87 video_frozen_max=128 strict=1
```

The paired validator passed. Per-command traffic differed by at most `0.33%`,
DSP-1 host writes by `0.13%`, and logic changes were identical. HLE models the
firmware's measured RQM delays; backend video phase can still differ slightly
because LLE executes the complete uPD7725 instruction stream.

The generated build uses `recomp/attract_profile.json`. Generated functions
yield at architectural basic-block boundaries when the host frame deadline is
reached. Analyzer-truncated call continuations remain LLE-only rather than
publishing a false non-returning ABI.

Both reports have `qualification_passed=true`, full attract coverage, no error
markers, zero audio underruns, sustained logic progress, and changing nonblank
video. The paired canonical-ROM release gate is satisfied.
