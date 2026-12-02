# `.rsf.<method>.N[.stage]` — the sub-sample part of each spike time (binary)

A [`.res`](res.md) holds each spike's time as a whole acquisition sample. A
realignment finds it more finely than that. The `.rsf` keeps the rest: one offset
per `.res` row, in samples, so the spike's time is

```
t[i] = res[i] + offset[i]          -0.5 <= offset[i] <= 0.5, later is positive
```

**Every waveform space is cut at `t[i]`.** The raw samples of the window, and the
sample before it that a temporal difference takes as its seed, are the natural
cubic spline through the recording's samples (with three samples of margin on
either side, `kSupersampleMargin`) at the fractional times, each rounded to int16.
The space's transform (stderiv, a spatial derivative) then runs on those samples
as on any window. An offset of 0 cuts exactly the recording's samples, so a
session without a `.rsf` is cut as before.

So the alignment is found once — in the raw records — and every other space is
cut from the same times, without losing the sub-sample part. On sirotaA-jg-000005
group 8 (the 40 largest clusters), rounding the aligned times to whole samples lost
about half of what the alignment gained in each spike's fit to its cluster's median.

**Naming.** Beside its `.res`, with the same name and `res` replaced by `rsf`:
`x.res.stderiv.8` → `x.rsf.stderiv.8`, `x.res.stderiv.8.U_h` → `x.rsf.stderiv.8.U_h`.
It follows the `.res` through every rename, copy and stage, and is rewritten
whenever the `.res` is. No `.rsf` (or one with another number of rows) means
every offset is 0.

**Readers / writers.** `neurofileio::readRsf` / `writeRsf` / `rsfPathForRes` /
`rsfOffsetsFor`; the cut is `spike_extract.hpp` (`SpikeWindowSpec::offsets`,
`supersample.hpp` `fractionalChannel`). fiber-kit: `neuro_io.read_rsf` /
`write_rsf` / `rsf_path_for_res` / `rsf_offsets_for` / `cut_fractional`.

## Layout

Little-endian:

```
Header (32 B)
  magic      4 B    'R' 'S' 'F' 0x01
  nSpikes    u64    rows of the .res
  group      u32    1-based spike group
  flags      u32    reserved (0)
  pad        12 B   zero
Body
  nSpikes × float32 offsets, samples, in .res order
```

`readRsf` rejects a bad magic or a newer version, a file whose size is not
exactly the header plus `nSpikes` floats, and an offset that is not finite or
lies beyond ±0.5. `writeRsf` refuses the same.

## Super-sampled spaces

A `_U<factor>` space keeps its own phase in ticks (its `.res.<token>_U<f>` and
the phase column of its `.fet`; [naming](naming.md)). The `.rsf` is the base
rate's: a `_U` space cut from a session with a `.rsf` is not yet cut at the
offset (it keeps its own phase).

## Reference files

`golden.rsf.1` (every field) and `rsf_cut_case.{fil,res,rsf,spk}` — a recording
from an integer formula, times with offsets, and the windows `extractSpikeWindows`
cuts there — are in both repositories (`contract.yaml`); fiber-kit's cut must give
the same bytes.
