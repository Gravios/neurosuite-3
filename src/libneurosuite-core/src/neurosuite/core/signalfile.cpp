// signalfile.cpp — see signalfile.hpp.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1          // fopencookie
#endif

#include "signalfile.hpp"

#include "butterworth.hpp"
#include "fileio64.hpp"
#include "subrecord.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace neurosuite {
namespace core {
namespace {

// ── The settings: <stem>.fil.params ──────────────────────────────────────────
// "program: ndm_hipass", then name<TAB>value.  An unknown name is an error: it
// could be a step of the signal this reader does not know, and the stream would
// silently lack it.
struct Settings {
    std::string filter = "butterworth", extension = "dat", precision = "auto";
    std::string recording;                 // a file in place of <stem>.<extension>
    std::vector<std::string> subtract;     // .sub records of what is taken off it before the filter
    double highPass = 800.0, lowPass = 0.0, samplingRate = 0.0;
    int order = 3, nChannels = 0;
};

bool number(const std::string& text, double& out)
{
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return !text.empty() && end == text.c_str() + text.size();
}

bool readSettings(const std::string& path, Settings& s, std::string& why)
{
    std::ifstream in(path);
    if (!in) { why = "no " + path + " (ndm_hipass --settings-only writes it)"; return false; }
    std::string line;
    if (!std::getline(in, line) || line != "program: ndm_hipass") {
        why = path + " is not a parameter file of ndm_hipass";
        return false;
    }
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        const std::size_t tab = line.find('\t');
        const std::string name = line.substr(0, tab);
        const std::string value = tab == std::string::npos ? std::string() : line.substr(tab + 1);
        double v = 0.0;
        bool ok = true;
        if      (name == "filter")         s.filter = value;
        else if (name == "inputExtension") s.extension = value;
        else if (name == "precision")      s.precision = value;
        else if (name == "recording")      s.recording = value;
        else if (name == "subtract")       s.subtract.push_back(value);
        else if (name == "highPassHz")   { ok = number(value, v); s.highPass = v; }
        else if (name == "lowPassHz")    { ok = number(value, v); s.lowPass = v; }
        else if (name == "samplingRate") { ok = number(value, v); s.samplingRate = v; }
        else if (name == "order")        { ok = number(value, v) && v == static_cast<int>(v); s.order = static_cast<int>(v); }
        else if (name == "nChannels")    { ok = number(value, v) && v == static_cast<int>(v); s.nChannels = static_cast<int>(v); }
        else if (name != "windowHalfLength") {
            why = path + ": unknown setting '" + name + "'";
            return false;
        }
        if (!ok) { why = path + ": " + name + " is '" + value + "', not a number"; return false; }
    }
    if (s.filter != "butterworth") {
        why = path + ": the " + s.filter + " filter is not made while reading; run ndm_hipass";
        return false;
    }
    if (s.nChannels < 1 || !(s.samplingRate > 0.0)) {
        why = path + " has no nChannels / samplingRate (written before 2026-12-26); "
              "ndm_hipass --settings-only adds them";
        return false;
    }
    if (s.precision != "auto" && s.precision != "double" && s.precision != "single" && s.precision != "float") {
        why = path + ": precision is '" + s.precision + "'";
        return false;
    }
    const int stages = (s.highPass > 0.0) + (s.lowPass > 0.0);
    if (s.highPass < 0.0 || s.lowPass < 0.0 || stages == 0 || s.highPass >= s.samplingRate / 2
        || s.lowPass >= s.samplingRate / 2 || (s.lowPass > 0.0 && s.highPass >= s.lowPass)
        || s.order < 1 || stages * ((s.order + 1) / 2) > BW_MAX_SECTIONS) {
        why = path + ": no filter with these corners and order";
        return false;
    }
    return true;
}

int threadCount()
{
    if (const char* e = std::getenv("OMP_NUM_THREADS")) {
        const int n = std::atoi(e);
        if (n > 0) return n;
    }
    const unsigned n = std::thread::hardware_concurrency();
    return n ? static_cast<int>(n) : 1;
}

// ── The filtered recording, by blocks ────────────────────────────────────────
class FilteredRecording {
public:
    ~FilteredRecording() { if (in_) std::fclose(in_); }

