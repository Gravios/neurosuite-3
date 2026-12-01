#include "templatematrixthread.h"
#include "threadhandoff.h"
#include "channelmask.h"
#include "templatematrixview.h"
#include "sortabletable.h"
#include "configuration.h"

#include <QApplication>
#include <QThreadPool>
#include <QMutexLocker>
#include <cmath>
#include <algorithm>

#ifdef _OPENMP
#include <omp.h>
#endif

// ---------------------------------------------------------------------------
// Shared .spk reader — see templatematrixthread.h.  int16 on disk, channel-major
// float out.  No 2-vs-4-byte branch: the toolchain's extractor writes int16.
// Reads through the epoch's snapshot — overlay first, pinned descriptor
// otherwise (epoch-snapshot step 7).
// ---------------------------------------------------------------------------
bool tmReadSpikeFloat(const Data::ClusteringSnapshot& snap, long fileIdx0, int nChan, int nSamp,
                      std::vector<int16_t>& rawScratch,
                      std::vector<float>& out)
{
    const size_t nPts = static_cast<size_t>(nChan) * static_cast<size_t>(nSamp);
    if (nPts == 0) return false;
    if (rawScratch.size() < nPts) rawScratch.resize(nPts);
    if (out.size() < nPts) out.resize(nPts);

    const qint64 off = static_cast<qint64>(fileIdx0)
                     * static_cast<qint64>(nPts)
                     * static_cast<qint64>(sizeof(int16_t));
    if (!snap.readSpk(rawScratch.data(),
                      static_cast<qint64>(nPts * sizeof(int16_t)), off))
        return false;

    for (int ch = 0; ch < nChan; ++ch)
        for (int sm = 0; sm < nSamp; ++sm)
            out[static_cast<size_t>(ch * nSamp + sm)] =
                static_cast<float>(
                    rawScratch[static_cast<size_t>(sm * nChan + ch)]);
    return true;
}

// ---------------------------------------------------------------------------
// Shared xcorr implementation (also used by PairXcorrThread).
// ---------------------------------------------------------------------------
float tmNormXcorr(const std::vector<float>& a,
                  const std::vector<float>& b,
                  int maxShift,
                  bool meanSubtract)
{
    const int N = static_cast<int>(a.size());
    if (N == 0) return 0.0f;

    float best = 0.0f;
    for (int lag = -maxShift; lag <= maxShift; ++lag) {
        // One pass over the overlapping window: dot product, both squared
        // norms, and (for Pearson) both plain sums so the per-window means can
        // be removed via the centring identity without a second pass.  Using
        // the full-length norms here (the old behaviour) penalised off-centre
        // lags, where the numerator sums over fewer terms.
        double sab = 0.0, saa = 0.0, sbb = 0.0, sa = 0.0, sb = 0.0;
        int cnt = 0;
        for (int i = 0; i < N; ++i) {
            int j = i + lag;
            if (j < 0 || j >= N) continue;
            const double ai = a[i], bj = b[j];
            sab += ai * bj; saa += ai * ai; sbb += bj * bj;
            sa  += ai;      sb  += bj;      ++cnt;
        }
        if (cnt == 0) continue;

        double xcorr = sab, normA = saa, normB = sbb;
        if (meanSubtract) {
            // Pearson: remove the overlap-window mean of each waveform via
            //   Σxy − (Σx)(Σy)/n,  Σx² − (Σx)²/n,  Σy² − (Σy)²/n.
            xcorr = sab - sa * sb / cnt;
            normA = saa - sa * sa / cnt;
            normB = sbb - sb * sb / cnt;
        }
        const double denom = std::sqrt(normA * normB);
        if (denom < 1e-12) continue;
        float val = static_cast<float>(std::abs(xcorr) / denom);
        if (val > best) best = val;
    }
    return best;
}

