// KK.h — C++17 modernised KlustaKwik clustering engine
// Additions over v1.7:
//   - Farthest-point seeding: InitCentresFarthestPoint / InitClassFromCentres
//   - Two-phase CEM:       CEMTwoPhase(timeMergeIter)
//   - Three-phase chunked: RunChunkedCEM(...)  — parallel over chunks via OpenMP
#pragma once
#include <unordered_set>
#include <atomic>
#include "Array.h"
#include "KlustaSave.h"
extern KlustaSave kSv;  // global in KlustaKwik.cpp
#include "KK_cuda.h"   // no-op when USE_CUDA not defined
#include "KK_sycl.h"   // no-op when USE_SYCL not defined
#include "KK_hip.h"    // no-op when USE_HIP  not defined
#include "KK_metal.h"  // no-op when USE_METAL not defined

// ---------------------------------------------------------------------------
// GPU dispatch macros — map backend-agnostic names to the active backend.
// KK.cpp uses gpu_upload_data / gpu_estep / etc. everywhere; the preprocessor
// selects the right prefix at compile time.  Adding a new backend only
// requires adding a new #elif block here and a new KK_<backend>.h/.cpp pair.
// ---------------------------------------------------------------------------
#if defined(USE_CUDA)
#  define gpu_upload_data    cuda_upload_data
#  define gpu_estep          cuda_estep
#  define gpu_mstep          cuda_mstep
#  define gpu_cstep          cuda_cstep
#  define gpu_deletion_loss  cuda_deletion_loss
#  define gpu_compute_score  cuda_compute_score
#  define gpu_download_logp  cuda_download_logp
#  define gpu_device_available() cuda_device_available()
#  define GPU_BACKEND_NAME   "CUDA"
#elif defined(USE_SYCL)
#  define gpu_upload_data    sycl_upload_data
#  define gpu_estep          sycl_estep
#  define gpu_mstep          sycl_mstep
#  define gpu_cstep          sycl_cstep
#  define gpu_deletion_loss  sycl_deletion_loss
#  define gpu_compute_score  sycl_compute_score
#  define gpu_download_logp  sycl_download_logp
#  define GPU_BACKEND_NAME   "SYCL"
#elif defined(USE_HIP)
#  define gpu_upload_data    hip_upload_data
#  define gpu_estep          hip_estep
#  define gpu_mstep          hip_mstep
#  define gpu_cstep          hip_cstep
#  define gpu_deletion_loss  hip_deletion_loss
#  define gpu_compute_score  hip_compute_score
#  define gpu_download_logp  hip_download_logp
#  define gpu_device_available() hip_device_available()
#  define GPU_BACKEND_NAME   "HIP"
#elif defined(USE_METAL)
#  define gpu_upload_data    metal_upload_data
#  define gpu_estep          metal_estep
#  define gpu_mstep          metal_mstep
#  define gpu_cstep          metal_cstep
#  define gpu_deletion_loss  metal_deletion_loss
#  define gpu_compute_score  metal_compute_score
#  define gpu_download_logp  metal_download_logp
#  define gpu_device_available() kk_metal_device_available()
#  define GPU_BACKEND_NAME   "Metal"
#endif

// KK_HAS_GPU: this build has a CEM GPU backend, so KK carries a `gpu`
// context and the EM steps have a GPU branch.  Every "is there a GPU
// backend" test in KiloKlustaKwik uses this one macro, so a new backend
// is added here and in the block above, not at each call site.
#if defined(USE_CUDA) || defined(USE_SYCL) || defined(USE_HIP) || defined(USE_METAL)
#  define KK_HAS_GPU 1
#endif
#include <functional>
#include <memory>
#include <neurosuite/core/mappedfile.hpp>
#include <numeric>
#include <unordered_map>
#include <map>
#include <vector>

// Forward declaration of KlustersRealign::RealignStats so the per-cluster
// realign helper below can take it by reference without pulling
// klusters_realign.h into every translation unit that includes KK.h.
// Definition lives in klusters_realign.h; KK.cpp includes that.
namespace KlustersRealign { struct RealignStats; }

class KK {
public:
    // -----------------------------------------------------------------------
    // Core EM
    // -----------------------------------------------------------------------
    void  AllocateArrays();
    void  AllocateCholeskyVecs();
    void  SaveBestMeans();

    // Return the active KlustaSave: per-worker if pKsv is set, else global kSv.
    KlustaSave&       ksv()       { return pKsv ? *pKsv : ::kSv; }
    const KlustaSave& ksv() const { return pKsv ? *pKsv : ::kSv; }
    void  LoadData();
    // Deep-copy this KK's clustering state into `out` for use as an
    // independent ParallelK worker.  `out` must be a default-constructed
    // KK (so its `gpu` is null and arrays are empty).  After the call,
    // `out` is set up identically to *this for an independent CEM run
    // on the CPU (gpu is left null, so all EM math runs on the host).
    void  cloneInto(KK& out, int ompTeamSize = 0) const;
    float Penalty(int n) const;
    float ComputeScore() const;
    // Per-phase quality summary printed to stderr.  See ReportClusterQuality
    // implementation in KK.cpp for metric definitions.  `phaseLabel` is a
    // short tag that appears in the log line, e.g. "Stage 2.1", "Stage 3.2".
    void  ReportClusterQuality(const char* phaseLabel) const;

    // Phase 9 CCG refractory-dip merge (testing; -Phase9CCGMergeEnable 1).
    // Merges shape-similar cluster pairs whose cross-correlogram shows a
    // refractory hole at the centre (mutually-refractory spike trains = same
    // unit).  Reassigns Class[] in place; returns the number of pair-merges.
    int   Phase9CCGMerge(float samplingRate);
    void  MStep();
    void  EStep();
    int   CStep();   // returns number of points that changed class
    void  ConsiderDeletion();
    void  LoadClu(const char *StartCluFile);
    int   TrySplits();
    float CEM(const char *CluFile = nullptr, int recurse = 1);
    void  Reindex();

    // -----------------------------------------------------------------------
    // RefineExisting — curate a hand-edited or previously-sorted .clu using
    // the existing centroids and per-cluster covariances as Gaussian priors.
    //
    // Pipeline (a subset of phases is selectable via mode argument):
    //
    //   A. REASSIGN: load .clu, MStep to fit full-Gaussian models, then run
    //      RefineIters EM iterations restricted by Mahalanobis gating so that
    //      only boundary spikes can change parent.  Keeps K constant.  Cheap.
    //
    //   B. SPLIT:    run DipSplit on each surviving cluster to recover units
    //      that the operator merged together, or that the original sort
    //      collapsed (e.g. drift-induced bimodality on a single channel).
    //      May increase K.
    //
    //   C. MERGE:    pairwise BIC-gated Mahalanobis merge on the post-split
    //      cluster set.  When chunk boundaries are available (extChunkBounds),
    //      pairs whose temporal occupancy lies in disjoint chunks are
    //      merged on a relaxed threshold (matches the drifting-unit case
    //      handled by RunChunkedCEM Phase 2's overlap-vote machinery).
    //      May decrease K.
    //
    // mode:
    //    "off"      — no-op (caller should not have entered here)
    //    "reassign" — A only
    //    "split"    — A + B
    //    "merge"    — A + C
    //    "full"     — A + B + C  (default)
    //
    // chunkBoundsSec: optional [first, ..., last] in seconds.  If empty,
    //    the temporal-occupancy gate in C is bypassed and all merges are
    //    judged on Mahalanobis + BIC alone.
    // -----------------------------------------------------------------------
    float RefineExistingClustering(
        const char* cluFile,
        const char* mode,
        int   nIters,
        float mergeThresh,
        float splitMinDepth,
        bool  lockNoiseClu,
        const std::vector<float>& chunkBoundsSec);

private:
    // Shared convergence loop body used by CEM() and CEMTwoPhase() Phase 1.
    // Runs MStep/EStep/CStep/ConsiderDeletion until convergence.
    // Returns the final score.
    //   enableSplits   — call TrySplits() every SplitEvery iterations
    //   enableDistDump — write LogP to Distfp (only used in CEM())
    //   maxIter        — iteration cap (0 = use global MaxIter)
    //   phaseLabel     — prefix for Verbose output (e.g. "P1", "P2")
    float RunEMLoop(bool enableSplits, bool enableDistDump,
                    int maxIter, const char *phaseLabel);

public:

    // -----------------------------------------------------------------------
    // Centre seeding for CEMTwoPhase
    // -----------------------------------------------------------------------
    void InitCentresFarthestPoint(int nCentres, int nSpatialDims);
    // K-means++ D²-weighted random seeding.  Picks centre 0 uniformly at
    // random; each subsequent centre is sampled with probability proportional
    // to its squared distance from the nearest already-chosen centre.
    // Compared with farthest-point, this is randomised (different seeds on
    // different runs even for identical data) but keeps the spread that makes
    // farthest-point work — the D²-weighting is the original Arthur & Vassilvitskii
    // 2007 algorithm, which has an O(log k) expected approximation guarantee.
    // Selected via -InitMethod kmeans++ at the driver level.
    void InitCentresKMeansPP(int nCentres, int nSpatialDims);
    void InitClassFromCentres(int nSpatialDims);

    // -----------------------------------------------------------------------
    // Two-phase CEM
    // Phase 1: spatial-only EM (dims 0..nDims-2) with farthest-point seeding.
    // Phase 2: short merge pass reintroducing the time dimension.
    // -----------------------------------------------------------------------
    float CEMTwoPhase(int timeMergeIter);

    // Reinitialise a pre-allocated KK scratch object for a new split trial
    // without freeing/reallocating its arrays.  Arrays were allocated at
    // maxPoints capacity; only nPoints is updated and point-indexed arrays
    // are zeroed to the new size.  Cluster-indexed arrays (Weight, Mean, Cov,
    // ClassAlive, AliveIndex) are small and zeroed entirely.
    // Must be called after the arrays were initially allocated via
    // AllocateArrays() with nPoints = maxPoints.
    void ReinitForSplit(int newNPoints, int newNDims, float newPenaltyMix);

    // -----------------------------------------------------------------------
    // Three-phase chunked CEM
    // -----------------------------------------------------------------------
    struct ChunkModel {
        int chunkIdx;
        int localClusterId;
        int globalClusterId;  // -1 until assigned by MergeChunkModels
        int nMembers;
        // Per-edge member counts — needed so Phase 5 (within-chunk merge)
        // can do mathematically-correct weighted averaging of meanWavLeft
        // and meanWavRight when merging two clusters.  Without these, the
        // surviving model's edge means would still reflect only one of
        // the merged clusters' edge spikes after Phase 5, giving Phase 6
        // stale templates.  Populated by Phase 4 mean-waveform harvest;
        // updated by Phase 5 merge.
        int nMembersLeft  = 0;
        int nMembersRight = 0;
        std::vector<float>   mean;    // [nDims]
        std::vector<float>   cov;     // [nDims*nDims], upper triangle populated
        std::vector<int16_t> meanWav; // [nChan*nSamples] channel-major, for template matching
        // Boundary-localised mean waveforms for cross-chunk xcorr in Phase 6.
        // meanWavLeft : mean of cluster's spikes in the FIRST 25% of the chunk by time
        // meanWavRight: mean of cluster's spikes in the LAST  25% of the chunk by time
        // Empty when the cluster has no spikes in the relevant window — caller
        // must fall back to chunk-wide meanWav in that case.  Drift-resistant
        // matching: pair X's right-edge with Y's left-edge when X.chunkIdx <
        // Y.chunkIdx, so the comparison uses the temporally-closest waveforms.
        std::vector<int16_t> meanWavLeft;
        std::vector<int16_t> meanWavRight;
    };

    int   MergeChunkModels(std::vector<ChunkModel>& models,
                           int   nSpatialDims,
                           float mergeThresh,
                           const std::vector<std::unordered_map<int,int>>& overlapVotes);


    // Per-chunk subspace reclustering — runs BEFORE Phase 1a and Phase 2.
    // For each per-chunk local cluster, projects its spikes into the top-subspaceDims
    // eigenvector subspace and tries to split it.  Updates perChunkClass and
    // perChunkModels in-place so downstream realignment and cross-chunk matching
    // see purer cluster models.
    // Within-chunk merge pass — runs after Phase 1a waveform realignment,
    // before Phase 2 cross-chunk matching.  Uses updated Data[] features to
    // merge over-split local clusters within each chunk.
    // Post-Phase-2 global waveform realignment.
    // Groups spikes by global Class[] assignment, builds per-cluster mean
    // waveform from .spk, runs xcorr alignment, then re-extracts from .fil.
    // This is what Klusters does interactively — here it runs automatically
    // after cross-chunk merging so all downstream analysis sees aligned waveforms.
    void GlobalRealignPass(int iters, float minXcorrScore,
                           int nChan, int nSamplesPerSpike, int bytesPerSample);

    // Within-chunk xcorr template matching — merges clusters whose mean
    // waveforms have normalised xcorr >= minScore (mutual best match).
    // Runs after Phase 1a realignment and meanWav harvest, before Phase 2.
    int  WithinChunkTemplateMatch(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nChan, int nSamplesPerSpike, float minScore);

    // k-NN-restricted variant of WithinChunkTemplateMatch.  See
    // KK.cpp for the algorithm and motivation.  Same signature so
    // callers can dispatch via a flag at the call site.  Gated by
    // MedianKnnTemplateMatchEnable; K via MedianKnnTemplateMatchK.
    int  WithinChunkTemplateMatchMedianKnn(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nChan, int nSamplesPerSpike, float minScore);