    bool open(const std::string& path, const Settings& s, std::string& why)
    {
        path_ = path;
        nCh_ = s.nChannels;
        in_ = std::fopen(path.c_str(), "rb");
        const std::int64_t bytes = in_ ? fileSize64(path) : -1;
        if (bytes < 0) { why = "cannot read " + path + ": " + std::strerror(errno); return false; }
        nRows_ = bytes / rowBytes();              // a trailing partial sample is dropped, as by the filter
        std::vector<BwSection> sos;
        if (s.highPass > 0.0) sos = bwDesign(s.order, s.highPass, s.samplingRate, true);
        if (s.lowPass > 0.0) {
            const auto l = bwDesign(s.order, s.lowPass, s.samplingRate, false);
            sos.insert(sos.end(), l.begin(), l.end());
        }
        M_ = bwMargin(sos);
        if (nRows_ <= M_) {
            why = path + " (" + std::to_string(nRows_) + " samples) is shorter than the filter's settling length ("
                  + std::to_string(M_) + " samples)";
            return false;
        }
        B_ = bwCpuBlock(M_);
        records_.resize(s.subtract.size());
        for (std::size_t i = 0; i < records_.size(); ++i) {
            if (!records_[i].open(s.subtract[i], &why)) return false;
            if (records_[i].recordingChannels() != nCh_ || records_[i].recordingSamples() != nRows_) {
                why = s.subtract[i] + ": the record of a recording of " + std::to_string(records_[i].recordingSamples())
                      + " samples of " + std::to_string(records_[i].recordingChannels()) + " channels; " + path + " has "
                      + std::to_string(nRows_) + " of " + std::to_string(nCh_);
                return false;
            }
        }
        single_ = s.precision == "single" || s.precision == "float";
        if (single_) cf_ = bwToCoefs<float>(sos); else cd_ = bwToCoefs<double>(sos);
        nThreads_ = std::min(threadCount(), nCh_);
        return true;
    }

    std::int64_t size() const { return nRows_ * rowBytes(); }

    /** @p n bytes from byte @p pos on, fewer at the end; -1 when the recording cannot be read. */
    std::int64_t read(std::int64_t pos, char* out, std::int64_t n)
    {
        std::int64_t done = 0;
        while (done < n && pos < size()) {
            const long long k = pos / rowBytes() / B_;
            const Block* b = block(k);
            if (!b) return -1;
            const std::int64_t off = pos - k * B_ * rowBytes();
            const std::int64_t have = std::min<std::int64_t>(n - done, b->bytes - off);
            std::memcpy(out + done, reinterpret_cast<const char*>(b->data.data()) + off, static_cast<std::size_t>(have));
            done += have;
            pos += have;
        }
        return done;
    }

    const std::string& path() const { return path_; }

private:
    struct Block {
        long long k = -1;                          // which one; -1: none
        std::int64_t bytes = 0;
        unsigned long long used = 0;
        std::vector<short> data;
    };

    std::int64_t rowBytes() const { return static_cast<std::int64_t>(nCh_) * static_cast<std::int64_t>(sizeof(short)); }

    template <typename T>
    void filterRows(const BwCoefs<T>& c, long long row0, long long s, long long e, short* out)
    {
        std::atomic<int> next{0};
        auto work = [&] {
            std::vector<T> scratch(static_cast<std::size_t>((e - s) + 2LL * M_));
            for (int ch = next++; ch < nCh_; ch = next++)
                bwFilterBlock<T>(raw_.data(), row0, nRows_, nCh_, ch, s, e, M_, c, scratch.data(), 1, out, s);
        };
        std::vector<std::thread> pool;
        for (int t = 1; t < nThreads_; ++t) pool.emplace_back(work);
        work();
        for (std::thread& t : pool) t.join();
    }

