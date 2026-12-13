// golden_formats_test.cpp — reference files for the template-library formats.
//
// test/golden/ holds one small file per format, written by neurofileio's C++
// writers: golden.wti.1 (v1), golden.wti.2 (v2, with parents),
// golden.wtf.standard.1, golden.wtl.1 (v2 summaries), golden.eap.1,
// golden.tcl.1, golden.spkc.standard.1, golden.rsf.1, and for the stage files
// golden.spkx.standard.1, golden.spkr.standard.1, golden.fetr.standard.1 and
// golden.addrows.1.rs (an added-rows index).  rsf_cut_case.* is a recording,
// times with sub-sample offsets and the windows cut there.  spkc_fit_cases.bin (written by
// fiber-kit) holds collision records and the partner fit expected of them.  fk.wti.1, fk.wti.2 and fk.wtl.1 (v1, spike lists) are written
// by fiber-kit's neuro_io.  fiber-kit ships byte-identical copies of all of
// them (test/test_golden_formats.py); neurobox ships those it reads
// (tests/contract/golden/); contract.yaml records their hashes.
//
// This test writes the golden.* content again and checks it is byte-identical
// to the committed files (so a writer change shows up here), then reads every
// committed file, fk.* included, and checks every field.
//
//     core_test_golden_formats <golden dir>            check
//     core_test_golden_formats <golden dir> --write    regenerate golden.* (then update
//                                                      both contract.yaml files
//                                                      and fiber-kit's copies)
//
// The content is spelled out once here and once in fiber-kit's test; keep the
// two in step.
#include "neurosuite/core/addedrows.hpp"
#include "neurosuite/core/decollide_fit.hpp"
#include "neurosuite/core/pcatree.hpp"
#include "neurosuite/core/spike_extract.hpp"
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <neurosuite/core/neurofileio.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace nf = neurofileio;
namespace fs = std::filesystem;

static int fails = 0;
static void check(bool ok, const std::string& what) {
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++fails; }
}

static constexpr int NS = 4, NCH = 2;

static nf::WtiIndex wti(bool withParents) {
    nf::WtiIndex x;
    x.nSamples = NS; x.nChannels = NCH; x.peakSample = 1; x.sr = 20000.0;
    auto row = [](int r, int u, const char* link, int bin, double a, double b, int64_t n, int parent) {
        nf::WtiRow w; w.row = r; w.unitId = u; w.link = link; w.bin = bin;
        w.a = a; w.b = b; w.nSpikes = n; w.parent = parent; return w;
    };
    x.rows = {row(0, 7, "drift", 0, 0.0,   120.5,  540, -1),
              row(1, 7, "drift", 1, 120.5, 241.25, 0,   withParents ? 0 : -1),
              row(2, 9, "adapt", 0, 1.5,   2.75,   33,  -1)};
    if (withParents) x.rows.push_back(row(3, 7, "collision", 0, 0.0, 120.5, 12, 0));
    return x;
}

static std::vector<int16_t> wtf() {
    return {0, 1, -1, 32767, -32768, 100, -100, 7,          // record 0
            -5, -4, -3, -2, -1, 0, 1, 2,                    // record 1
            1000, -2000, 3000, -4000, 5000, -6000, 7000, -8000};
}

static nf::WtlForest wtl() {
    nf::WtlForest f;
    f.nSamples = NS; f.nChannels = NCH;
    auto node = [](int id, int cls, const char* kind, int parent, double a, double b, int64_t count,
                   std::vector<float> mean, std::vector<float> sd) {
        nf::WtlNode n; n.node = id; n.classId = cls; n.kind = kind; n.parent = parent;
        n.a = a; n.b = b; n.count = count; n.mean = std::move(mean); n.std = std::move(sd); return n;
    };
    f.nodes = {node(0, 7, "drift-root", -1, 0.0, 120.5, 540,
                    {0.1f, -1.5f, 1e-3f, 1234.5678f, -0.0f, 3.0f, -250.25f, 1e-7f},
                    {2.1f, 3.0f, 0.5f, 10.75f, 0.0f, 1e-4f, 7.0f, 0.333333f}),
               node(1, 7, "adapt-leaf", 0, 1.5, 2.75, 0, {}, {}),
               node(2, 9, "drift-root", -1, 241.25, 360.0, 3,
                    {-1.0f, -2.0f, -3.0f, -4.0f, 5.0f, 6.0f, 7.0f, 8.0f},
                    {1.0f, 1.0f, 1.0f, 1.0f, 2.0f, 2.0f, 2.0f, 2.0f})};
    return f;
}

