/***************************************************************************
 * neurofileio.cpp — see neurofileio.h
 ***************************************************************************/
#include "neurofileio.h"
#include "custody.hpp"   // single source of truth for composition/parsing
#include "fileops.hpp"   // replaceFile / processId (ReplacingFile)

#include <charconv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstdint>
#include <limits>

namespace neurofileio {

// A double written for a text sidecar: the SHORTEST decimal that reads back to
// the identical double, always in fixed (never scientific) notation — e.g.
// 120 -> "120", 3656.1728 -> "3656.1728", 1e-5 -> "0.00001".  The stream default
// (6 significant digits) rounded window edges / sampling rates, so a re-read
// partition no longer met tEnd.  Non-finite values fall back to the stream text.
static std::string fmtExact(double x)
{
    char buf[400];                                  // fixed form of DBL_MAX is 309 digits
    const std::to_chars_result r =
        std::to_chars(buf, buf + sizeof buf, x, std::chars_format::fixed);
    if (r.ec == std::errc()) return std::string(buf, r.ptr);
    std::ostringstream os;
    os.precision(std::numeric_limits<double>::max_digits10);
    os << x;
    return os.str();
}

// The shortest text that reads back as the identical float (1234.5678f ->
// "1234.5678", 0.1f -> "0.1").  The stream default (6 significant digits)
// rounded .wtl running means/stds on every save (1234.5678 -> 1234.57), and a
// node re-folded after a reload combined the rounded values.
static std::string fmtFloat(float x)
{
    char buf[64];
    const std::to_chars_result r = std::to_chars(buf, buf + sizeof buf, x);
    if (r.ec == std::errc()) return std::string(buf, r.ptr);
    std::ostringstream os;
    os.precision(std::numeric_limits<float>::max_digits10);
    os << x;
    return os.str();
}

// ── .clu.N ────────────────────────────────────────────────────────────────
CluFile readClu(const std::string& path)
{
    CluFile out;
    std::ifstream in(path);
    if (!in) return out;

    std::string line;
    if (!std::getline(in, line)) return out;       // header (cluster count)
    {
        std::istringstream hs(line);
        if (!(hs >> out.nClusters)) return out;
    }
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        int id;
        if (ls >> id) out.ids.push_back(id);
    }
    out.ok = true;
    return out;
}

// ── a file written whole, or not at all ──────────────────────────────────────
// Every writer below goes through it.  The .clu, .res, .fet, .spk, .wti, .wtl, .evt, .eap, .tcl
// and .spkc are rewritten many times in a session's life (every Klusters Save rewrites the
// clustering, the offsets and the template library).  Written through std::ofstream(path) they were
// truncated first: a crash or a full disk left half a table, and a second name of the same file
// (a hard link -- fiber-unmix-children made the hierarchical stage's files that way) was
// rewritten with it.  So: the bytes go to a temporary file beside the target, which is moved
// onto it once everything is written (rename: atomic on one file system; it gives the name a new
// file, so another hard link keeps the old contents).  A SYMBOLIC link is followed: the file it
// names is replaced, and the link stays (a fiber-kit sub-session links to the session's files).
namespace {
class ReplacingFile {
public:
    ReplacingFile(const std::string& path, std::ios::openmode mode)
        : target(path)
    {
        std::error_code ec;
        if (std::filesystem::is_symlink(std::filesystem::path(path), ec)) {
            const std::filesystem::path real = std::filesystem::canonical(std::filesystem::path(path), ec);
            if (!ec) target = real.string();
        }
        temporary = target + ".tmp" + std::to_string(neurosuite::core::processId());
        out.open(temporary, mode | std::ios::out | std::ios::trunc);
    }
    ~ReplacingFile() { if (!done) discard(); }
    ReplacingFile(const ReplacingFile&) = delete;
    ReplacingFile& operator=(const ReplacingFile&) = delete;

    std::ofstream out;

    /** Everything was written: the temporary file takes the target's name.  False (and no
     *  change to the target) when a write failed or the move did. */
    bool commit()
    {
        out.flush();
        const bool written = static_cast<bool>(out);
        out.close();
        if (!written || !neurosuite::core::replaceFile(temporary, target)) { discard(); return false; }
        done = true;
        return true;
    }

private:
    void discard()
    {
        if (out.is_open()) out.close();
        std::error_code ec;
        std::filesystem::remove(std::filesystem::path(temporary), ec);
        done = true;
    }
    std::string target, temporary;
    bool done = false;
};
} // namespace

bool writeClu(const std::string& path, int nClusters,
              const std::vector<int>& ids)
{
    ReplacingFile file(path, std::ios::openmode{});
    std::ofstream& os = file.out;
    if (!os) return false;
    os << nClusters << '\n';
    for (int id : ids) os << id << '\n';
    return file.commit();
}

bool writeCluBinary(const std::string& path, int nClusters, const std::vector<int>& ids)
{
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& os = file.out;
    if (!os) return false;
    const int32_t hdr = static_cast<int32_t>(nClusters);
    os.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    // ids are int (platform int == int32 on the targets); write as int32_t to
    // match readCluBinary, which reads int32_t ids.
    for (int id : ids) { const int32_t v = static_cast<int32_t>(id);
        os.write(reinterpret_cast<const char*>(&v), sizeof(v)); }
    return file.commit();
}

CluFile readCluBinary(const std::string& path, int64_t nSpikes)
{
    CluFile out;
    if (nSpikes < 0) return out;
    std::ifstream in(path, std::ios::binary);
    if (!in) return out;

    // Validate the length BEFORE reading.  A well-formed binary .clu is exactly
    //     int32 header + nSpikes * int32 ids
    // and must be 1:1 with the .res it is paired against.  Reading only the first nSpikes ids of a
    // LONGER file silently accepts a clustering belonging to a different .res -- another run, group
    // or variant -- and mislabels every spike while still reporting ok, leaving the caller no way to
    // notice.  (loadClusterRes()'s own `clu.ids.size() != nSpikes` guard further down could never
    // fire for exactly this reason.)  Record what the file actually holds so callers can name it.
    in.seekg(0, std::ios::end);
    const std::streamoff bytes = in.tellg();
    in.seekg(0, std::ios::beg);
    if (bytes < static_cast<std::streamoff>(sizeof(int32_t))) return out;   // no header
    const int64_t payload = static_cast<int64_t>(bytes) - static_cast<int64_t>(sizeof(int32_t));
    if (payload % static_cast<int64_t>(sizeof(int32_t)) != 0) return out;   // not a binary .clu
    out.nInFile = payload / static_cast<int64_t>(sizeof(int32_t));
    if (out.nInFile != nSpikes) return out;                                 // different clustering

    int32_t header = 0;
    in.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (in.gcount() != static_cast<std::streamsize>(sizeof(header))) return out;
    out.nClusters = static_cast<int>(header);

    out.ids.reserve(static_cast<size_t>(nSpikes));
    for (int64_t k = 0; k < nSpikes; ++k) {
        int32_t id = 0;
        in.read(reinterpret_cast<char*>(&id), sizeof(id));
        if (in.gcount() != static_cast<std::streamsize>(sizeof(id))) return out;
        out.ids.push_back(static_cast<int>(id));
    }
    out.ok = true;
    return out;
}

// ── .res.N ────────────────────────────────────────────────────────────────
std::vector<int64_t> readRes(const std::string& path, bool* ok)
{
    std::vector<int64_t> out;
    std::ifstream in(path);
    if (!in) { if (ok) *ok = false; return out; }

    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        int64_t t;
        if (ls >> t) out.push_back(t);
    }
    if (ok) *ok = true;
    return out;
}

bool writeRes(const std::string& path, const std::vector<int64_t>& times)
{
    ReplacingFile file(path, std::ios::openmode{});
    std::ofstream& os = file.out;
    if (!os) return false;
    for (int64_t t : times) os << t << '\n';
    return file.commit();
}

bool writeResBinary(const std::string& path, const std::vector<int64_t>& times)
{
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& os = file.out;
    if (!os) return false;
    if (!times.empty())
        os.write(reinterpret_cast<const char*>(times.data()),
                 static_cast<std::streamsize>(times.size()) * static_cast<std::streamsize>(sizeof(int64_t)));
    return file.commit();
}

std::vector<int64_t> readResBinary(const std::string& path, bool* ok)
{
    std::vector<int64_t> out;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) { if (ok) *ok = false; return out; }
    const std::streamoff bytes = in.tellg();
    if (bytes < 0 || (bytes % 8) != 0) { if (ok) *ok = false; return out; }
    const int64_t n = static_cast<int64_t>(bytes) / 8;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(n));
    if (n > 0) {
        in.read(reinterpret_cast<char*>(out.data()),
                static_cast<std::streamsize>(n) * 8);
        if (in.gcount() != static_cast<std::streamsize>(n) * 8) {
            out.clear();
            if (ok) *ok = false;
            return out;
        }
    }
    if (ok) *ok = true;
    return out;
}

