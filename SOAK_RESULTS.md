# Native Attract Soak Results

Development evidence recorded on 2026-07-29:

- SNESRecomp commit: `9f97308`
- SuperMarioKartRecomp commit: `9513cf1`
- Frames per backend: `36000`
- Diagnostic derivative SHA-256:
  `089bdde6cd398dfe8408109bff290faaa39983be240e22ad73a7e91cdcdb1576`
- LLE firmware SHA-256:
  `91e87d11e1c30d172556bed2211cce2efa94ba595f58c5d264809ef4d363a97b`

Both backends exited successfully with `strict=1`. Their complete command
histograms were identical:

```text
00:16875,02:33389,04:81795,06:188362,0a:129,0c:872,28:6576,80:128
```

## HLE

```text
DEVELOPMENT PASS frames=36000 backend=hle resume=80805e
master=12865248004 video_hash=1783d26f3d1b0b6c
dsp1_reads=2550946 dsp1_writes=2366402
aot_hits=318838 interp_hits=149120 verified=0
logic_changes=35916 logic_frozen_max=46
audio_samples=19224445 audio_active_frames=35836
audio_underruns=0 audio_silent_max=86 audio_peak=24745
video_active_frames=33265 video_changes=30375
video_blank_max=471 video_frozen_max=470 strict=1
```

## LLE

```text
DEVELOPMENT PASS frames=36000 backend=lle resume=80805c
master=12865248008 video_hash=6d4b274b3e6d75cb
dsp1_reads=5634244 dsp1_writes=2366402
aot_hits=326577 interp_hits=149075 verified=0
logic_changes=35916 logic_frozen_max=46
audio_samples=19224449 audio_active_frames=35827
audio_underruns=0 audio_silent_max=86 audio_peak=23858
video_active_frames=32101 video_changes=30242
video_blank_max=486 video_frozen_max=485 strict=1
```

The matching command histogram and DSP-1 write count provide the LLE/HLE
coverage floor. Backend timing can differ because HLE completes commands at
the command boundary while LLE executes uPD7725 instructions.

These are development results from a patched derivative, not clean-ROM
qualification. The release gate remains false until both native backends pass
the same 36,000-frame contract with the canonical SMK SHA-256
`2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49`.