static const int EAP_N = 5, EAP_T = 4, EAP_GROUP = 1;
static const uint32_t EAP_FLAGS = 3;
static std::vector<int8_t> eap() {
    const int8_t A = nf::EAP_ABSENT;
    return {0, A, A, A,
            A, 2, A, A,
            -3, A, 127, A,
            A, A, A, -127,
            1, -1, A, 0};
}

static nf::TclRegistry tcl() {
    nf::TclRegistry r = nf::initTcl(5);
    r.entries[0].status = nf::TclStatus::Active; r.entries[0].label = "CA1 pyr a";
    r.entries[0].provenanceClu = 23; r.entries[0].provenanceStage = "gt"; r.entries[0].created = "2026-10-02";
    r.entries[2].status = nf::TclStatus::Tomb; r.entries[2].label = "old"; r.entries[2].provenanceClu = 4;
    r.entries[3].status = nf::TclStatus::Merged; r.entries[3].mergedInto = 0; r.entries[3].label = "x";
    r.entries[4].status = nf::TclStatus::Active; r.entries[4].provenanceClu = 0;
    return r;
}

// A sparse .spkc over 9 spikes: rows 1, 4 and 8, with the extreme sample values.
static const int SPKC_N = 9, SPKC_GROUP = 1;
static const uint32_t SPKC_FLAGS = 2;
static nf::SpkcFile spkc() {
    nf::SpkcFile f;
    f.nSpikes = SPKC_N; f.nSamples = NS; f.nChannels = NCH; f.group = SPKC_GROUP; f.flags = SPKC_FLAGS;
    f.rows = {1, 4, 8};
    for (int k = 0; k < 3 * NS * NCH; ++k) f.waveforms.push_back(static_cast<int16_t>((k * 37) % 211 - 100));
    f.waveforms[5] = -32768;
    f.waveforms[18] = 32767;
    f.ok = true;
    return f;
}

// golden.pct.1: a tree of local PCA spaces whose every value is exact in float32 -- a ROOT, a
// node from it (children layer, undone), and an alias of both made by fiber-kit.
namespace pt = neurosuite::pcatree;
static pt::Tree pctTree() {
    pt::Tree t;
    t.method = "standard"; t.group = 1; t.nChannels = NCH; t.nSamples = NS;
    auto basis = [](double s) {
        neurosuite::core::PcaBasis b;
        b.nCh = NCH; b.data2use = 3; b.recShift = 1; b.nComp = 2; b.centered = true;
        b.method = neurosuite::core::Method::Standard; b.nInputChannels = 0;
        for (int ch = 0; ch < NCH; ++ch) {
            b.means.push_back({1.5 * s + ch, -2.25 * s, 0.125 * s - ch});
            b.evec.push_back({0.5, -0.5, 0.75, 0.25 * s, 0.625, -0.125 * ch});
        }
        return b;
    };
    pt::Node r;
    r.id = 0; r.source = "klusters"; r.session = "ab12cd34"; r.action = "ROOT"; r.step = -1; r.cluster = -1;
    r.nSpikes = 9; r.members = pt::membersHash({0, 1, 2, 3, 4, 5, 6, 7, 8}); r.nFit = 9; r.tFirst = 100; r.tLast = 900;
    r.basis = basis(1.0);
    r.evalAligned = {{9.5f, 2.25f, 0.5f}, {4.0f, 1.0f, 0.25f}};
    r.evalStored = r.evalAligned;
    t.nodes.push_back(r);
    pt::Node g;
    g.id = 1; g.parents = {0}; g.source = "klusters"; g.session = "ab12cd34"; g.action = "GROUP"; g.step = 3;
    g.cluster = 5; g.layer = 1; g.status = 1; g.nSpikes = 4; g.members = pt::membersHash({1, 4, 6, 8}); g.nFit = 4;
    g.tFirst = 200; g.tLast = 800; g.maxShift = 4; g.meanAbsShift = 0.75f;
    g.basis = basis(-2.0);
    g.evalAligned = {{3.5f, 0.5f, 0.125f}, {2.0f, 0.75f, 0.0f}};
    g.evalStored = {{12.0f, 0.5f, 0.125f}, {6.5f, 0.75f, 0.0f}};
    t.nodes.push_back(g);
    pt::Node a;
    a.id = 2; a.parents = {1, 0}; a.source = "fiber-kit"; a.session = "polish"; a.action = "fiber-polish"; a.step = 0;
    a.cluster = 7; a.nSpikes = 4; a.members = g.members; a.tFirst = 200; a.tLast = 800;
    t.nodes.push_back(a);
    return t;
}