// Bytes a TEXT .res/.clu may contain: ASCII digits, a sign, and whitespace
// (space, TAB, CR, LF, VT, FF).
static bool isResTextByte(unsigned char c)
{
    return (c >= '0' && c <= '9') || c == '-' || c == '+' ||
           c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

// How much of the file the detector inspects.  A multiple of 8, so whenever the
// file is a candidate binary .res (size % 8 == 0, size > 0) the probe covers at
// least one whole int64 record.
static constexpr std::streamsize kResProbeBytes = 4096;

bool isBinaryClusterRes(const std::string& resPath)
{
    std::ifstream in(resPath, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff sz = in.tellg();
    if (sz <= 0 || (sz % 8) != 0) return false;            // necessary for binary
    in.seekg(0, std::ios::beg);
    const std::streamsize want = std::min<std::streamsize>(kResProbeBytes, static_cast<std::streamsize>(sz));
    std::vector<char> buf(static_cast<std::size_t>(want));
    in.read(buf.data(), want);
    if (in.gcount() != want) return false;
    // Any byte outside the text alphabet -> binary.  A binary int64 timestamp t
    // with |t| < 2^56 always carries a 0x00 (or, negative, 0xFF) high byte, so a
    // binary file of plausible timestamps is never all-text in its first record.
    for (char c : buf)
        if (!isResTextByte(static_cast<unsigned char>(c))) return true;
    return false;
}

bool isBinaryCountHeader(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    unsigned char head[4] = {0, 0, 0, 0};
    in.read(reinterpret_cast<char*>(head), 4);          // raw bytes of the file, read as such
    if (in.gcount() != 4) return false;
    for (const unsigned char c : head)
        if (!isResTextByte(c) && c != '.' && c != 'e' && c != 'E') return true;
    return false;
}

// Strict text .res parse: every non-blank line must hold exactly ONE integer
// (optional sign, digits, surrounding whitespace).  Anything else fails, so a
// binary file that slipped past detection cannot come back as garbage.
static bool readResTextStrict(const std::string& path, std::vector<int64_t>& out)
{
    out.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        auto isWs = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; };
        std::size_t b = 0, e = line.size();
        while (b < e && isWs(line[b]))     ++b;
        while (e > b && isWs(line[e - 1])) --e;
        if (b == e) continue;                               // blank line
        std::size_t k = b;
        if (line[k] == '-' || line[k] == '+') ++k;
        if (k == e) { out.clear(); return false; }          // a lone sign
        int64_t v = 0;
        const bool neg = (line[b] == '-');
        for (; k < e; ++k) {
            const char c = line[k];
            if (c < '0' || c > '9') { out.clear(); return false; }   // not one integer
            const int d = c - '0';
            if (v > (std::numeric_limits<int64_t>::max() - d) / 10) { out.clear(); return false; }  // overflow
            v = v * 10 + d;
        }
        out.push_back(neg ? -v : v);
    }
    if (in.bad()) { out.clear(); return false; }
    return true;
}

std::vector<int64_t> readResAuto(const std::string& path, bool* ok, bool* binary)
{
    if (ok) *ok = false;
    const bool bin = isBinaryClusterRes(path);
    if (binary) *binary = bin;
    std::vector<int64_t> out;
    if (bin) {
        bool rok = false;
        out = readResBinary(path, &rok);
        if (!rok) { out.clear(); return out; }
        // Plausibility: a real timestamp is far below 2^56 in magnitude.  A text
        // file that only looked binary (a stray byte outside the text alphabet)
        // reinterprets ASCII as the high byte -> |v| >= 2^56.  Reject it.
        static constexpr int64_t kLim = int64_t(1) << 56;
        for (int64_t t : out)
            if (t >= kLim || t <= -kLim) { out.clear(); return out; }
    } else {
        if (!readResTextStrict(path, out)) { out.clear(); return out; }
    }
    if (ok) *ok = true;
    return out;
}

ClusterResData readClusterRes(const std::string& cluPath,
                              const std::string& resPath)
{
    ClusterResData out;
    bool rok = false;
    out.times = readResAuto(resPath, &rok, &out.binary);
    if (!rok) return out;

    const int64_t nSpikes = static_cast<int64_t>(out.times.size());
    CluFile clu = out.binary ? readCluBinary(cluPath, nSpikes)
                             : readClu(cluPath);
    if (!clu.ok) return out;
    if (static_cast<int64_t>(clu.ids.size()) != nSpikes) return out;  // mismatch

    out.nClusters = clu.nClusters;
    out.ids       = std::move(clu.ids);
    out.ok        = true;
    return out;
}

// ── .fet.N ────────────────────────────────────────────────────────────────
FetFile readFet(const std::string& path)
{
    FetFile out;
    std::ifstream in(path);
    if (!in) return out;

    std::string line;
    if (!std::getline(in, line)) return out;       // header (feature count)
    {
        std::istringstream hs(line);
        if (!(hs >> out.nFeatures) || out.nFeatures < 0) return out;   // e.g. "-1": reject
    }
    // The header is untrusted: it only HINTS the row width.  Reserve at most a
    // bounded amount per row (a crafted "2000000000" must not allocate gigabytes
    // per line; "-1" used to make reserve() throw length_error).
    const std::size_t rowHint = static_cast<std::size_t>(std::min(out.nFeatures, 4096));
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::vector<int> row;
        row.reserve(rowHint);
        int v;
        while (ls >> v) row.push_back(v);
        if (!row.empty()) out.rows.push_back(std::move(row));
    }
    out.ok = true;
    return out;
}

FetBinaryFile readFetBinary(const std::string& path)
{
    FetBinaryFile out;
    std::ifstream in(path, std::ios::binary);
    if (!in) return out;

    int32_t nFeat = 0;
    in.read(reinterpret_cast<char*>(&nFeat), sizeof(nFeat));
    if (in.gcount() != static_cast<std::streamsize>(sizeof(nFeat)) || nFeat < 1)
        return out;
    out.nFeatures = static_cast<int>(nFeat);

    in.seekg(0, std::ios::end);
    const std::streamoff fileBytes = in.tellg();
    const int64_t dataBytes =
        static_cast<int64_t>(fileBytes) - static_cast<int64_t>(sizeof(nFeat));
    const int64_t rowBytes =
        static_cast<int64_t>(sizeof(int64_t)) * out.nFeatures;
    // A header-only file (dataBytes == 0) is a valid EMPTY group — exactly what
    // writeFetBinary writes for zero spikes, and what readSpk / readResBinary /
    // readCluBinary accept for theirs.
    if (dataBytes < 0 || (dataBytes % rowBytes) != 0) return out;
    out.nSpikes = dataBytes / rowBytes;

    in.seekg(static_cast<std::streamoff>(sizeof(nFeat)), std::ios::beg);
    const int64_t total = out.nSpikes * out.nFeatures;
    out.values.resize(static_cast<size_t>(total));
    if (total > 0) {
        in.read(reinterpret_cast<char*>(out.values.data()),
                static_cast<std::streamsize>(total) * 8);
        if (in.gcount() != static_cast<std::streamsize>(total) * 8) {
            out.values.clear();
            return out;
        }
    }
    out.ok = true;
    return out;
}

bool writeFetBinary(const std::string& path, int nFeatures,
                    const std::vector<int64_t>& values)
{
    if (nFeatures < 1) return false;
    if ((values.size() % static_cast<std::size_t>(nFeatures)) != 0) return false;  // not whole rows
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& os = file.out;
    if (!os) return false;
    const int32_t hdr = static_cast<int32_t>(nFeatures);
    os.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    if (!values.empty())
        os.write(reinterpret_cast<const char*>(values.data()),
                 static_cast<std::streamsize>(values.size()) * static_cast<std::streamsize>(sizeof(int64_t)));
    return file.commit();
}

SpkFile readSpk(const std::string& path, int nSamples, int nChannels)
{
    SpkFile out;
    out.nSamples  = nSamples;
    out.nChannels = nChannels;
    if (nSamples <= 0 || nChannels <= 0) return out;

    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return out;
    const std::streamoff bytes = in.tellg();
    const int64_t recVals  = static_cast<int64_t>(nSamples) * nChannels;
    const int64_t recBytes = recVals * static_cast<int64_t>(sizeof(int16_t));
    // A file that is not a whole number of (nSamples × nChannels) records has a
    // geometry mismatch (wrong group/variant) — reject rather than misread.
    if (bytes < 0 || recBytes <= 0 || (static_cast<int64_t>(bytes) % recBytes) != 0)
        return out;
    out.nSpikes = static_cast<int64_t>(bytes) / recBytes;

    in.seekg(0, std::ios::beg);
    const int64_t total = out.nSpikes * recVals;
    out.samples.resize(static_cast<size_t>(total));
    if (total > 0) {
        in.read(reinterpret_cast<char*>(out.samples.data()),
                static_cast<std::streamsize>(total) * static_cast<std::streamsize>(sizeof(int16_t)));
        if (in.gcount() != static_cast<std::streamsize>(total) * static_cast<std::streamsize>(sizeof(int16_t))) {
            out.samples.clear();
            out.nSpikes = 0;
            return out;
        }
    }
    out.ok = true;
    return out;
}

SpkFile readSpkRecords(const std::string& path, int nSamples, int nChannels,
                       const std::vector<int64_t>& indices)
{
    SpkFile out;
    out.nSamples  = nSamples;
    out.nChannels = nChannels;
    if (nSamples <= 0 || nChannels <= 0) return out;

    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return out;
    const std::streamoff bytes = in.tellg();
    const int64_t recVals  = static_cast<int64_t>(nSamples) * nChannels;
    const int64_t recBytes = recVals * static_cast<int64_t>(sizeof(int16_t));
    if (bytes < 0 || recBytes <= 0 || (static_cast<int64_t>(bytes) % recBytes) != 0)
        return out;                                   // geometry mismatch
    const int64_t nRec = static_cast<int64_t>(bytes) / recBytes;

    out.samples.resize(indices.size() * static_cast<std::size_t>(recVals));
    for (std::size_t k = 0; k < indices.size(); ++k) {
        const int64_t idx = indices[k];
        if (idx < 0 || idx >= nRec) { out.samples.clear(); return out; }  // out-of-range
        in.seekg(static_cast<std::streamoff>(idx) * static_cast<std::streamoff>(recBytes), std::ios::beg);
        in.read(reinterpret_cast<char*>(out.samples.data() + k * static_cast<std::size_t>(recVals)),
                static_cast<std::streamsize>(recBytes));
        if (in.gcount() != static_cast<std::streamsize>(recBytes)) { out.samples.clear(); return out; }
    }
    out.nSpikes = static_cast<int64_t>(indices.size());
    out.ok = true;
    return out;
}