    /** Takes the records off raw_, which holds the rows [row0, row1). */
    bool subtractRecords(long long row0, long long row1)
    {
        if (records_.empty()) return true;
        const std::size_t n = static_cast<std::size_t>((row1 - row0) * nCh_);
        wide_.assign(raw_.begin(), raw_.begin() + static_cast<std::ptrdiff_t>(n));
        for (SubRecord& r : records_)
            if (!r.subtractFrom(wide_.data(), nCh_, row0, row1 - row0)) return false;
        for (std::size_t i = 0; i < n; ++i) raw_[i] = static_cast<short>(std::clamp<std::int32_t>(wide_[i], -32768, 32767));
        return true;
    }

    const Block* block(long long k)
    {
        Block* slot = &blocks_[0];
        for (Block& b : blocks_) {
            if (b.k == k) { b.used = ++clock_; return &b; }
            if (b.used < slot->used) slot = &b;
        }
        const long long s = k * B_, e = std::min<long long>(s + B_, nRows_);
        const long long r0 = std::max<long long>(s - M_, 0), r1 = std::min<long long>(e + M_, nRows_);
        raw_.resize(static_cast<std::size_t>((B_ + 2LL * M_) * nCh_));
        const std::size_t want = static_cast<std::size_t>((r1 - r0) * nCh_);
        slot->k = -1;
        if (fseek64(in_, r0 * rowBytes(), SEEK_SET) != 0
            || std::fread(raw_.data(), sizeof(short), want, in_) != want
            || !subtractRecords(r0, r1))
            return nullptr;
        slot->data.resize(static_cast<std::size_t>(B_ * nCh_));
        if (single_) filterRows<float>(cf_, r0, s, e, slot->data.data());
        else         filterRows<double>(cd_, r0, s, e, slot->data.data());
        slot->k = k;
        slot->bytes = (e - s) * rowBytes();
        slot->used = ++clock_;
        return slot;
    }

