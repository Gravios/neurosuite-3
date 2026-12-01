/***************************************************************************
 * binfile.h
 *
 * Low-level binary I/O for .res, .fet, .clu files.
 *
 * Format:
 *   .res  — no header; N × int64_t timestamps (little-endian)
 *   .fet  — int32_t nDimensions; N × nDimensions × int64_t row-major
 *   .clu  — int32_t nClusters;   N × int32_t cluster ids
 *
 * All integers are native-endian (same machine reads and writes).
 * The spike count N is inferred from file size / record size.
 ***************************************************************************/

#pragma once

#include <QString>
#include <neurosuite/core/fileio64.hpp>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace BinFile {

// ---------------------------------------------------------------------------
// .res  — timestamps
// ---------------------------------------------------------------------------

/// Read all timestamps. Returns false on I/O error.
inline bool readRes(const QString& path, std::vector<int64_t>& ts)
{
    FILE* f = fopen(path.toLocal8Bit().constData(), "rb");
    if (!f) return false;
    neurosuite::core::fseek64(f, 0, SEEK_END);
    int64_t sz = static_cast<int64_t>(neurosuite::core::ftell64(f));
    rewind(f);
    int64_t n = sz / static_cast<int64_t>(sizeof(int64_t));
    ts.resize(static_cast<size_t>(n));
    bool ok = (static_cast<int64_t>(fread(ts.data(), sizeof(int64_t), static_cast<size_t>(n), f)) == n);
    fclose(f);
    return ok;
}

/// Write all timestamps. Returns false on I/O error.
inline bool writeRes(const QString& path, const std::vector<int64_t>& ts)
{
    FILE* f = fopen(path.toLocal8Bit().constData(), "wb");
    if (!f) return false;
    bool ok = (fwrite(ts.data(), sizeof(int64_t), ts.size(), f) == ts.size());
    fclose(f);
    return ok;
}

// ---------------------------------------------------------------------------
// .fet  — features
// ---------------------------------------------------------------------------

struct FetFile {
    int32_t              nDimensions = 0;
    int64_t              nSpikes     = 0;
    std::vector<int64_t> data; // [spike * nDimensions + dim], last dim = timestamp
};

/// Read .fet. Returns false on I/O error or corrupt header.
inline bool readFet(const QString& path, FetFile& fet)
{
    FILE* f = fopen(path.toLocal8Bit().constData(), "rb");
    if (!f) return false;

    if (fread(&fet.nDimensions, sizeof(int32_t), 1, f) != 1) { fclose(f); return false; }
    if (fet.nDimensions <= 0) { fclose(f); return false; }

    neurosuite::core::fseek64(f, 0, SEEK_END);
    int64_t sz = static_cast<int64_t>(neurosuite::core::ftell64(f)) - static_cast<int64_t>(sizeof(int32_t));
    rewind(f);
    neurosuite::core::fseek64(f, sizeof(int32_t), SEEK_SET);

    fet.nSpikes = sz / (static_cast<int64_t>(sizeof(int64_t)) * fet.nDimensions);
    int64_t total = fet.nSpikes * fet.nDimensions;
    fet.data.resize(static_cast<size_t>(total));
    bool ok = (static_cast<int64_t>(fread(fet.data.data(), sizeof(int64_t), static_cast<size_t>(total), f)) == total);
    fclose(f);
    return ok;
}

// ---------------------------------------------------------------------------
// .clu  — cluster ids
// ---------------------------------------------------------------------------

struct CluFile {
    int32_t              nClusters = 0;
    std::vector<int32_t> ids;      // one per spike, in timestamp order
};

/// Read .clu. Returns false on I/O error or corrupt header.
inline bool readClu(const QString& path, CluFile& clu)
{
    FILE* f = fopen(path.toLocal8Bit().constData(), "rb");
    if (!f) return false;

    if (fread(&clu.nClusters, sizeof(int32_t), 1, f) != 1) { fclose(f); return false; }

    neurosuite::core::fseek64(f, 0, SEEK_END);
    int64_t sz = static_cast<int64_t>(neurosuite::core::ftell64(f)) - static_cast<int64_t>(sizeof(int32_t));
    rewind(f);
    neurosuite::core::fseek64(f, sizeof(int32_t), SEEK_SET);

    int64_t n = sz / static_cast<int64_t>(sizeof(int32_t));
    clu.ids.resize(static_cast<size_t>(n));
    bool ok = (static_cast<int64_t>(fread(clu.ids.data(), sizeof(int32_t), static_cast<size_t>(n), f)) == n);
    fclose(f);
    return ok;
}

/// Write .clu. Returns false on I/O error.
inline bool writeClu(const QString& path, const CluFile& clu)
{
    FILE* f = fopen(path.toLocal8Bit().constData(), "wb");
    if (!f) return false;
    bool ok = (fwrite(&clu.nClusters, sizeof(int32_t), 1, f) == 1);
    if (ok)
        ok = (fwrite(clu.ids.data(), sizeof(int32_t), clu.ids.size(), f)
              == clu.ids.size());
    fclose(f);
    return ok;
}

// ---------------------------------------------------------------------------
// Random-access helpers (for realignment — no full load needed)
// ---------------------------------------------------------------------------

} // namespace BinFile