bool writeSpk(const std::string& path, int nSamples, int nChannels,
              const std::vector<int16_t>& samples)
{
    if (nSamples <= 0 || nChannels <= 0) return false;
    const int64_t recVals = static_cast<int64_t>(nSamples) * nChannels;
    // Refuse a buffer that is not a whole number of spike records.
    if (recVals <= 0 || (static_cast<int64_t>(samples.size()) % recVals) != 0)
        return false;
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& os = file.out;
    if (!os) return false;
    if (!samples.empty())
        os.write(reinterpret_cast<const char*>(samples.data()),
                 static_cast<std::streamsize>(samples.size()) * static_cast<std::streamsize>(sizeof(int16_t)));
    return file.commit();
}

std::vector<ColDecomp> readColAccepted(const std::string& path, bool* ok)
{
    if (ok) *ok = false;
    std::vector<ColDecomp> out;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return out;
    const std::streamoff fileBytes = in.tellg();
    in.seekg(0, std::ios::beg);
    if (fileBytes < 0) return out;

    auto rdU32 = [&](uint32_t& v) { in.read(reinterpret_cast<char*>(&v), 4); };
    auto rdI32 = [&](int32_t&  v) { in.read(reinterpret_cast<char*>(&v), 4); };
    auto rdI64 = [&](int64_t&  v) { in.read(reinterpret_cast<char*>(&v), 8); };
    auto rdF32 = [&](float&    v) { in.read(reinterpret_cast<char*>(&v), 4); };

    unsigned char magic[4] = {0, 0, 0, 0};
    in.read(reinterpret_cast<char*>(magic), 4);
    if (!in || magic[0] != 'C' || magic[1] != 'O' || magic[2] != 'L' || magic[3] != 0x01)
        return out;
    uint32_t nSpikes = 0, nRecords = 0, nTemplates = 0, group = 0, flags = 0;
    rdU32(nSpikes); rdU32(nRecords); rdU32(nTemplates); rdU32(group); rdU32(flags);
    if (!in) return out;                                     // short header
    // The whole layout must be present BEFORE anything is read or reserved: a
    // truncated file (or a crafted n_records/n_templates) is rejected outright
    // rather than yielding a prefix of its records.
    const int64_t need = 32 + 32 + static_cast<int64_t>(nTemplates) * 24
                       + static_cast<int64_t>(nRecords) * 60;
    if (static_cast<int64_t>(fileBytes) < need) return out;
    in.seekg(8, std::ios::cur);                              // header pad[8]
    in.seekg(32, std::ios::cur);                             // ColParams (32B)
    in.seekg(static_cast<std::streamoff>(nTemplates) * 24, std::ios::cur);  // ColTemplate[] (24B each)
    if (!in) return out;

    static constexpr uint32_t REC_FLAG_ACCEPTED = 1u;
    for (uint32_t r = 0; r < nRecords; ++r) {
        int64_t ts = 0; int32_t spikeIdx = 0, bsu = 0; float bsc = 0; uint32_t rf = 0; float rn = 0;
        int32_t u1 = 0, sh1 = 0; float sf1 = 0, a1 = 0; int32_t u2 = 0, sh2 = 0; float sf2 = 0, a2 = 0;
        rdI64(ts); rdI32(spikeIdx); rdI32(bsu); rdF32(bsc); rdU32(rf); rdF32(rn);
        rdI32(u1); rdI32(sh1); rdF32(sf1); rdF32(a1);
        rdI32(u2); rdI32(sh2); rdF32(sf2); rdF32(a2);
        if (!in) { out.clear(); return out; }               // short read despite the size check
        if (rf & REC_FLAG_ACCEPTED) {
            ColDecomp d;
            d.spikeIndex = spikeIdx;
            d.u1 = u1; d.sh1 = sh1; d.a1 = a1;
            d.u2 = u2; d.sh2 = sh2; d.a2 = a2;
            out.push_back(d);
        }
    }
    if (ok) *ok = true;
    return out;
}

// ── .wti — waveform-template index (see neurofileio.h) ──────────────────────
WtiIndex readWti(const std::string& path)
{
    WtiIndex idx;
    std::ifstream in(path);
    if (!in) return idx;

    std::string line;
    bool haveHeader = false;
    long declaredRows = -1;                       // from an "nRows" line, if present
    while (std::getline(in, line)) {
        // Trim a trailing CR (tolerate CRLF) and skip blank / comment lines.
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::size_t s = line.find_first_not_of(" \t");
        if (s == std::string::npos || line[s] == '#') continue;

        std::istringstream ls(line);
        std::string key;
        ls >> key;
        if (!haveHeader) {
            // The first non-blank, non-comment line MUST be "wti <version>".
            if (key != "wti") return WtiIndex{};
            int ver = 0;
            if (!(ls >> ver) || ver < 1 || ver > kWtiVersion) return WtiIndex{};
            idx.version = ver;
            haveHeader = true;
            continue;
        }
        if (key == "nSamples")        ls >> idx.nSamples;
        else if (key == "nChannels")  ls >> idx.nChannels;
        else if (key == "peakSample") ls >> idx.peakSample;
        else if (key == "sr")         ls >> idx.sr;
        else if (key == "nRows")      ls >> declaredRows;
        else if (key == "row") {
            WtiRow r;
            // v1: row <row> <unit> <link> <bin> <a> <b> <nSpikes>
            // v2: ... <nSpikes> <parent>  (parent appended; -1 = tree root)
            if (ls >> r.row >> r.unitId >> r.link >> r.bin >> r.a >> r.b >> r.nSpikes) {
                if (idx.version >= 2) ls >> r.parent;   // tolerant: absent -> default -1
                idx.rows.push_back(r);
            }
            // A malformed row line is skipped rather than aborting the whole index.
        }
        // Unknown keys are ignored, so the format can gain fields without
        // breaking older readers.
    }
    if (!haveHeader) return WtiIndex{};
    // If the writer declared a row count, it must match what we parsed.
    if (declaredRows >= 0 && declaredRows != static_cast<long>(idx.rows.size()))
        return WtiIndex{};
    idx.ok = true;
    return idx;
}

bool writeWti(const std::string& path, const WtiIndex& idx)
{
    ReplacingFile file(path, std::ios::openmode{});
    std::ofstream& out = file.out;
    if (!out) return false;
    // Emit v2 (with the trailing parent column) only when some row carries a
    // lineage parent; otherwise v1, byte-identical to pre-v2 output.
    bool anyParent = false;
    for (const WtiRow& r : idx.rows) if (r.parent >= 0) { anyParent = true; break; }
    const int ver = anyParent ? kWtiVersion : 1;
    out << "wti " << ver << "\n";
    out << "nSamples "   << idx.nSamples   << "\n";
    out << "nChannels "  << idx.nChannels  << "\n";
    out << "peakSample " << idx.peakSample << "\n";
    out << "sr "         << fmtExact(idx.sr) << "\n";
    out << "nRows "      << idx.rows.size() << "\n";
    out << (ver >= 2 ? "# row unit link bin a b nSpikes parent\n"
                     : "# row unit link bin a b nSpikes\n");
    for (const WtiRow& r : idx.rows) {
        out << "row " << r.row << ' ' << r.unitId << ' '
            << (r.link.empty() ? std::string("drift") : r.link) << ' '
            << r.bin << ' ' << fmtExact(r.a) << ' ' << fmtExact(r.b) << ' ' << r.nSpikes;
        if (ver >= 2) out << ' ' << r.parent;
        out << "\n";
    }
    return file.commit();
}

std::vector<int> wtiUnits(const WtiIndex& idx)
{
    std::vector<int> units;
    for (const WtiRow& r : idx.rows) units.push_back(r.unitId);
    std::sort(units.begin(), units.end());
    units.erase(std::unique(units.begin(), units.end()), units.end());
    return units;
}

std::vector<std::string> wtiLinks(const WtiIndex& idx, int unitId)
{
    std::vector<std::string> links;                 // first-seen order, de-duplicated
    for (const WtiRow& r : idx.rows) {
        if (r.unitId != unitId) continue;
        if (std::find(links.begin(), links.end(), r.link) == links.end())
            links.push_back(r.link);
    }
    return links;
}

std::vector<WtiRow> wtiSeries(const WtiIndex& idx, int unitId, const std::string& link)
{
    std::vector<WtiRow> rows;
    for (const WtiRow& r : idx.rows)
        if (r.unitId == unitId && r.link == link) rows.push_back(r);
    std::stable_sort(rows.begin(), rows.end(),
                     [](const WtiRow& a, const WtiRow& b) { return a.bin < b.bin; });
    return rows;
}