    // Phase 2a: per-cluster ordinary CEM in the full feature space.  For
    // each cluster in each chunk, runs CEM with splits enabled to find
    // bimodal substructure that Phase 1 missed.  Replaces the projection-
    // based subspace recluster, which over-accepted on elongated unimodal
    // clusters because the projection was built from cluster-specific
    // top-variance directions.  Updates perChunkClass[]; perChunkModels[]
    // is rebuilt by ChunkReCEMPerChunk in Phase 2b.
    void PerClusterCEMPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims, int onlyChunk = -1);

    // Phase 4b: per-cluster full CEM splitter.  Same kernel as
    // PerClusterCEMPerChunk (scratch sub-KK, warm-start, RunEMLoop with
    // TrySplits enabled) but with a random shuffle of source clusters
    // and an optional cap on sources processed per call
    // (FullCemSplitMaxSourcesPerCall).  Designed to be called alongside
    // WaveKnnSplitPerChunk in the Phase 4b alternation loop; the merge
    // step between iters consolidates either splitter's output before
    // the next iter picks another source.
    //
    // Unlike Phase 2a's variant, no large-cluster subdivision (the cap
    // controls per-call volume instead).  Each picked source cluster is
    // processed whole, exactly like klusters' interactive Recluster
    // action on that cluster's spikes.
    void FullCemSplitPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims,
        const std::map<int, std::vector<int>>* sourceAllowlist = nullptr,
        int reprobeDepth = 0);

    // Phase 4c neighborhood-remix split (patch 0062).  Runs once after the
    // Phase 4 loop converges; pools each random source with its N closest
    // clusters and re-splits, with a disjointness guard and a tightness mask.
    void RunPhase4cRemix(
        const std::vector<std::vector<int>>&  chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims);

    // Phase 8 variance-targeted knn-split (patch 0067).  Iterates Phase 4b's
    // WaveKnn-split machinery on the high-variance clusters only — those whose
    // waveform-space residual dispersion ρ = V_res / P_sig (on signal-support
    // channels) exceeds Phase8VarianceThreshold.  FullCEM is intentionally
    // skipped — diffuse clusters have no Gaussian-mixture modes for it to
    // find; knn-split is the right tool for redistributing their spikes to
    // nearby reference clusters.
    void RunPhase8VarianceSplit(
        const std::vector<std::vector<int>>&  chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims);

    // Shared waveform-space tightness metric (patch 0067).  ρ = V_res / P_sig
    // on signal-support channels; same definition as Phase 4c's inline lambda.
    // Returns +inf when ρ cannot be measured (too few spikes, no signal
    // support).  nSigOut receives the count of signal channels used.  rbuf
    // must be sized nChan*nSamp; the caller owns the allocation so the
    // function is thread-safe with no shared state.
    double computeClusterTightnessRho(
        const std::vector<int>&  globalSpikeIds,
        std::vector<int16_t>&    rbuf,
        int nChan, int nSamp, double signalChannelFraction,
        int& nSigOut);

    // Phase 4b quality-weighted split dispatcher.  Computes ISI
    // contamination + median-waveform variance for a random oversampled
    // pool of source clusters, then routes the neediest to FullCemSplit
    // (high contamination) or WaveKnnSplit (high variance).  See
    // KlustaKwik.cpp QualityWeightedSplit doc.
    void QualityWeightedSplitDispatch(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims);

    // Mixture-diagnostic metrics (used by QualityWeightedSplitDispatch).
    // Both take GLOBAL spike indices (into Data[] / the .spk file).
    double ClusterISIContamination(const std::vector<int>& globalSpikeIds,
                                   float refractorySamples) const;
    double ClusterWaveformVariance(const std::vector<int>& globalSpikeIds,
                                   int nChan, int nSamples);

    // Order-independent membership signature of a cluster: a commutative
    // fold of each member's (globalId, m_cumShift[globalId]).  Stable
    // cluster identity across Phase 4 iters (survives ID remaps; changes
    // when membership or alignment changes).  Used by the median cache
    // (patch 0052) and the split↔merge oscillation guard (patch 0053).
    uint64_t ClusterMembershipHash(const std::vector<int>& globalSpikeIds) const;

    // Split↔merge oscillation guard (patch 0053).  Maps a cluster
    // membership hash -> Phase 4 iter until which it is on split
    // cooldown.  A cluster that was split and then merged straight back
    // to a pre-split membership is "bouncing"; the dispatcher skips it
    // for AlternatingSplitCooldownIters iters so the split budget goes
    // to clusters that actually make progress.
    std::unordered_map<uint64_t, int> m_splitCooldown;
    int m_phase4Iter = 0;

    // Phase 2b: chunk-level warm-start CEM after PerClusterCEMPerChunk.
    // Runs ordinary CEM on the chunk's full data with the new fine-grained
    // labels as initial Class[], letting boundary spikes reassign and
    // ConsiderDeletion merge oversplit fragments back together.  Rebuilds
    // perChunkModels[] from the converged state.
    void ChunkReCEMPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims, int onlyChunk = -1);

    // Per-chunk DipSplit: runs immediately after Phase 1 chunked CEM.
    // For each chunk, builds a sub-KK with the chunk's data and current
    // Class[] labels, runs DipSplitPhase to find bimodal/elongated clusters
    // that the parametric CEM missed, and writes the refined labels back to
    // perChunkClass[ck].  Replaces the global Phase 8 DipSplit invocation —
    // running this early (per-chunk, before cross-chunk merging) gives
    // cleaner inputs to subsequent passes and avoids splitting clusters
    // whose apparent bimodality is an artefact of cross-chunk drift.
    void DipSplitPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims,
        const char* phaseLabel = "Stage 2.2", int onlyChunk = -1);

    // Phase 2a.6: k-NN-graph connected-components split.  Per-chunk,
    // per-cluster: build a k-NN graph in feature space, find connected
    // components, materialise multi-component clusters as separate
    // local IDs.  Default off (HullSplitEnable=0).  See
    // cluster_hull_split.h for the algorithm.
    //
    // Model rebuild is deferred to Phase 2b (ChunkReCEMPerChunk) which
    // always runs after this and regenerates ChunkModels from the
    // updated labels — so HullSplitPerChunk leaves perChunkModels
    // untouched.
    void HullSplitPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        int nFullDims,
        const char* phaseLabel = "Stage 2.6", int onlyChunk = -1);

    // Phase 2a.7: per-channel amplitude+phase bimodality split.  Reads
    // full spike waveforms for each cluster, extracts 4 features per
    // channel (peak amplitude, peak time, trough amplitude, trough time)
    // and tests 1D-per-feature + 2D-angle-sweep on (amp, time) pairs for
    // KDE-detectable valleys.  Catches the failure mode where two units
    // differ by a small combination of amplitude AND phase on a single
    // channel — invisible to DipSplit (signal spreads across multiple
    // PCs) and HullSplit (clusters are topologically connected in PCA
    // feature space).  Default off (PerChannelSplitEnable=0).
    //
    // Like HullSplit, leaves perChunkModels untouched — Phase 2b
    // (ChunkReCEMPerChunk) regenerates models from the post-split labels.
    void PerChannelSplitPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        int nChan, int nSamplesPerSpike,
        const char* phaseLabel = "Stage 2.7", int onlyChunk = -1);

    // Per-phase cluster-state diagnostic.  Walks perChunkClass[] and
    // reports total distinct non-noise local IDs (summed across chunks),
    // per-chunk K stats (min/median/max), and total spike counts per
    // chunk.  Cheap (one O(nSpikes) pass plus a sort over K_per_chunk
    // values); intended to be called after every Phase X mutation so
    // the log shows how K evolves through the pipeline.
    //
    // Note: a "cluster" here is a (chunk, local_id) pair.  Cross-chunk
    // identity comes only after Phase 5 / Phase 6 globalise.  The total
    // is therefore an upper bound on final unique units.
    void LogPerChunkClusterState(
        const std::vector<std::vector<int>>& chunkPoints,
        const std::vector<std::vector<int>>& perChunkClass,
        const char* phaseLabel) const;

    // Global counterpart to LogPerChunkClusterState.  After the chunked
    // phases have completed and Phase 5/6/7 operate on the global
    // Class[] / ClassAlive[] state, this helper logs the global cluster
    // count and noise fraction.  Same diagnostic role as the chunked
    // version — when total drops to 1 or noise% jumps to 100% between
    // two consecutive log lines, the phase between them is the
    // collapse-cause.
    void LogGlobalClusterState(const char* phaseLabel) const;

    // Refractory-period guided split: after SubspaceReclusterPerChunk, for
    // each cluster whose ISI violation rate exceeds minContamRate, attempt a
    // BIC-checked 2-cluster split seeded by violator vs non-violator centroids.
    void RefractorySplitPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims,
        float refractSamples,   // absolute refractory period in raw samples
        float minContamRate,    // minimum ISI contamination rate to trigger split (e.g. 0.01)
        float sessionSamples, int onlyChunk = -1);  // total recording length in raw samples (for normalisation)

    // Phase 2b.5: K-template chunk split.  After Phase 2b
    // (ChunkReCEMPerChunk) has converged each chunk's classification,
    // pick the K best-isolated clusters in each chunk as reference
    // templates and partition every remaining "source" cluster's spikes
    // by their nearest-template assignment.  Materialize each (source,
    // ref) bucket that meets KnnSplitMinNewClusterSize as a new chunk-
    // local cluster.  Phase 6 cross-chunk template matching consolidates
    // the new chunk-local clusters into global units.
    //
    // Reference selection per chunk: nbSpikes ≥ KnnSplitMinRefSize AND
    // trace(Σ)/nSpatial below the chunk's median (the "low variance"
    // criterion), sorted by trace(Σ)/nSpatial ascending, top KnnSplitK
    // taken.
    //
    // Source selection per chunk: every non-noise non-reference cluster
    // with nbSpikes ≥ KnnSplitMinSourceSize.  Each source spike is
    // assigned to its nearest reference template by Euclidean distance
    // over the spatial PC dims (time dim excluded).
    //
    // Models for affected clusters are rebuilt (means + counts) before
    // returning so Phase 2c alignment and Phase 3 template harvest see
    // a consistent state.  Cov fields are zero-filled and recomputed by
    // the downstream phases as needed.
    void KnnSplitPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims, int onlyChunk = -1);

    // Klusters-faithful KNN majority-vote split.  Same parameters as
    // KnnSplitPerChunk above but uses per-spike K-NN against a pool of
    // reference spikes (not means) with a majority-vote threshold.  Low-
    // confidence spikes stay in source (residual bucket) instead of being
    // force-assigned to a reference, which bounds the fragmentation.
    // Implementation in wave_knn_split.cpp; this method is the per-chunk
    // wrapper.  Activated when both -KnnSplitPerChunkEnable 1 and
    // -KnnSplitMode 1 are set.
    void WaveKnnSplitPerChunk(
        const std::vector<std::vector<int>>& chunkPoints,
        std::vector<std::vector<int>>&        perChunkClass,
        std::vector<std::vector<ChunkModel>>& perChunkModels,
        int nFullDims,
        const std::map<int, std::vector<int>>* sourceAllowlist = nullptr, int onlyChunk = -1);

    // ── Stage 2.12: fiber consolidation (validated; see fiber_stage.h) ──────
    // Consumes the Stage 2.11 fragments as seeds, builds an energy-local
    // trajectory per fragment, merges co-linear trajectories into fibers, and
    // re-assigns by whiteness residual + calibrated posterior.  Gathers its
    // own .fil/.res inputs (GroupChannelIds + <FileBase>.res.<ElecNo>).
    // Activated by -FiberStageEnable 1.  Implementation in fiber_stage_kk.cpp.
    void FiberStagePerChunk(
        const std::vector<std::vector<int>>&        chunkPoints,
        std::vector<std::vector<int>>&              perChunkClass,
        std::vector<std::vector<ChunkModel>>&       perChunkModels,
        int                                         nFullDims,
        const char*                                 stageTag = "Stage 2.12");

    // Standalone fiber-clustering branch (bypasses Phase 1-9): per-chunk
    // mean-shift ridge seeding + fiber consolidation; fills Class[].
    // Activated by -FiberStandaloneEnable 1.  Impl in fiber_stage_kk.cpp.
    float RunFiberStandalone(const std::vector<float>& chunkBoundsSec, float samplingRate);

  
    float RunChunkedCEM(float chunkMinutes,
                        float samplingRate,
                        float mergeThresh,
                        int   globalMergeIter,
                        int   timeMergeIter,
                        float chunkOverlapMinutes   = 0.0f,
                        float chunkPreseedFraction  = 0.0f);

    // Overload that accepts externally-computed chunk boundaries (in seconds).
    // Used by KlustaKwik.cpp when -ChunkFile is provided.  The boundaries
    // vector must be sorted ascending; the first element is typically 0.0
    // and the last is the session end time.  Each consecutive pair defines
    // one chunk: [bounds[k], bounds[k+1]).
    float RunChunkedCEM(const std::vector<float>& chunkBoundsSec,
                        float samplingRate,
                        float mergeThresh,
                        int   globalMergeIter,
                        int   timeMergeIter);

    // Phase 0 preseed: cluster a random subsample, return centres as a flat
    // vector [nCentres × nSpatialDims].  Returns empty on failure.
    std::vector<float> PreseedSubsampleCEM(float preseedFraction,
                                           int   nCentres,
                                           int   nSpatialDims,
                                           int   timeMergeIter);

    // Phase 1a waveform realignment — in-place .spk rewrite.
    //
    // Reads each spike's waveform from the .spk file, aligns it to its
    // chunk-cluster mean via integer circular cross-correlation, and writes
    // it back at the GLOBAL SPIKE INDEX p as the file offset:
    //
    //   offset = (kk_off_t)p * nChan * nSamplesPerSpike * bytesPerSample
    //
    // This is the only correct seek formula.  Using a sequential slot counter
    // (slot++) causes overlap-duplicated spikes to be written past nPoints,
    // inflating the .spk from nPoints×wavelen to (nPoints+nOverlap)×wavelen —
    // which is the root cause of the count mismatch Klusters reports.
    //
    // Overlap spikes (p appears in two adjacent chunks) are processed twice
    // and written to the SAME slot; last-write-wins, file size is unchanged.
    //
    // nChan == 0 or nSamplesPerSpike == 0 → silently skipped (safe default).
    // bytesPerSample: 2 for ≤16-bit recordings (default), 4 for 32-bit.

    // RefeaturizeFromShifts — used by Phase 4 (TimeShiftFinalize).
    // For each spike with a non-zero shift, re-extracts its waveform from
    // the .fil broadband file at (rawTs - shift - PeakSampleIndex), projects
    // through the PCA eigenvectors in SESSION.pca.N, re-normalises, and
    // writes back to Data[].  Falls back to circular shift from .spk when
    // .fil is unavailable.
    void RefeaturizeFromShifts(const std::vector<int>& spikeShifts,
                               int nChan, int nSamplesPerSpike);

    // WritePhase15Checkpoint — write corrected .spk and .fet to .pending
    // files using the committed shifts from m_cumShift[] and the features
    // already updated in Data[] by RefeaturizeFromShifts, then atomically
    // rename each .pending file over the original.  Name kept for legacy
    // on-disk compatibility; function is used by Phase 4 (shift commit).
    //
    // .spk: re-extracted from .fil at (rawTs + shift - PeakSampleIndex)
    // .fet: PCA features from Data[] + extTs (rawTs+shift) in last column
    // .res: NOT modified (detection timestamp is unchanged)
    void WritePhase15Checkpoint(const std::vector<int>& spikeShifts,
                                int nChan, int nSamplesPerSpike);

    // -----------------------------------------------------------------------
    // Post-split shift-probe refeaturization  (kiloklustakwik)
    // -----------------------------------------------------------------------
    // Hard upper bound on the pre-shifted basis fan's half-width.  A fan of
    // (2N+1) candidates means (2*5+1) = 11 worst case, which fits in a
    // small stack array per thread (CPU) / per SIMT lane (GPU).  The
    // runtime value comes from the MaxTimeShift parameter.
    static constexpr int kTimeShiftNmax = 5;

    // Optional per-CEM-call wall-clock cap (seconds), checked at the top of
    // every RunEMLoop iteration.  0 = unlimited.  Set transiently by the
    // Phase 2 refractory split so a single pathological cluster's CEM can't
    // grind indefinitely (past RefractorySplitMaxIter via nested splits);
    // shared across instances so nested split sub-CEMs honour it too.
    static std::atomic<double> s_cemCallTimeLimitSec;

    // TimeShiftBasis — cached PCA eigenvectors + per-dim normalisation
    // parameters loaded once at startup.  Populated by InitTimeShift() and
    // re-used by every TimeShiftSplitCluster() call (avoids re-reading
    // the .pca.N file on every split).
    //
    // Eigenvectors are pre-shifted and zero-padded at basis-build time: for
    // each δ in {-N, …, +N} we hold a separate copy of the (ch, k, j) tensor
    // whose row j corresponds to RAW-WAVEFORM sample index (recShift + j).
    // A negative δ pulls values in from "above" (earlier samples) with zero
    // outside the valid range; a positive δ pulls from "below" (later
    // samples).  Because PCs of biological spike waveforms taper to zero at
    // the window edges, the dropped/padded entry contributes negligibly.
    //
    // With this layout, the hot projection loop reads each raw sample
    // exactly once and accumulates (2N+1) feature values — no modulo, no
    // branching — via an inner j-loop that fans out over the candidate
    // array.
    struct TimeShiftBasis {
        int nChan       = 0;
        int data2use    = 0;
        int nComp       = 0;
        int recShift    = 0;
        bool isCentered = false;
        int  N          = 0;   // half-width; total candidates = 2N+1
        // Stderiv support: when true, the basis was loaded from .pcaD.N and
        // operates on spatially-derived waveforms in .spkD.N.  nChan is the
        // basis channel count (already reduced: nRawChannels − 1 for orders
        // 1 and 3; equal to nRawChannels for order 0/2).  rawChannels records
        // the group's raw channel count for .spkD indexing (stride).
        bool isStderiv  = false;
        int  rawChannels = 0;
        // Pre-shifted per-channel means (2N+1 copies).
        // Index: meanShifted[cand][ch][j] where cand=0..2N, δ=cand-N
        std::vector<std::vector<std::vector<double>>> meanShifted;
        // Pre-shifted per-channel eigenvectors (2N+1 copies).
        // Index: eigvecShifted[cand][ch][k*data2use + j]
        std::vector<std::vector<std::vector<double>>> eigvecShifted;
        bool valid() const { return nChan > 0 && data2use > 0 && nComp > 0 && N >= 0; }
        int  nCand() const { return 2 * N + 1; }
    };

    // Shift-probe state (instance-owned; zero-initialised).  Populated only
    // on the main KK object; K2/K3/Kc scratch objects leave it empty and
    // skip the probe (they operate on projected subspace copies, not the
    // full PCA-backed feature space, so the probe is meaningless there).
    TimeShiftBasis m_timeShiftBasis;
    std::vector<int>   m_cumShift;           // [nPoints] cumulative sample shift per spike (+ = later)
    bool               m_timeShiftReady = false;
    int                m_timeShiftCallCount = 0;
    int                m_timeShiftMaxAbs = 1;   // hard clamp on |cumShift|; = basis N

    // Per-call counter for Phase 4b splitters (WaveKnnSplitPerChunk +
    // FullCemSplitPerChunk).  Mixed into their random-shuffle seeds so
    // each call (each Phase 4b alternation iter) picks a DIFFERENT
    // random subset of source clusters when MaxSourcesPerCall caps the
    // batch.  Without this, the shuffle seed depends only on RandomSeed
    // (constant) + chunk index, so every iter picks the identical
    // clusters -- relabeling the same spikes every round.  Starts at 0
    // each process run, so RandomSeed reproducibility is preserved.
    unsigned           m_phase4SplitCallCount = 0;

    // Phase 4 median-template cache (patch 0052).  Key =
    // chunkIdx*MaxPossibleClusters + localClusterId.  Value =
    // (membershipHash, median template).  WithinChunkTemplateMatchMedianKnn
    // reuses the cached median when a cluster's membership + per-spike
    // cumulative shift are unchanged since the last Phase 4 iter (hash
    // match), skipping the O(N·wElems) rebuild.  Cleared at the start of
    // each Phase 4 phase by the caller.
    std::unordered_map<long long,
        std::pair<uint64_t, std::vector<int16_t>>> m_medianCache;