// ---------------------------------------------------------------------------
// Raw (non-normalised) peak cross-correlation: max over lags of |Σ a_i b_j|.
// No norm division — the value scales with waveform energy/amplitude, so two
// clusters with the same shape but different amplitude score differently
// (unlike cosine/Pearson, which are amplitude-invariant).  Unbounded; the
// matrix thread maps the resulting values onto [0,1] for display.
// ---------------------------------------------------------------------------
float tmRawXcorr(const std::vector<float>& a,
                 const std::vector<float>& b,
                 int maxShift)
{
    const int N = static_cast<int>(a.size());
    if (N == 0) return 0.0f;

    float best = 0.0f;
    for (int lag = -maxShift; lag <= maxShift; ++lag) {
        double sab = 0.0;
        for (int i = 0; i < N; ++i) {
            const int j = i + lag;
            if (j < 0 || j >= N) continue;
            sab += static_cast<double>(a[i]) * static_cast<double>(b[j]);
        }
        const float val = static_cast<float>(std::abs(sab));
        if (val > best) best = val;
    }
    return best;
}

// ---------------------------------------------------------------------------
float tmDisattenXcorr(const std::vector<float>& a,
                      const std::vector<float>& b,
                      const std::vector<float>& noiseA,
                      const std::vector<float>& noiseB,
                      int maxShift)
{
    const int N = static_cast<int>(a.size());
    if (N == 0) return 0.0f;

    float best = 0.0f;
    for (int lag = -maxShift; lag <= maxShift; ++lag) {
        double sab = 0.0, saa = 0.0, sbb = 0.0, na = 0.0, nb = 0.0;
        int cnt = 0;
        for (int i = 0; i < N; ++i) {
            const int j = i + lag;
            if (j < 0 || j >= N) continue;
            const double ai = a[i], bj = b[j];
            sab += ai * bj; saa += ai * ai; sbb += bj * bj;
            na  += noiseA[i]; nb += noiseB[j];        // noise energy of each mean
            ++cnt;
        }
        if (cnt == 0) continue;
        // Subtract the noise energy of the mean from each norm, but never below
        // 10% of the raw energy (a near-noise mean would otherwise blow up the
        // ratio); the final value is capped at 1.0 below for the colour map.
        const double normA = std::max(saa - na, 0.10 * saa);
        const double normB = std::max(sbb - nb, 0.10 * sbb);
        const double denom = std::sqrt(normA * normB);
        if (denom < 1e-12) continue;
        const float val = static_cast<float>(std::min(1.0, std::abs(sab) / denom));
        if (val > best) best = val;
    }
    return best;
}

// ---------------------------------------------------------------------------
float tmFastWinXcorr(const std::vector<float>& a,
                     const std::vector<float>& b,
                     int nChan, int nSamp, int peak,
                     int maxShift)
{
    if (nChan <= 0 || nSamp <= 0) return 0.0f;
    const int lo = std::max(0, peak - 8);
    const int hi = std::min(nSamp, peak + 8);
    const int win = hi - lo;
    if (win <= 1) return tmNormXcorr(a, b, maxShift, false);   // window degenerate: fall back

    // Extract the per-channel AP window into reduced channel-major vectors,
    // then reuse the cosine kernel (its global lag now spans only the windowed
    // concatenation, consistent with the full-template lag convention).
    std::vector<float> aw, bw;
    aw.reserve(static_cast<size_t>(nChan * win));
    bw.reserve(static_cast<size_t>(nChan * win));
    for (int ch = 0; ch < nChan; ++ch) {
        const int base = ch * nSamp;
        for (int s = lo; s < hi; ++s) { aw.push_back(a[base + s]); bw.push_back(b[base + s]); }
    }
    return tmNormXcorr(aw, bw, std::max(1, std::min(maxShift, win / 4)), false);
}