// ── .wtl — manual template-linkage sidecar (see neurofileio.h) ──────────────
WtlForest readWtl(const std::string& path)
{
    WtlForest f;
    std::ifstream in(path);
    if (!in) return f;

    std::string line;
    bool haveHeader = false;
    long declaredNodes = -1;                      // from an "nNodes" line, if present
    while (std::getline(in, line)) {
        // Trim a trailing CR (tolerate CRLF) and skip blank / comment lines.
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t s = line.find_first_not_of(" \t");
        if (s == std::string::npos || line[s] == '#') continue;

        std::istringstream ls(line);
        std::string key;
        ls >> key;
        if (!haveHeader) {
            // The first non-blank, non-comment line MUST be "wtl <version>".
            if (key != "wtl") return WtlForest{};
            int ver = 0;
            if (!(ls >> ver) || ver < 1 || ver > kWtlVersion) return WtlForest{};  // v1 (spikes), v2 (summary)
            f.version = ver;
            haveHeader = true;
            continue;
        }
        if (key == "nSamples")  { ls >> f.nSamples;  continue; }
        if (key == "nChannels") { ls >> f.nChannels; continue; }
        if (key == "nNodes")    { ls >> declaredNodes; continue; }
        if (key == "node") {
            // v2: node <node> <class> <kind> <parent> <a> <b> <count>  (summary on next lines)
            // v1: node <node> <class> <kind> <parent> <a> <b> <nSpikes> <spike...>
            WtlNode n;
            long long cnt = 0;
            if (!(ls >> n.node >> n.classId >> n.kind >> n.parent >> n.a >> n.b >> cnt))
                continue;                           // malformed fixed fields: skip the node
            if (cnt < 0) continue;
            n.count = static_cast<int64_t>(cnt);
            if (f.version == 1) {
                // v1 kept the spike indices on the line; drop them (v2 keeps only the
                // count + running mean/std, which a v1 node lacks: it stays a legacy
                // stub until a selection is folded in — see stats::combineMeanStd).
                bool bad = false;
                for (long long k = 0; k < cnt; ++k) { int64_t idx; if (!(ls >> idx)) { bad = true; break; } }
                if (bad) continue;                  // short tail: corrupt node, skip
            }
            f.nodes.push_back(std::move(n));        // v2 mean/std arrive on the next lines
            continue;
        }
        if (key == "mean" || key == "std") {
            if (f.nodes.empty()) continue;          // stray summary before any node
            long long N = 0;
            if (!(ls >> N) || N < 0) continue;
            // Each value needs at least two characters on the line (separator +
            // digit), so a count beyond that is a corrupt/crafted line: drop it
            // like a short tail, BEFORE reserving N floats.
            if (N > static_cast<long long>(line.size() / 2 + 1)) continue;
            std::vector<float> v; v.reserve(static_cast<std::size_t>(N));
            bool bad = false;
            for (long long k = 0; k < N; ++k) { float x; if (!(ls >> x)) { bad = true; break; } v.push_back(x); }
            if (bad) continue;                      // short tail: drop this summary line
            if (key == "mean") f.nodes.back().mean = std::move(v);
            else               f.nodes.back().std  = std::move(v);
            continue;
        }
        // Unknown keys are ignored, so the format can gain fields without
        // breaking older readers.
    }
    if (!haveHeader) return WtlForest{};
    // If the writer declared a node count, it must match what we parsed.
    if (declaredNodes >= 0 && declaredNodes != static_cast<long>(f.nodes.size()))
        return WtlForest{};
    f.ok = true;
    return f;
}

bool writeWtl(const std::string& path, const WtlForest& f)
{
    ReplacingFile file(path, std::ios::openmode{});
    std::ofstream& out = file.out;
    if (!out) return false;
    out << "wtl " << kWtlVersion << "\n";             // always the current (summary) version
    out << "nSamples " << f.nSamples << "\n";
    out << "nChannels " << f.nChannels << "\n";
    out << "nNodes " << f.nodes.size() << "\n";
    out << "# node class kind parent a b count\n";
    out << "# mean <N> ...  then  std <N> ...   (N = nSamples*nChannels, 0 = placeholder)\n";
    for (const WtlNode& n : f.nodes) {
        out << "node " << n.node << ' ' << n.classId << ' '
            << (n.kind.empty() ? std::string("drift-root") : n.kind) << ' '
            << n.parent << ' ' << fmtExact(n.a) << ' ' << fmtExact(n.b) << ' ' << n.count << "\n";
        out << "mean " << n.mean.size();
        for (float x : n.mean) out << ' ' << fmtFloat(x);
        out << "\n";
        out << "std " << n.std.size();
        for (float x : n.std) out << ' ' << fmtFloat(x);
        out << "\n";
    }
    return file.commit();
}

std::vector<int> wtlClasses(const WtlForest& f)
{
    std::vector<int> classes;
    for (const WtlNode& n : f.nodes) classes.push_back(n.classId);
    std::sort(classes.begin(), classes.end());
    classes.erase(std::unique(classes.begin(), classes.end()), classes.end());
    return classes;
}

std::vector<WtlNode> wtlClassNodes(const WtlForest& f, int classId)
{
    std::vector<WtlNode> out;                       // file order (root before its leaves)
    for (const WtlNode& n : f.nodes)
        if (n.classId == classId) out.push_back(n);
    return out;
}

std::vector<WtlNode> wtlChildren(const WtlForest& f, int nodeId)
{
    std::vector<WtlNode> out;
    for (const WtlNode& n : f.nodes)
        if (n.parent == nodeId) out.push_back(n);
    return out;
}

// ── .eap — EAP membership + offset matrix (see neurofileio.h) ───────────────
EapFile readEap(const std::string& path)
{
    EapFile e;
    std::ifstream in(path, std::ios::binary);
    if (!in) return e;

    unsigned char magic[4] = {0, 0, 0, 0};
    in.read(reinterpret_cast<char*>(magic), 4);
    if (!in || magic[0] != 'E' || magic[1] != 'A' || magic[2] != 'P'
        || magic[3] < 1 || magic[3] > kEapVersion)              // every version from 1 up (contract.yaml)
        return e;
    uint32_t nSpikes = 0, nClasses = 0, group = 0, flags = 0;
    auto rdU32 = [&](uint32_t& v) { in.read(reinterpret_cast<char*>(&v), 4); };
    rdU32(nSpikes); rdU32(nClasses); rdU32(group); rdU32(flags);
    in.seekg(12, std::ios::cur);                            // pad -> 32B header (4+4*4+12)
    if (!in) return e;

    // Check the body is all there BEFORE allocating it: the header's
    // nSpikes*nClasses (up to 2^64) is untrusted.
    const uint64_t n64 = static_cast<uint64_t>(nSpikes) * static_cast<uint64_t>(nClasses);
    const std::streampos bodyStart = in.tellg();
    in.seekg(0, std::ios::end);
    const std::streamoff fileBytes = in.tellg();
    in.seekg(bodyStart);
    if (!in || fileBytes < 0 || bodyStart < 0) return e;
    if (fileBytes < static_cast<std::streamoff>(bodyStart)) return e;           // short header
    if (nClasses > static_cast<uint32_t>(std::numeric_limits<int>::max())) return e;
    if (n64 > static_cast<uint64_t>(fileBytes - static_cast<std::streamoff>(bodyStart))) return e;  // short body
    const std::size_t n = static_cast<std::size_t>(n64);
    std::vector<int8_t> cells(n);
    if (n) in.read(reinterpret_cast<char*>(cells.data()), static_cast<std::streamsize>(n));
    if (!in && n) return e;                                 // short body

    e.nSpikes  = static_cast<int64_t>(nSpikes);
    e.nClasses = static_cast<int>(nClasses);
    e.group    = static_cast<int>(group);
    e.flags    = flags;
    e.cells    = std::move(cells);
    e.ok = true;
    return e;
}

bool writeEap(const std::string& path, int64_t nSpikes, int nClasses, int group,
              uint32_t flags, const std::vector<int8_t>& cells)
{
    if (nSpikes < 0 || nClasses < 0) return false;
    if (cells.size() != static_cast<std::size_t>(nSpikes) * static_cast<std::size_t>(nClasses))
        return false;                                       // not a whole N×T matrix
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& out = file.out;
    if (!out) return false;
    const unsigned char magic[4] = {'E', 'A', 'P', static_cast<unsigned char>(kEapVersion)};
    out.write(reinterpret_cast<const char*>(magic), 4);
    const uint32_t hs = static_cast<uint32_t>(nSpikes), hc = static_cast<uint32_t>(nClasses),
                   hg = static_cast<uint32_t>(group),   hf = flags;
    auto wrU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    wrU32(hs); wrU32(hc); wrU32(hg); wrU32(hf);
    const char pad[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};   // -> 32B header
    out.write(pad, 12);
    if (!cells.empty())
        out.write(reinterpret_cast<const char*>(cells.data()),
                  static_cast<std::streamsize>(cells.size()));
    return file.commit();
}

bool initEap(const std::string& path, int64_t nSpikes, int nClasses, int group)
{
    if (nSpikes < 0 || nClasses < 0) return false;
    std::vector<int8_t> cells(static_cast<std::size_t>(nSpikes) * nClasses, EAP_ABSENT);
    return writeEap(path, nSpikes, nClasses, group, 0u, cells);
}

// ── .spkc ──────────────────────────────────────────────────────────────────────
namespace {
bool spkcIndexValid(const std::vector<int64_t>& rows, int64_t nSpikes)
{
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i] < 0 || rows[i] >= nSpikes) return false;
        if (i > 0 && rows[i] <= rows[i - 1]) return false;      // strictly ascending
    }
    return true;
}
} // namespace