    std::string path_;
    std::FILE* in_ = nullptr;
    int nCh_ = 0, M_ = 0, nThreads_ = 1;
    long long B_ = 0, nRows_ = 0;
    bool single_ = false;
    BwCoefs<double> cd_{};
    BwCoefs<float> cf_{};
    std::vector<short> raw_;
    std::vector<std::int32_t> wide_;
    std::vector<SubRecord> records_;
    std::array<Block, 3> blocks_;
    unsigned long long clock_ = 0;
};

// ── The FILE* on it ──────────────────────────────────────────────────────────
struct Stream {
    FilteredRecording signal;
    std::int64_t pos = 0;
};

[[maybe_unused]] std::int64_t streamRead(Stream* s, char* buf, std::int64_t n)
{
    const std::int64_t got = s->signal.read(s->pos, buf, n);
    if (got < 0) {
        std::fprintf(stderr, "error: reading %s failed; stopped\n", s->signal.path().c_str());
        std::fflush(stderr);
        std::_Exit(1);
    }
    s->pos += got;
    return got;
}

[[maybe_unused]] std::int64_t streamSeek(Stream* s, std::int64_t offset, int whence)
{
    const std::int64_t from = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? s->pos : s->signal.size();
    if (from + offset < 0) { errno = EINVAL; return -1; }
    return s->pos = from + offset;
}

#if defined(__linux__)
constexpr bool kCanStream = true;
std::FILE* makeStream(Stream* s)
{
    cookie_io_functions_t io{};
    io.read = [](void* c, char* buf, std::size_t n) -> ssize_t {
        return static_cast<ssize_t>(streamRead(static_cast<Stream*>(c), buf, static_cast<std::int64_t>(n)));
    };
    io.seek = [](void* c, off64_t* offset, int whence) -> int {
        const std::int64_t p = streamSeek(static_cast<Stream*>(c), *offset, whence);
        if (p < 0) return -1;
        *offset = p;
        return 0;
    };
    io.close = [](void* c) -> int { delete static_cast<Stream*>(c); return 0; };
    return ::fopencookie(s, "rb", io);
}
#elif defined(__APPLE__)
constexpr bool kCanStream = true;
std::FILE* makeStream(Stream* s)
{
    return ::funopen(s,
        [](void* c, char* buf, int n) -> int { return static_cast<int>(streamRead(static_cast<Stream*>(c), buf, n)); },
        nullptr,
        [](void* c, fpos_t offset, int whence) -> fpos_t { return streamSeek(static_cast<Stream*>(c), offset, whence); },
        [](void* c) -> int { delete static_cast<Stream*>(c); return 0; });
}
#else
constexpr bool kCanStream = false;
std::FILE* makeStream(Stream*) { return nullptr; }
#endif

std::FILE* fromRecording(const std::string& path, std::string& why)
{
    // A link to a .fil that is gone (the steps' temporary input link): the target's stem.
    std::string fil = path;
    std::error_code ec;
    for (int hop = 0; hop < 16 && fs::is_symlink(fs::symlink_status(fil, ec)); ++hop) {
        const fs::path to = fs::read_symlink(fil, ec);
        if (ec) break;
        fil = (to.is_absolute() ? to : fs::path(fil).parent_path() / to).string();
    }
    if (fil.size() <= 4 || fil.compare(fil.size() - 4, 4, ".fil") != 0) { why = "no " + path; return nullptr; }
    const std::string stem = fil.substr(0, fil.size() - 4);
    if (!kCanStream) {
        why = "no " + fil + " (this system cannot filter while reading; run ndm_hipass)";
        return nullptr;
    }
    Settings s;
    if (!readSettings(fil + ".params", s, why)) { why = "no " + fil + ", and " + why; return nullptr; }
    auto stream = std::make_unique<Stream>();
    // Files named in the settings are named from the settings' directory.
    const fs::path dir = fs::path(fil).parent_path();
    const std::string source = s.recording.empty() ? stem + "." + s.extension : (dir / s.recording).string();
    for (std::string& r : s.subtract) r = (dir / r).string();
    if (!stream->signal.open(source, s, why)) { why = "no " + fil + ", and " + why; return nullptr; }
    std::FILE* f = makeStream(stream.get());
    if (!f) { why = "no " + fil + ", and no stream for it"; return nullptr; }
    stream.release();                              // fclose deletes it

    static std::mutex lock;
    static std::set<std::string> told;
    const std::lock_guard<std::mutex> hold(lock);
    if (told.insert(fil).second) {
        std::string band;
        char text[64];
        if (s.highPass > 0.0) { std::snprintf(text, sizeof text, "high-pass %g Hz", s.highPass); band += text; }
        if (s.lowPass > 0.0)  { std::snprintf(text, sizeof text, "%slow-pass %g Hz", band.empty() ? "" : ", ", s.lowPass); band += text; }
        const std::string less = s.subtract.empty() ? std::string()
            : " less " + std::to_string(s.subtract.size()) + " record" + (s.subtract.size() == 1 ? "" : "s") + " of a strip";
        std::fprintf(stderr, "no %s: filtering %s%s while reading (%s, order %d)\n",
                     fil.c_str(), source.c_str(), less.c_str(), band.c_str(), s.order);
    }
    return f;
}

}  // namespace

std::FILE* openSignal(const std::string& path, std::string* error)
{
    errno = 0;
    if (std::FILE* f = std::fopen(path.c_str(), "rb")) return f;
    const int e = errno;
    std::string why = path + ": " + std::strerror(e);
    if (e == ENOENT)
        if (std::FILE* f = fromRecording(path, why)) return f;
    if (error) *error = why;
    else std::fprintf(stderr, "error: %s\n", why.c_str());
    errno = e;
    return nullptr;
}

}  // namespace core
}  // namespace neurosuite