float tmProfileSim(const std::vector<float>& a,
                   const std::vector<float>& b,
                   int nSamp)
{
    // See the header for what the three components are and why zero-lag.
    if (nSamp < 6) return 0.0f;
    const int nChan = static_cast<int>(std::min(a.size(), b.size()))
                      / std::max(nSamp, 1);
    if (nChan < 2) return 0.0f;
    // Excursion-ratio floor: keeps a silent channel's log ratio finite and
    // near zero instead of amplifying baseline noise.  File units; ~1/6 of
    // the typical baseline noise SD on the reference session.
    const double eps = 30.0;

    std::vector<double> ampA(static_cast<size_t>(nChan)), ampB(static_cast<size_t>(nChan));
    std::vector<double> polA(static_cast<size_t>(nChan)), polB(static_cast<size_t>(nChan));
    double shapeSum = 0.0; int shapeCnt = 0;
    for (int c = 0; c < nChan; ++c) {
        const float* pa = &a[static_cast<size_t>(c) * nSamp];
        const float* pb = &b[static_cast<size_t>(c) * nSamp];
        double baseA = 0.0, baseB = 0.0;
        for (int s = 0; s < 4; ++s) { baseA += pa[s]; baseB += pb[s]; }
        baseA /= 4.0; baseB /= 4.0;
        double maxA = pa[0], minA = pa[0], maxB = pb[0], minB = pb[0];
        double mA = 0.0, mB = 0.0;
        for (int s = 0; s < nSamp; ++s) {
            const double va = pa[s], vb = pb[s];
            maxA = std::max(maxA, va); minA = std::min(minA, va); mA += va;
            maxB = std::max(maxB, vb); minB = std::min(minB, vb); mB += vb;
        }
        mA /= nSamp; mB /= nSamp;
        ampA[static_cast<size_t>(c)] = maxA - minA;
        ampB[static_cast<size_t>(c)] = maxB - minB;
        polA[static_cast<size_t>(c)] =
            std::log((std::max(maxA - baseA, 0.0) + eps) / (std::max(baseA - minA, 0.0) + eps));
        polB[static_cast<size_t>(c)] =
            std::log((std::max(maxB - baseB, 0.0) + eps) / (std::max(baseB - minB, 0.0) + eps));
        double dot = 0.0, na = 0.0, nb = 0.0;
        for (int s = 0; s < nSamp; ++s) {
            const double da = pa[s] - mA, db = pb[s] - mB;
            dot += da * db; na += da * da; nb += db * db;
        }
        if (na > 1e-9 && nb > 1e-9) {                 // both carry signal here
            shapeSum += dot / std::sqrt(na * nb);
            ++shapeCnt;
        }
    }

    double sum = 0.0; int cnt = 0;
    {   // 1. amplitude-profile cosine (raw, not centred: co-location itself)
        double dot = 0.0, na = 0.0, nb = 0.0;
        for (int c = 0; c < nChan; ++c) {
            dot += ampA[static_cast<size_t>(c)] * ampB[static_cast<size_t>(c)];
            na  += ampA[static_cast<size_t>(c)] * ampA[static_cast<size_t>(c)];
            nb  += ampB[static_cast<size_t>(c)] * ampB[static_cast<size_t>(c)];
        }
        if (na > 1e-9 && nb > 1e-9) { sum += dot / std::sqrt(na * nb); ++cnt; }
    }
    {   // 2. polarity-profile Pearson (centred: the SHAPE of the source/sink
        //    profile, not its overall sign, which is negative everywhere)
        double mA = 0.0, mB = 0.0;
        for (int c = 0; c < nChan; ++c) { mA += polA[static_cast<size_t>(c)]; mB += polB[static_cast<size_t>(c)]; }
        mA /= nChan; mB /= nChan;
        double dot = 0.0, na = 0.0, nb = 0.0;
        for (int c = 0; c < nChan; ++c) {
            const double da = polA[static_cast<size_t>(c)] - mA;
            const double db = polB[static_cast<size_t>(c)] - mB;
            dot += da * db; na += da * da; nb += db * db;
        }
        if (na > 1e-9 && nb > 1e-9) { sum += dot / std::sqrt(na * nb); ++cnt; }
    }
    if (shapeCnt > 0) { sum += shapeSum / shapeCnt; ++cnt; }   // 3. shape
    return (cnt > 0) ? static_cast<float>(sum / cnt) : 0.0f;
}