// pct_fit_case.spk / .pct: records both repositories fit the same node on, and that node as
// pcatree::fitNode fits it.  The records are integers from a formula (no floating point), so
// they are the same bytes wherever this runs; the fit is compared within a tolerance.
static constexpr int FIT_N = 120, FIT_NS = 24, FIT_NC = 4;
static std::vector<int16_t> fitRecords() {
    std::vector<int16_t> r(static_cast<size_t>(FIT_N) * FIT_NS * FIT_NC);
    const int amp[FIT_NC] = {16, 5, 1, 1};
    for (int i = 0; i < FIT_N; ++i) {
        const int jit = (i * 37 % 5) - 2;
        for (int s = 0; s < FIT_NS; ++s) {
            const int t = s - 10 - jit;
            const int base = (t >= -4 && t <= 4) ? -(64 - 4 * t * t) : (t > 4 && t <= 10) ? 2 * (t - 4) * (10 - t) : 0;
            for (int ch = 0; ch < FIT_NC; ++ch) {
                int v = amp[ch] * base;
                const int u = s - 18 - jit;
                if (ch == 3 && i % 4 == 0) v += u == 0 ? 24 : (u == 1 || u == -1) ? 12 : 0;
                v += (i * 7 + s * 3 + ch * 5) % 11 - 5;
                r[(static_cast<size_t>(i) * FIT_NS + s) * FIT_NC + ch] = static_cast<int16_t>(v);
            }
        }
    }
    return r;
}
static pt::Tree fitTree(const std::vector<int16_t>& rec) {
    pt::Tree t;
    t.method = "raw"; t.group = 1; t.nChannels = FIT_NC; t.nSamples = FIT_NS;
    const pt::RecordFn record = [&](int64_t row) { return rec.data() + static_cast<size_t>(row) * FIT_NS * FIT_NC; };
    std::vector<int64_t> all, some;
    for (int i = 0; i < FIT_N; ++i) { all.push_back(i); if (i % 3) some.push_back(i); }
    pt::FitParams p;
    p.nComp = 3; p.recShift = 2; p.data2use = 20; p.alignChannels = 2; p.maxSpikes = 3000;
    pt::Node r, g;
    p.maxShift = 0;
    pt::fitNode(record, FIT_NS, FIT_NC, all, nullptr, p, r);
    r.id = 0; r.source = "klusters"; r.action = "ROOT";
    p.maxShift = 3;
    pt::fitNode(record, FIT_NS, FIT_NC, some, nullptr, p, g);
    g.id = 1; g.parents = {0}; g.source = "klusters"; g.action = "GROUP"; g.cluster = 2;
    t.nodes = {r, g};
    return t;
}
static bool writeFitCase(const fs::path& d) {
    const std::vector<int16_t> rec = fitRecords();
    std::ofstream out(d / "pct_fit_case.spk", std::ios::binary);
    out.write(reinterpret_cast<const char*>(rec.data()), static_cast<std::streamsize>(rec.size() * sizeof(int16_t)));   // reinterpret_cast: raw int16 records
    out.close();
    return static_cast<bool>(out) && pt::write((d / "pct_fit_case.pct").string(), fitTree(rec));
}

// golden.rsf.1: offsets exact in float32, both ends of the range.
static nf::RsfFile rsf() {
    nf::RsfFile f;
    f.group = 3;
    f.offsets = {0.0f, 0.25f, -0.5f, 0.5f, -0.125f, 0.375f, 0.0f};
    return f;
}

