// subrecord.hpp — read a .sub file: what a strip subtracted from a recording
// (doc/ndmanager-plugins/formats/sub.md).
//
//   neurosuite::core::SubRecord rec;
//   std::string why;
//   if (!rec.open("rat01-es1.sub.6", &why)) ...
//   rec.subtractFrom(buf, nChannels, firstRow, rows);   // int32, sample-major
//
// The recording before the strip less the records of its groups is the recording
// after it, sample for sample.  Records add up, and one record may hold a sample
// in several runs (a difference an int16 does not hold), so subtract them all in
// a wider type and clip once.
//
// The index is held in memory (16 bytes per run), the values are read from the
// file.  ndm_subrecord.py is the writer and the Python reader; both refuse the
// same files.
//
// Header-only.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef NEUROSUITE_CORE_SUBRECORD_HPP
#define NEUROSUITE_CORE_SUBRECORD_HPP

#include "fileio64.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace neurosuite {
namespace core {

class SubRecord {
public:
    SubRecord() = default;
    ~SubRecord() { if (file_) std::fclose(file_); }
    SubRecord(const SubRecord&) = delete;
    SubRecord& operator=(const SubRecord&) = delete;
    SubRecord(SubRecord&& o) noexcept { *this = std::move(o); }
    SubRecord& operator=(SubRecord&& o) noexcept
    {
        std::swap(file_, o.file_);
        std::swap(group_, o.group_);
        std::swap(recChannels_, o.recChannels_);
        std::swap(recSamples_, o.recSamples_);
        std::swap(body_, o.body_);
        std::swap(longest_, o.longest_);
        channels_.swap(o.channels_);
        starts_.swap(o.starts_);
        counts_.swap(o.counts_);
        offsets_.swap(o.offsets_);
        return *this;
    }

    /** Reads the header and the index.  False, with the reason in @p why, for a
     *  file that is not a whole .sub of version 1. */
    bool open(const std::string& path, std::string* why)
    {
        const auto no = [&](const std::string& reason) { if (why) *why = path + ": " + reason; return false; };
        file_ = std::fopen(path.c_str(), "rb");
        if (!file_) return no(std::strerror(errno));
        unsigned char h[64];
        if (std::fread(h, 1, sizeof h, file_) != sizeof h) return no("shorter than the 64-byte header");
        if (std::memcmp(h, "SUB", 3) != 0) return no("not a .sub file");
        if (h[3] != 1) return no("version " + std::to_string(h[3]) + " of the .sub layout; this reader takes version 1");
        std::uint32_t u[5];
        std::int64_t q[3];
        std::memcpy(u, h + 4, sizeof u);
        std::memcpy(q, h + 24, sizeof q);
        const std::int64_t headerBytes = u[0], nCh = u[2], nRuns = q[1], nSamples = q[2];
        group_ = u[1];
        recChannels_ = u[3];
        recSamples_ = q[0];
        if (nRuns == -1) return no("not finished (the strip that was writing it did not end)");
        const std::int64_t size = fileSize64(path);
        if (nCh < 1 || nCh > recChannels_ || recSamples_ < 0 || nRuns < 0 || nSamples < 0 || headerBytes != 64 + 4 * nCh
            || nRuns > size / 16 || nSamples > size / (2 * nCh) || size != headerBytes + 2 * nSamples * nCh + 16 * nRuns)
            return no("its size is not what its header says");
        body_ = headerBytes;
        std::vector<std::uint32_t> ch(static_cast<std::size_t>(nCh));
        starts_.resize(static_cast<std::size_t>(nRuns));
        counts_.resize(static_cast<std::size_t>(nRuns));
        if (std::fread(ch.data(), 4, ch.size(), file_) != ch.size()
            || fseek64(file_, headerBytes + 2 * nSamples * nCh, SEEK_SET) != 0
            || std::fread(starts_.data(), 8, starts_.size(), file_) != starts_.size()
            || std::fread(counts_.data(), 8, counts_.size(), file_) != counts_.size())
            return no("cannot be read");
        channels_.assign(ch.begin(), ch.end());
        std::vector<std::int64_t> sorted = channels_;
        std::sort(sorted.begin(), sorted.end());
        if (sorted.back() >= recChannels_ || std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
            return no("a channel outside the recording, or listed twice");
        offsets_.resize(starts_.size());
        std::int64_t held = 0;
        for (std::size_t i = 0; i < starts_.size(); ++i) {
            if (counts_[i] < 1 || starts_[i] < 0 || counts_[i] > recSamples_ - starts_[i] || (i && starts_[i] < starts_[i - 1]))
                return no("a run that is empty, out of order or outside the recording");
            offsets_[i] = held;
            held += counts_[i];
            longest_ = std::max(longest_, counts_[i]);
        }
        if (held != nSamples) return no("the runs do not hold the samples its header says");
        return true;
    }

    std::int64_t recordingChannels() const { return recChannels_; }
    std::int64_t recordingSamples() const { return recSamples_; }
    std::int64_t group() const { return group_; }

    /** @p buf holds @p rows samples of the whole recording from sample @p first
     *  on, @p nCh values each: takes this record's values off them.  False when the
     *  values cannot be read. */
    bool subtractFrom(std::int32_t* buf, std::int64_t nCh, std::int64_t first, std::int64_t rows)
    {
        const std::int64_t end = first + rows, width = static_cast<std::int64_t>(channels_.size());
        // No run is longer than longest_, so none that starts before this holds a sample here.
        std::size_t i = static_cast<std::size_t>(std::lower_bound(starts_.begin(), starts_.end(), first - longest_ + 1) - starts_.begin());
        for (; i < starts_.size() && starts_[i] < end; ++i) {
            const std::int64_t lo = std::max(starts_[i], first), hi = std::min(starts_[i] + counts_[i], end);
            if (hi <= lo) continue;
            const std::int64_t at = body_ + 2 * width * (offsets_[i] + lo - starts_[i]);
            values_.resize(static_cast<std::size_t>((hi - lo) * width));
            if (at != next_ && fseek64(file_, at, SEEK_SET) != 0) return false;
            next_ = -1;
            if (std::fread(values_.data(), 2, values_.size(), file_) != values_.size()) return false;
            next_ = at + 2 * static_cast<std::int64_t>(values_.size());
            const std::int16_t* v = values_.data();
            for (std::int64_t t = lo; t < hi; ++t) {
                std::int32_t* row = buf + (t - first) * nCh;
                for (const std::int64_t c : channels_) row[c] -= *v++;
            }
        }
        return true;
    }

private:
    std::FILE* file_ = nullptr;
    std::int64_t group_ = 0, recChannels_ = 0, recSamples_ = 0, body_ = 0, longest_ = 0;
    std::int64_t next_ = -1;                           // where the file stands, when known
    std::vector<std::int64_t> channels_, starts_, counts_, offsets_;
    std::vector<std::int16_t> values_;
};

}  // namespace core
}  // namespace neurosuite

#endif  // NEUROSUITE_CORE_SUBRECORD_HPP