// ---------------------------------------------------------------------------
TemplateMatrixThread::TemplateMatrixThread(TemplateMatrixView& v, Data& d,
                                           const std::shared_ptr<KlustersJobToken>& viewToken,
                                           QList<int> sel, QList<int> clusterScope)
    : view(v), data(d), token(viewToken), snapshot(d.currentSnapshot()), scores(nullptr),
      selection(std::move(sel)),
      activeClusters(std::move(clusterScope))
{
    setAutoDelete(true);
    //The creation of the job launches the request, as the old thread's
    //constructor did with start().
    jobGeneration = token->generation.load(std::memory_order_acquire);
    token->active.fetch_add(1, std::memory_order_acq_rel);
    KlustersJobPool::start(this, KlustersJobPool::BatchPriority);   // full matrix compute
}

void TemplateMatrixThread::post(QEvent* event)
{
    // Fence against view destruction: ~TemplateMatrixView sets viewDead under
    // the same mutex, so while we hold it and viewDead is false the view is a
    // valid event receiver.  A refused event deletes itself — and with it the
    // matrix it owns.
    QMutexLocker lock(&token->postMutex);
    if (token->viewDead) {
        delete event;
        return;
    }
    threadhandoff::post(&view, event);
}

void TemplateMatrixThread::run()
{
    process();
    //Retire: this must be the last touch of any shared state (Data above
    //all).  The synchronous quiesce in stopRunningThreadsSync() and the
    //document-close pool drain treat active == 0 as "no job is inside a
    //Data call anymore".
    token->active.fetch_sub(1, std::memory_order_acq_rel);
}