// The stage files: values from integer formulas, both int16 ends among them.
// golden.spkx.standard.1: two extended records (margin 2) of a 9-row .spk, one made from row 1.
static nf::SpkxFile spkx() {
    nf::SpkxFile f;
    f.nSpikes = 9; f.nSamples = NS; f.nChannels = NCH; f.margin = 2; f.group = 1;
    f.rows = {2, 7}; f.times = {300, 905}; f.sources = {1, -1};
    const int len = (NS + 4) * NCH;
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < len; ++i) f.records.push_back(static_cast<int16_t>((k * 37 + i * 11) % 301 - 150));
    f.records[3] = -32768; f.records[len + 5] = 32767;
    return f;
}
// golden.spkr.standard.1: three residual records, one of each kind.
static nf::SpkrFile spkr() {
    nf::SpkrFile f;
    f.nSpikes = 9; f.nSamples = NS; f.nChannels = NCH; f.group = 1;
    f.rows = {1, 4, 8}; f.offsets = {-3, 5, 0}; f.classes = {2, -1, 0};
    f.kinds = {0, 1, 2}; f.twins = {-1, 6, 1};
    for (int i = 0; i < 3 * NS * NCH; ++i) f.waveforms.push_back(static_cast<int16_t>((i * 53) % 199 - 99));
    f.waveforms[0] = 32767; f.waveforms[9] = -32768;
    return f;
}
// golden.fetr.standard.1: the features of those three records, 3 columns, the time last.
static nf::FetrFile fetr() {
    nf::FetrFile f;
    f.nSpikes = 9; f.nFeatures = 3; f.group = 1;
    f.rows = {1, 4, 8};
    f.values = {-7, 12, 97, 2147483648LL, -2147483649LL, 405, 0, -1, 800};
    return f;
}
// golden.addrows.1.rs: stage rs of group 1 keeps 3 added rows among 6 of the group,
// at stage rows 1, 4 and 5 (formats/addedrows.md's example shape).
static neurosuite::addedrows::Index addrows() {
    neurosuite::addedrows::Index i;
    i.nShared = 6; i.positions = {1, 4, 5}; i.ok = true;
    return i;
}

// rsf_cut_case.fil / .res / .rsf / .spk: a recording from an integer formula, spike times
// with sub-sample offsets, and the windows extractSpikeWindows cuts there (raw, base rate).
// fiber-kit's neuro_io.cut_fractional must cut the same bytes.
static constexpr int RC_T = 600, RC_TC = 5, RC_NS = 16, RC_PEAK = 6;
static const std::vector<int> kRcChans = {4, 1, 2};
static std::vector<int16_t> rcFil() {
    std::vector<int16_t> f(static_cast<size_t>(RC_T) * RC_TC);
    for (int t = 0; t < RC_T; ++t)
        for (int ch = 0; ch < RC_TC; ++ch) {
            const int u = (t * (ch + 3)) % 97 - 48;                 // a triangle-ish wave
            const int w = ((t / 7 + ch) % 5) * 40 - 80;
            f[static_cast<size_t>(t) * RC_TC + ch] = static_cast<int16_t>(u * 25 + w + ((t * 13 + ch * 7) % 9) - 4);
        }
    return f;
}
static std::vector<int64_t> rcRes() { return {RC_PEAK, RC_PEAK + 1, 40, 41, 120, 233, 400, RC_T - RC_NS + RC_PEAK}; }
static std::vector<float>   rcOff() { return {0.25f, -0.5f, 0.5f, 0.0f, -0.375f, 0.125f, 0.4375f, -0.25f}; }
static std::vector<int16_t> rcCut(const fs::path& filPath) {
    const std::vector<int64_t> ts = rcRes();
    const std::vector<float> off = rcOff();
    neurosuite::core::SpikeWindowSpec spec;
    spec.nSamp = RC_NS; spec.peakSample = RC_PEAK; spec.totalNbChannels = RC_TC;
    spec.groupChannels = kRcChans.data(); spec.nChan = static_cast<int>(kRcChans.size());
    spec.offsets = off.data();
    std::vector<int16_t> out;
    std::FILE* f = std::fopen(filPath.string().c_str(), "rb");
    if (!f) return out;
    neurosuite::core::extractSpikeWindows(f, static_cast<int64_t>(ts.size()), spec,
        [&](int64_t i) { return ts[static_cast<size_t>(i)]; },
        [&](int64_t, const int16_t* r) { out.insert(out.end(), r, r + RC_NS * kRcChans.size()); });
    std::fclose(f);
    return out;
}
static bool writeRsfCase(const fs::path& d) {
    const std::vector<int16_t> fil = rcFil();
    {
        std::ofstream o(d / "rsf_cut_case.fil", std::ios::binary);
        o.write(reinterpret_cast<const char*>(fil.data()), static_cast<std::streamsize>(fil.size() * 2));   // reinterpret_cast: raw int16
    }
    const std::vector<int64_t> ts = rcRes();
    {
        std::ofstream o(d / "rsf_cut_case.res", std::ios::binary);
        o.write(reinterpret_cast<const char*>(ts.data()), static_cast<std::streamsize>(ts.size() * 8));     // reinterpret_cast: raw int64
    }
    nf::RsfFile r;
    r.group = 1;
    r.offsets = rcOff();
    if (!nf::writeRsf((d / "rsf_cut_case.rsf").string(), r)) return false;
    const std::vector<int16_t> spk = rcCut(d / "rsf_cut_case.fil");
    std::ofstream o(d / "rsf_cut_case.spk", std::ios::binary);
    o.write(reinterpret_cast<const char*>(spk.data()), static_cast<std::streamsize>(spk.size() * 2));        // reinterpret_cast: raw int16
    return static_cast<bool>(o) && !spk.empty();
}