SpkcFile readSpkc(const std::string& path)
{
    SpkcFile f;
    std::ifstream in(path, std::ios::binary);
    if (!in) return f;
    unsigned char magic[4] = {0, 0, 0, 0};
    in.read(reinterpret_cast<char*>(magic), 4);
    if (!in || magic[0] != 'S' || magic[1] != 'P' || magic[2] != 'C'
        || magic[3] < 1 || magic[3] > kSpkcVersion)             // every version from 1 up (contract.yaml)
        return f;
    uint32_t nRows = 0, nSamples = 0, nChannels = 0, nSpikes = 0, group = 0, flags = 0;
    auto rdU32 = [&](uint32_t& v) { in.read(reinterpret_cast<char*>(&v), 4); };
    rdU32(nRows); rdU32(nSamples); rdU32(nChannels); rdU32(nSpikes); rdU32(group); rdU32(flags);
    in.seekg(4, std::ios::cur);                              // pad -> 32B header (4 + 6*4 + 4)
    if (!in) return f;

    // The header is untrusted: check the file holds index and body BEFORE allocating either.
    const std::streampos bodyStart = in.tellg();
    in.seekg(0, std::ios::end);
    const std::streamoff fileBytes = in.tellg();
    in.seekg(bodyStart);
    if (!in || fileBytes < 0 || bodyStart < 0 || fileBytes < static_cast<std::streamoff>(bodyStart)) return f;
    const uint64_t avail = static_cast<uint64_t>(fileBytes - static_cast<std::streamoff>(bodyStart));
    const uint64_t maxInt = static_cast<uint64_t>(std::numeric_limits<int>::max());
    if (nSamples == 0 || nChannels == 0 || nSamples > maxInt || nChannels > maxInt) return f;
    const uint64_t rec = static_cast<uint64_t>(nSamples) * nChannels;
    if (rec > (std::numeric_limits<uint64_t>::max() - 8) / 2) return f;
    const uint64_t perRow = 8 + rec * 2;                     // an index entry and a record
    if (static_cast<uint64_t>(nRows) > avail / perRow) return f;   // short index or body

    f.rows.resize(nRows);
    if (nRows)
        in.read(reinterpret_cast<char*>(f.rows.data()), static_cast<std::streamsize>(nRows * 8ull));
    f.waveforms.resize(static_cast<std::size_t>(nRows * rec));
    if (!f.waveforms.empty())
        in.read(reinterpret_cast<char*>(f.waveforms.data()),
                static_cast<std::streamsize>(f.waveforms.size() * 2));
    if (!in || !spkcIndexValid(f.rows, static_cast<int64_t>(nSpikes))) {
        f.rows.clear(); f.waveforms.clear();
        return f;
    }
    f.nSpikes = static_cast<int64_t>(nSpikes);
    f.nSamples = static_cast<int>(nSamples);
    f.nChannels = static_cast<int>(nChannels);
    f.group = static_cast<int>(group);
    f.flags = flags;
    f.ok = true;
    return f;
}

bool writeSpkc(const std::string& path, const SpkcFile& f)
{
    if (f.nSpikes < 0 || f.nSamples <= 0 || f.nChannels <= 0) return false;
    if (f.nSpikes > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) return false;
    const std::size_t rec = static_cast<std::size_t>(f.nSamples) * static_cast<std::size_t>(f.nChannels);
    if (f.waveforms.size() != f.rows.size() * rec) return false;
    if (!spkcIndexValid(f.rows, f.nSpikes)) return false;
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& out = file.out;
    if (!out) return false;
    const unsigned char magic[4] = {'S', 'P', 'C', static_cast<unsigned char>(kSpkcVersion)};
    out.write(reinterpret_cast<const char*>(magic), 4);
    auto wrU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    wrU32(static_cast<uint32_t>(f.rows.size())); wrU32(static_cast<uint32_t>(f.nSamples));
    wrU32(static_cast<uint32_t>(f.nChannels));   wrU32(static_cast<uint32_t>(f.nSpikes));
    wrU32(static_cast<uint32_t>(f.group));       wrU32(f.flags);
    const char pad[4] = {0, 0, 0, 0};
    out.write(pad, 4);
    if (!f.rows.empty())
        out.write(reinterpret_cast<const char*>(f.rows.data()), static_cast<std::streamsize>(f.rows.size() * 8));
    if (!f.waveforms.empty())
        out.write(reinterpret_cast<const char*>(f.waveforms.data()),
                  static_cast<std::streamsize>(f.waveforms.size() * 2));
    return file.commit();
}

int64_t spkcFind(const SpkcFile& f, int64_t row)
{
    const auto it = std::lower_bound(f.rows.begin(), f.rows.end(), row);
    return (it != f.rows.end() && *it == row) ? static_cast<int64_t>(it - f.rows.begin()) : -1;
}

// ── .rsf ───────────────────────────────────────────────────────────────────────
namespace {
bool rsfOffsetsValid(const std::vector<float>& v)
{
    for (const float x : v)
        if (!std::isfinite(x) || x < -0.5f || x > 0.5f) return false;
    return true;
}
} // namespace

RsfFile readRsf(const std::string& path)
{
    RsfFile f;
    std::ifstream in(path, std::ios::binary);
    if (!in) return f;
    unsigned char magic[4] = {0, 0, 0, 0};
    in.read(reinterpret_cast<char*>(magic), 4);
    if (!in || magic[0] != 'R' || magic[1] != 'S' || magic[2] != 'F'
        || magic[3] < 1 || magic[3] > kRsfVersion)              // every version from 1 up (contract.yaml)
        return f;
    uint64_t nSpikes = 0;
    uint32_t group = 0, flags = 0;
    in.read(reinterpret_cast<char*>(&nSpikes), 8);
    in.read(reinterpret_cast<char*>(&group), 4);
    in.read(reinterpret_cast<char*>(&flags), 4);
    in.seekg(12, std::ios::cur);                             // -> 32 B header
    if (!in) return f;
    const std::streampos bodyStart = in.tellg();
    in.seekg(0, std::ios::end);
    const std::streamoff fileBytes = in.tellg();
    in.seekg(bodyStart);
    if (!in || bodyStart < 0 || fileBytes < static_cast<std::streamoff>(bodyStart)) return f;
    const uint64_t avail = static_cast<uint64_t>(fileBytes - static_cast<std::streamoff>(bodyStart));
    if (avail % 4 != 0 || nSpikes != avail / 4) return f;    // exactly one float per row: no more, no less
    f.offsets.resize(static_cast<std::size_t>(nSpikes));
    if (nSpikes)
        in.read(reinterpret_cast<char*>(f.offsets.data()), static_cast<std::streamsize>(nSpikes * 4));
    if (!in || !rsfOffsetsValid(f.offsets)) { f.offsets.clear(); return f; }
    f.group = static_cast<int>(group);
    f.flags = flags;
    f.ok = true;
    return f;
}

bool writeRsf(const std::string& path, const RsfFile& f)
{
    if (!rsfOffsetsValid(f.offsets) || f.group < 0) return false;
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& out = file.out;
    if (!out) return false;
    const unsigned char magic[4] = {'R', 'S', 'F', static_cast<unsigned char>(kRsfVersion)};
    out.write(reinterpret_cast<const char*>(magic), 4);
    const uint64_t n = f.offsets.size();
    const uint32_t group = static_cast<uint32_t>(f.group);
    out.write(reinterpret_cast<const char*>(&n), 8);
    out.write(reinterpret_cast<const char*>(&group), 4);
    out.write(reinterpret_cast<const char*>(&f.flags), 4);
    const char pad[12] = {};
    out.write(pad, 12);
    if (n) out.write(reinterpret_cast<const char*>(f.offsets.data()), static_cast<std::streamsize>(n * 4));
    return file.commit();
}

std::string rsfPathForRes(const std::string& resPath)
{
    const std::size_t slash = resPath.find_last_of("/\\");
    const std::size_t from = slash == std::string::npos ? 0 : slash + 1;
    const std::size_t mid = resPath.rfind(".res.");
    if (mid != std::string::npos && mid >= from)
        return resPath.substr(0, mid) + ".rsf." + resPath.substr(mid + 5);
    if (resPath.size() >= 4 && resPath.size() - 4 >= from && resPath.compare(resPath.size() - 4, 4, ".res") == 0)
        return resPath.substr(0, resPath.size() - 4) + ".rsf";
    return {};
}

std::vector<float> rsfOffsetsFor(const std::string& resPath, int64_t nSpikes, bool* found)
{
    if (found) *found = false;
    std::vector<float> z(static_cast<std::size_t>(std::max<int64_t>(0, nSpikes)), 0.0f);
    const std::string p = rsfPathForRes(resPath);
    if (p.empty()) return z;
    RsfFile f = readRsf(p);
    if (!f.ok || static_cast<int64_t>(f.offsets.size()) != nSpikes) return z;
    if (found) *found = true;
    return std::move(f.offsets);
}

// ── .spkr — sparse residual waveforms (see neurofileio.h) ───────────────────
namespace {
constexpr unsigned char kSpkrVersion = 1;
// kinds / twins as the format allows them: a known kind; no twin for a recovered spike, a row
// of the .spk other than the row itself for the others.
bool spkrTwinsValid(const std::vector<int64_t>& rows, const std::vector<int32_t>& kinds,
                    const std::vector<int64_t>& twins, int64_t nSpikes)
{
    if (kinds.size() != rows.size() || twins.size() != rows.size()) return false;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const int32_t k = kinds[i];
        if (k == static_cast<int32_t>(SpkrKind::Recovered)) { if (twins[i] != -1) return false; }
        else if (k == static_cast<int32_t>(SpkrKind::Detected) || k == static_cast<int32_t>(SpkrKind::Repeated)) {
            if (twins[i] < 0 || twins[i] >= nSpikes || twins[i] == rows[i]) return false;
        } else return false;
    }
    return true;
}
} // namespace