#if defined(KK_HAS_GPU)
    // Opaque GPU handle for shift-probe kernels.  Allocated by InitTimeShift
    // when a GPU device is available; null otherwise (falls through to CPU
    // path).  Freed by CloseTimeShift().
    struct TimeShiftGpuCtx;
    TimeShiftGpuCtx* m_timeShiftGpuCtx = nullptr;
#endif

    // Load PCA basis + keep FILE* to .spk open for the duration of the run.
    // N_halfWidth: pre-shifted basis fan half-width (0..kTimeShiftNmax); the
    // probe will test 2N+1 candidate shifts per call.  Passing 0 disables.
    // Returns true if the basis loaded and .spk is readable — the probe is a
    // no-op when either fails (so a legacy run without .pca/.spk still works).
    bool InitTimeShift(int nChan, int nSamplesPerSpike, int N_halfWidth);
    void CloseTimeShift();
    // Closes the probe's .spk (mapping or FILE*) and nothing else: Windows will not
    // replace a file that is mapped or open, and TimeShiftFinalize replaces the .spk.
    void CloseTimeShiftSpk();

    // Test shifts in {-maxShiftAbs … +maxShiftAbs} (currently only ±1 supported
    // via defaults) on every spike in cluster `cid`.  For each candidate TOTAL
    // shift, circularly shifts the spike's waveform (read from .spk), projects
    // through the cached PCA basis, and assembles a trial feature vector.
    // Chooses the candidate whose cluster-wide sum-of-per-dim variance is
    // largest (= "max variance" criterion — the shift that most exposes
    // residual mixture structure for the next split round).  Commits the
    // chosen shift by writing the trial features into Data[], updating
    // the normalised timestamp column, and recording the delta in m_cumShift.
    // No disk writes.  Returns the number of spikes whose shift changed.
    int TimeShiftSplitCluster(int clusterId, int nChan, int nSamplesPerSpike);

    // Same algorithm as TimeShiftSplitCluster but takes an explicit list
    // of global spike indices.  Used by per-chunk split paths where the
    // affected spikes are a subset of a chunk's points and the global Class[]
    // has not yet been updated (chunks commit back via MergeChunkModels).
    int TimeShiftSplit(const std::vector<int>& globalSpikeIndices,
                                  int nChan, int nSamplesPerSpike);

    // Apply the committed cumulative shift for spike `p` (m_cumShift[p],
    // in samples) to a freshly-read .spk waveform `row` IN PLACE.
    // Layout of `row`: sample-major, [nSamples × nChan] interleaved as
    // row[s * nChan + ch].  Implements per-channel circular shift —
    // adequate for high-pass-filtered waveforms with near-flat edges
    // since the wrapped samples are baseline noise.  No-op if cumShift
    // for this spike is 0 or m_cumShift is empty (probe never ran).
    //
    // Used by Phase 4 mean-waveform harvest so meanWav / meanWavLeft /
    // meanWavRight reflect the shifted spike geometry that the rest of
    // the pipeline (PCA features in Data[]) already sees post-probe.
    // Without this, Phase 5/6 template matching compares un-shifted
    // mean waveforms while EStep/MStep operate on shifted features —
    // an inconsistency that biases template-merge decisions.
    void ShiftWaveformRowInPlace(int16_t* row, int p,
                                 int nChan, int nSamples) const;

    // Merge tightener probe: for each spike, pick the shift δ ∈ {-N, …, +N}
    // that MINIMISES its Mahalanobis² distance to the receiving cluster's
    // Gaussian (mean `destMean`, Cholesky factor `destChol` lower-triangular,
    // stored contiguously as [nDims²]).  Per-spike selection (NOT cluster-
    // wide): different spikes may commit different deltas.  Used inside
    // ConsiderDeletion after a cluster is deleted and its points reassigned
    // to their second-best cluster — the probe tightens their fit.
    // Returns the number of spikes whose committed shift changed.
    int TimeShiftMergeTighten(
        const std::vector<int>& globalSpikeIndices,
        int nChan, int nSamplesPerSpike,
        const float* destMean,     // [nDims]
        const float* destChol);    // [nDims²] lower-triangular

    // ---- Cluster-internal alignment (Phase 1a replacement) ---------------
    // Per-spike min-Mahalanobis² alignment of spikes against their OWN
    // cluster's Gaussian.  Equivalent problem statement to canonical xcorr
    // realignment but operates in feature space (using Chol rather than
    // raw-waveform cross-correlation) — which automatically weights
    // dimensions by their discriminative power.  Runs at the Phase 1a
    // slot in the driver (Phase 1a), replacing the canonical xcorr pass
    // that has been removed.
    //
    // Returns the number of spikes whose shift changed.  A no-op when the
    // cluster has < 2 spikes or when the probe isn't ready.
    int TimeShiftAlignCluster(int clusterId, int nChan, int nSamplesPerSpike);

    // Whole-session alignment pass: iterates alive clusters (skipping the
    // noise cluster and any cluster with < 5 spikes), calls
    // TimeShiftAlignCluster on each, and logs a summary.  Cluster stats
    // (Mean + Cholesky) must be fresh — caller is responsible for running
    // MStep + EStep beforehand.
    int TimeShiftAlignPhase(int nChan, int nSamplesPerSpike);

    // Klusters-faithful per-spike realignment pass.  For each alive cluster
    // (excluding noise and clusters with fewer than KlustersRealignMinSize
    // spikes), runs the exact algorithm that src/klusters/src/spikerealign.cpp
    // uses for the interactive "Realign top-ch" button:
    //   1. Build the cluster's mean waveform from .spk content (via
    //      TimeShiftReadSpikeWave, which already accounts for m_cumShift).
    //   2. Pre-align the template so its peak sits at PeakSampleIndex (using
    //      Σ_ch |amp| as the peak metric, like klusters does).
    //   3. Per-spike normalised cross-correlation against the pre-aligned
    //      template using XcorrDispatch (same library klusters uses, routes
    //      to CUDA→HIP→SYCL→OpenMP).
    //   4. Add each spike's computed shift to m_cumShift[p].  No .fil
    //      re-extraction happens here — TimeShiftFinalize handles that at
    //      the end of the run, so .spk/.fet/.res get rewritten in one pass
    //      using the accumulated shifts.
    //
    // Differences from TimeShiftAlignPhase:
    //   • Per-spike shifts (klusters style) rather than per-cluster shift
    //     selection via variance minimisation across pre-shifted PCA bases.
    //   • Sample-major xcorr operates directly on raw int16 waveforms; no
    //     intermediate PCA projection.
    //   • Designed to be run AFTER the legacy TimeShift mechanism (or with
    //     it disabled), as a final tightening pass before TimeShiftFinalize.
    //
    // Returns the number of spikes whose cumulative shift changed in this
    // pass.  Caller is responsible for running MStep/EStep before the next
    // log-likelihood evaluation, since spike features will be re-projected
    // by TimeShiftFinalize.
    int KlustersStyleRealignAllClusters(int nChan, int nSamplesPerSpike);

    // Per-chunk variant of KlustersStyleRealignAllClusters — operates on
    // the live per-chunk cluster labels (perChunkClass) rather than the
    // global Class[].  Used by the Phase 4 in-loop realignment hook.
    //
    // For each chunk:
    //   * builds a [localClusterId -> spike global IDs] map from
    //     chunkPoints[ck] indexed by perChunkClass[ck];
    //   * calls KlustersStyleRealignOneCluster for each local cluster
    //     (>= minSize, != 0/noise).
    //
    // Shifts commit to m_cumShift just like the global variant, and the
    // changed-spike list is appended to outChangedSpikeIds for an
    // efficient RefeaturizeChangedSpikes pass downstream.
    //
    // Returns total nSpikesChanged across all chunks.
    int KlustersStyleRealignPerChunkClusters(
            const std::vector<std::vector<int>>& chunkPoints,
            const std::vector<std::vector<int>>& perChunkClass,
            int nChan, int nSamplesPerSpike,
            std::vector<int>& outChangedSpikeIds);

    // Per-cluster realignment helper shared by the global and per-chunk
    // variants.  Reads spike waveforms via TimeShiftReadSpikeWave (which
    // honours m_cumShift), computes optimal per-spike shifts via
    // KlustersRealign::ComputeClusterShiftsFlat, and commits to
    // m_cumShift (clamped to ±m_timeShiftMaxAbs).  Returns the number
    // of spikes whose cumulative shift changed; appends those spike
    // global IDs to outChangedSpikeIds.
    int KlustersStyleRealignOneCluster(
            const std::vector<int>& spikeGlobalIds,
            int nChan, int nSamplesPerSpike,
            int peakPos, int maxShift, int minSize,
            std::vector<int>& outChangedSpikeIds,
            KlustersRealign::RealignStats& stats);

    // Incremental-realign primitive (patch 0054): align a subset of
    // spikes against an externally-supplied template (the canonical's
    // post-merge meanWav), committing shifts.  See KK.cpp.
    int RealignSpikesAgainstTemplate(
            const std::vector<int>& spikeGlobalIds,
            const int16_t* tmplSampleMajor,
            int nChan, int nSamplesPerSpike,
            int peakPos, int maxShift,
            std::vector<int>& outChangedSpikeIds,
            KlustersRealign::RealignStats& stats);

    // Lazy load of <FileBase>.fil's group-channel subset into the
    // m_filGroupCache buffer.  Reads .fil sequentially once, projecting
    // each row through GroupChannelIds to drop the channels we don't
    // need.  Returns true on success; false if .fil is missing,
    // NbTotalChannels is unset, or memory allocation fails.  Cached
    // for the lifetime of the KK instance.  Subsequent calls are no-ops.
    bool EnsureFilGroupCache(int nChan);

    // Selective version of RefeaturizeFromShifts: refeaturizes only the
    // spikes listed in changedSpikeIds.  Reads from the mmap'd .fil
    // (loaded lazily on first call) so repeated invocations are cheap.
    // For each listed spike, uses m_cumShift[p] as the absolute shift
    // from the original timestamp (matching RefeaturizeFromShifts'
    // semantics).  No-op if the changed list is empty.
    void RefeaturizeChangedSpikes(
            const std::vector<int>& changedSpikeIds,
            int nChan, int nSamplesPerSpike);

    // Energy-COM (centre-of-mass) per-spike realignment.  For each spike,
    // sums channel-energy across the .spk window, computes the
    // weighted-mean time index of that energy distribution, and applies
    // an additive integer shift to align that COM time with
    // PeakSampleIndex (clamped against the cumulative-shift cap).  After
    // all per-spike shifts, calls RefeaturizeFromShifts to re-extract
    // and re-project shifted spikes from .fil.  No-ops when
    // -EnergyCOMRealign 0 or the time-shift probe isn't initialised.
    // Returns the number of spikes whose cumulative shift changed.
    int EnergyCOMRealignPhase(int nChan, int nSamplesPerSpike);

    // Run cluster-mean alignment (via TimeShiftAlignPhase) and, when
    // EnergyCOMRealign != 0, an additional energy-COM pass.  Gated by
    // the per-phase enableFlag passed in (e.g., TimeShiftAlignAfterPhase4).
    // Banners include the supplied phaseLabel.  Caller is responsible
    // for any post-alignment MStep / EStep / score refresh appropriate
    // to the phase boundary (matches the existing Phase 1a convention,
    // where the next phase's own state refresh suffices; the dedicated
    // post-Phase-7 site does its own ComputeScore + ReportClusterQuality).
    void RunAlignmentBlock(int enableFlag, const char* phaseLabel);

    // ---- Phase 7b: final mean-waveform subtraction merge ------------
    //
    // Optional cleanup pass after Phase 7a.  For each pair of live
    // global clusters (id ≥ 2), computes the normalised L2 residual
    // between their mean waveforms under cyclic time-shift search:
    //
    //     D(i, j) = min over τ ∈ [−K, K] of
    //               ||shift_τ(mean[i]) - mean[j]||² /
    //               max(||mean[i]||², ||mean[j]||²)
    //
    // where K = MeanSubtractionMergeMaxShift (default 3).  The min-
    // over-shifts step makes the metric robust to the 1-2 sample
    // residual misalignment that cluster-mean alignment can leave
    // between two clusters (each converges to its own optimum vs
    // its members, but those optima may not coincide across clusters).
    //
    // Pairs with D < MeanSubtractionMergeThresh are merged via union-
    // find (smallest D first; transitive merges allowed).  Unlike Phase
    // 5/6 xcorr template matching, this metric is amplitude-sensitive
    // — two clusters with identical SHAPE but different amplitudes
    // will NOT merge here.  Use when amplitude carries identity (e.g.,
    // a small unit and a large unit with similar spike shape that
    // xcorr would erroneously fuse).
    //
    // Reads spike waveforms from .spk / .spkD via pickInputPath; uses
    // ShiftWaveformRowInPlace so the aggregated means reflect the
    // post-alignment view.  Returns the number of merges applied;
    // 0 means no pair was below threshold, in which case Class[] is
    // unchanged and the caller can skip the state-refresh block.
    //
    // No-op when MeanSubtractionMergeEnable == 0 or no spike file is
    // available.  Banner: "[Stage 3.4] Mean-subtraction merge: …"
    int FinalMeanSubtractionMerge(int nChan, int nSamplesPerSpike);

    // ---- Phase 2b mode 3: residual-PCA refinement (per-chunk driver) ----
    //
    // Iterative loop that:
    //   (a) runs VBGMM on the current chunk features;
    //   (b) for each alive cluster, subtracts the per-channel mean
    //       waveform from each spike, runs PCA on the residual covariance,
    //       projects residuals onto the top-K eigenvectors, and runs
    //       VBGMM on the residual sub-features — SPLITTING the cluster
    //       when the residual VBGMM finds more than one survivor;
    //   (c) per-spike xcorr realignment on the 1–2 channels with the
    //       largest mean-waveform peak-to-peak amplitude (the dominant
    //       channels for that cluster), updating m_cumShift in-place.
    //
    // Loops up to ResidualPCAIter times or until the chunk's per-spike
    // label-change fraction falls below ResidualPCAConvTol.
    //
    // Called from the Phase 2b chunk loop when -Phase2bMode 3.  Operates
    // on the per-chunk sub-KK `Ks` (writes labels back into Ks.Class) and
    // the outer (this) KK's m_cumShift array.  Safe to call from inside
    // the chunk parallel-for: writes to m_cumShift use disjoint per-chunk
    // global indices, and TimeShiftReadSpikeWave's FILE* fallback is
    // serialised on a named critical section.
    void RunPhase2bMode3Chunk(KK& Ks, const std::vector<int>& pts,
                              int nChan, int nSamplesPerSpike,
                              int nStart, int chunkIdx);

    // ---- DipSplit: bimodal-cluster detection & split (Phase 8) ----------
    //
    // For each alive cluster that passes a χ²-calibrated bloat gate (its
    // 90th-percentile Mahalanobis² exceeds F · χ²(nDims, 0.9)), project
    // onto its top-3 principal components and run a KDE-based valley test
    // on each.  If the deepest valley depth ≥ DipSplitValleyThresh, seed
    // a k=2 partition at the valley, refine with a few k-means iterations,
    // and accept the split only if BIC(k=2) < BIC(k=1) and each child
    // cluster has ≥ DipSplitMinSize members.
    //
    // Addresses the CEM failure mode where a bimodal cluster looks
    // approximately Gaussian in full-dim but reveals a valley in some 2D
    // projection.  Caller is responsible for running MStep + EStep before
    // DipSplitPhase (bloat gate needs fresh LogP[]) and after any accepted
    // split (cluster stats out of date).
    //
    // Returns the number of accepted splits.
    int  DipSplitPhase();


    // Extended form: returns a pointer-to-string-literal describing the
    // outcome, used by DipSplitPhase for aggregate logging.  Tags:
    // "split", "small", "not_bloated", "no_valley", "small_child",
    // "bic_worse", "no_free_id".
    bool DipSplitAttemptEx(int clusterId, const char*& reason_out);

    // -----------------------------------------------------------------------
    // Shift-aware merge decision (kiloklustakwik)
    //
    // Evaluates whether ConsiderDeletion's candidate victim cluster becomes
    // mergeable once we allow its spikes to shift temporally into their
    // second-best clusters.  Addresses the common failure mode of a single
    // biological unit being fragmented into two clusters because the spike
    // detector triggered at different peak samples.
    //
    // For each destination cluster `dest` that would receive spikes from
    // the victim, finds the CLUSTER-WIDE δ ∈ {-N,…,+N} that minimises the
    // sub-batch's aggregate Mahalanobis² under dest's Gaussian.  A non-zero
    // δ is accepted only when it beats δ=0 by more than
    //     chi2(nDims, 0.95) × sub_batch_size
    // which gives each spike a per-spike "improvement budget" of the 95th
    // percentile of its null-hypothesis χ² distribution.  Otherwise δ=0 is
    // retained (no shift committed on that sub-batch).
    //
    // Selection is CLUSTER-WIDE per destination — a consistent winning δ
    // across all spikes going to the same destination is the signal of
    // systematic mis-alignment.  Per-spike scatter of individual best-δs
    // is noise and is suppressed by the χ² threshold.
    // -----------------------------------------------------------------------
    struct TimeShiftMergePlan {
        bool               valid              = false;
        float              lossReductionTotal = 0.0f;  // always ≤ 0; in natural log units
        // Per-spike commit data, same order as the input list (victim's spikes)
        std::vector<int>   globalIdx;    // [nMem]       global point indices
        std::vector<int>   chosenCand;   // [nMem]       cand∈[0,2N]; = N means no shift
        std::vector<float> chosenFeats;  // [nMem * nPCA] projected features at chosen cand
        std::vector<float> chosenTime;   // [nMem]       normalised time at chosen cand
        int                nPCA = 0;     // PCA feature count (for chosenFeats stride)
    };

    // Build a TimeShiftMergePlan for a candidate victim cluster.  Returns
    // true when the evaluation succeeded (probe is ready, victim has >=1
    // spike, .spk reads succeeded).  `plan.lossReductionTotal` is the
    // change in DeletionLoss[victim] that would be realised if the plan
    // were committed (always ≤ 0, since δ=0 is among the candidates and
    // we apply the χ² threshold before switching).
    bool TimeShiftMergeEvaluate(
        int victim, int nChan, int nSamplesPerSpike,
        TimeShiftMergePlan& plan);

    // Commit a plan: write chosen features into Data[], bump m_cumShift[],
    // and re-upload to GPU if needed.  Idempotent — running on an
    // already-committed plan is a no-op.
    void TimeShiftMergeCommit(const TimeShiftMergePlan& plan);

    // After CEM completes, re-run RefeaturizeFromShifts and WritePhase15Checkpoint
    // with m_cumShift as the final shift vector.  This is the ONLY point at
    // which .fil re-extraction and .spk/.fet rewrites occur (the probe itself
    // is pure in-memory circular shift — wrap-around at ±1 sample is
    // negligible relative to the PCA basis vectors).
    void TimeShiftFinalize(int nChan, int nSamplesPerSpike);

