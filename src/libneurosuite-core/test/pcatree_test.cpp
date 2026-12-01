// pcatree_test.cpp -- the tree of local per-channel PCA spaces (pcatree.hpp, formats/pct.md).
//
//   * fitNode aligns inside the cluster: on spikes made of one shape jittered by up to 2 samples,
//     the largest eigenvalue of the big channel aligned is a fraction of the one as stored, and
//     the mean shift applied is the jitter's; NEGATIVE CONTROL: maxShift 0 gives the same two
//     spectra and no shift;
//   * a sub-group with its own small bump on a low-amplitude channel separates along that
//     channel's first aligned component;
//   * write / read round-trip (fields, every float), and writing what was read gives the same
//     bytes; an alias node uses its parent's basis; childrenOf;
//   * NEGATIVE CONTROLS: a bad magic, another version, a file cut short, bytes after the last
//     node: not read; an alias without a parent, a node without a whole basis: not written; a
//     window past the record and fewer than 2 spikes: not fitted;
//   * membersHash: order-free, one row changed or missing changes it;
//   * pathForClu: ".clu." -> ".pct.".
// Own main; writes scratch files in the working directory.
#include <neurosuite/core/pcatree.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace pt = neurosuite::pcatree;
namespace fs = std::filesystem;

static int g_fail = 0, g_ran = 0;
static void check(bool ok, const std::string& what)
{
    ++g_ran;
    std::printf("%s %s\n", ok ? "  ok:" : "FAIL:", what.c_str());
    if (!ok) ++g_fail;
}
static std::vector<char> slurp(const std::string& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

namespace {
constexpr int NS = 32, NC = 4;

// One spike: a big biphasic shape on channel 0, a smaller one on 1, small ones on 2 and 3; the
// sub-group has a bump of its own on channel 3.  Jittered by `shift` samples, plus noise.
std::vector<int16_t> spike(int shift, bool subGroup, std::mt19937& rng)
{
    std::normal_distribution<double> noise(0.0, 5.0);
    std::vector<int16_t> r(static_cast<std::size_t>(NS) * NC);
    for (int s = 0; s < NS; ++s) {
        const double t = s - 12 - shift;
        const double shape = -std::exp(-t * t / 4.0) + 0.4 * std::exp(-(t - 5) * (t - 5) / 8.0);
        const double amp[NC] = {1000, 300, 60, 50};
        for (int ch = 0; ch < NC; ++ch) {
            double v = amp[ch] * shape;
            if (ch == 3 && subGroup) { const double u = s - 22 - shift; v += 40 * std::exp(-u * u / 3.0); }
            r[static_cast<std::size_t>(s) * NC + ch] = static_cast<int16_t>(std::lround(v + noise(rng)));
        }
    }
    return r;
}
}  // namespace

int main()
{
    std::mt19937 rng(7);
    std::uniform_int_distribution<int> jitter(-2, 2);
    const int N = 1200;
    std::vector<std::vector<int16_t>> recs;
    std::vector<int> jit;
    std::vector<char> sub;
    std::vector<int64_t> rows, times;
    for (int i = 0; i < N; ++i) {
        jit.push_back(jitter(rng));
        sub.push_back(i % 4 == 0);
        recs.push_back(spike(jit.back(), sub.back(), rng));
        rows.push_back(i);
        times.push_back(1000 + 37 * i);
    }
    const pt::RecordFn record = [&](int64_t r) { return recs[static_cast<std::size_t>(r)].data(); };

    // ── alignment ──
    pt::FitParams p;
    p.nComp = 3; p.recShift = 4; p.data2use = 24; p.maxShift = 4; p.alignChannels = 2;
    pt::Node a;
    std::string err;
    const bool ok = pt::fitNode(record, NS, NC, rows, &times, p, a, &err);
    double meanJit = 0.0;
    for (const int j : jit) meanJit += std::abs(j);
    meanJit /= N;
    check(ok && a.nFit == N && a.nSpikes == N && a.tFirst == 1000 && a.tLast == 1000 + 37 * (N - 1),
          "fitNode: every spike fitted (under maxSpikes), the time span" + (ok ? std::string() : ": " + err));
    const double ratio = ok ? a.evalAligned[0][0] / a.evalStored[0][0] : 1.0;
    check(ok && ratio < 0.1, "aligned, the big channel's largest eigenvalue is a fraction of the one as stored: "
                                 + std::to_string(ratio));
    check(ok && std::fabs(a.meanAbsShift - meanJit) < 0.15,
          "the mean shift applied is the jitter's: " + std::to_string(a.meanAbsShift) + " vs " + std::to_string(meanJit));
    pt::Node b;
    pt::FitParams p0 = p; p0.maxShift = 0;
    const bool ok0 = pt::fitNode(record, NS, NC, rows, &times, p0, b, &err);
    check(ok0 && b.meanAbsShift == 0.f && b.maxShift == 0 && std::fabs(b.evalAligned[0][0] - b.evalStored[0][0]) < 1e-3 * b.evalStored[0][0],
          "NEGATIVE CONTROL: maxShift 0 -- no shift, the same spectrum aligned and as stored");

    // ── a sub-group on a small channel ──
    if (ok) {
        const auto& B = a.basis;
        const int ch = 3, D = B.data2use;
        auto score = [&](int i) {
            double v = 0.0;
            for (int s = 0; s < D; ++s)
                v += (recs[static_cast<std::size_t>(i)][static_cast<std::size_t>(B.recShift + s) * NC + ch] - B.means[ch][static_cast<std::size_t>(s)])
                     * B.evec[ch][static_cast<std::size_t>(s)];
            return v;
        };
        double m1 = 0, m0 = 0, v1 = 0, v0 = 0; int n1 = 0, n0 = 0;
        for (int i = 0; i < N; ++i) { const double x = score(i); if (sub[i]) { m1 += x; ++n1; } else { m0 += x; ++n0; } }
        m1 /= n1; m0 /= n0;
        for (int i = 0; i < N; ++i) { const double x = score(i); if (sub[i]) v1 += (x - m1) * (x - m1); else v0 += (x - m0) * (x - m0); }
        const double d = std::fabs(m1 - m0) / std::sqrt((v1 + v0) / (N - 2));
        check(d > 3.0, "the sub-group separates along channel 3's first aligned component: d' " + std::to_string(d));
    }

    // ── file ──
    pt::Tree t;
    t.method = "stderiv_C5"; t.group = 8; t.nChannels = NC; t.nSamples = NS;
    a.id = 0; a.source = "klusters"; a.session = "s1"; a.action = "ROOT"; a.cluster = -1;
    t.nodes.push_back(a);
    pt::Node c = b; c.id = 1; c.parents = {0}; c.source = "klusters"; c.session = "s1"; c.action = "SPLIT";
    c.step = 4; c.cluster = 12; c.layer = 1; c.status = 1;
    t.nodes.push_back(c);
    pt::Node al; al.id = 2; al.parents = {1}; al.source = "fiber-kit"; al.session = "polish"; al.action = "RENUMBER_PARTIAL";
    al.step = 5; al.cluster = 30; al.nSpikes = c.nSpikes;
    t.nodes.push_back(al);
    const std::string f1 = "pcatree_test.pct", f2 = "pcatree_test2.pct";
    err.clear();
    const bool wrote = pt::write(f1, t, &err);
    check(wrote, "write a root, a node and an alias" + (err.empty() ? std::string() : ": " + err));
    const pt::Tree r = pt::read(f1);
    bool same = r.ok && r.method == t.method && r.group == 8 && r.nChannels == NC && r.nSamples == NS && r.nodes.size() == 3;
    for (std::size_t k = 0; same && k < 3; ++k) {
        const pt::Node &x = t.nodes[k], &y = r.nodes[k];
        same = x.id == y.id && x.parents == y.parents && x.source == y.source && x.session == y.session && x.action == y.action
            && x.step == y.step && x.cluster == y.cluster && x.layer == y.layer && x.status == y.status && x.nSpikes == y.nSpikes
            && x.members == y.members
            && x.nFit == y.nFit && x.tFirst == y.tFirst && x.tLast == y.tLast && x.maxShift == y.maxShift
            && x.meanAbsShift == y.meanAbsShift && x.basis.nCh == y.basis.nCh && x.basis.data2use == y.basis.data2use
            && x.basis.recShift == y.basis.recShift && x.basis.nComp == y.basis.nComp;
        for (int ch = 0; same && ch < x.basis.nCh; ++ch) {
            for (std::size_t s = 0; same && s < x.basis.means[ch].size(); ++s)
                same = static_cast<float>(x.basis.means[ch][s]) == static_cast<float>(y.basis.means[ch][s]);
            for (std::size_t s = 0; same && s < x.basis.evec[ch].size(); ++s)
                same = static_cast<float>(x.basis.evec[ch][s]) == static_cast<float>(y.basis.evec[ch][s]);
            same = same && x.evalAligned[ch] == y.evalAligned[ch] && x.evalStored[ch] == y.evalStored[ch];
        }
    }
    check(same, "read gives back every field and float written" + (r.ok ? std::string() : ": " + r.error));
    check(pt::write(f2, r, &err) && slurp(f1) == slurp(f2), "writing what was read gives the same bytes");
    check(r.basisOf(2) && r.basisOf(2)->id == 1 && r.basisOf(1)->id == 1 && r.childrenOf(0) == std::vector<int64_t>{1}
              && r.childrenOf(1) == std::vector<int64_t>{2} && r.nextId() == 3,
          "an alias uses its parent's basis; childrenOf; nextId");

    // ── NEGATIVE CONTROLS ──
    const std::vector<char> good = slurp(f1);
    auto spit = [](const std::string& p2, const std::vector<char>& v) { std::ofstream(p2, std::ios::binary).write(v.data(), static_cast<std::streamsize>(v.size())); };
    std::vector<char> bad = good; bad[0] = 'X'; spit(f2, bad);
    check(!pt::read(f2).ok, "NEGATIVE CONTROL: a bad magic is not read: " + pt::read(f2).error);
    bad = good; bad[4] = 2; spit(f2, bad);
    check(!pt::read(f2).ok, "NEGATIVE CONTROL: another version is not read: " + pt::read(f2).error);
    bad = good; bad.resize(good.size() - 7); spit(f2, bad);
    check(!pt::read(f2).ok, "NEGATIVE CONTROL: a file cut short is not read: " + pt::read(f2).error);
    bad = good; bad.push_back(0); spit(f2, bad);
    check(!pt::read(f2).ok, "NEGATIVE CONTROL: bytes after the last node: not read: " + pt::read(f2).error);
    // (each refusal's reason checked: it is the one this case is about)
    auto refusedWith = [](bool done, const std::string& why, const std::string& expect) {
        return !done && why.find(expect) != std::string::npos;
    };
    pt::Tree t2 = t; t2.nodes[2].parents.clear();
    std::string why;
    bool done = pt::write(f2, t2, &why);
    check(refusedWith(done, why, "has no parent"), "NEGATIVE CONTROL: an alias without a parent is not written: " + why);
    t2 = t; t2.nodes[1].evalStored.pop_back(); why.clear();
    done = pt::write(f2, t2, &why);
    check(refusedWith(done, why, "no whole basis"), "NEGATIVE CONTROL: a node without a whole basis is not written: " + why);
    pt::Node x;
    pt::FitParams pw = p; pw.recShift = 10; pw.data2use = 30; why.clear();
    done = pt::fitNode(record, NS, NC, rows, nullptr, pw, x, &why);
    check(refusedWith(done, why, "window"), "NEGATIVE CONTROL: a window past the record is not fitted: " + why);
    why.clear();
    done = pt::fitNode(record, NS, NC, std::vector<int64_t>{3}, nullptr, p, x, &why);
    check(refusedWith(done, why, "at least 2"), "NEGATIVE CONTROL: one spike is not fitted: " + why);

    {
        std::vector<int64_t> r1 = {5, 9, 12, 40}, r2 = {40, 12, 9, 5}, r3 = {5, 9, 12, 41}, r4 = {5, 9, 12};
        check(pt::membersHash(r1) == pt::membersHash(r2) && pt::membersHash(r1) != pt::membersHash(r3)
                  && pt::membersHash(r1) != pt::membersHash(r4) && a.members == pt::membersHash(rows),
              "membersHash: the same rows in any order give the same hash; one row different or missing, another");
    }
    check(pt::pathForClu("/d/rat.clu.stderiv_C5.8.cur") == "/d/rat.pct.stderiv_C5.8.cur" && pt::pathForClu("/d.clu.x/rat.fet.1").empty(),
          "pathForClu: .clu. -> .pct. in the file name only");

    fs::remove(f1); fs::remove(f2);
    std::printf("%s (%d checks, %d failed)\n", g_fail ? "FAILED" : "OK", g_ran, g_fail);
    return g_fail ? 1 : 0;
}
