// pcatree.hpp — the tree of local per-channel PCA spaces of a curation (formats/pct.md).
//
// Every step that changes a cluster's members (a merge, a split, a recluster, ...) is a node:
// the per-channel PCA basis fitted on the cluster's spikes as they are after the step, aligned
// inside the cluster first, with every eigenvalue of each channel both aligned and as stored.
// A node's parents are the nodes of the clusters the step took its spikes from, so the file is
// the lineage of the clustering with the space each cluster was seen in.  A step that renames a
// cluster without moving a spike makes an alias node: no basis of its own, its first parent's.
//
//   <base>.pct.<method>.<group>[.<stage>]   named like the .clu it belongs to (".clu." -> ".pct.")
//
// Header-only; writes nothing but the file it is asked to.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef NEUROSUITE_PCATREE_HPP
#define NEUROSUITE_PCATREE_HPP

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "pca_fit.hpp"
#include "pca_projection.hpp"

namespace neurosuite {
namespace pcatree {

inline constexpr char     kMagic[4] = {'P', 'C', 'T', 'R'};
inline constexpr uint32_t kVersion  = 1;

/** One cluster at one step. */
struct Node {
    int64_t id = -1;                       ///< unique in the file
    std::vector<int64_t> parents;          ///< the nodes its spikes came from (empty: a root)
    std::string source;                    ///< who recorded it: "klusters", "fiber-kit"
    std::string session;                   ///< the curation log's session id, or the fiber-kit stage
    std::string action;                    ///< ROOT, OPEN, RESYNC, GROUP, SPLIT, RECLUSTER, ... (Klusters' log names) or a fiber-kit step
    int64_t step = -1;                     ///< the step's index in its session (the log's action_idx)
    int32_t cluster = -1;                  ///< the cluster id after the step (-1: the whole group)
    uint8_t layer = 0;                     ///< 0 parents (.clu), 1 children (.clc)
    uint8_t status = 0;                    ///< 0 kept, 1 undone
    int64_t nSpikes = 0;                   ///< the cluster's spikes after the step
    uint64_t members = 0;                  ///< membersHash of its rows: the cluster, whatever its id later
    int32_t nFit = 0;                      ///< spikes fitted (0: an alias -- its basis is its first parent's)
    int64_t tFirst = 0, tLast = 0;         ///< its first and last spike time (samples)
    int32_t maxShift = 0;                  ///< the alignment's search range (0: fitted as stored)
    float   meanAbsShift = 0.f;            ///< the mean |shift| the alignment applied (samples)
    core::PcaBasis basis;                  ///< fitted on the aligned spikes (nCh 0 for an alias)
    std::vector<std::vector<float>> evalAligned;  ///< [ch][data2use], descending
    std::vector<std::vector<float>> evalStored;   ///< the same of the spikes as stored
    bool alias() const { return nFit == 0; }
};

struct Tree {
    bool ok = false;
    std::string error;
    std::string method;                    ///< the waveform space the bases were fitted in
    int32_t group = 0, nChannels = 0, nSamples = 0;   ///< of the .spk records
    std::vector<Node> nodes;               ///< in the order they were made