static bool writeAll(const fs::path& d) {
    const std::string b = (d / "golden").string();
    return nf::writeWti(b + ".wti.1", wti(false))
        && nf::writeWti(b + ".wti.2", wti(true))
        && nf::writeSpk(b + ".wtf.standard.1", NS, NCH, wtf())
        && nf::writeWtl(b + ".wtl.1", wtl())
        && nf::writeEap(b + ".eap.1", EAP_N, EAP_T, EAP_GROUP, EAP_FLAGS, eap())
        && nf::writeTcl(b + ".tcl.1", tcl())
        && nf::writeSpkc(b + ".spkc.standard.1", spkc())
        && pt::write(b + ".pct.1", pctTree())
        && nf::writeRsf(b + ".rsf.1", rsf())
        && nf::writeSpkx(b + ".spkx.standard.1", spkx())
        && nf::writeSpkr(b + ".spkr.standard.1", spkr())
        && nf::writeFetr(b + ".fetr.standard.1", fetr())
        && neurosuite::addedrows::writeIndex(b + ".addrows.1.rs", addrows());
}

static const char* const kFiles[] = {"golden.wti.1", "golden.wti.2", "golden.wtf.standard.1",
                                     "golden.wtl.1", "golden.eap.1", "golden.tcl.1",
                                     "golden.spkc.standard.1", "golden.pct.1", "golden.rsf.1",
                                     "golden.spkx.standard.1", "golden.spkr.standard.1",
                                     "golden.fetr.standard.1", "golden.addrows.1.rs"};

static std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