private:
    // Open .spk/.spkD once and cache either a FILE handle or an mmap
    // pointer for the duration of the probe run.  Opened by InitTimeShift(),
    // closed by CloseTimeShift().
    //
    // The mmap path (m_timeShiftSpkMap != nullptr) is preferred when
    // available — the kernel page cache gives us shared memory semantics
    // across subsequent cluster probes without re-reading the file, and
    // cluster-scatter random access avoids fseeko/fread overhead.  The
    // FILE* path is retained as a fallback (e.g. for NFS mounts where
    // a mapping fails).
    //
    // The mapping is a neurosuite::core::MappedFile (mmap, or the Windows file
    // mapping); m_timeShiftSpkMap is its base, kept for the readers.
    FILE*   m_timeShiftSpkFp  = nullptr;
    std::unique_ptr<neurosuite::core::MappedFile> m_timeShiftSpkMapping;
    const void* m_timeShiftSpkMap = nullptr;  // the mapping's base (or nullptr)
    size_t  m_timeShiftSpkLen = 0;            // its length in bytes

    // Reusable per-cluster scratch buffers.  Resized on demand; cleared between
    // clusters so high-water-mark is retained.
    std::vector<int16_t> m_timeShiftWaveScratch;        // [waveSamples] one spike
    std::vector<float>   m_timeShiftTrialFeats;         // [3 candidates × nMem × (nDims-1)]
    std::vector<float>   m_timeShiftTrialTime;          // [3 candidates × nMem]

    // Read one spike's full waveform (nChan × nSamplesPerSpike int16_t values)
    // into dst.  Branches internally on m_timeShiftSpkMap vs m_timeShiftSpkFp
    // so callers don't need to know which access mode init chose.  Returns
    // true on success; false if neither backing store is valid, bounds fail,
    // or I/O errors out.  Used by all three projection paths (TimeShiftSplit,
    // TimeShiftMergeTighten, TimeShiftMergeEvaluate).
    bool TimeShiftReadSpikeWave(int p, int waveSamples, int16_t* dst);

    // Apply SDIFF_ALLPAIRS + temporal first-difference in place to one spike's
    // waveform (nChan × nSamplesPerSpike int16_t, sample-major layout).  This
    // is the EXACT transformation process_extractspikes_stderiv applies when
    // writing .spkD, with saturation at the int16 boundary at both stages.
    //
    // Per-spike boundary: sdiff[-1, ch] = 0.  Matches the per-spike convention
    // of process_pca_stderiv (isolated spike windows) rather than the
    // streaming boundary used inside process_extractspikes_stderiv.  The
    // difference is a single-sample effect at t=0 and is far smaller than the
    // shift-probe approximation we're already accepting.
    //
    // Used by RefeaturizeFromShifts (before projection) and
    // WritePhase15Checkpoint (before writing .spkD.pending) to make the
    // round-trip .fil → (shifted window) → .spkD.pending produce outputs
    // bit-compatible with ndm_extractspikes_stderiv's writes.
    static void ApplySdiffAllpairsTemporalDiff(
        int16_t* wave, int nChan, int nSamplesPerSpike);