void TemplateMatrixThread::process()
{
    auto postDone = [this]() {
        post(new TemplateMatrixEvent(*this));
    };

    if (cancelled()) { postDone(); return; }

    // ── 1. Cluster list ──────────────────────────────────────────────────
    {
        const QList<dataType> allIds = snapshot->clusterIds();
        if (!activeClusters.isEmpty()) {
            // Scoped: build the list DIRECTLY as [noise, children...] rather than
            // building every cluster and filtering after.  The matrix is sized from
            // this list, so what goes in it is the matrix -- a parent with 7
            // children gives 8x8.
            //
            // Noise is kept and artifact is not, matching the unscoped build below.
            // Noise earns its row: comparing a child against it is how spikes get
            // judged and moved back out, so it is a destination the curator uses.
            // Artifact has no waveform, so its row would be empty in every one of
            // these three views, which compare templates.
            //
            // Noise is included regardless of spike count so the shape does not
            // change under the user as the bin empties and fills; children still
            // need spikes, since a child with none has nothing to compare.
            for (dataType id : allIds)
                if (id == ClusterId::Noise) clusterList.append(static_cast<int>(id));
            for (int id : activeClusters)
                if (id > 1 && snapshot->nbOfSpikes(id) > 0) clusterList.append(id);
        } else {
            // Include noise cluster (id=1) so its spikes can be compared
            // and selectively moved back to real unit clusters.
            // Skip artifact cluster (id=0) — no meaningful waveform.
            // Reserved chunk clusters (the chunks a fiber-kit chunk run left unsorted)
            // are not units: they take no part in any matrix.  (The scoped list above
            // holds children; resolveMatrixScope already left out a reserved parent's.)
            for (dataType id : allIds)
                if (id >= 1 && !isReservedClusterId(id) && snapshot->nbOfSpikes(id) > 0)
                    clusterList.append(static_cast<int>(id));
        }
        std::sort(clusterList.begin(), clusterList.end());
    }


    const int nClusters = clusterList.size();
    if (nClusters < 2) { postDone(); return; }

    const int    nChan    = data.nbOfChannels();
    const int    nSamp    = data.nbSamplesPerWaveform();
    const int    nPts     = nChan * nSamp;
    const int    maxShift = std::max(1, nSamp / 4);
    const int    metric    = configuration().getTemplateXcorrMetric(); // 0=cos 1=pear 2=raw 3=disatten 4=fastAP
    const bool   needNoise = (metric == 3);                            // disattenuation needs a variance pass
    const int    peak       = data.peakSampleIndex();                  // 0-based AP-window centre (fast-AP metric)
    const QString spkPath = data.getSpkFileName();

    if (spkPath.isEmpty() || nPts <= 0) { postDone(); return; }

    // ── 2. Pre-fetch spike file indices (serial, mutex-safe) ─────────────
    allFileIdx.resize(static_cast<size_t>(nClusters));
    for (int ci = 0; ci < nClusters; ++ci) {
        if (cancelled()) { postDone(); return; }
        SortableTable posTable;
        if (!snapshot->spikePositions(clusterList[ci], posTable)) continue;
        const long nSpk = static_cast<long>(snapshot->nbOfSpikes(clusterList[ci]));
        allFileIdx[static_cast<size_t>(ci)].reserve(static_cast<size_t>(nSpk));
        for (long s = 0; s < nSpk; ++s)
            allFileIdx[static_cast<size_t>(ci)].push_back(
                static_cast<int>(posTable(1, s + 1)) - 1);
    }

    if (cancelled()) { postDone(); return; }

    // ── 3. Parallel waveform reading — one FILE* per cluster/thread ──────
    // Compute mean waveforms only.  Per-spike waveforms are NOT retained;
    // they are re-read on demand by PairXcorrThread when the user selects a cell.
    meanWav.assign(static_cast<size_t>(nClusters),
                   std::vector<float>(static_cast<size_t>(nPts), 0.0f));
    // Per-point noise energy of each MEAN (within-cluster sample variance / N),
    // filled only when the disattenuated metric needs it.  This is the job's
    // `noiseWav` MEMBER (not a local): it travels in the completion event so the
    // template strip can disattenuate against the same quantity.  Empty otherwise.
    if (needNoise)
        noiseWav.assign(static_cast<size_t>(nClusters),
                        std::vector<float>(static_cast<size_t>(nPts), 0.0f));

    const Data::ClusteringSnapshot& snap = *snapshot;   // this epoch's bytes (overlay + pinned descriptor)

#if defined(_MSC_VER) && !defined(__clang__)
// MSVC (OpenMP 2.0) rejects data members in data-sharing clauses (C3028).
// Without the clauses everything is shared: the members as before, and the
// const locals the other branch copies per thread, which are only read.
#pragma omp parallel for schedule(dynamic,1)
#else
#pragma omp parallel for schedule(dynamic,1) default(none) \
    shared(meanWav, noiseWav, allFileIdx, snap) \
    firstprivate(nClusters, nPts, nChan, nSamp, needNoise)
#endif
    for (int ci = 0; ci < nClusters; ++ci) {
        if (cancelled()) continue;

        const auto& fidx = allFileIdx[static_cast<size_t>(ci)];
        const long  nSpk = static_cast<long>(fidx.size());
        if (nSpk == 0) continue;

        std::vector<double>  acc(static_cast<size_t>(nPts), 0.0);
        std::vector<double>  accsq;
        if (needNoise) accsq.assign(static_cast<size_t>(nPts), 0.0);
        std::vector<int16_t> raw;
        std::vector<float>   sp;
        long valid = 0;

        for (long s = 0; s < nSpk; ++s) {
            if (cancelled()) break;
            if (!tmReadSpikeFloat(snap, fidx[static_cast<size_t>(s)],
                                  nChan, nSamp, raw, sp))
                continue;
            for (int p = 0; p < nPts; ++p) {
                const double v = sp[static_cast<size_t>(p)];
                acc[static_cast<size_t>(p)] += v;
                if (needNoise) accsq[static_cast<size_t>(p)] += v * v;
            }
            ++valid;
        }

        if (valid > 0)
            for (int p = 0; p < nPts; ++p) {
                const double mean = acc[static_cast<size_t>(p)] / valid;
                meanWav[static_cast<size_t>(ci)][static_cast<size_t>(p)] =
                    static_cast<float>(mean);
                if (needNoise) {
                    const double var = accsq[static_cast<size_t>(p)] / valid - mean * mean;
                    // noise energy of the sample MEAN = sample variance / N
                    noiseWav[static_cast<size_t>(ci)][static_cast<size_t>(p)] =
                        static_cast<float>(std::max(0.0, var) / valid);
                }
            }
    }

    if (cancelled()) { postDone(); return; }

    // ── 3b. Restrict the MATRIX to the selected channels ──────────────────
    // Into local copies, deliberately: meanWav is handed to PairXcorrThread by
    // the view together with Data::nbOfChannels(), so the member must keep every
    // channel or that spike scoring would read past a compacted template.  The
    // matrix below uses the compacted copies instead.  Compacted rather than
    // zeroed — see channelmask.h.
    const std::vector<std::vector<float>>* matMean  = &meanWav;
    const std::vector<std::vector<float>>* matNoise = &noiseWav;
    std::vector<std::vector<float>> maskedMean, maskedNoise;
    {
        std::vector<int> sel;
        sel.reserve(static_cast<size_t>(selection.size()));
        for (int c : selection) sel.push_back(c);
        const std::vector<int> keep = cmResolveMask(sel, nChan);
        if (!keep.empty()) {
            maskedMean.resize(meanWav.size());
            for (size_t k = 0; k < meanWav.size(); ++k)
                cmCompactChannels(meanWav[k], nChan, nSamp, keep, maskedMean[k]);
            maskedNoise.resize(noiseWav.size());
            for (size_t k = 0; k < noiseWav.size(); ++k)
                cmCompactChannels(noiseWav[k], nChan, nSamp, keep, maskedNoise[k]);
            matMean  = &maskedMean;
            matNoise = &maskedNoise;
        }
    }
    const std::vector<std::vector<float>>& mMean  = *matMean;
    const std::vector<std::vector<float>>& mNoise = *matNoise;

    // ── 4. Parallel pairwise mean xcorr matrix ────────────────────────────
    scores = new Array<double>();
    scores->setSize(nClusters, nClusters);
    for (int i = 1; i <= nClusters; ++i)
        for (int j = 1; j <= nClusters; ++j)
            (*scores)(i, j) = (i == j) ? 1.0 : 0.0;

    std::vector<std::pair<int,int>> pairs;
    pairs.reserve(static_cast<size_t>(nClusters * (nClusters-1) / 2));
    for (int ci = 0; ci < nClusters; ++ci)
        for (int cj = ci+1; cj < nClusters; ++cj)
            pairs.emplace_back(ci, cj);
    const int nPairs = static_cast<int>(pairs.size());
    const bool pearson  = (metric == 1);
    const bool raw      = (metric == 2);
    const bool disatten = (metric == 3);
    const bool fastap   = (metric == 4);
    const bool profile  = (metric == 5);

#if defined(_MSC_VER) && !defined(__clang__)
// MSVC (OpenMP 2.0) rejects data members in data-sharing clauses (C3028).
// Without the clauses everything is shared: the members as before, and the
// const locals the other branch copies per thread, which are only read.
#pragma omp parallel for schedule(dynamic,4)
#else
#pragma omp parallel for schedule(dynamic,4) default(none) \
    shared(mMean, mNoise, pairs, scores) \
    firstprivate(nPairs, maxShift, pearson, raw, disatten, fastap, profile, nChan, nSamp, peak)
#endif
    for (int pi = 0; pi < nPairs; ++pi) {
        if (cancelled()) continue;
        const int ci = pairs[static_cast<size_t>(pi)].first;
        const int cj = pairs[static_cast<size_t>(pi)].second;
        float s;
        if (raw)
            s = tmRawXcorr(mMean[static_cast<size_t>(ci)],
                           mMean[static_cast<size_t>(cj)], maxShift);
        else if (disatten)
            s = tmDisattenXcorr(mMean[static_cast<size_t>(ci)],
                                mMean[static_cast<size_t>(cj)],
                                mNoise[static_cast<size_t>(ci)],
                                mNoise[static_cast<size_t>(cj)], maxShift);
        else if (fastap)
            s = tmFastWinXcorr(mMean[static_cast<size_t>(ci)],
                               mMean[static_cast<size_t>(cj)],
                               nChan, nSamp, peak, maxShift);
        else if (profile)
            // Channel count derived inside from the vector size, so this is
            // correct under a channel mask (the compacted copies).
            s = tmProfileSim(mMean[static_cast<size_t>(ci)],
                             mMean[static_cast<size_t>(cj)], nSamp);
        else
            s = tmNormXcorr(mMean[static_cast<size_t>(ci)],
                            mMean[static_cast<size_t>(cj)], maxShift, pearson);
        (*scores)(ci+1, cj+1) = s;
        (*scores)(cj+1, ci+1) = s;
    }

    // Raw xcorr is unbounded and heavy-tailed: it scales with the product of the
    // two waveform energies, so across pairs it is ≈ log-normal.  Dividing by the
    // global max (the old scheme) is a pure rescale — it leaves the skew, so the
    // bulk collapses to the bottom of the colour ramp and pairs are
    // indistinguishable.  Instead normalise in LOG space: take ln(raw) of the
    // positive off-diagonal cells, and map it linearly onto [0,1] over
    // [median − 2σ, median + 2σ] with σ the robust 1.4826·MAD (a central
    // percentile band is the fallback when the MAD is ~0).  A log-normal
    // distribution then spreads symmetrically across the ramp (median pair → 0.5).
    // The ln-domain interval [lo,hi] is stored so the completion event can hand it
    // to the template strip, which maps its raw cells on the SAME scale.  Diagonal
    // stays 1.0.  Serial pass — the parallel fill is already done.
    if (raw && !cancelled()) {
        std::vector<double> ls;
        ls.reserve(static_cast<size_t>(nPairs));
        for (int pi = 0; pi < nPairs; ++pi) {
            const int ci = pairs[static_cast<size_t>(pi)].first;
            const int cj = pairs[static_cast<size_t>(pi)].second;
            const double v = (*scores)(ci+1, cj+1);
            if (v > 0.0) ls.push_back(std::log(v));
        }
        double lo = 0.0, hi = 0.0;
        if (!ls.empty()) {
            const size_t mid = ls.size() / 2;
            std::nth_element(ls.begin(), ls.begin() + mid, ls.end());
            const double med = ls[mid];
            std::vector<double> dev(ls.size());
            for (size_t i = 0; i < ls.size(); ++i) dev[i] = std::fabs(ls[i] - med);
            std::nth_element(dev.begin(), dev.begin() + mid, dev.end());
            const double sigma = 1.4826 * dev[mid];
            if (sigma > 1e-9) {
                lo = med - 2.0 * sigma;
                hi = med + 2.0 * sigma;
            } else {
                // Degenerate MAD (near-identical raws): a central percentile band,
                // which collapses to lo==hi (→ 0.5 everywhere) when truly flat.
                std::sort(ls.begin(), ls.end());
                const auto pct = [&](double p) {
                    const double idx = p * static_cast<double>(ls.size() - 1);
                    const size_t i = static_cast<size_t>(idx);
                    const double f = idx - static_cast<double>(i);
                    return (i + 1 < ls.size()) ? ls[i] * (1.0 - f) + ls[i+1] * f : ls[i];
                };
                lo = pct(0.02);
                hi = pct(0.98);
            }
        }
        rawLogLo = lo;
        rawLogHi = hi;
        for (int pi = 0; pi < nPairs; ++pi) {
            const int ci = pairs[static_cast<size_t>(pi)].first;
            const int cj = pairs[static_cast<size_t>(pi)].second;
            const double v = tmRawLogNorm((*scores)(ci+1, cj+1), lo, hi);
            (*scores)(ci+1, cj+1) = v;
            (*scores)(cj+1, ci+1) = v;
        }
    }

    postDone();
}