    const Node* find(int64_t id) const
    {
        for (const Node& n : nodes) if (n.id == id) return &n;
        return nullptr;
    }
    int64_t nextId() const
    {
        int64_t m = -1;
        for (const Node& n : nodes) m = std::max(m, n.id);
        return m + 1;
    }
    /** The node whose basis @p id uses: itself, or for an alias the first ancestor with one. */
    const Node* basisOf(int64_t id) const
    {
        const Node* n = find(id);
        for (std::size_t guard = 0; n && n->alias() && guard <= nodes.size(); ++guard)
            n = n->parents.empty() ? nullptr : find(n->parents.front());
        return (n && !n->alias()) ? n : nullptr;
    }
    /** The nodes made from @p id, in the order they were made. */
    std::vector<int64_t> childrenOf(int64_t id) const
    {
        std::vector<int64_t> out;
        for (const Node& n : nodes)
            if (std::find(n.parents.begin(), n.parents.end(), id) != n.parents.end()) out.push_back(n.id);
        return out;
    }
};

// ── file ──────────────────────────────────────────────────────────────────

namespace detail {
struct Out {
    std::FILE* f = nullptr;
    bool ok = true;
    void raw(const void* p, std::size_t n) { ok = ok && std::fwrite(p, 1, n, f) == n; }
    template <class T> void put(T v) { raw(&v, sizeof v); }
    void str(const std::string& s) { put(static_cast<uint32_t>(s.size())); raw(s.data(), s.size()); }
    void floats(const std::vector<float>& v, std::size_t n)
    {
        std::vector<float> w(n, 0.f);
        std::copy_n(v.begin(), std::min(n, v.size()), w.begin());
        raw(w.data(), n * sizeof(float));
    }
};
struct In {
    std::FILE* f = nullptr;
    bool ok = true;
    std::uint64_t left = 0;      ///< bytes of the file not read yet: no count read from it may ask for more
    void raw(void* p, std::size_t n)
    {
        ok = ok && n <= left && std::fread(p, 1, n, f) == n;
        if (ok) left -= n;
    }
    template <class T> T get() { T v{}; raw(&v, sizeof v); return v; }
    std::string str()
    {
        const uint32_t n = get<uint32_t>();
        if (!ok || n > (1u << 20) || n > left) { ok = false; return {}; }
        std::string s(n, '\0');
        raw(s.data(), n);
        return s;
    }
    std::vector<float> floats(std::size_t n)
    {
        if (!ok || n > left / sizeof(float)) { ok = false; return {}; }
        std::vector<float> v(n);
        raw(v.data(), n * sizeof(float));
        return v;
    }
};
}  // namespace detail

/** Writes @p tree to @p path (replacing it).  False with @p error when a node is not whole. */
inline bool write(const std::string& path, const Tree& tree, std::string* error = nullptr)
{
    auto fail = [&](const std::string& why) { if (error) *error = why; return false; };
    for (const Node& n : tree.nodes) {
        if (n.alias()) {
            if (n.parents.empty()) return fail("alias node " + std::to_string(n.id) + " has no parent");
            continue;
        }
        const auto& b = n.basis;
        if (!b.valid() || static_cast<int>(b.means.size()) != b.nCh || static_cast<int>(b.evec.size()) != b.nCh
            || static_cast<int>(n.evalAligned.size()) != b.nCh || static_cast<int>(n.evalStored.size()) != b.nCh)
            return fail("node " + std::to_string(n.id) + " has no whole basis");
    }
    detail::Out o;
    o.f = std::fopen(path.c_str(), "wb");
    if (!o.f) return fail("cannot write " + path);
    o.raw(kMagic, 4);
    o.put(kVersion);
    o.str(tree.method);
    o.put(tree.group); o.put(tree.nChannels); o.put(tree.nSamples);
    o.put(static_cast<uint64_t>(tree.nodes.size()));
    for (const Node& n : tree.nodes) {
        o.put(n.id);
        o.put(static_cast<uint32_t>(n.parents.size()));
        for (const int64_t p : n.parents) o.put(p);
        o.str(n.source); o.str(n.session); o.str(n.action);
        o.put(n.step); o.put(n.cluster); o.put(n.layer); o.put(n.status); o.put(static_cast<uint16_t>(0));
        o.put(n.nSpikes); o.put(n.members); o.put(n.nFit); o.put(n.tFirst); o.put(n.tLast); o.put(n.maxShift); o.put(n.meanAbsShift);
        if (n.alias()) continue;
        const auto& b = n.basis;
        o.put(static_cast<int32_t>(b.nCh)); o.put(static_cast<int32_t>(b.data2use)); o.put(static_cast<int32_t>(b.recShift));
        o.put(static_cast<int32_t>(b.nComp)); o.put(static_cast<int32_t>(b.method)); o.put(static_cast<int32_t>(b.nInputChannels));
        const std::size_t D = static_cast<std::size_t>(b.data2use);
        for (int ch = 0; ch < b.nCh; ++ch) {
            const auto& m = b.means[static_cast<std::size_t>(ch)];
            const auto& e = b.evec[static_cast<std::size_t>(ch)];
            o.floats(std::vector<float>(m.begin(), m.end()), D);
            o.floats(std::vector<float>(e.begin(), e.end()), D * static_cast<std::size_t>(b.nComp));
            o.floats(n.evalAligned[static_cast<std::size_t>(ch)], D);
            o.floats(n.evalStored[static_cast<std::size_t>(ch)], D);
        }
    }
    const bool ok = o.ok && std::fflush(o.f) == 0;
    std::fclose(o.f);
    if (!ok) { std::remove(path.c_str()); return fail("cannot write " + path); }
    return true;
}

/** Reads @p path; ok false with error when it is not a whole PCA tree of this version. */
inline Tree read(const std::string& path)
{
    Tree t;
    auto fail = [&](const std::string& why) { t = Tree(); t.error = why; return t; };
    detail::In in;
    in.f = std::fopen(path.c_str(), "rb");
    if (!in.f) return fail("cannot read " + path);
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> closer(in.f, &std::fclose);
    std::error_code ec;
    in.left = static_cast<std::uint64_t>(std::filesystem::file_size(path, ec));
    if (ec) return fail("cannot read " + path);
    char magic[4];
    in.raw(magic, 4);
    if (!in.ok || std::memcmp(magic, kMagic, 4) != 0) return fail(path + " is not a PCA tree");
    const uint32_t version = in.get<uint32_t>();
    if (version != kVersion) return fail(path + ": version " + std::to_string(version) + " is not read");
    t.method = in.str();
    t.group = in.get<int32_t>(); t.nChannels = in.get<int32_t>(); t.nSamples = in.get<int32_t>();
    const uint64_t n = in.get<uint64_t>();
    if (!in.ok || n > (1u << 24)) return fail(path + ": bad node count");
    // A node takes at least kMinNodeBytes: a count the file cannot hold is refused before anything
    // is allocated for it (a damaged header must not ask for gigabytes).
    constexpr std::uint64_t kMinNodeBytes = 84;
    if (n > in.left / kMinNodeBytes) return fail(path + " is cut short");
    t.nodes.reserve(static_cast<std::size_t>(n));
    for (uint64_t k = 0; k < n && in.ok; ++k) {
        Node x;
        x.id = in.get<int64_t>();
        const uint32_t np = in.get<uint32_t>();
        if (!in.ok || np > (1u << 16) || np > in.left / sizeof(int64_t)) return fail(path + ": bad parent count");
        for (uint32_t j = 0; j < np; ++j) x.parents.push_back(in.get<int64_t>());
        x.source = in.str(); x.session = in.str(); x.action = in.str();
        x.step = in.get<int64_t>(); x.cluster = in.get<int32_t>(); x.layer = in.get<uint8_t>(); x.status = in.get<uint8_t>();
        (void)in.get<uint16_t>();
        x.nSpikes = in.get<int64_t>(); x.members = in.get<uint64_t>(); x.nFit = in.get<int32_t>(); x.tFirst = in.get<int64_t>(); x.tLast = in.get<int64_t>();
        x.maxShift = in.get<int32_t>(); x.meanAbsShift = in.get<float>();
        if (in.ok && !x.alias()) {
            auto& b = x.basis;
            b.nCh = in.get<int32_t>(); b.data2use = in.get<int32_t>(); b.recShift = in.get<int32_t>();
            b.nComp = in.get<int32_t>(); b.method = static_cast<core::Method>(in.get<int32_t>()); b.nInputChannels = in.get<int32_t>();
            b.centered = true;
            if (!in.ok || b.nCh < 1 || b.nCh > 1024 || b.data2use < 1 || b.data2use > 65536 || b.nComp < 1 || b.nComp > b.data2use)
                return fail(path + ": node " + std::to_string(x.id) + " has a bad basis geometry");
            const std::size_t D = static_cast<std::size_t>(b.data2use);
            const std::uint64_t basisBytes = static_cast<std::uint64_t>(b.nCh) * D * (static_cast<std::uint64_t>(b.nComp) + 3) * sizeof(float);
            if (basisBytes > in.left) return fail(path + " is cut short");
            for (int ch = 0; ch < b.nCh && in.ok; ++ch) {
                const std::vector<float> m = in.floats(D), e = in.floats(D * static_cast<std::size_t>(b.nComp));
                b.means.emplace_back(m.begin(), m.end());
                b.evec.emplace_back(e.begin(), e.end());
                x.evalAligned.push_back(in.floats(D));
                x.evalStored.push_back(in.floats(D));
            }
        }
        if (in.ok) t.nodes.push_back(std::move(x));
    }
    if (!in.ok) return fail(path + " is cut short");
    if (std::fgetc(in.f) != EOF) return fail(path + " has bytes after its last node");
    t.ok = true;
    return t;
}

/** A cluster's identity by its members: a hash of its rows (0-based) that does not depend on
 *  their order or on the cluster's id, so a cluster renamed, or brought back by an undo, is
 *  found again.  Sum of a 64-bit mix of each row, plus the count. */
inline uint64_t membersHash(const std::vector<int64_t>& rows)
{
    uint64_t h = 0;
    for (const int64_t r : rows) {
        uint64_t z = static_cast<uint64_t>(r) + 0x9E3779B97F4A7C15ull;    // splitmix64
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        h += z ^ (z >> 31);
    }
    return h ^ (static_cast<uint64_t>(rows.size()) * 0xD6E8FEB86659FD93ull);
}

// ── fitting ───────────────────────────────────────────────────────────────

struct FitParams {
    int nComp = 3;              ///< components per channel
    int recShift = 0;           ///< the window: [recShift, recShift + data2use) of each record
    int data2use = 0;           ///< 0: the whole record
    int maxShift = 4;           ///< alignment search, samples either way (0: fit as stored)
    int alignChannels = 2;      ///< the cluster's largest channels the alignment matches on
    int maxSpikes = 3000;       ///< fitted on at most this many, evenly through the rows
    core::Method method = core::Method::Standard;
    int nInputChannels = 0;
};

/** Record @p row of the .spk: nSamples x nChannels int16, channel fastest. */
using RecordFn = std::function<const int16_t*(int64_t row)>;

/** Fits @p out's basis (and both eigenvalue spectra) on @p rows (ascending), aligned inside
 *  them: each spike is shifted by up to maxShift samples to best match (least squares) the mean
 *  of the others on the cluster's alignChannels largest channels, twice; a sample shifted past
 *  the record's end takes the record's edge value.  @p times (all rows', or null) gives the
 *  time span.  Fills basis, evalAligned, evalStored, nFit, maxShift, meanAbsShift, nSpikes,
 *  members, tFirst, tLast; the identity fields are the caller's. */
inline bool fitNode(const RecordFn& record, int nSamples, int nChannels, const std::vector<int64_t>& rows,
                    const std::vector<int64_t>* times, const FitParams& p, Node& out, std::string* error = nullptr)
{
    auto fail = [&](const std::string& why) { if (error) *error = why; return false; };
    if (nSamples < 1 || nChannels < 1) return fail("no record geometry");
    if (rows.size() < 2) return fail("a node needs at least 2 spikes");
    const int D = p.data2use > 0 ? p.data2use : nSamples;
    if (p.recShift < 0 || p.recShift + D > nSamples) return fail("the window does not fit the records");
    out.nSpikes = static_cast<int64_t>(rows.size());
    out.members = membersHash(rows);
    if (times && !times->empty()) {
        out.tFirst = std::numeric_limits<int64_t>::max(); out.tLast = std::numeric_limits<int64_t>::min();
        for (const int64_t r : rows) {
            if (r < 0 || r >= static_cast<int64_t>(times->size())) continue;
            out.tFirst = std::min(out.tFirst, (*times)[static_cast<std::size_t>(r)]);
            out.tLast = std::max(out.tLast, (*times)[static_cast<std::size_t>(r)]);
        }
    }
    // evenly through the rows
    const std::size_t n = std::min<std::size_t>(rows.size(), static_cast<std::size_t>(std::max(2, p.maxSpikes)));
    std::vector<const int16_t*> rec(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t k = static_cast<std::size_t>(static_cast<double>(i) * rows.size() / n);
        rec[i] = record(rows[k]);
        if (!rec[i]) return fail("a record could not be read");
    }
    auto at = [&](std::size_t i, int s, int ch) {
        s = std::clamp(s, 0, nSamples - 1);
        return static_cast<double>(rec[i][static_cast<std::size_t>(s) * nChannels + ch]);
    };
    std::vector<int> shift(n, 0);
    const int m = std::max(0, p.maxShift);
    if (m > 0) {
        for (int pass = 0; pass < 2; ++pass) {
            // the mean of the spikes as now aligned, and its largest channels (peak to peak in the window)
            std::vector<double> tmpl(static_cast<std::size_t>(D) * nChannels, 0.0);
            for (std::size_t i = 0; i < n; ++i)
                for (int s = 0; s < D; ++s)
                    for (int ch = 0; ch < nChannels; ++ch)
                        tmpl[static_cast<std::size_t>(s) * nChannels + ch] += at(i, p.recShift + s + shift[i], ch);
            for (double& v : tmpl) v /= static_cast<double>(n);
            std::vector<std::pair<double, int>> ptp;
            for (int ch = 0; ch < nChannels; ++ch) {
                double lo = tmpl[static_cast<std::size_t>(ch)], hi = lo;
                for (int s = 0; s < D; ++s) {
                    lo = std::min(lo, tmpl[static_cast<std::size_t>(s) * nChannels + ch]);
                    hi = std::max(hi, tmpl[static_cast<std::size_t>(s) * nChannels + ch]);
                }
                ptp.emplace_back(hi - lo, ch);
            }
            std::sort(ptp.begin(), ptp.end(), [](const auto& a, const auto& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
            const int k = std::clamp(p.alignChannels, 1, nChannels);
            for (std::size_t i = 0; i < n; ++i) {
                double best = std::numeric_limits<double>::max();
                int bestShift = 0;
                for (int d = -m; d <= m; ++d) {
                    double e = 0.0;
                    for (int c = 0; c < k; ++c) {
                        const int ch = ptp[static_cast<std::size_t>(c)].second;
                        for (int s = 0; s < D; ++s) {
                            const double r = at(i, p.recShift + s + d, ch) - tmpl[static_cast<std::size_t>(s) * nChannels + ch];
                            e += r * r;
                        }
                    }
                    if (e < best - 1e-9 || (std::fabs(e - best) <= 1e-9 && std::abs(d) < std::abs(bestShift))) { best = e; bestShift = d; }
                }
                shift[i] = bestShift;
            }
        }
    }
    double sumShift = 0.0;
    for (const int s : shift) sumShift += std::abs(s);
    std::vector<std::vector<double>> ea, es;
    core::PcaBasis basis;
    if (!core::fitPca(static_cast<int>(n), nChannels, D, p.recShift, p.nComp,
                      [&](int i, int ch, int s) { return at(static_cast<std::size_t>(i), p.recShift + s + shift[static_cast<std::size_t>(i)], ch); },
                      basis, p.method, p.nInputChannels, &ea))
        return fail("the aligned basis could not be fitted");
    core::PcaBasis stored;
    if (!core::fitPca(static_cast<int>(n), nChannels, D, p.recShift, 1,
                      [&](int i, int ch, int s) { return at(static_cast<std::size_t>(i), p.recShift + s, ch); },
                      stored, p.method, p.nInputChannels, &es))
        return fail("the spectrum as stored could not be fitted");
    out.basis = std::move(basis);
    out.evalAligned.assign(static_cast<std::size_t>(nChannels), {});
    out.evalStored.assign(static_cast<std::size_t>(nChannels), {});
    for (int ch = 0; ch < nChannels; ++ch) {
        out.evalAligned[static_cast<std::size_t>(ch)].assign(ea[static_cast<std::size_t>(ch)].begin(), ea[static_cast<std::size_t>(ch)].end());
        out.evalStored[static_cast<std::size_t>(ch)].assign(es[static_cast<std::size_t>(ch)].begin(), es[static_cast<std::size_t>(ch)].end());
    }
    out.nFit = static_cast<int32_t>(n);
    out.maxShift = m;
    out.meanAbsShift = static_cast<float>(sumShift / static_cast<double>(n));
    return true;
}

/** The pcatree path of a cluster file: ".clu." swapped for ".pct." in its name ("" without one). */
inline std::string pathForClu(const std::string& cluPath)
{
    const std::size_t slash = cluPath.find_last_of("/\\");
    const std::size_t at = cluPath.rfind(".clu.");
    if (at == std::string::npos || (slash != std::string::npos && at < slash)) return {};
    return cluPath.substr(0, at) + ".pct." + cluPath.substr(at + 5);
}

}  // namespace pcatree
}  // namespace neurosuite

#endif  // NEUROSUITE_PCATREE_HPP