public:

    // -----------------------------------------------------------------------
    // Pre-allocated scratch arrays — sized by AllocateArrays(), reused every
    // MStep / ConsiderDeletion call.  Eliminates ~125 K short-lived heap
    // allocs per typical run (one new[100] + delete[] per EM iteration each).
    // -----------------------------------------------------------------------
    Array<int>   m_classMembers;   // [MaxPossibleClusters] — point counts per cluster
    Array<float> m_deletionLoss;   // [MaxPossibleClusters] — score-loss estimate

    // -----------------------------------------------------------------------
    // Dimensions
    // -----------------------------------------------------------------------
    int nDims  = 0;
    int nDims2 = 0;

    // -----------------------------------------------------------------------
    // Cluster bookkeeping
    // -----------------------------------------------------------------------
    int   nStartingClusters = 0;
    int   nClustersAlive    = 0;
    int   nPoints           = 0;
    int   NoisePoint        = 1;
    int   FullStep          = 1;
    float penaltyMix        = 0.0f;

    // Hard floor for ConsiderDeletion: it will never delete a cluster if doing
    // so would bring nClustersAlive below this value.  Set from MinClusters by
    // the outer loop in KlustaKwik.cpp, and propagated to chunk sub-objects by
    // RunChunkedCEM so that per-chunk EM never drops below the user's requested
    // minimum — which is what causes under-clustering when MinClusters=MaxClusters.
    // Default 1 matches legacy behaviour (noise cluster always kept).
    int   minClustersAlive  = 1;

    // Raw time range for the last feature dimension, captured by LoadData()
    // before normalisation so RunChunkedCEM can convert chunkMinutes ->
    // normalised chunk boundaries without needing kSv.dataMin/dataMax.
    float timeRawMin = 0.0f;
    float timeRawMax = 1.0f;

    // Per-dimension normalisation parameters saved by LoadData() so
    // RefeaturizeFromShifts can apply identical normalisation to
    // re-projected PCA features.
    std::vector<float> dimMin_;    // [nDims] raw minima
    std::vector<float> dimRange_;  // [nDims] 1/(max-min), or 1 if flat

    // Precomputed constant: log(2π)^(nDims/2).
    // Set by AllocateArrays() and updated whenever nDims changes (CEMTwoPhase
    // temporarily reduces nDims for the spatial phase).  Avoids recomputing
    // the transcendental inside the EStep inner loop (optimisation #11).
    float log2piHalf = 0.0f;

    // -----------------------------------------------------------------------
    // Data arrays
    // -----------------------------------------------------------------------
    Array<float> Data;       // [nPoints x nDims]  point-major
    Array<float> Centres;    // [MaxPossibleClusters x nDims]  farthest-point seeds
    Array<float> Weight;     // [MaxPossibleClusters]
    Array<float> Mean;       // [MaxPossibleClusters x nDims]
    Array<float> Cov;        // [MaxPossibleClusters x nDims²]  upper-tri stored
    Array<float> LogP;       // [MaxPossibleClusters x nPoints]  cluster-major (c*nPoints+p)
    Array<int>   Class;      // [nPoints]
    Array<int>   OldClass;   // [nPoints]
    Array<int>   Class2;     // [nPoints]
    Array<int>   BestClass;  // [nPoints]
    Array<int>   ClassAlive; // [MaxPossibleClusters]
    Array<int>   AliveIndex; // [MaxPossibleClusters]

    // -----------------------------------------------------------------------
    // Per-instance Cholesky storage — flat contiguous allocation
    //
    // Previously: unique_ptr<vector<Array<float>>> holding MaxPossibleClusters
    // separate heap blocks.  100 separate allocations (old design) meant:
    //   - 100 distinct TLB entries in the EStep hot path
    //   - pointer-chase overhead on every separate block access
    //
    // Now: two flat std::vector<float> of size MaxPossibleClusters * nDims²,
    // laid out as [cluster 0 | cluster 1 | ... | cluster K-1].
    // All Cholesky data is contiguous → single TLB entry, cache-line friendly.
    // Access: cholFlat.data() + c * nDims2
    //
    // Allocated by AllocateCholeskyVecs(); sized to MaxPossibleClusters * nDims2.
    // -----------------------------------------------------------------------
    std::vector<float> cholFlat;      // [MaxPossibleClusters * nDims²]
    std::vector<float> bestCholFlat;  // [MaxPossibleClusters * nDims²]

    // When true, CEMTwoPhase inner loops skip SaveBestMeans() and do not
    // update kSv.BestScoreSave.  Set automatically on chunk sub-objects so
    // parallel per-chunk EM cannot corrupt the outer loop's best-score state.
    bool suppressBestSave  = false;
    // When true, CEMTwoPhase ignores InitMethod and preseedCentres and
    // initialises Class[] with the canonical KlustaKwik random pattern
    // (irand(1, nStartingClusters - 1) per spike).  Set by the chunked
    // RunChunkedCEM driver so each chunk gets a fresh independent random
    // start regardless of the user's -InitMethod flag, which still
    // controls non-chunked CEM and any nested CEMTwoPhase calls outside
    // Phase 1.
    bool chunkInitRandom   = false;
    int  ompTeamSize       = 0;    // 0 = use all OMP threads; set by ParallelK workers

    // Optional per-instance KlustaSave for parallel workers.
    // When non-null, ksv() returns *pKsv instead of the global kSv.
    // Null by default — global kSv used in the normal single-worker path.
    KlustaSave* pKsv       = nullptr;
    // When non-empty, CEMTwoPhase uses these as initial Voronoi centres
    // instead of running InitCentresFarthestPoint.
    // Layout: [nCentres × nDims], spatial dims only (time column = 0).
    std::vector<float> preseedCentres;

    // ── .fil group-channel cache (for in-loop RefeaturizeChangedSpikes) ─
    // The .fil file is sample-interleaved across ALL ADC channels in
    // the recording (NbTotalChannels, typically 32–64).  For one spike
    // group we only need GroupChannelIds (typically 4–8 of those
    // channels).  Reading the full .fil into memory for every
    // refeaturize call is wasteful; instead we read the .fil once
    // sequentially and project just the group's channels into this
    // cache, packed as int16_t [sessionSamples × nChan] in
    // [sample][group-channel] order.
    //
    // Subsequent spike reads index directly:
    //   int16_t v = m_filGroupCache[sampleOffset * nChan + c];
    //
    // Memory footprint for a typical 30-min, 32.5 kHz, 8-channel-per-
    // group session is ~0.9 GB — vs ~7 GB for the full 64-ch file.
    //
    // Lazily populated by EnsureFilGroupCache() on first call; reused
    // across the run.  m_filGroupSessionSamples is the sample count
    // computed from the .fil's byte size; m_filGroupNChan records the
    // nChan that was current at load time (the cache becomes invalid
    // if nChan changes mid-run, which doesn't happen in practice).
    // The std::vector cleans itself up; no explicit dtor needed.
    std::vector<int16_t> m_filGroupCache;
    int64_t              m_filGroupSessionSamples = 0;
    int                  m_filGroupNChan          = 0;