SpkrFile readSpkr(const std::string& path)
{
    SpkrFile f;
    std::ifstream in(path, std::ios::binary);
    if (!in) return f;
    unsigned char magic[4] = {0, 0, 0, 0};
    in.read(reinterpret_cast<char*>(magic), 4);
    if (!in || magic[0] != 'S' || magic[1] != 'P' || magic[2] != 'R' || magic[3] != kSpkrVersion)
        return f;
    uint32_t nRows = 0, nSamples = 0, nChannels = 0, nSpikes = 0, group = 0, flags = 0;
    auto rdU32 = [&](uint32_t& v) { in.read(reinterpret_cast<char*>(&v), 4); };
    rdU32(nRows); rdU32(nSamples); rdU32(nChannels); rdU32(nSpikes); rdU32(group); rdU32(flags);
    in.seekg(4, std::ios::cur);                              // pad -> 32B header
    if (!in) return f;

    // The header is untrusted: check the file holds the tables BEFORE allocating them.
    const std::streampos bodyStart = in.tellg();
    in.seekg(0, std::ios::end);
    const std::streamoff fileBytes = in.tellg();
    in.seekg(bodyStart);
    if (!in || fileBytes < 0 || bodyStart < 0 || fileBytes < static_cast<std::streamoff>(bodyStart)) return f;
    const uint64_t avail = static_cast<uint64_t>(fileBytes - static_cast<std::streamoff>(bodyStart));
    const uint64_t maxInt = static_cast<uint64_t>(std::numeric_limits<int>::max());
    if (nSamples == 0 || nChannels == 0 || nSamples > maxInt || nChannels > maxInt) return f;
    const uint64_t rec = static_cast<uint64_t>(nSamples) * nChannels;
    if (rec > (std::numeric_limits<uint64_t>::max() - 16) / 2) return f;
    const uint64_t perRow = 8 + 4 + 4 + 4 + 8 + rec * 2;     // index, offset, class, kind, twin, record
    if (static_cast<uint64_t>(nRows) > avail / perRow) return f;

    f.rows.resize(nRows); f.offsets.resize(nRows); f.classes.resize(nRows); f.kinds.resize(nRows); f.twins.resize(nRows);
    if (nRows) {
        in.read(reinterpret_cast<char*>(f.rows.data()), static_cast<std::streamsize>(nRows * 8ull));
        in.read(reinterpret_cast<char*>(f.offsets.data()), static_cast<std::streamsize>(nRows * 4ull));
        in.read(reinterpret_cast<char*>(f.classes.data()), static_cast<std::streamsize>(nRows * 4ull));
        in.read(reinterpret_cast<char*>(f.kinds.data()), static_cast<std::streamsize>(nRows * 4ull));
        in.read(reinterpret_cast<char*>(f.twins.data()), static_cast<std::streamsize>(nRows * 8ull));
    }
    f.waveforms.resize(static_cast<std::size_t>(nRows * rec));
    if (!f.waveforms.empty())
        in.read(reinterpret_cast<char*>(f.waveforms.data()),
                static_cast<std::streamsize>(f.waveforms.size() * 2));
    if (!in || !spkcIndexValid(f.rows, static_cast<int64_t>(nSpikes))
        || !spkrTwinsValid(f.rows, f.kinds, f.twins, static_cast<int64_t>(nSpikes))) {
        f.rows.clear(); f.offsets.clear(); f.classes.clear(); f.kinds.clear(); f.twins.clear(); f.waveforms.clear();
        return f;
    }
    f.nSpikes = static_cast<int64_t>(nSpikes);
    f.nSamples = static_cast<int>(nSamples);
    f.nChannels = static_cast<int>(nChannels);
    f.group = static_cast<int>(group);
    f.flags = flags;
    f.ok = true;
    return f;
}

bool writeSpkr(const std::string& path, const SpkrFile& f)
{
    if (f.nSpikes < 0 || f.nSamples <= 0 || f.nChannels <= 0) return false;
    if (f.nSpikes > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) return false;
    const std::size_t rec = static_cast<std::size_t>(f.nSamples) * static_cast<std::size_t>(f.nChannels);
    if (f.waveforms.size() != f.rows.size() * rec) return false;
    if (f.offsets.size() != f.rows.size() || f.classes.size() != f.rows.size()) return false;
    if (!spkcIndexValid(f.rows, f.nSpikes)) return false;
    if (!spkrTwinsValid(f.rows, f.kinds, f.twins, f.nSpikes)) return false;
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& out = file.out;
    if (!out) return false;
    const unsigned char magic[4] = {'S', 'P', 'R', kSpkrVersion};
    out.write(reinterpret_cast<const char*>(magic), 4);
    auto wrU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    wrU32(static_cast<uint32_t>(f.rows.size())); wrU32(static_cast<uint32_t>(f.nSamples));
    wrU32(static_cast<uint32_t>(f.nChannels));   wrU32(static_cast<uint32_t>(f.nSpikes));
    wrU32(static_cast<uint32_t>(f.group));       wrU32(f.flags);
    const char pad[4] = {0, 0, 0, 0};
    out.write(pad, 4);
    if (!f.rows.empty()) {
        out.write(reinterpret_cast<const char*>(f.rows.data()), static_cast<std::streamsize>(f.rows.size() * 8));
        out.write(reinterpret_cast<const char*>(f.offsets.data()), static_cast<std::streamsize>(f.offsets.size() * 4));
        out.write(reinterpret_cast<const char*>(f.classes.data()), static_cast<std::streamsize>(f.classes.size() * 4));
        out.write(reinterpret_cast<const char*>(f.kinds.data()), static_cast<std::streamsize>(f.kinds.size() * 4));
        out.write(reinterpret_cast<const char*>(f.twins.data()), static_cast<std::streamsize>(f.twins.size() * 8));
    }
    if (!f.waveforms.empty())
        out.write(reinterpret_cast<const char*>(f.waveforms.data()),
                  static_cast<std::streamsize>(f.waveforms.size() * 2));
    return file.commit();
}

int64_t spkrFind(const SpkrFile& f, int64_t row)
{
    const auto it = std::lower_bound(f.rows.begin(), f.rows.end(), row);
    return (it != f.rows.end() && *it == row) ? static_cast<int64_t>(it - f.rows.begin()) : -1;
}

// ── .fetr ──
namespace { constexpr unsigned char kFetrVersion = 1; }

FetrFile readFetr(const std::string& path)
{
    FetrFile f;
    std::ifstream in(path, std::ios::binary);
    if (!in) return f;
    unsigned char magic[4] = {0, 0, 0, 0};
    in.read(reinterpret_cast<char*>(magic), 4);
    if (!in || magic[0] != 'F' || magic[1] != 'T' || magic[2] != 'R' || magic[3] != kFetrVersion)
        return f;
    uint32_t nRows = 0, nFeatures = 0, nSpikes = 0, group = 0, flags = 0;
    auto rdU32 = [&](uint32_t& v) { in.read(reinterpret_cast<char*>(&v), 4); };
    rdU32(nRows); rdU32(nFeatures); rdU32(nSpikes); rdU32(group); rdU32(flags);
    in.seekg(8, std::ios::cur);                              // pad -> 32B header
    if (!in) return f;

    // The header is untrusted: check the file holds the tables BEFORE allocating them.
    const std::streampos bodyStart = in.tellg();
    in.seekg(0, std::ios::end);
    const std::streamoff fileBytes = in.tellg();
    in.seekg(bodyStart);
    if (!in || fileBytes < 0 || bodyStart < 0 || fileBytes < static_cast<std::streamoff>(bodyStart)) return f;
    const uint64_t avail = static_cast<uint64_t>(fileBytes - static_cast<std::streamoff>(bodyStart));
    if (nFeatures < 2 || nFeatures > static_cast<uint32_t>(std::numeric_limits<int>::max())) return f;
    const uint64_t perRow = 8 + static_cast<uint64_t>(nFeatures) * 8;       // index, feature row
    if (static_cast<uint64_t>(nRows) > avail / perRow) return f;

    f.rows.resize(nRows);
    f.values.resize(static_cast<std::size_t>(nRows) * nFeatures);
    if (nRows) {
        in.read(reinterpret_cast<char*>(f.rows.data()), static_cast<std::streamsize>(nRows * 8ull));
        in.read(reinterpret_cast<char*>(f.values.data()), static_cast<std::streamsize>(f.values.size() * 8));
    }
    if (!in || !spkcIndexValid(f.rows, static_cast<int64_t>(nSpikes))) {
        f.rows.clear(); f.values.clear();
        return f;
    }
    f.nSpikes = static_cast<int64_t>(nSpikes);
    f.nFeatures = static_cast<int>(nFeatures);
    f.group = static_cast<int>(group);
    f.flags = flags;
    f.ok = true;
    return f;
}

