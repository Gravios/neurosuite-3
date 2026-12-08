/***************************************************************************
    medianfilter_core.h  --  the median filter's GPU work-item, as a plain
                             function (process_medianfilter_sycl.cpp)

    out[t] = x[t] - median(x[t - w .. t + w]) per channel, wrapped to int16,
    as process_medianfilter.cpp defines it.  One work-item filters one
    (channel, tile of MF_TILE frames), as the CUDA and Metal kernels do: it
    sorts the window centred on its first frame, then slides it one frame at
    a time.  Its sorted window is wLen = 2w + 1 shorts in a scratch buffer,
    element i at win[i * winStride] (winStride = the number of work-items, so
    neighbouring items touch neighbouring shorts).

    copyright  (C) 2026 neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#ifndef MEDIANFILTER_CORE_H
#define MEDIANFILTER_CORE_H

#define MF_TILE 512

// `data` holds the chunk with w frames of context on either side: frame t
// (-w <= t < nFrames + w) of channel c is data[(t + w) * nChannels + c].
// `out` holds frames 0 .. nFrames - 1, interleaved likewise.
inline void mfTile(int ch, long long tile, const short* data, short* out, long long nFrames,
                   int nChannels, int w, short* win, long long winStride)
{
    const long long t0 = tile * MF_TILE;
    if (ch >= nChannels || t0 >= nFrames) return;
    const long long t1 = (t0 + MF_TILE < nFrames) ? t0 + MF_TILE : nFrames;
    const int wLen = 2 * w + 1;
    const long long stride = nChannels;
#define MF_WIN(i) win[(long long)(i) * winStride]
    // Sorted window centred on t0: frames t0 - w .. t0 + w (insertion sort).
    for (int i = 0; i < wLen; ++i) {
        const short v = data[(t0 + i) * stride + ch];          // frame t0 - w + i
        int j = i - 1;
        while (j >= 0 && MF_WIN(j) > v) { MF_WIN(j + 1) = MF_WIN(j); --j; }
        MF_WIN(j + 1) = v;
    }
    for (long long t = t0; t < t1; ++t) {
        if (t > t0) {
            // Slide: frame t - w - 1 leaves, frame t + w enters.
            const short oldV = data[(t - 1) * stride + ch];
            const short newV = data[(t + 2LL * w) * stride + ch];
            if (newV != oldV) {
                int lo = 0, hi = wLen;                               // lower_bound(oldV)
                while (lo < hi) {
                    const int mid = (lo + hi) / 2;
                    if (MF_WIN(mid) < oldV) lo = mid + 1; else hi = mid;
                }
                int idx = lo;
                if (newV > oldV) {
                    while (idx + 1 < wLen && MF_WIN(idx + 1) < newV) { MF_WIN(idx) = MF_WIN(idx + 1); ++idx; }
                } else {
                    while (idx > 0 && MF_WIN(idx - 1) > newV) { MF_WIN(idx) = MF_WIN(idx - 1); --idx; }
                }
                MF_WIN(idx) = newV;
            }
        }
        const int x = data[(t + w) * stride + ch];
        // Wrap into int16 as the CPU's short assignment does.
        out[t * stride + ch] = (short)(unsigned short)((unsigned)(x - (int)MF_WIN(w)) & 0xFFFFu);
    }
#undef MF_WIN
}

#endif  // MEDIANFILTER_CORE_H