#if defined(KK_HAS_GPU)
    // GPU context — allocated by LoadData() when a device is present.
    // nullptr on chunk sub-objects (K2/K3/Kc) which always run on the CPU.
    // Freed by ~KK() when non-null.
    KK_GPU *gpu = nullptr;

    ~KK() { if (gpu) { gpu->free_all(); delete gpu; } }
#endif

    // ── Rule of three / five: explicit non-copyable, non-movable ─────────────
    // KK owns a `gpu` resource through ~KK(); a default copy would alias
    // the pointer, leading to a double-free when both copies are destroyed.
    // The default move would shallow-copy `gpu` and leave the source's
    // pointer non-null, with the same hazard.
    //
    // The codebase initialises worker KKs via `vector<KK>(N)` (default
    // ctor, no copy/move) and configures them via field assignment or via
    // the `cloneInto(out, ...)` helper.  All currently-needed paths work
    // without copy or move, so we delete both to make accidental copies
    // (or `vector<KK>::push_back`) a compile error rather than a runtime
    // double-free.
    //
    // Default ctor is restored explicitly because = delete on copies/moves
    // would otherwise also suppress the implicit default ctor.
    KK() = default;
    KK(const KK&)            = delete;
    KK& operator=(const KK&) = delete;
    KK(KK&&)            = delete;
    KK& operator=(KK&&) = delete;
};