bool writeFetr(const std::string& path, const FetrFile& f)
{
    if (f.nSpikes < 0 || f.nFeatures < 2) return false;
    if (f.nSpikes > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) return false;
    if (f.values.size() != f.rows.size() * static_cast<std::size_t>(f.nFeatures)) return false;
    if (!spkcIndexValid(f.rows, f.nSpikes)) return false;
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& out = file.out;
    if (!out) return false;
    const unsigned char magic[4] = {'F', 'T', 'R', kFetrVersion};
    out.write(reinterpret_cast<const char*>(magic), 4);
    auto wrU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    wrU32(static_cast<uint32_t>(f.rows.size())); wrU32(static_cast<uint32_t>(f.nFeatures));
    wrU32(static_cast<uint32_t>(f.nSpikes));     wrU32(static_cast<uint32_t>(f.group));
    wrU32(f.flags);
    const char pad[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    out.write(pad, 8);
    if (!f.rows.empty()) {
        out.write(reinterpret_cast<const char*>(f.rows.data()), static_cast<std::streamsize>(f.rows.size() * 8));
        out.write(reinterpret_cast<const char*>(f.values.data()), static_cast<std::streamsize>(f.values.size() * 8));
    }
    return file.commit();
}

int64_t fetrFind(const FetrFile& f, int64_t row)
{
    const auto it = std::lower_bound(f.rows.begin(), f.rows.end(), row);
    return (it != f.rows.end() && *it == row) ? static_cast<int64_t>(it - f.rows.begin()) : -1;
}

// ── .spkx ──
namespace {
constexpr unsigned char kSpkxVersion = 1;
bool spkxSourcesValid(const std::vector<int64_t>& sources, int64_t nSpikes)
{
    for (const int64_t r : sources) if (r < -1 || r >= nSpikes) return false;
    return true;
}
} // namespace

SpkxFile readSpkx(const std::string& path)
{
    SpkxFile f;
    std::ifstream in(path, std::ios::binary);
    if (!in) return f;
    unsigned char magic[4] = {0, 0, 0, 0};
    in.read(reinterpret_cast<char*>(magic), 4);
    if (!in || magic[0] != 'S' || magic[1] != 'P' || magic[2] != 'X' || magic[3] != kSpkxVersion)
        return f;
    uint32_t nRows = 0, nSamples = 0, nChannels = 0, nSpikes = 0, group = 0, margin = 0, flags = 0;
    auto rdU32 = [&](uint32_t& v) { in.read(reinterpret_cast<char*>(&v), 4); };
    rdU32(nRows); rdU32(nSamples); rdU32(nChannels); rdU32(nSpikes); rdU32(group); rdU32(margin); rdU32(flags);
    if (!in) return f;

    // The header is untrusted: check the file holds the tables BEFORE allocating them.
    const std::streampos bodyStart = in.tellg();
    in.seekg(0, std::ios::end);
    const std::streamoff fileBytes = in.tellg();
    in.seekg(bodyStart);
    if (!in || fileBytes < 0 || bodyStart < 0 || fileBytes < static_cast<std::streamoff>(bodyStart)) return f;
    const uint64_t avail = static_cast<uint64_t>(fileBytes - static_cast<std::streamoff>(bodyStart));
    const uint64_t maxInt = static_cast<uint64_t>(std::numeric_limits<int>::max()) / 4;
    if (nSamples == 0 || nChannels == 0 || nSamples > maxInt || nChannels > maxInt || margin > maxInt) return f;
    const uint64_t rec = (static_cast<uint64_t>(nSamples) + 2ull * margin) * nChannels;
    if (rec > (std::numeric_limits<uint64_t>::max() - 32) / 2) return f;
    const uint64_t perRow = 8 + 8 + 8 + rec * 2;              // index, time, source, record
    if (static_cast<uint64_t>(nRows) > avail / perRow) return f;

    f.rows.resize(nRows); f.times.resize(nRows); f.sources.resize(nRows);
    if (nRows) {
        in.read(reinterpret_cast<char*>(f.rows.data()), static_cast<std::streamsize>(nRows * 8ull));
        in.read(reinterpret_cast<char*>(f.times.data()), static_cast<std::streamsize>(nRows * 8ull));
        in.read(reinterpret_cast<char*>(f.sources.data()), static_cast<std::streamsize>(nRows * 8ull));
    }
    f.records.resize(static_cast<std::size_t>(nRows * rec));
    if (!f.records.empty())
        in.read(reinterpret_cast<char*>(f.records.data()), static_cast<std::streamsize>(f.records.size() * 2));
    if (!in || !spkcIndexValid(f.rows, static_cast<int64_t>(nSpikes)) || !spkxSourcesValid(f.sources, static_cast<int64_t>(nSpikes))) {
        f.rows.clear(); f.times.clear(); f.sources.clear(); f.records.clear();
        return f;
    }
    f.nSpikes = static_cast<int64_t>(nSpikes);
    f.nSamples = static_cast<int>(nSamples);
    f.nChannels = static_cast<int>(nChannels);
    f.margin = static_cast<int>(margin);
    f.group = static_cast<int>(group);
    f.flags = flags;
    f.ok = true;
    return f;
}

bool writeSpkx(const std::string& path, const SpkxFile& f)
{
    if (f.nSpikes < 0 || f.nSamples <= 0 || f.nChannels <= 0 || f.margin < 0) return false;
    if (f.nSpikes > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) return false;
    const std::size_t rec = static_cast<std::size_t>(f.extendedSamples()) * static_cast<std::size_t>(f.nChannels);
    if (f.records.size() != f.rows.size() * rec) return false;
    if (f.times.size() != f.rows.size() || f.sources.size() != f.rows.size()) return false;
    if (!spkcIndexValid(f.rows, f.nSpikes) || !spkxSourcesValid(f.sources, f.nSpikes)) return false;
    ReplacingFile file(path, std::ios::binary);
    std::ofstream& out = file.out;
    if (!out) return false;
    const unsigned char magic[4] = {'S', 'P', 'X', kSpkxVersion};
    out.write(reinterpret_cast<const char*>(magic), 4);
    auto wrU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    wrU32(static_cast<uint32_t>(f.rows.size())); wrU32(static_cast<uint32_t>(f.nSamples));
    wrU32(static_cast<uint32_t>(f.nChannels));   wrU32(static_cast<uint32_t>(f.nSpikes));
    wrU32(static_cast<uint32_t>(f.group));       wrU32(static_cast<uint32_t>(f.margin));
    wrU32(f.flags);
    if (!f.rows.empty()) {
        out.write(reinterpret_cast<const char*>(f.rows.data()), static_cast<std::streamsize>(f.rows.size() * 8));
        out.write(reinterpret_cast<const char*>(f.times.data()), static_cast<std::streamsize>(f.times.size() * 8));
        out.write(reinterpret_cast<const char*>(f.sources.data()), static_cast<std::streamsize>(f.sources.size() * 8));
    }
    if (!f.records.empty())
        out.write(reinterpret_cast<const char*>(f.records.data()), static_cast<std::streamsize>(f.records.size() * 2));
    return file.commit();
}

int64_t spkxFind(const SpkxFile& f, int64_t row)
{
    const auto it = std::lower_bound(f.rows.begin(), f.rows.end(), row);
    return (it != f.rows.end() && *it == row) ? static_cast<int64_t>(it - f.rows.begin()) : -1;
}

bool spkxCut(const SpkxFile& f, int64_t k, int64_t t, int16_t* out)
{
    if (!f.ok || k < 0 || k >= static_cast<int64_t>(f.rows.size()) || !out) return false;
    const int64_t d = t - f.times[static_cast<std::size_t>(k)];
    if (d < -f.margin || d > f.margin) return false;
    const std::size_t nc = static_cast<std::size_t>(f.nChannels);
    const std::size_t rec = static_cast<std::size_t>(f.extendedSamples()) * nc;
    const int16_t* from = f.records.data() + static_cast<std::size_t>(k) * rec
                        + static_cast<std::size_t>(d + f.margin) * nc;
    std::copy(from, from + static_cast<std::size_t>(f.nSamples) * nc, out);
    return true;
}

EapFile growEap(const EapFile& in, int newT)
{
    if (!in.ok || newT <= in.nClasses) return in;           // no-op: already wide enough
    EapFile out = in;
    out.nClasses = newT;
    out.cells.assign(static_cast<std::size_t>(in.nSpikes) * newT, EAP_ABSENT);
    for (int64_t i = 0; i < in.nSpikes; ++i)
        for (int j = 0; j < in.nClasses; ++j)
            out.cells[static_cast<std::size_t>(i) * newT + j] =
                in.cells[static_cast<std::size_t>(i) * in.nClasses + j];
    return out;
}

std::vector<int64_t> eapClassSpikes(const EapFile& e, int classId)
{
    std::vector<int64_t> out;
    if (!e.ok || classId < 0 || classId >= e.nClasses) return out;
    for (int64_t i = 0; i < e.nSpikes; ++i)
        if (eapPresent(e.cells[static_cast<std::size_t>(i) * e.nClasses + classId]))
            out.push_back(i);
    return out;
}

std::vector<std::pair<int,int8_t>> eapSpikeClasses(const EapFile& e, int64_t spike)
{
    std::vector<std::pair<int,int8_t>> out;
    if (!e.ok || spike < 0 || spike >= e.nSpikes) return out;
    const std::size_t base = static_cast<std::size_t>(spike) * e.nClasses;
    for (int j = 0; j < e.nClasses; ++j) {
        const int8_t v = e.cells[base + j];
        if (eapPresent(v)) out.emplace_back(j, v);
    }
    return out;
}

// ── .tcl — template-class registry (see neurofileio.h) ──────────────────────
static std::string tclStatusToken(const TclEntry& t)
{
    switch (t.status) {
        case TclStatus::Active: return "active";
        case TclStatus::Tomb:   return "tomb";
        case TclStatus::Merged: return "merged:" + std::to_string(t.mergedInto);
        case TclStatus::Free:
        default:                return "free";
    }
}

// Strict decimal int: optional sign then digits, nothing else ("3abc" fails).
static bool parseIntStrict(const std::string& t, int& v)
{
    if (t.empty()) return false;
    std::size_t k = (t[0] == '-' || t[0] == '+') ? 1 : 0;
    if (k == t.size()) return false;
    long long acc = 0;
    for (; k < t.size(); ++k) {
        if (t[k] < '0' || t[k] > '9') return false;
        acc = acc * 10 + (t[k] - '0');
        if (acc > static_cast<long long>(std::numeric_limits<int>::max()) + 1) return false;
    }
    if (t[0] == '-') acc = -acc;
    if (acc < std::numeric_limits<int>::min() || acc > std::numeric_limits<int>::max()) return false;
    v = static_cast<int>(acc);
    return true;
}

TclRegistry readTcl(const std::string& path)
{
    TclRegistry reg;
    std::ifstream in(path);
    if (!in) return reg;

    std::string line;
    bool haveHeader = false;
    long declaredN = -1;
    std::vector<TclEntry> rows;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t s = line.find_first_not_of(" \t");
        if (s == std::string::npos || line[s] == '#') continue;
        if (!haveHeader) {
            std::istringstream hs(line);
            std::string key; int ver = 0;
            if (!(hs >> key >> ver) || key != "tcl" || ver < 1 || ver > kTclVersion) return TclRegistry{};
            reg.version = ver; haveHeader = true; continue;
        }
        // nClasses header line (space-separated) vs a col row (TAB-separated).
        if (line.compare(0, 9, "nClasses ") == 0) {
            std::istringstream ns(line);
            std::string key, extra;
            if (!(ns >> key >> declaredN) || declaredN < 0 || (ns >> extra)) return TclRegistry{};
            continue;
        }
        // col row: col <TAB> status <TAB> label <TAB> prov_clu <TAB> prov_stage <TAB> created
        // A malformed row fails the whole read: skipping it would shift every
        // later entry off its column (the engine indexes entries BY column).
        std::vector<std::string> f;
        std::string cur;
        for (char c : line) { if (c == '\t') { f.push_back(cur); cur.clear(); } else cur += c; }
        f.push_back(cur);
        if (f.size() < 2) return TclRegistry{};
        TclEntry e;
        if (!parseIntStrict(f[0], e.col)) return TclRegistry{};
        const std::string& st = f[1];
        if      (st == "active") e.status = TclStatus::Active;
        else if (st == "tomb")   e.status = TclStatus::Tomb;
        else if (st == "free")   e.status = TclStatus::Free;
        else if (st.compare(0, 7, "merged:") == 0) {
            e.status = TclStatus::Merged;
            if (!parseIntStrict(st.substr(7), e.mergedInto)) return TclRegistry{};
        } else return TclRegistry{};                         // unknown status token
        auto dash = [](const std::string& v) { return v == "-" ? std::string() : v; };
        if (f.size() > 2) e.label = dash(f[2]);
        if (f.size() > 3) { const std::string p = dash(f[3]);
            if (p.empty()) e.provenanceClu = -1;
            else if (!parseIntStrict(p, e.provenanceClu)) return TclRegistry{}; }
        if (f.size() > 4) e.provenanceStage = dash(f[4]);
        if (f.size() > 5) e.created = dash(f[5]);
        rows.push_back(e);
    }
    if (!haveHeader) return TclRegistry{};
    const long n = (declaredN >= 0) ? declaredN : static_cast<long>(rows.size());
    // Exactly one row per column 0..n-1: no duplicate, missing or out-of-range
    // col (this also bounds a crafted nClasses by the rows actually present).
    if (static_cast<long>(rows.size()) != n) return TclRegistry{};
    std::vector<TclEntry> byCol(rows.size());
    std::vector<char> seen(rows.size(), 0);
    for (const TclEntry& e : rows) {
        if (e.col < 0 || e.col >= n || seen[static_cast<std::size_t>(e.col)]) return TclRegistry{};
        seen[static_cast<std::size_t>(e.col)] = 1;
        if (e.status == TclStatus::Merged &&
            (e.mergedInto < 0 || e.mergedInto >= n || e.mergedInto == e.col)) return TclRegistry{};
        byCol[static_cast<std::size_t>(e.col)] = e;
    }
    reg.nClasses = static_cast<int>(n);
    reg.entries  = std::move(byCol);
    reg.ok = true;
    return reg;
}