static void checkWti(const nf::WtiIndex& got, const nf::WtiIndex& want, int version, const std::string& n) {
    check(got.ok, n + ": reads");
    check(got.version == version, n + ": version " + std::to_string(got.version));
    check(got.nSamples == NS && got.nChannels == NCH && got.peakSample == 1 && got.sr == 20000.0,
          n + ": header");
    check(got.rows.size() == want.rows.size(), n + ": row count");
    for (size_t i = 0; i < got.rows.size() && i < want.rows.size(); ++i) {
        const auto &g = got.rows[i], &w = want.rows[i];
        check(g.row == w.row && g.unitId == w.unitId && g.link == w.link && g.bin == w.bin
                  && g.a == w.a && g.b == w.b && g.nSpikes == w.nSpikes && g.parent == w.parent,
              n + ": row " + std::to_string(i));
    }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: %s <golden dir> [--write]\n", argv[0]); return 2; }
    const fs::path golden = argv[1];
    if (argc > 2 && std::string(argv[2]) == "--write") {
        fs::create_directories(golden);
        if (!writeAll(golden) || !writeFitCase(golden) || !writeRsfCase(golden)) { std::printf("cannot write into %s\n", golden.c_str()); return 1; }
        std::printf("wrote the golden files into %s\n", golden.c_str());
        return 0;
    }

    // 1. The writers still produce the committed bytes.
    const fs::path tmp = fs::temp_directory_path() / ("golden_formats_" + std::to_string(std::random_device{}()));
    fs::create_directories(tmp);
    check(writeAll(tmp), "write into a temporary directory");
    for (const char* f : kFiles) {
        const std::string want = slurp(golden / f);
        check(!want.empty(), std::string(f) + ": committed file present");
        check(slurp(tmp / f) == want, std::string(f) + ": the C++ writer reproduces the committed bytes");
    }
    fs::remove_all(tmp);

    // 2. The readers read every field back.
    const std::string b = (golden / "golden").string();
    checkWti(nf::readWti(b + ".wti.1"), wti(false), 1, "golden.wti.1");
    checkWti(nf::readWti(b + ".wti.2"), wti(true), 2, "golden.wti.2");

    const nf::SpkFile s = nf::readSpk(b + ".wtf.standard.1", NS, NCH);
    check(s.ok && s.nSpikes == 3 && s.samples == wtf(), "golden.wtf.standard.1: 3 records, every sample");

    const nf::WtlForest gw = nf::readWtl(b + ".wtl.1"), ww = wtl();
    check(gw.ok && gw.version == 2 && gw.nSamples == NS && gw.nChannels == NCH, "golden.wtl.1: header");
    check(gw.nodes.size() == ww.nodes.size(), "golden.wtl.1: node count");
    for (size_t i = 0; i < gw.nodes.size() && i < ww.nodes.size(); ++i) {
        const auto &g = gw.nodes[i], &w = ww.nodes[i];
        check(g.node == w.node && g.classId == w.classId && g.kind == w.kind && g.parent == w.parent
                  && g.a == w.a && g.b == w.b && g.count == w.count,
              "golden.wtl.1: node " + std::to_string(i) + " fields");
        check(g.mean == w.mean && g.std == w.std,
              "golden.wtl.1: node " + std::to_string(i) + " mean/std exactly (round-trip precision)");
    }

    const nf::EapFile e = nf::readEap(b + ".eap.1");
    check(e.ok && e.nSpikes == EAP_N && e.nClasses == EAP_T && e.group == EAP_GROUP
              && e.flags == EAP_FLAGS && e.cells == eap(),
          "golden.eap.1: header and every cell");

    const nf::TclRegistry gt = nf::readTcl(b + ".tcl.1"), wt = tcl();
    check(gt.ok && gt.version == 1 && gt.nClasses == 5 && gt.entries.size() == 5, "golden.tcl.1: header");
    for (size_t i = 0; i < gt.entries.size() && i < wt.entries.size(); ++i) {
        const auto &g = gt.entries[i], &w = wt.entries[i];
        check(g.col == w.col && g.status == w.status && g.label == w.label
                  && g.provenanceClu == w.provenanceClu && g.provenanceStage == w.provenanceStage
                  && g.created == w.created && g.mergedInto == w.mergedInto,
              "golden.tcl.1: entry " + std::to_string(i));
    }

    const nf::SpkcFile gs = nf::readSpkc(b + ".spkc.standard.1"), ws = spkc();
    check(gs.ok && gs.nSpikes == SPKC_N && gs.nSamples == NS && gs.nChannels == NCH
              && gs.group == SPKC_GROUP && gs.flags == SPKC_FLAGS,
          "golden.spkc.standard.1: header");
    check(gs.rows == ws.rows && gs.waveforms == ws.waveforms, "golden.spkc.standard.1: the index and every sample");
    check(nf::spkcFind(gs, 4) == 1 && nf::spkcFind(gs, 5) == -1, "golden.spkc.standard.1: a listed row is found, another is not");

    // golden.pct.1: every field of every node.
    {
        const pt::Tree g = pt::read(b + ".pct.1"), w = pctTree();
        bool same = g.ok && g.method == w.method && g.group == w.group && g.nChannels == w.nChannels
                    && g.nSamples == w.nSamples && g.nodes.size() == w.nodes.size();
        for (size_t k = 0; same && k < g.nodes.size(); ++k) {
            const pt::Node &x = g.nodes[k], &y = w.nodes[k];
            same = x.id == y.id && x.parents == y.parents && x.source == y.source && x.session == y.session
                && x.action == y.action && x.step == y.step && x.cluster == y.cluster && x.layer == y.layer
                && x.status == y.status && x.nSpikes == y.nSpikes && x.members == y.members && x.nFit == y.nFit
                && x.tFirst == y.tFirst && x.tLast == y.tLast && x.maxShift == y.maxShift && x.meanAbsShift == y.meanAbsShift
                && x.basis.nCh == y.basis.nCh && x.basis.means == y.basis.means && x.basis.evec == y.basis.evec
                && x.evalAligned == y.evalAligned && x.evalStored == y.evalStored;
        }
        check(same, "golden.pct.1: every field of every node");
    }
    // golden.rsf.1: every offset.
    {
        const nf::RsfFile g = nf::readRsf(b + ".rsf.1"), w = rsf();
        check(g.ok && g.group == w.group && g.flags == 0 && g.offsets == w.offsets, "golden.rsf.1: header and every offset");
    }
    // The stage files: every field.
    {
        const nf::SpkxFile g = nf::readSpkx(b + ".spkx.standard.1"), w = spkx();
        check(g.ok && g.nSpikes == w.nSpikes && g.nSamples == w.nSamples && g.nChannels == w.nChannels
                  && g.margin == w.margin && g.group == w.group && g.rows == w.rows && g.times == w.times
                  && g.sources == w.sources && g.records == w.records, "golden.spkx.standard.1: every field");
        const nf::SpkrFile r = nf::readSpkr(b + ".spkr.standard.1"), wr = spkr();
        check(r.ok && r.nSpikes == wr.nSpikes && r.group == wr.group && r.rows == wr.rows && r.offsets == wr.offsets
                  && r.classes == wr.classes && r.kinds == wr.kinds && r.twins == wr.twins && r.waveforms == wr.waveforms,
              "golden.spkr.standard.1: every field");
        const nf::FetrFile t = nf::readFetr(b + ".fetr.standard.1"), wt = fetr();
        check(t.ok && t.nSpikes == wt.nSpikes && t.nFeatures == wt.nFeatures && t.group == wt.group
                  && t.rows == wt.rows && t.values == wt.values, "golden.fetr.standard.1: every field");
        const auto a = neurosuite::addedrows::readIndex(b + ".addrows.1.rs"), wa = addrows();
        check(a.ok && a.nShared == wa.nShared && a.positions == wa.positions, "golden.addrows.1.rs: every field");
    }
    // rsf_cut_case: the recording, times and offsets are the formula's, and extractSpikeWindows
    // cuts the committed windows from them again.
    {
        const std::vector<int16_t> fil = rcFil();
        const std::string f = slurp(golden / "rsf_cut_case.fil");
        check(f.size() == fil.size() * 2 && std::memcmp(f.data(), fil.data(), f.size()) == 0, "rsf_cut_case.fil: the formula's recording");
        const nf::RsfFile r = nf::readRsf((golden / "rsf_cut_case.rsf").string());
        check(r.ok && r.offsets == rcOff(), "rsf_cut_case.rsf: the offsets");
        const std::vector<int16_t> cut = rcCut(golden / "rsf_cut_case.fil");
        const std::string spk = slurp(golden / "rsf_cut_case.spk");
        check(!cut.empty() && spk.size() == cut.size() * 2 && std::memcmp(spk.data(), cut.data(), spk.size()) == 0,
              "rsf_cut_case.spk: extractSpikeWindows cuts the committed windows at the fractional times");
    }
    // pct_fit_case: the records are the formula's, and fitNode fits the committed nodes again.
    {
        const std::vector<int16_t> rec = fitRecords();
        const std::string spk = slurp(golden / "pct_fit_case.spk");
        check(spk.size() == rec.size() * sizeof(int16_t) && std::memcmp(spk.data(), rec.data(), spk.size()) == 0,
              "pct_fit_case.spk: the formula's records");
        const pt::Tree want = pt::read((golden / "pct_fit_case.pct").string()), got = fitTree(rec);
        bool close = want.ok && want.nodes.size() == 2 && got.nodes.size() == 2;
        for (size_t k = 0; close && k < 2; ++k) {
            const pt::Node &x = got.nodes[k], &y = want.nodes[k];
            close = x.nFit == y.nFit && x.members == y.members && x.meanAbsShift == y.meanAbsShift
                    && x.basis.nCh == y.basis.nCh && x.basis.nComp == y.basis.nComp;
            for (int ch = 0; close && ch < x.basis.nCh; ++ch) {
                const auto &ea = x.evalAligned[static_cast<size_t>(ch)], &eb = y.evalAligned[static_cast<size_t>(ch)];
                for (size_t j = 0; close && j < ea.size(); ++j)
                    close = std::fabs(ea[j] - eb[j]) <= 1e-4f * std::max(1.0f, std::fabs(eb[0]));
                for (size_t s2 = 0; close && s2 < x.basis.means[static_cast<size_t>(ch)].size(); ++s2)
                    close = std::fabs(x.basis.means[static_cast<size_t>(ch)][s2] - y.basis.means[static_cast<size_t>(ch)][s2]) <= 1e-3;
                const int D = x.basis.data2use;
                for (int c = 0; close && c < x.basis.nComp; ++c) {
                    // a component whose eigenvalue is not separated from the next is not compared
                    if (c + 1 < static_cast<int>(eb.size()) && eb[static_cast<size_t>(c)] < 1.01f * eb[static_cast<size_t>(c + 1)]) continue;
                    double dot = 0;
                    for (int s2 = 0; s2 < D; ++s2)
                        dot += x.basis.evec[static_cast<size_t>(ch)][static_cast<size_t>(c * D + s2)] * y.basis.evec[static_cast<size_t>(ch)][static_cast<size_t>(c * D + s2)];
                    close = dot > 0.9999;
                }
            }
        }
        check(close, "pct_fit_case.pct: fitNode fits the committed nodes again (spectra, means, separated components)");
    }

    // The partner fit of a collision row, on cases shared with fiber-kit (inputs and the
    // expected result; written by fiber-kit's tools/gen_spkc_fit_cases.py, layout there).
    // Whether a partner is accepted and its offset must agree; a corrected sample may differ
    // by one unit (the two implementations sum in a different order).
    {
        const std::string cases = slurp(golden / "spkc_fit_cases.bin");
        uint32_t head[3] = {0, 0, 0};
        const bool sized = cases.size() >= 16 && cases.compare(0, 4, std::string("SFC\x01", 4)) == 0;
        if (sized) std::memcpy(head, cases.data() + 4, sizeof(head));
        const size_t nCases = head[0], rec = static_cast<size_t>(head[1]) * head[2];
        const size_t each = 4 + 2 * rec + 4 * rec + 4 * rec + 4 + 4 + 2 * rec;
        check(sized && nCases > 0 && rec > 0 && cases.size() == 16 + nCases * each, "spkc_fit_cases.bin: header and size");
        size_t agree = 0, exact = 0, accepted = 0, within = 0;
        if (sized && cases.size() == 16 + nCases * each) {
            namespace df = neurosuite::decollide_fit;
            const char* at = cases.data() + 16;
            std::vector<int16_t> w16(rec), want(rec), got(rec);
            std::vector<float> w(rec), own(rec), partner(rec);
            for (size_t i = 0; i < nCases; ++i, at += each) {
                int32_t tau = 0, wantTau = 0; uint32_t wantAccepted = 0;
                std::memcpy(&tau, at, 4);
                std::memcpy(w16.data(), at + 4, 2 * rec);
                std::memcpy(own.data(), at + 4 + 2 * rec, 4 * rec);
                std::memcpy(partner.data(), at + 4 + 6 * rec, 4 * rec);
                std::memcpy(&wantAccepted, at + 4 + 10 * rec, 4);
                std::memcpy(&wantTau, at + 8 + 10 * rec, 4);
                std::memcpy(want.data(), at + 12 + 10 * rec, 2 * rec);
                for (size_t k = 0; k < rec; ++k) w[k] = static_cast<float>(w16[k]);
                const df::Fit f = df::fitPartner(w.data(), own.data(), partner.data(),
                                                 static_cast<int>(head[1]), static_cast<int>(head[2]), tau);
                df::subtractPartner(w, partner.data(), static_cast<int>(head[1]), static_cast<int>(head[2]), f);
                df::toInt16(w, got.data());
                if (f.accepted == (wantAccepted != 0) && f.tau == wantTau) ++agree;
                if (f.accepted) ++accepted;
                int worst = 0;
                for (size_t k = 0; k < rec; ++k) worst = std::max(worst, std::abs(static_cast<int>(got[k]) - static_cast<int>(want[k])));
                if (worst == 0) ++exact;
                if (worst <= 1) ++within;
            }
        }
        std::printf("  spkc_fit_cases.bin: %zu cases, %zu accepted, %zu agree, %zu records identical, %zu within one unit\n",
                    nCases, accepted, agree, exact, within);
        check(agree == nCases, "spkc_fit_cases.bin: every partner accepted or refused, and at the offset, as fiber-kit has it");
        check(within == nCases, "spkc_fit_cases.bin: every corrected record within one unit of fiber-kit's");
        check(accepted > 0 && accepted < nCases, "spkc_fit_cases.bin: the cases hold both accepted and refused partners");
    }

    // 3. The files fiber-kit writes: v1/v2 .wti with its trailing provenance
    //    columns (ignored here), and a v1 .wtl, read as legacy stubs (count =
    //    the number of spikes listed, no summary).
    const std::string k = (golden / "fk").string();
    checkWti(nf::readWti(k + ".wti.1"), wti(false), 1, "fk.wti.1");
    checkWti(nf::readWti(k + ".wti.2"), wti(true), 2, "fk.wti.2");
    const nf::WtlForest fw = nf::readWtl(k + ".wtl.1");
    struct V1 { int node, cls; const char* kind; int parent; double a, b; int64_t count; };
    const V1 v1[] = {{0, 7, "drift-root", -1, 0.0, 120.5, 3},
                     {1, 7, "adapt-leaf", 0, 1.5, 2.75, 0},
                     {2, 9, "collision-leaf", -1, 241.25, 360.0, 2}};
    check(fw.ok && fw.version == 1 && fw.nodes.size() == 3, "fk.wtl.1: a v1 forest of 3 nodes");
    for (size_t i = 0; i < fw.nodes.size() && i < 3; ++i) {
        const auto& g = fw.nodes[i];
        check(g.node == v1[i].node && g.classId == v1[i].cls && g.kind == v1[i].kind
                  && g.parent == v1[i].parent && g.a == v1[i].a && g.b == v1[i].b
                  && g.count == v1[i].count && g.mean.empty() && g.std.empty(),
              "fk.wtl.1: node " + std::to_string(i) + " (a stub: count, no summary)");
    }

    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("golden_formats: all checks passed\n");
    return 0;
}