bool writeTcl(const std::string& path, const TclRegistry& reg)
{
    ReplacingFile file(path, std::ios::openmode{});
    std::ofstream& out = file.out;
    if (!out) return false;
    out << "tcl " << reg.version << "\n";
    out << "nClasses " << reg.nClasses << "\n";
    out << "# col\tstatus\tlabel\tprovenance_clu\tprovenance_stage\tcreated\n";
    auto dash = [](const std::string& v) { return v.empty() ? std::string("-") : v; };
    for (const TclEntry& e : reg.entries) {
        out << e.col << '\t' << tclStatusToken(e) << '\t' << dash(e.label) << '\t'
            << (e.provenanceClu < 0 ? std::string("-") : std::to_string(e.provenanceClu)) << '\t'
            << dash(e.provenanceStage) << '\t' << dash(e.created) << "\n";
    }
    return file.commit();
}

TclRegistry initTcl(int nClasses)
{
    TclRegistry reg;
    reg.version = kTclVersion;
    reg.nClasses = (nClasses < 0) ? 0 : nClasses;
    reg.entries.resize(static_cast<std::size_t>(reg.nClasses));
    for (int i = 0; i < reg.nClasses; ++i) {
        reg.entries[static_cast<std::size_t>(i)].col = i;
        reg.entries[static_cast<std::size_t>(i)].status = TclStatus::Free;
    }
    reg.ok = true;
    return reg;
}

std::vector<EvtEntry> readEvt(const std::string& path, bool* ok)
{
    std::vector<EvtEntry> out;
    std::ifstream in(path);
    if (!in) { if (ok) *ok = false; return out; }

    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        EvtEntry e;
        if (!(ls >> e.timeMs)) continue;           // skip malformed lines
        // The label is the remainder of the line after the time token.
        std::string rest;
        std::getline(ls, rest);
        // trim a single leading space/tab left by the time token.
        size_t b = rest.find_first_not_of(" \t");
        e.label = (b == std::string::npos) ? std::string() : rest.substr(b);
        out.push_back(std::move(e));
    }
    if (ok) *ok = true;
    return out;
}

bool writeEvt(const std::string& path, const std::vector<EvtEntry>& events)
{
    ReplacingFile file(path, std::ios::openmode{});
    std::ofstream& os = file.out;
    if (!os) return false;
    // "%.6f" ms (nanosecond resolution, never scientific) — the convention of
    // the in-repo .evt writer process_plxconvert; the stream default kept only 6
    // significant digits, i.e. 1 s resolution past ~2.8 h.
    char buf[400];
    for (const auto& e : events) {
        std::snprintf(buf, sizeof buf, "%.6f", e.timeMs);
        os << buf << '\t' << e.label << '\n';
    }
    return file.commit();
}

// ── .dat / .lfp ─────────────────────────────────────────────────────────────
int64_t datSampleCount(const std::string& path, int nbChannels)
{
    if (nbChannels <= 0) return -1;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return -1;
    const std::streamoff bytes = in.tellg();
    if (bytes < 0) return -1;
    return static_cast<int64_t>(bytes)
         / (static_cast<int64_t>(nbChannels) * 2);
}

int64_t readDatWindow(const std::string& path, int nbChannels,
                      int64_t startSample, int64_t nSamples, int16_t* out)
{
    if (nbChannels <= 0 || nSamples < 0 || startSample < 0 || !out) return -1;
    std::ifstream in(path, std::ios::binary);
    if (!in) return -1;

    const std::streamoff byteOff =
        static_cast<std::streamoff>(startSample)
        * static_cast<std::streamoff>(nbChannels) * 2;
    in.seekg(byteOff, std::ios::beg);
    if (!in) return 0;                              // seek past EOF -> nothing

    const std::streamsize want =
        static_cast<std::streamsize>(nSamples)
        * static_cast<std::streamsize>(nbChannels)
        * static_cast<std::streamsize>(sizeof(int16_t));
    in.read(reinterpret_cast<char*>(out), want);
    const std::streamsize got = in.gcount();
    return static_cast<int64_t>(got) / (static_cast<int64_t>(nbChannels) * 2);
}

static bool fileExists(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    return f.good();
}

// ── Mandatory-method resolution (chain-of-custody naming) ───────────────────

std::string methodPath(const std::string& base, const std::string& type,
                       const std::string& method, int group)
{
    return neurosuite::custody::methodPath(base, type, method, group);
}

std::string stagePath(const std::string& base, const std::string& type,
                      const std::string& method, int group, const std::string& stage)
{
    return neurosuite::custody::stagePath(base, type, method, group, stage);
}

ResolvedInput resolveInputForMethod(const std::string& base, const std::string& type,
                                    int group, const std::string& method)
{
    ResolvedInput r;
    r.path    = methodPath(base, type, method, group);
    r.variant = method;
    r.dotted  = true;
    r.found   = fileExists(r.path);
    return r;
}

std::string methodFromPath(const std::string& path)
{
    // Delegate to the single source of truth.  custody::methodOf is robust
    // against a dotted base (the slot before the group is the method only if it
    // is NOT a known type token), fixing the prior a.b.spk.5 -> "spk" misparse.
    return neurosuite::custody::methodOf(path);
}

}  // namespace neurofileio
