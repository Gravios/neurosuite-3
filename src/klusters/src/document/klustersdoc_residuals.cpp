/***************************************************************************
 * klustersdoc_residuals.cpp -- the partner's spike of a collision row
 *
 * The corrected collision rows (klustersdoc_spkc.cpp) show a row as its own
 * unit's spike: the partner is subtracted.  This is the other half -- the
 * partner's spike, with the own unit subtracted -- for looking at the collision
 * itself and for checking that the partner named is the right one
 * (formats/spkr.md).
 *
 *   record(i) = W(t_i + tau)  -  median over j of  W(t_j + tau)
 *
 * W(t) is the window the group's .spk would hold for a spike at time t, cut from
 * the recording in the .spk's own domain (KlustersDoc::spikeCutSpecFor), so the
 * partner is centred and whole, also where it leaves row i's own window.  The j
 * are the row's NEIGHBOURS in its own cluster: of the up to kPool spikes nearest
 * to it in time that are not collisions, the kNearest whose records are closest
 * to the row's own part (its corrected record).  Cut at the same displacement,
 * their windows hold the own unit where it lies in row i's window; the median
 * over them is free of what any one of them holds besides.
 *
 * No detrending.  The recording is high-passed, and what a window keeps of the
 * background is what a .spk record of the partner's unit keeps too; a line
 * fitted over a spike's 1.6 ms would take part of the spike with it.  The
 * report gives the records' edge level beside the same rows' .spk records' so
 * that a trend would be seen.
 *
 * DUPLICATES.  The partner's spike may be a row already.  Every record is given
 * a kind (neurofileio::SpkrKind, residualtwins.h): detected when a row lies
 * within kTwin samples of t_i + tau -- the partner's own by preference, else any
 * cluster's --, repeated when another collision row's residual is the same spike,
 * recovered otherwise.  Nothing here
 * adds a row; the kinds are for the tools that do.
 *
 * The records live in memory (KlustersDoc::residuals), are shown through
 * Data::setResidualRecords -- the waveform tables only -- and are written to the
 * stage's .spkr at Save.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "klustersdoc.h"
#include "klustersdoc_internal.h"

#include "configuration.h"
#include "data.h"
#include "filecommit.h"
#include "residualtwins.h"
#include "spkoverlay.h"

#include "neurosuite/core/custody.hpp"
#include "neurosuite/core/neurofileio.h"
#include "neurosuite/core/spike_extract.hpp"
#include "neurosuite/core/fileio64.hpp"
#include "pca_row_projection.h"

#include <QDateTime>
#include <QDebug>
#include <QElapsedTimer>
#include <QDir>
#include <QFileInfo>
#include <QTextStream>

#include <algorithm>
#include <map>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

using namespace klustersdoc_internal;   // featureMethod, methodIsStderiv

namespace {

constexpr int kPool          = 400;   ///< spikes of the row's cluster nearest in time that are looked at
constexpr int kNearest       = 50;    ///< ... of which this many, the nearest in waveform, make the median
constexpr int kMinNeighbours = 10;    ///< a cluster with fewer clean spikes gives no residual
constexpr int kTwin          = 6;     ///< samples within which two spike times are one spike
constexpr int kChunk         = 64;    ///< rows cut from the recording in one pass
constexpr int kEdge          = 4;     ///< samples at either end of a record that make its edge level
constexpr int kAlign         = 6;     ///< samples a residual may be moved to bring its peak to the template's
constexpr int kMatchMinRows  = 50;    ///< clean rows a cluster needs to be scored against
constexpr int kMatchSample   = 5000;  ///< rows a cluster's spread is taken from
constexpr int kDoubtfulSpikes = 20;   ///< a partner with fewer spikes is not called doubtful
constexpr int kDoubtfulOneIn = 5;     ///< doubtful: the partner fits best for fewer than 1 in this many
constexpr int kTemplateRows  = 200;   ///< rows of the partner's cluster its local template is the mean of

/** |mean| of a record's first and last kEdge samples, over the channels. */
double edgeLevel(const int16_t* rec, int nSamp, int nChan)
{
    const int e = std::min(kEdge, nSamp / 2);
    if (e <= 0) return 0.0;
    double sum = 0.0;
    for (int s = 0; s < e; ++s)
        for (int c = 0; c < nChan; ++c)
            sum += rec[static_cast<std::size_t>(s) * nChan + c] + rec[static_cast<std::size_t>(nSamp - 1 - s) * nChan + c];
    return std::fabs(sum / (2.0 * e * nChan));
}

/** A cursor into the recording for each thread that cuts windows (extractSpikeWindows seeks and
 *  reads its FILE*): as many as OpenMP would start, one when the build has no OpenMP or a
 *  further cursor does not open.  Empty when the recording itself does not open. */
struct Cursors {
    std::vector<FILE*> files;
    explicit Cursors(const QString& path, bool wanted = true)
    {
        if (!wanted) return;
        int n = 1;
#ifdef _OPENMP
        n = std::max(1, omp_get_max_threads());
#endif
        for (int i = 0; i < n; ++i) {
            FILE* f = std::fopen(path.toLocal8Bit().constData(), "rb");
            if (!f) break;
            files.push_back(f);
        }
        while (files.size() > 1 && static_cast<int>(files.size()) < n) { std::fclose(files.back()); files.pop_back(); }
    }
    ~Cursors() { for (FILE* f : files) std::fclose(f); }
    Cursors(const Cursors&) = delete;
    Cursors& operator=(const Cursors&) = delete;
    int threads() const { return std::max<int>(1, static_cast<int>(files.size())); }
    /** The calling thread's cursor (null when the recording did not open). */
    FILE* mine() const
    {
        if (files.empty()) return nullptr;
#ifdef _OPENMP
        return files[static_cast<std::size_t>(omp_get_thread_num()) % files.size()];
#else
        return files.front();
#endif
    }
};

/** The windows of a set of jobs: per job its target's, then its neighbours'. */
struct WindowSet {
    std::vector<std::size_t> first;      ///< jobs + 1: where each job's windows start
    std::vector<int16_t>     windows;    ///< first.back() records
};

/** Cuts @p times -- per job the target's time, then each neighbour's -- from the recording in
 *  one pass, in time order (the extractor's cursor only moves forward). */
void cutWindows(FILE* fil, const neurosuite::core::SpikeWindowSpec& window, std::size_t rec,
                const std::vector<std::vector<qint64>>& times, WindowSet& ws, int64_t* outOfRange)
{
    ws.first.assign(times.size() + 1, 0);
    for (std::size_t j = 0; j < times.size(); ++j) ws.first[j + 1] = ws.first[j] + times[j].size();
    ws.windows.assign(ws.first.back() * rec, 0);
    struct Request { qint64 time; std::size_t slot; };
    std::vector<Request> requests;
    requests.reserve(ws.first.back());
    for (std::size_t j = 0; j < times.size(); ++j)
        for (std::size_t k = 0; k < times[j].size(); ++k) requests.push_back(Request{times[j][k], ws.first[j] + k});
    std::sort(requests.begin(), requests.end(), [](const Request& a, const Request& b) { return a.time < b.time; });
    // The windows of a job lie minutes apart: one window per read.  With the extractor's
    // 8 MB buffer each of them was a refill, about a thousand times what it used.
    neurosuite::core::SpikeWindowSpec one = window;
    one.bufferBytes = 0;
    neurosuite::core::extractSpikeWindows(
        fil, static_cast<int64_t>(requests.size()), one,
        [&](int64_t i) { return static_cast<int64_t>(requests[static_cast<std::size_t>(i)].time); },
        [&](int64_t i, const int16_t* row) {
            std::copy(row, row + rec, ws.windows.begin() + static_cast<std::ptrdiff_t>(requests[static_cast<std::size_t>(i)].slot * rec));
        },
        outOfRange);
}

/** Job @p job's target window less the median of its neighbours' windows, value by value. */
void targetLessMedian(const WindowSet& ws, std::size_t job, std::size_t rec, int16_t* out)
{
    const std::size_t at = ws.first[job], n = ws.first[job + 1] - at - 1;
    const int16_t* target = &ws.windows[at * rec];
    std::vector<int16_t> column(n);
    for (std::size_t i = 0; i < rec; ++i) {
        double med = 0.0;
        if (n > 0) {
            for (std::size_t k = 0; k < n; ++k) column[k] = ws.windows[(at + 1 + k) * rec + i];
            std::nth_element(column.begin(), column.begin() + static_cast<std::ptrdiff_t>(n / 2), column.end());
            med = column[n / 2];
            if (n % 2 == 0)                                    // the mean of the two middle values
                med = 0.5 * (med + *std::max_element(column.begin(), column.begin() + static_cast<std::ptrdiff_t>(n / 2)));
        }
        out[i] = static_cast<int16_t>(std::clamp<long>(std::lround(target[i] - med), -32768, 32767));
    }
}

double medianOf(std::vector<double>& v)
{
    if (v.empty()) return 0.0;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
    return v[v.size() / 2];
}

/** Rows @p rows (0-based, any order) of the binary .fet @p path, one after the other in
 *  @p out; false when the file is not @p nDims columns by @p nSpikes rows. */
bool readFetRows(const QString& path, const std::vector<qint64>& rows, int nDims, qint64 nSpikes, std::vector<int64_t>& out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    qint32 header = 0;
    // reinterpret_cast: the .fet's header is a native int32, its body native int64 rows.
    if (f.read(reinterpret_cast<char*>(&header), sizeof(header)) != sizeof(header) || header != nDims || nDims < 2) return false;
    const qint64 rowBytes = static_cast<qint64>(nDims) * static_cast<qint64>(sizeof(int64_t));
    if (f.size() != static_cast<qint64>(sizeof(header)) + nSpikes * rowBytes) return false;
    out.assign(rows.size() * static_cast<std::size_t>(nDims), 0);
    for (std::size_t k = 0; k < rows.size(); ++k) {
        if (rows[k] < 0 || rows[k] >= nSpikes) return false;
        if (!f.seek(static_cast<qint64>(sizeof(header)) + rows[k] * rowBytes)) return false;
        if (f.read(reinterpret_cast<char*>(&out[k * static_cast<std::size_t>(nDims)]), rowBytes) != rowBytes) return false;
    }
    return true;
}

/** The first nCh x nComp columns of @p row: @p record (a .spk record of @p nChan channels)
 *  through @p pca, as a .fet row is made. */
void projectRecord(const neurosuite::core::PcaBasis& pca, const int16_t* record, int nChan, qint64* row)
{
    std::vector<int64_t> coef(static_cast<std::size_t>(pca.nCh) * static_cast<std::size_t>(pca.nComp));
    klusters::projectSpikeOntoPca(pca, [&](int ch, int j) {
        return static_cast<double>(record[static_cast<std::size_t>(pca.recShift + j) * nChan + ch]);
    }, coef.data());
    for (std::size_t k = 0; k < coef.size(); ++k) row[k] = coef[k];
}

/** The feature spaces of @p doc a residual record can be given a row in, the .clu's own
 *  first: every usable space that is a projection of a .spk method in @p spkMethods through
 *  a basis fitting records of @p nChan x @p nSamp, and (when @p withDetached) every usable
 *  space without a basis.  @p bases gets each space's basis (unset for a detached one),
 *  @p skipped the spaces left out and why. */
QList<KlustersDoc::ResidualSpace> residualSpacesOf(const KlustersDoc& doc, const QStringList& spkMethods, int nChan, int nSamp,
                                                   std::vector<neurosuite::core::PcaBasis>& bases, QStringList& skipped,
                                                   bool withDetached = true)
{
    QList<KlustersDoc::ResidualSpace> spaces;
    bases.clear();
    const QString stem = QFileInfo(doc.url()).absolutePath() + QLatin1Char('/') + doc.documentBaseName();
    const QString group = doc.currentElectrodeGroupID();
    for (const KlustersDoc::FeatureSpace& fs : doc.availableFeatureSpaces()) {
        if (!fs.usable) { skipped << QObject::tr("%1: %2").arg(fs.method, fs.reason); continue; }
        KlustersDoc::ResidualSpace space;
        space.method = fs.method;
        // (the method of a stage's own .spk is not read off its name by custody::methodOf:
        // the stage tag follows the group)
        space.spkMethod = fs.spkMethod.isEmpty() ? featureMethod(fs.spkPath) : fs.spkMethod;
        space.fetPath = fs.fetPath;
        space.fetCommitted = fs.method == doc.cluMethod()
                                 ? doc.origFetFilePath()
                                 : doc.ownOfStage(QString::fromStdString(neurosuite::custody::methodPath(
                                       stem.toStdString(), "fet", fs.method.toStdString(), group.toInt())));
        {
            QFile f(fs.fetPath);
            qint32 header = 0;
            // reinterpret_cast: the .fet's header is a native int32.
            if (!f.open(QIODevice::ReadOnly) || f.read(reinterpret_cast<char*>(&header), sizeof(header)) != sizeof(header) || header < 2) {
                skipped << QObject::tr("%1: its .fet cannot be read").arg(fs.method);
                continue;
            }
            space.nDims = header;
        }
        neurosuite::core::PcaBasis pca;
        if (!fs.projection) {
            if (!withDetached) { skipped << QObject::tr("%1: not a projection of the waveforms (no basis)").arg(fs.method); continue; }
            space.detached = true;
        } else {
            const QString pcaPath = resolveFeature(stem, QStringLiteral("pca"), group, fs.method);
            if (!neurosuite::core::loadPca(pcaPath.toStdString(), pca) || !pca.valid()) {
                skipped << QObject::tr("%1: no readable basis %2").arg(fs.method, QFileInfo(pcaPath).fileName());
                continue;
            }
            if (neurosuite::custody::supersampleOf(space.spkMethod.toStdString()) > 1) {
                skipped << QObject::tr("%1: a super-sampled waveform space").arg(fs.method);
                continue;
            }
            if (!spkMethods.contains(space.spkMethod)) {
                skipped << QObject::tr("%1: no record in its waveform method (%2)").arg(fs.method, space.spkMethod);
                continue;
            }
            if (pca.nCh > nChan || pca.recShift < 0 || pca.recShift + pca.data2use > nSamp || pca.nCh * pca.nComp > space.nDims - 1) {
                skipped << QObject::tr("%1: its basis does not fit the records or the .fet").arg(fs.method);
                continue;
            }
            if (neurosuite::core::hasTemporalDiff(pca.method) != methodIsStderiv(space.spkMethod)) {
                skipped << QObject::tr("%1: its basis and its waveforms are in different domains").arg(fs.method);
                continue;
            }
        }
        spaces << space;
        bases.push_back(pca);
    }
    return spaces;
}

} // namespace

QString KlustersDoc::ownOfStage(const QString& shared, bool build) const
{
    if (docUrl.isEmpty() || shared.isEmpty()) return shared;
    const neurosuite::custody::Anchor anchor = neurosuite::custody::parseAnchor(QFileInfo(docUrl).fileName().toStdString());
    if (!anchor.ok || anchor.suffix.empty() || !neurosuite::custody::isClusterIdType(anchor.type)) return shared;
    return stageRowsFile(shared, QString::fromStdString(anchor.suffix), build);
}

QString KlustersDoc::stageRowsFile(const QString& shared, const QString& stage, bool build) const
{
    namespace ar = neurosuite::addedrows;
    if (shared.isEmpty() || stage.isEmpty()) return shared;
    const QFileInfo fi(shared);
    const neurosuite::custody::Anchor a = neurosuite::custody::parseAnchor(fi.fileName().toStdString());
    // The stage keeps only the rows it added: its index is beside the group's files.
    if (a.ok && a.suffix.empty() && ar::overlayType(a.type)) {
        const QString index = QString::fromStdString(ar::indexPath(
            (fi.absolutePath() + QLatin1Char('/') + QString::fromStdString(a.base)).toStdString(), a.group, stage.toStdString()));
        if (addedRows.indexPath != index) {
            addedRows.indexPath = index;
            addedRows.forDoc = docUrl;
            addedRows.index = QFileInfo::exists(index) ? ar::readIndex(QFile::encodeName(index).toStdString()) : ar::Index();
            if (QFileInfo::exists(index) && !addedRows.index.ok)
                qWarning().noquote() << "[added rows]" << QString::fromStdString(addedRows.index.error);
        }
        if (addedRows.index.ok) {
            const QString delta = QString::fromStdString(ar::deltaPathFor(fi.absoluteFilePath().toStdString(), stage.toStdString()));
            if (!delta.isEmpty() && QFileInfo::exists(delta)) {
                const QString merged = QString::fromStdString(ar::mergedPathFor(fi.absoluteFilePath().toStdString(), stage.toStdString()));
                if (!addedRows.files.contains(merged))
                    addedRows.files.insert(merged, AddedRowsFile{fi.absoluteFilePath(), delta, ar::headerBytes(a.type), false});
                if (build && !ensureStageFile(merged)) return shared;      // its row count then refuses it
                return merged;
            }
        }
    }
    const QString own = shared + QLatin1Char('.') + stage;
    return QFileInfo::exists(own) ? own : shared;
}

bool KlustersDoc::ensureStageFile(const QString& path) const
{
    auto it = addedRows.files.find(path);
    if (it == addedRows.files.end() || it->built) return true;
    QElapsedTimer t; t.start();
    std::string why;
    if (!neurosuite::addedrows::merge(QFile::encodeName(it->shared).toStdString(), QFile::encodeName(it->delta).toStdString(),
                                      it->header, addedRows.index, QFile::encodeName(path).toStdString(), &why)) {
        qWarning().noquote() << "[added rows] could not build" << QFileInfo(path).fileName() << ":" << QString::fromStdString(why);
        return false;
    }
    it->built = true;
    qInfo().noquote() << "[added rows]" << QFileInfo(path).fileName() << "built from" << QFileInfo(it->shared).fileName()
                      << "and" << QFileInfo(it->delta).fileName() << "in" << t.elapsed() << "ms";
    return true;
}

qint64 KlustersDoc::stageFileSize(const QString& path) const
{
    const auto it = addedRows.files.constFind(path);
    if (it == addedRows.files.constEnd() || it->built) return QFileInfo(path).size();
    const std::int64_t rec = neurosuite::addedrows::recordBytes(QFile::encodeName(it->shared).toStdString(), it->header,
                                                                addedRows.index.nShared);
    return rec > 0 ? it->header + addedRows.index.total() * rec : -1;
}

bool KlustersDoc::stageHasOwnRows() const
{
    if (keepsAddedRowsOnly()) return true;
    const neurosuite::custody::Anchor a = neurosuite::custody::parseAnchor(QFileInfo(docUrl).fileName().toStdString());
    if (!a.ok || a.suffix.empty()) return false;
    const QString tag = QLatin1Char('.') + QString::fromStdString(a.suffix);
    return origResPath.endsWith(tag) || origResPath.endsWith(tag + QStringLiteral(".merged"));
}

void KlustersDoc::removeAddedRowsFiles()
{
    for (auto it = addedRows.files.constBegin(); it != addedRows.files.constEnd(); ++it) {
        QFile::remove(it.key());
        QFile::remove(it.key() + QStringLiteral(".pending"));
    }
    addedRows = AddedRowsState();
}

bool KlustersDoc::stageAddedRowsSplit(std::vector<std::string>& targets, QString* error)
{
    namespace ar = neurosuite::addedrows;
    if (addedRows.files.isEmpty()) return true;
    std::vector<std::string> extra;
    for (const std::string& t : targets) {
        const auto it = addedRows.files.constFind(QFile::decodeName(t.c_str()));
        if (it == addedRows.files.constEnd()) continue;
        const std::string delta = QFile::encodeName(it->delta).toStdString();
        const std::string shared = QFile::encodeName(it->shared).toStdString();
        const ar::SplitResult r = ar::split(filecommit::staged(t), shared, delta, it->header, addedRows.index,
                                            filecommit::staged(delta), filecommit::staged(shared));
        if (!r.ok) {
            if (error) *error = tr("Could not split %1 into the stage's added rows and the shared rows; nothing was "
                                   "saved:\n%2").arg(QFileInfo(it.key()).fileName(), QString::fromStdString(r.error));
            filecommit::discardStaged(extra);
            return false;
        }
        // Only the half whose rows changed is written (a nudge of the group's rows leaves the
        // delta, one of the added rows the group's file).
        std::vector<std::string> written;
        if (r.deltaChanged) written.push_back(delta);
        if (r.sharedChanged) written.push_back(shared);
        std::string fe;
        for (const std::string& w : written) {
            if (!filecommit::flushFile(filecommit::staged(w), &fe)) {
                if (error) *error = tr("Could not write the split of %1:\n%2").arg(QFileInfo(it.key()).fileName(), QString::fromStdString(fe));
                extra.insert(extra.end(), written.begin(), written.end());
                filecommit::discardStaged(extra);
                return false;
            }
        }
        extra.insert(extra.end(), written.begin(), written.end());
        qInfo().noquote() << "[added rows]" << QFileInfo(it.key()).fileName() << ":" << r.addedChanged << "added row(s) changed"
                          << (r.deltaChanged ? "(delta written)," : "(delta kept),") << r.rowsChanged << "shared row(s) changed"
                          << (r.sharedChanged ? "(written to " + QFileInfo(it->shared).fileName() + ")" : QStringLiteral("(shared file kept)"));
    }
    targets.insert(targets.end(), extra.begin(), extra.end());
    return true;
}

QString KlustersDoc::spkrPathFor(const QString& method) const
{
    const QString spkc = spkcPathFor(method);          // <base>.spkc.<method>.<group>[.<stage>]
    if (spkc.isEmpty()) return QString();
    const QString marker = QStringLiteral(".spkc.");
    const int at = spkc.lastIndexOf(marker);
    if (at < 0) return QString();
    return spkc.left(at) + QStringLiteral(".spkr.") + spkc.mid(at + marker.size());
}

QString KlustersDoc::spkxPathFor(const QString& method) const
{
    const QString spkc = spkcPathFor(method);          // <base>.spkc.<method>.<group>[.<stage>]
    if (spkc.isEmpty()) return QString();
    const QString marker = QStringLiteral(".spkc.");
    const int at = spkc.lastIndexOf(marker);
    if (at < 0) return QString();
    return spkc.left(at) + QStringLiteral(".spkx.") + spkc.mid(at + marker.size());
}

std::shared_ptr<const neurofileio::SpkxFile> KlustersDoc::extendedRecords(const QString& method) const
{
    if (!clusteringData) return nullptr;
    const QString path = spkxPathFor(method);
    if (path.isEmpty() || !QFileInfo::exists(path)) return nullptr;
    auto x = std::make_shared<neurofileio::SpkxFile>(neurofileio::readSpkx(path.toStdString()));
    if (!x->ok || x->nSpikes != static_cast<int64_t>(clusteringData->totalNbOfSpikes())
        || x->nSamples != clusteringData->nbSamplesPerWaveform() || x->nChannels != clusteringData->nbOfChannels()) {
        qWarning().noquote() << "[extended records]" << QFileInfo(path).fileName()
                             << (x->ok ? "is not of the open rows (spike count or geometry); not used" : "cannot be read; not used");
        return nullptr;
    }
    return x;
}

bool KlustersDoc::residualRecord(qint64 row, std::vector<int16_t>& record, int* offset, int* classId,
                                 int* kind, qint64* twin) const
{
    const auto it = residuals.constFind(row);
    if (it == residuals.constEnd() || !it->bytes) return false;
    record.resize(static_cast<std::size_t>(it->bytes->size()) / sizeof(int16_t));
    std::memcpy(record.data(), it->bytes->constData(), record.size() * sizeof(int16_t));
    if (offset) *offset = it->offset;
    if (classId) *classId = it->classId;
    if (kind) *kind = it->kind;
    if (twin) *twin = it->twin;
    return true;
}

std::vector<int> KlustersDoc::residualNeighbours(qint64 row, const QVector<int>& clean) const
{
    std::vector<int> out;
    if (!clusteringData || clean.isEmpty()) return out;
    const std::size_t rec = static_cast<std::size_t>(clusteringData->nbSamplesPerWaveform()) * clusteringData->nbOfChannels();
    const qint64 recBytes = static_cast<qint64>(rec * sizeof(int16_t));
    const std::shared_ptr<const Data::ClusteringSnapshot> snap = clusteringData->currentSnapshot();
    // Near in time: the kPool clean spikes of the cluster around the row.
    const int pos = static_cast<int>(std::lower_bound(clean.begin(), clean.end(), static_cast<int>(row)) - clean.begin());
    int lo = std::max(0, pos - kPool / 2);
    const int hi = std::min(static_cast<int>(clean.size()), lo + kPool);
    lo = std::max(0, hi - kPool);
    // Near in waveform: against the row's own part, its corrected record.
    std::vector<int16_t> own(rec), other(rec);
    if (!snap->readSpk(own.data(), recBytes, row * recBytes)) return out;
    std::vector<std::pair<double, int>> byDistance;
    byDistance.reserve(static_cast<std::size_t>(hi - lo));
    for (int k = lo; k < hi; ++k) {
        if (clean[k] == row || !snap->readSpk(other.data(), recBytes, static_cast<qint64>(clean[k]) * recBytes)) continue;
        double d = 0.0;
        for (std::size_t i = 0; i < rec; ++i) { const double x = static_cast<double>(own[i]) - other[i]; d += x * x; }
        byDistance.emplace_back(d, clean[k]);
    }
    if (static_cast<int>(byDistance.size()) < kMinNeighbours) return out;
    const std::size_t keep = std::min<std::size_t>(byDistance.size(),
        std::max<std::size_t>(kMinNeighbours, std::min<std::size_t>(kNearest, byDistance.size() / 4)));
    std::partial_sort(byDistance.begin(), byDistance.begin() + static_cast<std::ptrdiff_t>(keep), byDistance.end());
    for (std::size_t k = 0; k < keep; ++k) out.push_back(byDistance[k].second);
    return out;
}

KlustersDoc::ResidualReport KlustersDoc::rebuildResiduals()
{
    namespace nf = neurofileio;
    ResidualReport R;
    QElapsedTimer timer; timer.start();
    if (!clusteringData) { R.reason = tr("No session is open."); return R; }
    if (clusteringData->supersampleFactor() != 1) {
        R.reason = tr("A super-sampled waveform space is shown: residuals are made in the session's own.");
        return R;
    }
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const int nSamp = clusteringData->nbSamplesPerWaveform();
    const int nChan = clusteringData->nbOfChannels();
    const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
    const qint64 recBytes = static_cast<qint64>(rec * sizeof(int16_t));
    if (nSpikes < 1 || rec == 0) { R.reason = tr("The document carries no waveforms."); return R; }
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeOf = [&](qint64 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row + 1), timeDim)); };
    const std::shared_ptr<const Data::ClusteringSnapshot> snap = clusteringData->currentSnapshot();

    // ── the cluster of every row, each cluster's rows ──
    std::vector<int> clu(static_cast<std::size_t>(nSpikes), 0);
    QHash<int, QVector<int>> rowsOfCluster;
    for (const dataType id : clusteringData->clusterIds()) {
        QVector<int> rows = clusteringData->clusterSpkIndices(static_cast<int>(id));
        std::sort(rows.begin(), rows.end());
        for (const int r : rows)
            if (r >= 0 && r < nSpikes) clu[static_cast<std::size_t>(r)] = static_cast<int>(id);
        rowsOfCluster.insert(static_cast<int>(id), rows);
    }

    // ── the stage's .spkr, once: the records a Save left ──
    if (!residualsRead) {
        residualsRead = true;
        const QString path = spkrPathFor(activeFeatureMethod());
        const nf::SpkrFile f = path.isEmpty() ? nf::SpkrFile{} : nf::readSpkr(path.toStdString());
        // Written after the save's files: a .spkr older than the times or the waveforms it was made
        // for is of the save before (the last one did not get to it -- Klusters was ended first),
        // and its records were cut at other times.  Two seconds: files of one save.
        bool current = true;
        for (const QString& of : {origResPath, origSpkPath})
            if (!path.isEmpty() && QFileInfo::exists(path) && QFileInfo::exists(of)
                && QFileInfo(path).lastModified().addSecs(2) < QFileInfo(of).lastModified()) {
                current = false;
                qInfo().noquote() << "[residuals]" << QFileInfo(path).fileName() << "is older than" << QFileInfo(of).fileName()
                                  << "(a save that did not finish): its records are made again";
            }
        if (current && f.ok && f.nSpikes == nSpikes && f.nSamples == nSamp && f.nChannels == nChan) {
            for (std::size_t k = 0; k < f.rows.size(); ++k) {
                Residual r;
                r.time = timeOf(f.rows[k]);                 // the file was written for the saved times
                r.cluster = clu[static_cast<std::size_t>(f.rows[k])];
                r.offset = f.offsets[k]; r.madeFor = f.offsets[k];
                r.classId = f.classes[k]; r.kind = f.kinds[k]; r.twin = f.twins[k];
                // reinterpret_cast: the int16 records as the bytes the overlay serves.
                r.bytes = std::make_shared<const QByteArray>(reinterpret_cast<const char*>(&f.waveforms[k * rec]),
                                                             static_cast<qsizetype>(recBytes));
                residuals.insert(f.rows[k], r);
            }
        }
    }

    // ── the rows wanted: each with a fitted partner (the first of the row) ──
    struct Want { qint64 row; int classId; int tau; };
    std::vector<Want> wants;
    {
        QSet<qint64> seen;
        for (const CollisionFit& f : collisionFits)
            if (f.row >= 0 && f.row < nSpikes && !seen.contains(f.row)) { seen.insert(f.row); wants.push_back(Want{f.row, f.classId, f.tau}); }
        std::sort(wants.begin(), wants.end(), [](const Want& a, const Want& b) { return a.row < b.row; });
    }
    R.wanted = static_cast<qint64>(wants.size());
    {
        QSet<qint64> keep;
        for (const Want& w : wants) keep.insert(w.row);
        for (auto it = residuals.begin(); it != residuals.end();)
            if (!keep.contains(it.key())) { it = residuals.erase(it); ++R.dropped; } else ++it;
        if (R.dropped > 0) ++residualsEpoch;
    }
    if (wants.empty()) {
        if (collisionFits.empty() && !configuration().getCorrectCollisionRows())
            R.reason = tr("Preferences > Cluster view > Subtract the partner from collision rows is off: no partner is fitted, so there is none to show.");
        R.ok = true;
        R.milliseconds = timer.elapsed();
        return R;
    }
    std::vector<char> isCollision(static_cast<std::size_t>(nSpikes), 0);
    for (const Want& w : wants) isCollision[static_cast<std::size_t>(w.row)] = 1;
    QHash<int, QVector<int>> cleanOf;                      // per cluster: its rows that are not collisions
    auto cleanRows = [&](int cluster) -> const QVector<int>& {
        auto it = cleanOf.find(cluster);
        if (it != cleanOf.end()) return it.value();
        QVector<int> rows;
        for (const int r : rowsOfCluster.value(cluster))
            if (!isCollision[static_cast<std::size_t>(r)]) rows.append(r);
        return cleanOf.insert(cluster, rows).value();
    };

    // ── the recording, when it can be cut in the .spk's own domain ──
    const QString spkMethod = featureMethod(clusteringData->getSpkFileName());
    const auto token = neurosuite::custody::parseMethodToken(spkMethod.toStdString());
    const bool cuttable = methodIsStderiv(spkMethod)
                          || (token.family == "standard" && token.kind == '\0' && token.lag == 0);
    const QString recording = rawRecordingPath();
    const bool recordingThere = cuttable && QFileInfo::exists(recording);

    // ── which records are still what they were made for ──
    std::vector<Want> todo;
    for (const Want& w : wants) {
        const auto it = residuals.constFind(w.row);
        // (a record made from the .spk -- centred on the row, not on the partner -- is made
        // again once there is a recording to cut it from)
        if (it != residuals.constEnd() && it->bytes && it->time == timeOf(w.row)
            && it->cluster == clu[static_cast<std::size_t>(w.row)] && it->madeFor == w.tau && it->classId == w.classId
            && !(recordingThere && it->offset != it->madeFor))
            ++R.kept;
        else
            todo.push_back(w);
    }

    const Cursors cursors(recording, recordingThere && !todo.empty());
    const bool fromFil0 = cursors.mine() != nullptr;
    SpikeCutSpec cut;
    QString cutLog;
    bool cutFits = fromFil0;
    if (fromFil0) {
        QTextStream log(&cutLog);
        spikeCutSpecFor(spkMethod, nullptr, cut, log);
        if (cut.window.nSamp != nSamp || cut.window.nChan != nChan) cutFits = false;
    }
    const bool fromFil = fromFil0 && cutFits;
    R.fromRecording = fromFil || (recordingThere && todo.empty());
    R.source = fromFil ? QFileInfo(recording).fileName() : QFileInfo(clusteringData->getSpkFileName()).fileName();

    // ── the records ──
    // A chunk of rows is one job: its neighbours, its windows and its medians need nothing of
    // another's, so the chunks run side by side (a cursor into the recording each) and what
    // they made is put into the table afterwards, in row order.
    struct Made { qint64 row; Residual r; double edgeNew; double edgeOld; bool hasOld; };
    const long long nChunks = static_cast<long long>((todo.size() + kChunk - 1) / kChunk);
    std::vector<std::vector<Made>> made(static_cast<std::size_t>(nChunks));
    std::vector<std::vector<qint64>> alone(static_cast<std::size_t>(nChunks));   // rows without neighbours
    std::vector<int64_t> outside(static_cast<std::size_t>(nChunks), 0);
    for (const Want& w : todo) cleanRows(clu[static_cast<std::size_t>(w.row)]);  // filled here, only read below
    const QHash<int, QVector<int>>& cleanKnown = cleanOf;
    struct Job { Want want; std::vector<int> neighbours; qint64 time; };
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 1) num_threads(cursors.threads())
#endif
    for (long long chunk = 0; chunk < nChunks; ++chunk) {
        const std::size_t c0 = static_cast<std::size_t>(chunk) * kChunk;
        const std::size_t c1 = std::min(todo.size(), c0 + kChunk);
        FILE* fil = fromFil ? cursors.mine() : nullptr;
        std::vector<Job> jobs;
        for (std::size_t q = c0; q < c1; ++q) {
            const Want& w = todo[q];
            const int cluster = clu[static_cast<std::size_t>(w.row)];
            const auto known = cleanKnown.constFind(cluster);
            if (cluster <= 1 || known == cleanKnown.constEnd() || known->size() < kMinNeighbours) {
                alone[static_cast<std::size_t>(chunk)].push_back(w.row);
                continue;
            }
            // Near in time, and of those near in waveform.
            Job j;
            j.want = w; j.time = timeOf(w.row);
            j.neighbours = residualNeighbours(w.row, *known);
            if (static_cast<int>(j.neighbours.size()) < kMinNeighbours) { alone[static_cast<std::size_t>(chunk)].push_back(w.row); continue; }
            jobs.push_back(std::move(j));
        }
        if (jobs.empty()) continue;

        // The windows: the row's and each neighbour's, at the partner's displacement.  From
        // the recording they are cut in one pass; without it they are the .spk's own records,
        // at no displacement.
        WindowSet ws;
        if (fil) {
            std::vector<std::vector<qint64>> times(jobs.size());
            for (std::size_t j = 0; j < jobs.size(); ++j) {
                times[j].push_back(jobs[j].time + jobs[j].want.tau);
                for (const int nb : jobs[j].neighbours) times[j].push_back(timeOf(nb) + jobs[j].want.tau);
            }
            cutWindows(fil, cut.window, rec, times, ws, &outside[static_cast<std::size_t>(chunk)]);
        } else {
            ws.first.assign(jobs.size() + 1, 0);
            for (std::size_t j = 0; j < jobs.size(); ++j) ws.first[j + 1] = ws.first[j] + 1 + jobs[j].neighbours.size();
            ws.windows.assign(ws.first.back() * rec, 0);
            for (std::size_t j = 0; j < jobs.size(); ++j) {
                snap->readSpkRaw(&ws.windows[ws.first[j] * rec], recBytes, jobs[j].want.row * recBytes);
                for (std::size_t k = 0; k < jobs[j].neighbours.size(); ++k)
                    snap->readSpk(&ws.windows[(ws.first[j] + 1 + k) * rec], recBytes, static_cast<qint64>(jobs[j].neighbours[k]) * recBytes);
            }
        }

        std::vector<int16_t> out(rec), own(rec);
        for (std::size_t j = 0; j < jobs.size(); ++j) {
            targetLessMedian(ws, j, rec, out.data());
            Made m;
            m.row = jobs[j].want.row;
            m.r.time = jobs[j].time;
            m.r.cluster = clu[static_cast<std::size_t>(jobs[j].want.row)];
            m.r.offset = fil ? jobs[j].want.tau : 0;           // where the record is centred
            m.r.madeFor = jobs[j].want.tau;                    // the fitted offset it was made for
            m.r.classId = jobs[j].want.classId;
            // reinterpret_cast: the int16 record as the bytes the overlay serves.
            m.r.bytes = std::make_shared<const QByteArray>(reinterpret_cast<const char*>(out.data()), static_cast<qsizetype>(recBytes));
            m.edgeNew = edgeLevel(out.data(), nSamp, nChan);
            m.hasOld = snap->readSpkRaw(own.data(), recBytes, jobs[j].want.row * recBytes);
            m.edgeOld = m.hasOld ? edgeLevel(own.data(), nSamp, nChan) : 0.0;
            made[static_cast<std::size_t>(chunk)].push_back(std::move(m));
        }
    }
    std::vector<double> edgeNew, edgeOld;
    for (long long chunk = 0; chunk < nChunks; ++chunk) {
        const std::size_t c = static_cast<std::size_t>(chunk);
        R.outOfRecording += outside[c];
        for (const qint64 row : alone[c]) { ++R.withoutNeighbours; residuals.remove(row); }
        for (const Made& m : made[c]) {
            residuals.insert(m.row, m.r);
            ++R.computed;
            edgeNew.push_back(m.edgeNew);
            if (m.hasOld) edgeOld.push_back(m.edgeOld);
        }
    }
    R.edgeOfResiduals = medianOf(edgeNew);
    R.edgeOfRecords = medianOf(edgeOld);
    if (R.computed > 0 || R.withoutNeighbours > 0) ++residualsEpoch;

    // ── is the residual spike a row already? (every record, every time: it depends on the others) ──
    {
        const nf::EapFile eap = currentEap(stageEapPath(), nSpikes);
        const std::vector<int> home = (eap.ok && eap.nSpikes == nSpikes) ? collisionClassHomes(eap, clu) : std::vector<int>();
        QHash<int, std::vector<std::pair<long long, long long>>> timesOf;  // per cluster: (time, row), ascending
        auto times = [&](int cluster) -> const std::vector<std::pair<long long, long long>>& {
            auto it = timesOf.find(cluster);
            if (it != timesOf.end()) return it.value();
            std::vector<std::pair<long long, long long>> v;
            for (const int r : rowsOfCluster.value(cluster)) v.emplace_back(timeOf(r), r);
            std::sort(v.begin(), v.end());
            return timesOf.insert(cluster, v).value();
        };
        std::vector<residualtwins::Spike> spikes;
        for (const Want& w : wants) {
            if (!residuals.contains(w.row)) continue;
            const int partner = (w.classId >= 0 && w.classId < static_cast<int>(home.size())) ? home[static_cast<std::size_t>(w.classId)] : -1;
            spikes.push_back(residualtwins::Spike{timeOf(w.row) + w.tau, w.row, partner});
        }
        residualtwins::Rows allRows;                       // every row of the group, by time
        allRows.reserve(static_cast<std::size_t>(nSpikes));
        for (qint64 i = 0; i < nSpikes; ++i) allRows.emplace_back(timeOf(i), i);
        std::sort(allRows.begin(), allRows.end());
        const std::vector<residualtwins::Verdict> verdicts = residualtwins::classify(
            spikes, [&](int cluster) -> const residualtwins::Rows& { return times(cluster); }, allRows, kTwin);
        for (std::size_t i = 0; i < spikes.size(); ++i) {
            Residual& r = residuals[spikes[i].row];
            r.kind = verdicts[i].kind;
            r.twin = verdicts[i].twin;
        }
        for (auto it = residuals.constBegin(); it != residuals.constEnd(); ++it) {
            if (it->kind == static_cast<int>(nf::SpkrKind::Detected)) ++R.detected;
            else if (it->kind == static_cast<int>(nf::SpkrKind::Repeated)) ++R.repeated;
            else ++R.recovered;
        }
    }

    R.ok = true;
    R.milliseconds = timer.elapsed();
    qInfo().noquote() << "[residuals]" << R.wanted << "rows with a fitted partner:" << R.computed << "records made from" << R.source
                      << (R.fromRecording ? "(centred on the partner)," : "(the row's own window: no recording to cut),")
                      << R.kept << "kept," << R.dropped << "dropped," << R.withoutNeighbours << "without neighbours;"
                      << R.recovered << "recovered," << R.detected << "already a row of the partner's," << R.repeated << "repeated;"
                      << "edge level" << R.edgeOfResiduals << "(their .spk records:" << R.edgeOfRecords << ");" << R.milliseconds << "ms";
    return R;
}

void KlustersDoc::pushResiduals()
{
    if (!clusteringData) return;
    std::shared_ptr<SpkOverlay> overlay;
    if (residualsOn && !residuals.isEmpty()) {
        const qint64 recBytes = static_cast<qint64>(clusteringData->nbSamplesPerWaveform()) * clusteringData->nbOfChannels()
                                * static_cast<qint64>(sizeof(int16_t));
        overlay = std::make_shared<SpkOverlay>();
        for (auto it = residuals.constBegin(); it != residuals.constEnd(); ++it)
            if (it->bytes && static_cast<qint64>(it->bytes->size()) == recBytes) overlay->records.insert(it.key() * recBytes, it->bytes);
    }
    clusteringData->setResidualRecords(overlay);
    if (childData) childData->setResidualRecords(overlay);
    for (const dataType id : clusteringData->clusterIds()) forceClusterRefresh(static_cast<int>(id));
}

KlustersDoc::ResidualReport KlustersDoc::showResiduals(bool on)
{
    ResidualReport R;
    residualsOn = on;
    if (on) R = rebuildResiduals();
    else R.ok = true;
    pushResiduals();
    return R;
}

bool KlustersDoc::writeSpkr(const QString& path, QString* error) const
{
    namespace nf = neurofileio;
    auto fail = [&](const QString& why) { if (error) *error = why; return false; };
    if (!clusteringData) return fail(QStringLiteral("no session"));
    const int nSamp = clusteringData->nbSamplesPerWaveform(), nChan = clusteringData->nbOfChannels();
    const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
    nf::SpkrFile f;
    f.nSpikes = static_cast<int64_t>(clusteringData->totalNbOfSpikes());
    f.nSamples = nSamp; f.nChannels = nChan;
    f.group = currentElectrodeGroupID().toInt();
    QList<qint64> rows = residuals.keys();
    std::sort(rows.begin(), rows.end());
    for (const qint64 row : rows) {
        const Residual& r = residuals[row];
        if (!r.bytes || static_cast<std::size_t>(r.bytes->size()) != rec * sizeof(int16_t)) continue;
        f.rows.push_back(row);
        f.offsets.push_back(r.offset);
        f.classes.push_back(r.classId);
        f.kinds.push_back(r.kind);
        f.twins.push_back(r.twin);
        const std::size_t at = f.waveforms.size();
        f.waveforms.resize(at + rec);
        std::memcpy(&f.waveforms[at], r.bytes->constData(), rec * sizeof(int16_t));
    }
    if (!nf::writeSpkr(path.toStdString(), f)) return fail(QStringLiteral("could not write %1").arg(path));
    return true;
}

QString KlustersDoc::fetrPathFor(const QString& method) const
{
    const QString spkc = spkcPathFor(method);          // <base>.spkc.<method>.<group>[.<stage>]
    if (spkc.isEmpty()) return QString();
    const QString marker = QStringLiteral(".spkc.");
    const int at = spkc.lastIndexOf(marker);
    if (at < 0) return QString();
    return spkc.left(at) + QStringLiteral(".fetr.") + spkc.mid(at + marker.size());
}

KlustersDoc::FetrReport KlustersDoc::writeFetrFiles()
{
    namespace nf = neurofileio;
    FetrReport F;
    if (!clusteringData) return F;
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const int nSamp = clusteringData->nbSamplesPerWaveform();
    const int nChan = clusteringData->nbOfChannels();
    const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeOf = [&](qint64 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row + 1), timeDim)); };

    // ── the records, as the .spkr lists them ──
    std::vector<qint64> rows;
    {
        QList<qint64> keys = residuals.keys();
        std::sort(keys.begin(), keys.end());
        for (const qint64 row : keys) {
            const Residual& r = residuals[row];
            if (r.bytes && static_cast<std::size_t>(r.bytes->size()) == rec * sizeof(int16_t)) rows.push_back(row);
        }
    }
    F.rows = static_cast<qint64>(rows.size());

    // ── the .spk methods a record can be had in: the shown one, and -- when the records are
    // centred on the partner, cut from the recording -- every one the recording can be cut in ──
    const QString shownMethod = featureMethod(clusteringData->getSpkFileName());
    const QString recording = rawRecordingPath();
    bool fromRecording = QFileInfo::exists(recording);
    for (const qint64 row : rows) fromRecording = fromRecording && residuals[row].offset == residuals[row].madeFor;
    std::map<QString, std::unique_ptr<SpikeCutSpec>> cutOf;      // filled in place: a spec is not copied
    QStringList methods{shownMethod};
    if (fromRecording) {
        for (const FeatureSpace& fs : availableFeatureSpaces()) {
            const QString m = fs.spkMethod.isEmpty() ? featureMethod(fs.spkPath) : fs.spkMethod;
            if (!fs.usable || methods.contains(m)) continue;
            const auto token = neurosuite::custody::parseMethodToken(m.toStdString());
            if (!(methodIsStderiv(m) || (token.family == "standard" && token.kind == '\0' && token.lag == 0))) continue;
            auto cut = std::make_unique<SpikeCutSpec>();
            QString cutLog;
            QTextStream log(&cutLog);
            spikeCutSpecFor(m, nullptr, *cut, log);
            if (cut->window.nSamp != nSamp || cut->window.nChan != nChan) continue;
            cutOf[m] = std::move(cut);
            methods << m;
        }
    }
    std::vector<neurosuite::core::PcaBasis> bases;
    const QList<ResidualSpace> spaces = residualSpacesOf(*this, methods, nChan, nSamp, bases, F.skipped, /*withDetached=*/false);

    // A space that gets no .fetr keeps none from before: it would be read as current.
    for (const QString& line : F.skipped) {
        const QString path = fetrPathFor(line.left(line.indexOf(QLatin1Char(':'))));
        if (!path.isEmpty() && QFileInfo::exists(path)) QFile::remove(path);
        fetrEpochs.remove(path);
    }

    // ── the records of a method: those in memory for the shown one, cut again for another ──
    QHash<QString, std::vector<int16_t>> recordsOf;
    auto records = [&](const QString& m) -> const std::vector<int16_t>* {
        const auto have = recordsOf.constFind(m);
        if (have != recordsOf.constEnd()) return &have.value();
        std::vector<int16_t> out(rows.size() * rec);
        if (m == shownMethod) {
            for (std::size_t k = 0; k < rows.size(); ++k) std::memcpy(&out[k * rec], residuals[rows[k]].bytes->constData(), rec * sizeof(int16_t));
        } else {
            // The same neighbours and the same displacement as the record in memory, the
            // windows in this method's domain.
            std::vector<int> clu(static_cast<std::size_t>(nSpikes), 0);
            QHash<int, QVector<int>> cleanOf;
            for (const dataType id : clusteringData->clusterIds()) {
                QVector<int> rowsOfIt = clusteringData->clusterSpkIndices(static_cast<int>(id));
                std::sort(rowsOfIt.begin(), rowsOfIt.end());
                QVector<int> clean;
                for (const int r : rowsOfIt) {
                    if (r < 0 || r >= nSpikes) continue;
                    clu[static_cast<std::size_t>(r)] = static_cast<int>(id);
                    if (!residuals.contains(r)) clean.append(r);
                }
                cleanOf.insert(static_cast<int>(id), clean);
            }
            const Cursors cursors(recording);
            if (!cursors.mine()) return nullptr;
            const QHash<int, QVector<int>>& cleanKnown = cleanOf;          // only read below
            const QHash<qint64, Residual>& made = residuals;
            const neurosuite::core::SpikeWindowSpec& window = cutOf.at(m)->window;
            const long long nChunks = static_cast<long long>((rows.size() + kChunk - 1) / kChunk);
            // A chunk is one job, as in rebuildResiduals: side by side, a cursor each.
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 1) num_threads(cursors.threads())
#endif
            for (long long chunk = 0; chunk < nChunks; ++chunk) {
                const std::size_t c0 = static_cast<std::size_t>(chunk) * kChunk;
                const std::size_t c1 = std::min(rows.size(), c0 + kChunk);
                std::vector<std::vector<qint64>> times(c1 - c0);
                for (std::size_t k = c0; k < c1; ++k) {
                    const int offset = made.value(rows[k]).offset;
                    times[k - c0].push_back(timeOf(rows[k]) + offset);
                    const auto known = cleanKnown.constFind(clu[static_cast<std::size_t>(rows[k])]);
                    if (known == cleanKnown.constEnd()) continue;
                    for (const int nb : residualNeighbours(rows[k], *known))
                        times[k - c0].push_back(timeOf(nb) + offset);
                }
                WindowSet ws;
                int64_t outOfRange = 0;
                cutWindows(cursors.mine(), window, rec, times, ws, &outOfRange);
                for (std::size_t k = c0; k < c1; ++k) targetLessMedian(ws, k - c0, rec, &out[k * rec]);
            }
            F.recut << m;
        }
        return &recordsOf.insert(m, std::move(out)).value();
    };

    // ── the .spkr of every other method: what each space's .fetr was projected from ──
    {
        const QString shownPath = spkrPathFor(activeFeatureMethod());      // written by writeSpkr
        QSet<QString> current{shownPath};
        for (const QString& m : methods) {
            const QString path = spkrPathFor(m);
            if (path.isEmpty() || path == shownPath) continue;
            current.insert(path);
            if (fetrEpochs.value(path, 0) == residualsEpoch && QFileInfo::exists(path)) continue;
            const std::vector<int16_t>* recs = rows.empty() ? nullptr : records(m);
            if (!rows.empty() && !recs) { current.remove(path); continue; }
            nf::SpkrFile f;
            f.nSpikes = nSpikes; f.nSamples = nSamp; f.nChannels = nChan; f.group = currentElectrodeGroupID().toInt();
            f.rows.assign(rows.begin(), rows.end());
            for (const qint64 row : rows) {
                const Residual& r = residuals[row];
                f.offsets.push_back(r.offset); f.classes.push_back(r.classId); f.kinds.push_back(r.kind); f.twins.push_back(r.twin);
            }
            if (recs) f.waveforms = *recs;
            if (!nf::writeSpkr(path.toStdString(), f)) { current.remove(path); continue; }
            fetrEpochs.insert(path, residualsEpoch);
            F.spkrWritten << m;
        }
        // A .spkr of this stage in any other method was written for another set of rows.
        const QFileInfo any(spkrPathFor(QStringLiteral("*")));
        for (const QFileInfo& fi : any.dir().entryInfoList(QStringList{any.fileName()}, QDir::Files)) {
            if (current.contains(fi.absoluteFilePath()) || fi.fileName().count(QLatin1Char('.')) != QFileInfo(shownPath).fileName().count(QLatin1Char('.')))
                continue;
            if (QFile::remove(fi.absoluteFilePath())) F.spkrRemoved << fi.fileName();
            fetrEpochs.remove(fi.absoluteFilePath());
        }
    }

    for (qsizetype q = 0; q < spaces.size(); ++q) {
        const ResidualSpace& space = spaces[q];
        const QString path = fetrPathFor(space.method);
        if (path.isEmpty()) continue;
        if (fetrEpochs.value(path, 0) == residualsEpoch && QFileInfo::exists(path)) { F.current << space.method; continue; }
        const std::size_t nd = static_cast<std::size_t>(space.nDims);
        nf::FetrFile f;
        f.nSpikes = nSpikes; f.nFeatures = space.nDims; f.group = currentElectrodeGroupID().toInt();
        f.rows.assign(rows.begin(), rows.end());
        // The columns the basis does not give are the row's own in this space.
        const std::vector<int16_t>* recs = rows.empty() ? nullptr : records(space.spkMethod);
        if (!rows.empty() && (!recs || !readFetRows(space.fetPath, rows, space.nDims, nSpikes, f.values))) {
            F.skipped << tr("%1: its records or its .fet could not be read").arg(space.method);
            continue;
        }
        std::vector<qint64> row(nd);
        for (std::size_t k = 0; k < rows.size(); ++k) {
            for (std::size_t d = 0; d < nd; ++d) row[d] = f.values[k * nd + d];
            projectRecord(bases[static_cast<std::size_t>(q)], &(*recs)[k * rec], nChan, row.data());
            row[nd - 1] = timeOf(rows[k]) + residuals[rows[k]].offset;
            for (std::size_t d = 0; d < nd; ++d) f.values[k * nd + d] = row[d];
        }
        if (!nf::writeFetr(path.toStdString(), f)) { F.skipped << tr("%1: could not write %2").arg(space.method, QFileInfo(path).fileName()); continue; }
        fetrEpochs.insert(path, residualsEpoch);
        F.written << space.method;
    }
    qInfo().noquote() << "[residuals]" << F.rows << "records in feature space: .fetr written for" << (F.written.isEmpty() ? QStringLiteral("none") : F.written.join(QStringLiteral(", ")))
                      << (F.current.isEmpty() ? QString() : QStringLiteral("; current: ") + F.current.join(QStringLiteral(", ")))
                      << (F.recut.isEmpty() ? QString() : QStringLiteral("; records cut again in: ") + F.recut.join(QStringLiteral(", ")))
                      << (F.spkrWritten.isEmpty() ? QString() : QStringLiteral("; .spkr also written for: ") + F.spkrWritten.join(QStringLiteral(", ")))
                      << (F.spkrRemoved.isEmpty() ? QString() : QStringLiteral("; removed (another set of rows): ") + F.spkrRemoved.join(QStringLiteral(", ")))
                      << (F.skipped.isEmpty() ? QString() : QStringLiteral("; none for: ") + F.skipped.join(QStringLiteral("; ")));
    return F;
}

KlustersDoc::ResidualSpikes KlustersDoc::alignedResidualSpikes(const QList<int>& clusters, bool children, const QStringList& spkMethods)
{
    namespace nf = neurofileio;
    ResidualSpikes S;
    if (!clusteringData) { S.reason = tr("No session is open."); return S; }
    Data* layer = children ? childData : clusteringData;
    if (!layer) { S.reason = tr("The session has no child clustering."); return S; }
    const ResidualReport built = rebuildResiduals();
    if (!built.ok) { S.reason = built.reason; return S; }
    if (residuals.isEmpty()) {
        S.reason = !built.reason.isEmpty() ? built.reason : tr("No row has a fitted partner (Clusters > Mark Collisions finds them).");
        return S;
    }
    const QString recording = rawRecordingPath();
    if (!QFileInfo::exists(recording)) {
        S.reason = tr("There is no recording (%1) to cut the spikes from.").arg(QFileInfo(recording).fileName());
        return S;
    }
    S.source = QFileInfo(recording).fileName();
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const int nSamp = clusteringData->nbSamplesPerWaveform();
    const int nChan = clusteringData->nbOfChannels();
    const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
    const qint64 recBytes = static_cast<qint64>(rec * sizeof(int16_t));
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeOf = [&](qint64 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row + 1), timeDim)); };
    const std::shared_ptr<const Data::ClusteringSnapshot> snap = clusteringData->currentSnapshot();
    const int peak = std::clamp(clusteringData->getPeakPositionInWaveform() - 1, 0, nSamp - 1);

    // ── every method must be one the recording can be cut in ──
    const QString shownMethod = featureMethod(clusteringData->getSpkFileName());
    QStringList methods = spkMethods;
    if (!methods.contains(shownMethod)) methods.prepend(shownMethod);
    std::map<QString, std::unique_ptr<SpikeCutSpec>> cutOf;      // filled in place: a spec is not copied
    for (const QString& m : methods) {
        const auto token = neurosuite::custody::parseMethodToken(m.toStdString());
        const bool cuttable = methodIsStderiv(m) || (token.family == "standard" && token.kind == '\0' && token.lag == 0);
        auto cut = std::make_unique<SpikeCutSpec>();
        QString cutLog;
        QTextStream log(&cutLog);
        if (cuttable) spikeCutSpecFor(m, nullptr, *cut, log);
        if (!cuttable || cut->window.nSamp != nSamp || cut->window.nChan != nChan) {
            if (m != shownMethod) {
                S.methodsSkipped << tr("%1: cannot be cut from the recording").arg(m);
                continue;
            }
            S.reason = tr("The shown .spk (method %1) cannot be cut from the recording (only the standard and the stderiv "
                          "spaces can), so the new rows would have no record.").arg(m);
            return S;
        }
        cutOf[m] = std::move(cut);
    }
    methods.clear();
    for (const auto& entry : cutOf) methods << entry.first;
    methods.sort();
    S.methods = methods;

    // ── the cluster of every row; the rows that are collisions; every row by time ──
    std::vector<int> clu(static_cast<std::size_t>(nSpikes), 0);
    QHash<int, QVector<int>> rowsOfCluster;
    for (const dataType id : clusteringData->clusterIds()) {
        QVector<int> rows = clusteringData->clusterSpkIndices(static_cast<int>(id));
        std::sort(rows.begin(), rows.end());
        for (const int r : rows)
            if (r >= 0 && r < nSpikes) clu[static_cast<std::size_t>(r)] = static_cast<int>(id);
        rowsOfCluster.insert(static_cast<int>(id), rows);
    }
    QHash<int, QVector<int>> cleanOf;
    auto cleanRows = [&](int cluster) -> const QVector<int>& {
        auto it = cleanOf.find(cluster);
        if (it != cleanOf.end()) return it.value();
        QVector<int> rows;
        for (const int r : rowsOfCluster.value(cluster))
            if (!residuals.contains(r)) rows.append(r);
        return cleanOf.insert(cluster, rows).value();
    };
    residualtwins::Rows allRows;
    allRows.reserve(static_cast<std::size_t>(nSpikes));
    for (qint64 i = 0; i < nSpikes; ++i) allRows.emplace_back(timeOf(i), i);
    std::sort(allRows.begin(), allRows.end());
    const nf::EapFile eap = currentEap(stageEapPath(), nSpikes);
    const std::vector<int> home = (eap.ok && eap.nSpikes == nSpikes) ? collisionClassHomes(eap, clu) : std::vector<int>();

    // ── the partner's template around a row: where its peak is, on which channel, with which sign ──
    struct Peak { int sample = 0; int channel = 0; int sign = -1; bool ok = false; };
    QHash<QPair<int, int>, Peak> peakOf;                       // (cluster, stretch of kTemplateRows) -> peak
    std::vector<int16_t> buf(rec);
    auto templatePeak = [&](int cluster, qint64 row) -> Peak {
        const QVector<int>& rows = cleanRows(cluster);
        if (rows.size() < kMinNeighbours) return Peak();
        const int pos = static_cast<int>(std::lower_bound(rows.begin(), rows.end(), static_cast<int>(row)) - rows.begin());
        const QPair<int, int> key(cluster, pos / kTemplateRows);
        const auto it = peakOf.constFind(key);
        if (it != peakOf.constEnd()) return it.value();
        int lo = std::max(0, key.second * kTemplateRows - kTemplateRows / 2);
        const int hi = std::min(static_cast<int>(rows.size()), lo + 2 * kTemplateRows);
        lo = std::max(0, hi - 2 * kTemplateRows);
        std::vector<double> mean(rec, 0.0);
        int used = 0;
        const int step = std::max(1, (hi - lo) / kTemplateRows);
        for (int k = lo; k < hi; k += step) {
            if (!snap->readSpk(buf.data(), recBytes, static_cast<qint64>(rows[k]) * recBytes)) continue;
            for (std::size_t i = 0; i < rec; ++i) mean[i] += buf[i];
            ++used;
        }
        Peak p;
        if (used > 0) {
            double best = -1.0;
            for (int s = std::max(0, peak - kAlign); s <= std::min(nSamp - 1, peak + kAlign); ++s)
                for (int c = 0; c < nChan; ++c) {
                    const double v = mean[static_cast<std::size_t>(s) * nChan + c];
                    if (std::fabs(v) > best) { best = std::fabs(v); p.sample = s; p.channel = c; p.sign = v < 0.0 ? -1 : 1; }
                }
            p.ok = best > 0.0;
        }
        peakOf.insert(key, p);
        return p;
    };

    // ── the candidates: recovered residuals of the selection, each aligned at its peak ──
    struct Candidate { qint64 row; qint64 time; int partner; int displacement; int shift; };
    std::vector<Candidate> candidates;
    for (const int id : clusters) {
        for (const int r : layer->clusterSpkIndices(id)) {
            const auto it = residuals.constFind(r);
            if (it == residuals.constEnd() || !it->bytes) continue;
            ++S.candidates;
            if (it->kind != static_cast<int>(nf::SpkrKind::Recovered) || it->offset != it->madeFor) { ++S.known; continue; }
            const int partner = (it->classId >= 0 && it->classId < static_cast<int>(home.size())) ? home[static_cast<std::size_t>(it->classId)] : -1;
            if (partner <= 1) { ++S.unmatched; continue; }
            const Peak p = templatePeak(partner, r);
            int shift = 0;
            if (p.ok) {
                // reinterpret_cast: the stored bytes as the int16 record they are.
                const int16_t* record = reinterpret_cast<const int16_t*>(it->bytes->constData());
                double best = 0.0;
                bool any = false;
                for (int s = std::max(0, p.sample - kAlign); s <= std::min(nSamp - 1, p.sample + kAlign); ++s) {
                    const double v = p.sign * static_cast<double>(record[static_cast<std::size_t>(s) * nChan + p.channel]);
                    if (!any || v > best) { best = v; shift = s - p.sample; any = true; }
                }
            }
            candidates.push_back(Candidate{r, timeOf(r) + it->offset + shift, partner, it->offset + shift, shift});
        }
    }
    // Nothing is made that a row already holds: not a row at the aligned time, and one spike once.
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.partner != b.partner ? a.partner < b.partner : (a.time != b.time ? a.time < b.time : a.row < b.row);
    });
    std::vector<Candidate> kept;
    for (const Candidate& c : candidates) {
        if (residualtwins::nearestRow(allRows, c.time, kTwin, c.row) >= 0) { ++S.alreadyRow; continue; }
        if (!kept.empty() && kept.back().partner == c.partner && c.time - kept.back().time <= kTwin) { ++S.repeated; continue; }
        kept.push_back(c);
    }
    std::sort(kept.begin(), kept.end(), [](const Candidate& a, const Candidate& b) { return a.time != b.time ? a.time < b.time : a.row < b.row; });

    // ── their neighbours, once (the same for every method) ──
    struct Job { Candidate c; std::vector<int> neighbours; };
    std::vector<Job> jobs;
    for (const Candidate& c : kept) {
        Job j;
        j.c = c;
        j.neighbours = residualNeighbours(c.row, cleanRows(clu[static_cast<std::size_t>(c.row)]));
        if (static_cast<int>(j.neighbours.size()) < kMinNeighbours) { ++S.withoutNeighbours; continue; }
        jobs.push_back(std::move(j));
    }
    S.spikes.resize(jobs.size());
    for (std::size_t j = 0; j < jobs.size(); ++j) {
        ResidualSpike& out = S.spikes[j];
        out.sourceRow = jobs[j].c.row; out.time = jobs[j].c.time; out.partner = jobs[j].c.partner; out.shift = jobs[j].c.shift;
        ++S.perPartner[out.partner];
        if (out.shift != 0) ++S.moved;
    }

    // ── the records, in every method: the window at the aligned time less the own unit there ──
    // Cut over a window half a window wider either side (the .spkx record, formats/spkx.md):
    // a tool that moves the row later -- realign, nudge, re-extract on save -- cuts it from
    // there, as it would cut any other row from the recording.  The .spk record is the middle.
    S.margin = nSamp / 2;
    const std::size_t extRec = static_cast<std::size_t>(nSamp + 2 * S.margin) * nChan;
    for (const QString& m : methods) {
        neurosuite::core::SpikeWindowSpec wide = cutOf.at(m)->window;   // (points into cutOf's spec, which stays)
        wide.nSamp      += 2 * S.margin;
        wide.peakSample += S.margin;
        FILE* fil = std::fopen(recording.toLocal8Bit().constData(), "rb");
        if (!fil) { S.reason = tr("Could not open %1.").arg(recording); S.spikes.clear(); return S; }
        for (std::size_t c0 = 0; c0 < jobs.size(); c0 += kChunk) {
            const std::size_t c1 = std::min(jobs.size(), c0 + kChunk);
            std::vector<std::vector<qint64>> times(c1 - c0);
            for (std::size_t j = c0; j < c1; ++j) {
                times[j - c0].push_back(jobs[j].c.time);
                for (const int nb : jobs[j].neighbours) times[j - c0].push_back(timeOf(nb) + jobs[j].c.displacement);
            }
            WindowSet ws;
            int64_t outOfRange = 0;
            cutWindows(fil, wide, extRec, times, ws, &outOfRange);
            for (std::size_t j = c0; j < c1; ++j) {
                std::vector<int16_t>& ext = S.spikes[j].extended[m];
                ext.resize(extRec);
                targetLessMedian(ws, j - c0, extRec, ext.data());
                std::vector<int16_t>& record = S.spikes[j].records[m];
                const auto from = ext.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(S.margin) * nChan);
                record.assign(from, from + static_cast<std::ptrdiff_t>(rec));
            }
        }
        std::fclose(fil);
    }

    // ── a feature row each, in EVERY space: the projection of the record of the space's waveforms ──
    std::vector<neurosuite::core::PcaBasis> bases;
    S.spaces = residualSpacesOf(*this, methods, nChan, nSamp, bases, S.spacesSkipped);
    if (S.spaces.isEmpty() || S.spaces.front().method != cluMethod()) {
        S.reason = tr("The session's own feature space (%1) has no basis that fits its records: the new rows would have no features.%2")
                       .arg(cluMethod(), S.spacesSkipped.isEmpty() ? QString() : QStringLiteral("  ") + S.spacesSkipped.join(QStringLiteral("; ")));
        S.spikes.clear();
        return S;
    }
    {
        std::vector<qint64> sourceRows;
        for (const ResidualSpike& spike : S.spikes) sourceRows.push_back(spike.sourceRow);
        for (qsizetype q = 0; q < S.spaces.size(); ++q) {
            const ResidualSpace& space = S.spaces[q];
            const std::size_t nd = static_cast<std::size_t>(space.nDims);
            // The columns a projection does not give (any the space adds after the components)
            // are the source row's: they describe the same stretch of recording.
            std::vector<int64_t> rowsOfSource;
            if (!readFetRows(space.fetPath, sourceRows, space.nDims, nSpikes, rowsOfSource)) {
                S.reason = tr("Could not read the rows of %1.").arg(QFileInfo(space.fetPath).fileName());
                S.spikes.clear();
                return S;
            }
            for (std::size_t j = 0; j < S.spikes.size(); ++j) {
                ResidualSpike& spike = S.spikes[j];
                std::vector<qint64>& row = spike.features[space.method];
                row.assign(rowsOfSource.begin() + static_cast<std::ptrdiff_t>(j * nd), rowsOfSource.begin() + static_cast<std::ptrdiff_t>((j + 1) * nd));
                if (!space.detached) projectRecord(bases[static_cast<std::size_t>(q)], spike.records[space.spkMethod].data(), nChan, row.data());
                row[nd - 1] = spike.time;
            }
        }
    }
    // ── does a spike look like the partner it is named for?  Its row in the .clu's own space
    // against every cluster's clean rows there: a Gaussian per cluster with independent columns
    // (the squared distance in units of the cluster's spread, plus the log of that spread, so
    // that a broad cluster is not the best fit of everything). ──
    {
        const ResidualSpace& space = S.spaces.front();
        const int nd = space.nDims - 1;                           // the time is no feature
        struct Model { int cluster; std::vector<double> mean, spread; double logSpread = 0.0; };
        std::vector<Model> models;
        for (auto it = rowsOfCluster.constBegin(); it != rowsOfCluster.constEnd(); ++it) {
            if (it.key() <= 1) continue;
            const QVector<int>& clean = cleanRows(it.key());
            if (clean.size() < kMatchMinRows) continue;
            const int step = std::max(1, static_cast<int>(clean.size()) / kMatchSample);
            std::vector<qint64> sample;
            for (int k = 0; k < clean.size(); k += step) sample.push_back(clean[k]);
            std::vector<int64_t> values;
            if (!readFetRows(space.fetPath, sample, space.nDims, nSpikes, values)) { models.clear(); break; }
            Model m;
            m.cluster = it.key();
            m.mean.assign(static_cast<std::size_t>(nd), 0.0);
            m.spread.assign(static_cast<std::size_t>(nd), 0.0);
            const double count = static_cast<double>(sample.size());
            for (std::size_t r = 0; r < sample.size(); ++r)
                for (int d = 0; d < nd; ++d) m.mean[static_cast<std::size_t>(d)] += static_cast<double>(values[r * static_cast<std::size_t>(space.nDims) + d]) / count;
            for (std::size_t r = 0; r < sample.size(); ++r)
                for (int d = 0; d < nd; ++d) {
                    const double v = static_cast<double>(values[r * static_cast<std::size_t>(space.nDims) + d]) - m.mean[static_cast<std::size_t>(d)];
                    m.spread[static_cast<std::size_t>(d)] += v * v / count;
                }
            for (int d = 0; d < nd; ++d) {
                m.spread[static_cast<std::size_t>(d)] = std::max(1.0, m.spread[static_cast<std::size_t>(d)]);   // a variance; a feature is an integer
                m.logSpread += std::log(m.spread[static_cast<std::size_t>(d)]);
            }
            models.push_back(std::move(m));
        }
        if (models.size() >= 2) {
            QHash<int, QHash<int, qint64>> bestOf;                 // partner -> best-fitting cluster -> spikes
            std::vector<double> score(models.size());
            for (ResidualSpike& spike : S.spikes) {
                const std::vector<qint64>& row = spike.features[space.method];
                int partnerAt = -1;
                std::size_t best = 0;
                for (std::size_t q = 0; q < models.size(); ++q) {
                    double sum = models[q].logSpread;
                    for (int d = 0; d < nd; ++d) {
                        const double v = static_cast<double>(row[static_cast<std::size_t>(d)]) - models[q].mean[static_cast<std::size_t>(d)];
                        sum += v * v / models[q].spread[static_cast<std::size_t>(d)];
                    }
                    score[q] = sum;
                    if (sum < score[best]) best = q;
                    if (models[q].cluster == spike.partner) partnerAt = static_cast<int>(q);
                }
                spike.looksLike = models[best].cluster;
                if (partnerAt < 0) continue;                       // the partner has too few clean rows to be scored
                int better = 0;
                for (std::size_t q = 0; q < models.size(); ++q) if (score[q] < score[static_cast<std::size_t>(partnerAt)]) ++better;
                spike.partnerRank = better;
                ResidualSpikes::Match& m = S.matchOf[spike.partner];
                ++m.scored;
                if (better == 0) ++m.best;
                if (better < 3) ++m.near;
                ++bestOf[spike.partner][spike.looksLike];
            }
            for (auto it = S.matchOf.begin(); it != S.matchOf.end(); ++it) {
                const QHash<int, qint64>& counts = bestOf[it.key()];
                for (auto c = counts.constBegin(); c != counts.constEnd(); ++c)
                    if (c.value() > it->looksLikeCount || (c.value() == it->looksLikeCount && c.key() < it->looksLike)) { it->looksLike = c.key(); it->looksLikeCount = c.value(); }
                if (it->scored >= kDoubtfulSpikes && it->best * kDoubtfulOneIn < it->scored) S.doubtful << it.key();
            }
            std::sort(S.doubtful.begin(), S.doubtful.end());
        }
    }

    S.ok = true;
    qInfo().noquote() << "[residual spikes]" << S.candidates << "residuals in the selection:" << S.spikes.size() << "spikes ready ("
                      << S.moved << "moved by the alignment);" << S.known << "known already," << S.unmatched << "without a partner cluster,"
                      << S.alreadyRow << "on a row once aligned," << S.repeated << "repeated," << S.withoutNeighbours << "without neighbours";
    for (const int partner : S.doubtful)
        qInfo().noquote() << "[residual spikes] doubtful: of the" << S.matchOf[partner].scored << "spikes named for cluster" << partner
                          << "it fits" << S.matchOf[partner].best << "best;" << S.matchOf[partner].looksLikeCount << "fit cluster" << S.matchOf[partner].looksLike << "best";
    return S;
}

// ── Template Pursuit ─────────────────────────────────────────────────────────
// A spike the detector missed, clicked in the trace view, is the template.  The recording is
// read in blocks; on the template's peak channel every extremum of its sign at least
// `detect` x its peak deep is a candidate, and its window -- in the recording's own domain
// (what a standard .spk holds), on the template's channels: those where its peak-to-peak is at
// least `channelFraction` of its largest, the others being noise that only lowers the
// correlation -- matches when its correlation with the template and its scale on it are within
// the options.  The template is then the median of the matches (a sample of them), and the
// search is repeated, so that it becomes the unit's rather than the one noisy spike's.  The
// first round, whose template is the one spike, takes a looser correlation
// (`seedCorrelation`); the next ones the one asked for, and so do the matches kept.  The matches that are rows already (within kTwin) are
// counted per cluster -- they say whose spike it may be.  Of the others, those with another
// spike in their window (a row of any cluster, or another match: `collision`) are left out --
// their records would be two spikes' -- and the rest are made ready to be rows: cut in every method the recording can be cut in, projected in every space with a basis.
namespace {
constexpr int    kPursuitAlign   = 8;        ///< samples either side of the click the seed's peak is looked for
constexpr qint64 kPursuitBlock   = 1 << 18;  ///< samples read at a time
constexpr int    kPursuitSample  = 1000;     ///< matches the next template is the median of, at most
constexpr double kPursuitNoise   = 4.0;      ///< a seed's peak must be this many noise SDs (median |x| / 0.6745)

/** The correlation of @p a with @p b over the values @p idx (b's energy there @p nb); @p dot
 *  gets their dot product. */
double correlation(const double* a, const double* b, const std::vector<std::size_t>& idx, double nb, double* dot)
{
    double ab = 0.0, aa = 0.0;
    for (const std::size_t i : idx) { ab += a[i] * b[i]; aa += a[i] * a[i]; }
    if (dot) *dot = ab;
    return (aa > 0.0 && nb > 0.0) ? ab / std::sqrt(aa * nb) : 0.0;
}
} // namespace

int KlustersDoc::pursuitCollisionReach() const
{
    if (!clusteringData) return 0;
    SpikeCutSpec raw;
    QString cutLog;
    QTextStream log(&cutLog);
    spikeCutSpecFor(QStringLiteral("standard"), nullptr, raw, log);
    return std::max(raw.window.peakSample, raw.window.nSamp - 1 - raw.window.peakSample);
}

KlustersDoc::PursuitResult KlustersDoc::pursueTemplate(const PursuitOptions& o, const QStringList& spkMethods)
{
    PursuitResult P;
    QElapsedTimer clock;
    clock.start();
    if (!clusteringData) { P.reason = tr("No session is open."); return P; }
    const QString recording = rawRecordingPath();
    if (!QFileInfo::exists(recording)) {
        P.reason = tr("There is no recording (%1) to look in.").arg(QFileInfo(recording).fileName());
        return P;
    }
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const int nSamp = clusteringData->nbSamplesPerWaveform();
    const int nChan = clusteringData->nbOfChannels();
    const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeOf = [&](qint64 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row + 1), timeDim)); };
    if (nSamp != clusteringData->baseNbSamplesPerWaveform()) {
        P.reason = tr("The space shown is super-sampled: show one at the recording's rate first.");
        return P;
    }

    // ── the methods the new rows get a record in, as Add Residual Spikes cuts them ──
    const QString shownMethod = featureMethod(clusteringData->getSpkFileName());
    QStringList methods = spkMethods;
    if (!methods.contains(shownMethod)) methods.prepend(shownMethod);
    std::map<QString, std::unique_ptr<SpikeCutSpec>> cutOf;      // filled in place: a spec is not copied
    ResidualSpikes& S = P.found;
    for (const QString& m : methods) {
        const auto token = neurosuite::custody::parseMethodToken(m.toStdString());
        const bool cuttable = methodIsStderiv(m) || (token.family == "standard" && token.kind == '\0' && token.lag == 0);
        auto cut = std::make_unique<SpikeCutSpec>();
        QString cutLog;
        QTextStream log(&cutLog);
        if (cuttable) spikeCutSpecFor(m, nullptr, *cut, log);
        if (!cuttable || cut->window.nSamp != nSamp || cut->window.nChan != nChan || cut->window.supersample > 1) {
            if (m != shownMethod) { S.methodsSkipped << tr("%1: cannot be cut from the recording").arg(m); continue; }
            P.reason = tr("The shown .spk (method %1) cannot be cut from the recording (only the standard and the stderiv "
                          "spaces can), so the new rows would have no record.").arg(m);
            return P;
        }
        cutOf[m] = std::move(cut);
    }
    methods.clear();
    for (const auto& entry : cutOf) methods << entry.first;
    methods.sort();
    S.methods = methods;

    // ── the domain the template is matched in: the recording's own, at its rate ──
    SpikeCutSpec raw;
    {
        QString cutLog;
        QTextStream log(&cutLog);
        spikeCutSpecFor(QStringLiteral("standard"), nullptr, raw, log);
    }
    const int peak = raw.window.peakSample;
    const int totalNbChan = raw.window.totalNbChannels;
    if (raw.window.nSamp != nSamp || raw.window.nChan != nChan || totalNbChan < nChan || raw.groupChannels.size() != nChan) {
        P.reason = tr("The group's channels and window do not fit the recording.");
        return P;
    }
    FILE* fil = std::fopen(recording.toLocal8Bit().constData(), "rb");
    if (!fil) { P.reason = tr("Could not open %1.").arg(recording); return P; }
    struct Closer { FILE* f; ~Closer() { if (f) std::fclose(f); } } closer{fil};
    const qint64 frame = static_cast<qint64>(totalNbChan) * static_cast<qint64>(sizeof(int16_t));
    const qint64 total = neurosuite::core::detail::sizeOf(fil) / frame;
    P.from = std::clamp<qint64>(o.from, 0, total);
    P.to = o.to < 0 ? total : std::clamp<qint64>(o.to, P.from, total);
    if (o.seed - peak < 0 || o.seed - peak + nSamp > total) { P.reason = tr("The click is too near the recording's edge."); return P; }

    // Samples [a, b) of every channel of the group, as doubles, sample-major.
    std::vector<int16_t> frames;
    auto readSpan = [&](qint64 a, qint64 b, std::vector<double>& out) {
        a = std::max<qint64>(0, a);
        b = std::min(total, b);
        out.assign(static_cast<std::size_t>(std::max<qint64>(0, b - a)) * nChan, 0.0);
        if (b <= a) return true;
        frames.resize(static_cast<std::size_t>(b - a) * totalNbChan);
        if (neurosuite::core::detail::seek64(fil, a * frame) != 0
            || std::fread(frames.data(), static_cast<std::size_t>(frame), static_cast<std::size_t>(b - a), fil) != static_cast<std::size_t>(b - a))
            return false;
        for (qint64 s = 0; s < b - a; ++s)
            for (int c = 0; c < nChan; ++c)
                out[static_cast<std::size_t>(s) * nChan + c] = frames[static_cast<std::size_t>(s) * totalNbChan + raw.groupChannels[c]];
        return true;
    };

    // ── the seed: its peak near the click, on the channel where it is largest ──
    std::vector<double> buf;
    std::vector<double> tpl(rec);
    {
        const qint64 a = o.seed - peak - kPursuitAlign;
        if (!readSpan(a, a + nSamp + 2 * kPursuitAlign, buf) || a < 0) { P.reason = tr("Could not read the recording at the click."); return P; }
        double best = -1.0;
        int at = 0;
        for (int s = peak; s <= peak + 2 * kPursuitAlign; ++s)
            for (int c = 0; c < nChan; ++c) {
                const double v = buf[static_cast<std::size_t>(s) * nChan + c];
                if (std::fabs(v) > best) { best = std::fabs(v); at = s; P.channel = c; P.sign = v < 0.0 ? -1 : 1; }
            }
        P.seed = o.seed + (at - (peak + kPursuitAlign));
        P.seedPeak = best;
        std::copy(buf.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(at - peak) * nChan),
                  buf.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(at - peak) * nChan + rec), tpl.begin());
    }
    // its depth against the noise of its channel around it (the median |x| of a second of it)
    {
        const qint64 half = static_cast<qint64>(std::max(1.0, getSamplingRate()) / 2);
        if (!readSpan(P.seed - half, P.seed + half, buf)) { P.reason = tr("Could not read the recording at the click."); return P; }
        std::vector<double> v;
        for (std::size_t s = 0; s < buf.size() / nChan; ++s) v.push_back(std::fabs(buf[s * nChan + P.channel]));
        const double sd = medianOf(v) / 0.6745;
        if (sd > 0.0 && P.seedPeak < kPursuitNoise * sd) {
            P.reason = tr("No spike under the click: its largest value near it (%1, channel %2) is %3 noise SDs deep, under %4.")
                           .arg(qRound(P.seedPeak)).arg(raw.groupChannels[P.channel]).arg(P.seedPeak / sd, 0, 'f', 1).arg(kPursuitNoise);
            return P;
        }
    }
    const std::vector<double> seedWindow = tpl;

    // ── every row by time: what is a row already ──
    std::vector<int> clu(static_cast<std::size_t>(nSpikes), 0);
    for (const dataType id : clusteringData->clusterIds())
        for (const int r : clusteringData->clusterSpkIndices(static_cast<int>(id)))
            if (r >= 0 && r < nSpikes) clu[static_cast<std::size_t>(r)] = static_cast<int>(id);
    residualtwins::Rows allRows;
    allRows.reserve(static_cast<std::size_t>(nSpikes));
    for (qint64 i = 0; i < nSpikes; ++i) allRows.emplace_back(timeOf(i), i);
    std::sort(allRows.begin(), allRows.end());

    // ── the rounds ──
    struct Match { qint64 time; double corr; };
    std::vector<Match> matches;
    std::vector<qint64> previous;
    const qint64 span = P.to - P.from;
    const qint64 work = std::max<qint64>(1, span) * std::max(1, o.rounds);
    std::mt19937 rng(12345);
    const int rounds = std::max(1, o.rounds);
    std::vector<std::size_t> idx;                                // the values compared: the template's channels'
    double lastThreshold = o.minCorrelation;
    for (int round = 0; round < rounds; ++round) {
        // the template's channels: its peak-to-peak at least channelFraction of its largest (its
        // peak channel always)
        std::vector<double> ptp(static_cast<std::size_t>(nChan), 0.0);
        for (int c = 0; c < nChan; ++c) {
            double lo = 0.0, hi = 0.0;
            for (int t = 0; t < nSamp; ++t) {
                const double v = tpl[static_cast<std::size_t>(t) * nChan + c];
                lo = t == 0 ? v : std::min(lo, v);
                hi = t == 0 ? v : std::max(hi, v);
            }
            ptp[static_cast<std::size_t>(c)] = hi - lo;
        }
        const double top = *std::max_element(ptp.begin(), ptp.end());
        idx.clear();
        P.channels.clear();
        for (int c = 0; c < nChan; ++c) {
            if (c != P.channel && ptp[static_cast<std::size_t>(c)] < o.channelFraction * top) continue;
            P.channels << raw.groupChannels[c];
            for (int t = 0; t < nSamp; ++t) idx.push_back(static_cast<std::size_t>(t) * nChan + c);
        }
        // the first round's template is the one spike: a looser correlation (when there is a next round)
        const double threshold = (round == 0 && rounds > 1) ? std::min(o.seedCorrelation, o.minCorrelation) : o.minCorrelation;
        lastThreshold = threshold;
        double tt = 0.0;
        for (const std::size_t i : idx) tt += tpl[i] * tpl[i];
        const double depth = o.detect * P.sign * tpl[static_cast<std::size_t>(peak) * nChan + P.channel];
        if (tt <= 0.0 || depth <= 0.0) { P.reason = tr("The template has no peak of its sign on its channel."); return P; }
        matches.clear();
        P.candidates = 0;
        std::vector<double> next;                                // a sample of the matches, for the next template
        qint64 seen = 0;
        auto score = [&](qint64 t, const std::vector<double>& b, qint64 b0) {
            const double* w = &b[static_cast<std::size_t>(t - peak - b0) * nChan];
            double dot = 0.0;
            const double r = correlation(w, tpl.data(), idx, tt, &dot);
            const double scale = dot / tt;
            ++P.candidates;
            if (r < threshold || scale < o.minScale || scale > o.maxScale) return;
            matches.push_back(Match{t, r});
            // reservoir: every match equally likely to be in the sample
            ++seen;
            if (static_cast<qint64>(next.size() / rec) < kPursuitSample) next.insert(next.end(), w, w + rec);
            else {
                const qint64 k = std::uniform_int_distribution<qint64>(0, seen - 1)(rng);
                if (k < kPursuitSample) std::copy(w, w + rec, next.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(k) * rec));
            }
        };
        std::vector<std::pair<qint64, double>> extrema;
        for (qint64 b0 = P.from; b0 < P.to; b0 += kPursuitBlock) {
            const qint64 b1 = std::min(P.to, b0 + kPursuitBlock);
            const qint64 r0 = b0 - nSamp - 1;                    // the block with a window's margin either side
            if (!readSpan(r0, b1 + nSamp + 1, buf)) { P.reason = tr("Could not read the recording."); return P; }
            const qint64 lo = std::max<qint64>(0, r0);
            const qint64 n = static_cast<qint64>(buf.size() / nChan);
            auto x = [&](qint64 t) { return P.sign * buf[static_cast<std::size_t>(t - lo) * nChan + P.channel]; };
            // the extrema deep enough, one per kTwin samples (the deepest), then their windows
            extrema.clear();
            for (qint64 t = std::max(b0, lo + peak + 1); t < b1 && t - peak + nSamp < lo + n; ++t) {
                const double v = x(t);
                if (v < depth || v < x(t - 1) || v <= x(t + 1)) continue;
                if (!extrema.empty() && t - extrema.back().first <= kTwin) {
                    if (v > extrema.back().second) extrema.back() = {t, v};
                    continue;
                }
                extrema.emplace_back(t, v);
            }
            for (const auto& e : extrema) score(e.first, buf, lo);
            if (o.progress && !o.progress(static_cast<qint64>(round) * span + (b1 - P.from), work)) {
                P.cancelled = true;
                P.reason = tr("Cancelled.");
                return P;
            }
        }
        P.rounds = round + 1;
        std::vector<qint64> times;
        for (const Match& m : matches) times.push_back(m.time);
        const qint64 kept = static_cast<qint64>(next.size() / rec);
        if (times == previous || kept < 3) break;                // settled, or too few to make a template of
        previous = times;
        // the next template: the median of the sample, value by value
        std::vector<double> column(static_cast<std::size_t>(kept));
        for (std::size_t i = 0; i < rec; ++i) {
            for (qint64 k = 0; k < kept; ++k) column[static_cast<std::size_t>(k)] = next[static_cast<std::size_t>(k) * rec + i];
            tpl[i] = medianOf(column);
        }
        if (round + 1 == rounds) break;
    }
    // the search stopped after the loose first round (too few matches for a template): the
    // matches kept are those as close as asked
    if (lastThreshold < o.minCorrelation)
        matches.erase(std::remove_if(matches.begin(), matches.end(), [&](const Match& m) { return m.corr < o.minCorrelation; }),
                      matches.end());
    {
        double ss = 0.0;
        for (const std::size_t i : idx) ss += seedWindow[i] * seedWindow[i];
        P.templateDrift = correlation(tpl.data(), seedWindow.data(), idx, ss, nullptr);
    }

    // ── the matches that are rows already, and the others: the spikes to make ──
    std::vector<Match> fresh;
    for (const Match& m : matches) {
        const long long row = residualtwins::nearestRow(allRows, m.time, kTwin, -1);
        if (row >= 0) { ++P.rows; ++P.rowsByCluster[clu[static_cast<std::size_t>(row)]]; continue; }
        fresh.push_back(m);
    }
    // a collision: another spike within reach -- a row, of any cluster, or another match (both go)
    P.collision = o.collision < 0 ? std::max(peak, nSamp - 1 - peak) : o.collision;
    if (P.collision > 0) {
        std::vector<Match> alone;
        for (std::size_t j = 0; j < fresh.size(); ++j) {           // fresh is in time order
            const qint64 t = fresh[j].time;
            const bool hit = residualtwins::nearestRow(allRows, t, P.collision, -1) >= 0
                             || (j > 0 && t - fresh[j - 1].time <= P.collision)
                             || (j + 1 < fresh.size() && fresh[j + 1].time - t <= P.collision);
            if (hit) ++P.collided;
            else alone.push_back(fresh[j]);
        }
        fresh.swap(alone);
    }
    P.matches = static_cast<qint64>(matches.size());
    if (static_cast<qint64>(fresh.size()) > o.maxSpikes) {
        std::sort(fresh.begin(), fresh.end(), [](const Match& a, const Match& b) { return a.corr > b.corr; });
        P.dropped = static_cast<qint64>(fresh.size()) - o.maxSpikes;
        fresh.resize(static_cast<std::size_t>(o.maxSpikes));
    }
    std::sort(fresh.begin(), fresh.end(), [](const Match& a, const Match& b) { return a.time < b.time; });
    P.added = static_cast<qint64>(fresh.size());
    {
        std::vector<double> c;
        for (const Match& m : fresh) c.push_back(m.corr);
        P.medianCorrelation = medianOf(c);
    }
    if (fresh.empty()) {
        P.ok = true;
        P.milliseconds = clock.elapsed();
        return P;
    }

    // ── the new rows: a record in every method, a feature row in every space with a basis ──
    S.source = QFileInfo(recording).fileName();
    S.margin = 0;                                                // the records are the recording's: none extended
    S.spikes.resize(fresh.size());
    for (std::size_t j = 0; j < fresh.size(); ++j) {
        ResidualSpike& out = S.spikes[j];
        out.time = fresh[j].time;
        out.partner = -1;                                        // one new cluster for them all
        // the row nearest in time, which the new row is put beside (KlustersApp::writeResidualStage)
        auto at = std::lower_bound(allRows.begin(), allRows.end(), std::make_pair(static_cast<long long>(out.time), -1LL));
        if (at == allRows.end()) --at;
        else if (at != allRows.begin() && out.time - std::prev(at)->first < at->first - out.time) --at;
        out.sourceRow = nSpikes > 0 ? at->second : 0;
    }
    if (nSpikes <= 0) { P.reason = tr("The session has no row to put the new ones beside."); S.spikes.clear(); return P; }
    S.perPartner[-1] = static_cast<qint64>(S.spikes.size());
    for (const QString& m : methods) {
        std::vector<std::vector<qint64>> times(S.spikes.size());
        for (std::size_t j = 0; j < S.spikes.size(); ++j) times[j].push_back(S.spikes[j].time);
        WindowSet ws;
        int64_t outOfRange = 0;
        cutWindows(fil, cutOf.at(m)->window, rec, times, ws, &outOfRange);
        for (std::size_t j = 0; j < S.spikes.size(); ++j)
            S.spikes[j].records[m].assign(ws.windows.begin() + static_cast<std::ptrdiff_t>(ws.first[j] * rec),
                                          ws.windows.begin() + static_cast<std::ptrdiff_t>(ws.first[j] * rec + rec));
    }
    std::vector<neurosuite::core::PcaBasis> bases;
    S.spaces = residualSpacesOf(*this, methods, nChan, nSamp, bases, S.spacesSkipped, /*withDetached*/ false);
    if (S.spaces.isEmpty() || S.spaces.front().method != cluMethod()) {
        P.reason = tr("The session's own feature space (%1) has no basis that fits its records: the new rows would have no features.%2")
                       .arg(cluMethod(), S.spacesSkipped.isEmpty() ? QString() : QStringLiteral("  ") + S.spacesSkipped.join(QStringLiteral("; ")));
        S.spikes.clear();
        return P;
    }
    for (qsizetype q = 0; q < S.spaces.size(); ++q) {
        const ResidualSpace& space = S.spaces[q];
        const std::size_t nd = static_cast<std::size_t>(space.nDims);
        for (ResidualSpike& spike : S.spikes) {
            std::vector<qint64>& row = spike.features[space.method];
            row.assign(nd, 0);                                   // a column the projection does not give: 0
            projectRecord(bases[static_cast<std::size_t>(q)], spike.records[space.spkMethod].data(), nChan, row.data());
            row[nd - 1] = spike.time;
        }
    }
    S.ok = true;
    P.ok = true;
    P.milliseconds = clock.elapsed();
    QStringList compared;
    for (const int c : P.channels) compared << QString::number(c);
    qInfo().noquote() << "[template pursuit] seed" << P.seed << "channel" << raw.groupChannels[P.channel] << "sign" << P.sign
                      << "channels" << compared.join(QLatin1Char(','))
                      << "span" << P.from << ".." << P.to << ":" << P.rounds << "round(s)," << P.candidates << "candidates,"
                      << P.matches << "matches," << P.rows << "rows already," << P.added << "new (" << P.dropped << "left out),"
                      << "template vs seed r =" << P.templateDrift << "," << P.milliseconds << "ms";
    return P;
}

KlustersDoc::ExtendedRebuild KlustersDoc::rebuildExtendedRecords(const QStringList& spkMethods, bool write)
{
    namespace nf = neurofileio;
    ExtendedRebuild X;
    if (!clusteringData) { X.reason = tr("No session is open."); return X; }
    const ResidualReport built = rebuildResiduals();
    if (!built.ok) { X.reason = built.reason; return X; }
    if (residuals.isEmpty()) { X.reason = tr("No row has a fitted partner: there are no residual spikes to find."); return X; }
    const QString recording = rawRecordingPath();
    if (!QFileInfo::exists(recording)) { X.reason = tr("There is no recording (%1).").arg(QFileInfo(recording).fileName()); return X; }
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const int nSamp = clusteringData->nbSamplesPerWaveform();
    const int nChan = clusteringData->nbOfChannels();
    const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeOf = [&](qint64 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row + 1), timeDim)); };
    X.margin = nSamp / 2;
    const std::size_t extRec = static_cast<std::size_t>(nSamp + 2 * X.margin) * nChan;

    // ── the methods: cut as Add Residual Spikes cuts them; each one's .spk of this stage ──
    const QString shownMethod = featureMethod(clusteringData->getSpkFileName());
    QStringList methods = spkMethods;
    if (!methods.contains(shownMethod)) methods.prepend(shownMethod);
    const QString stem = QFileInfo(docUrl).absolutePath() + QLatin1Char('/') + documentBaseName();
    std::map<QString, std::unique_ptr<SpikeCutSpec>> cutOf;          // filled in place: a spec is not copied
    std::map<QString, QString> spkOf;
    for (const QString& m : methods) {
        const auto token = neurosuite::custody::parseMethodToken(m.toStdString());
        const bool cuttable = methodIsStderiv(m) || (token.family == "standard" && token.kind == '\0' && token.lag == 0);
        auto cut = std::make_unique<SpikeCutSpec>();
        QString cutLog;
        QTextStream log(&cutLog);
        if (cuttable) spikeCutSpecFor(m, nullptr, *cut, log);
        const QString spk = m == shownMethod ? clusteringData->getSpkFileName()
                                             : ownOfStage(QString::fromStdString(neurosuite::custody::methodPath(
                                                   stem.toStdString(), "spk", m.toStdString(), electrodeGroupID.toInt())));
        if (!cuttable || cut->window.nSamp != nSamp || cut->window.nChan != nChan || cut->window.supersample > 1) {
            if (m == shownMethod) { X.reason = tr("The shown .spk (method %1) is not cut from the recording at its rate.").arg(m); return X; }
            X.methodsSkipped << tr("%1: cannot be cut from the recording").arg(m);
            continue;
        }
        if (QFileInfo(spk).size() != nSpikes * static_cast<qint64>(rec * sizeof(int16_t))) {
            if (m == shownMethod) { X.reason = tr("%1 is not of the open rows.").arg(QFileInfo(spk).fileName()); return X; }
            X.methodsSkipped << tr("%1: %2 is not of the open rows").arg(m, QFileInfo(spk).fileName());
            continue;
        }
        cutOf[m] = std::move(cut);
        spkOf[m] = spk;
    }
    for (const auto& entry : cutOf) X.methods << entry.first;
    X.methods.sort();

    // ── the clean rows of every cluster (as the residuals take their neighbours) ──
    std::vector<int> clu(static_cast<std::size_t>(nSpikes), 0);
    QHash<int, QVector<int>> cleanOf;
    for (const dataType id : clusteringData->clusterIds()) {
        QVector<int> rows = clusteringData->clusterSpkIndices(static_cast<int>(id));
        std::sort(rows.begin(), rows.end());
        QVector<int> clean;
        for (const int r : rows) {
            if (r >= 0 && r < nSpikes) clu[static_cast<std::size_t>(r)] = static_cast<int>(id);
            if (!residuals.contains(r)) clean.append(r);
        }
        cleanOf.insert(static_cast<int>(id), clean);
    }
    residualtwins::Rows allRows;
    allRows.reserve(static_cast<std::size_t>(nSpikes));
    for (qint64 i = 0; i < nSpikes; ++i) allRows.emplace_back(timeOf(i), i);
    std::sort(allRows.begin(), allRows.end());

    // ── the rows at a residual's time: (row, source collision row), nearest to the time first ──
    struct Pair2 { qint64 row; qint64 source; qint64 gap; };
    std::vector<Pair2> pairs;
    for (auto it = residuals.constBegin(); it != residuals.constEnd(); ++it) {
        if (!it->bytes) continue;
        ++X.residuals;
        const qint64 c = it.key();
        const qint64 t0 = timeOf(c) + it->madeFor;
        auto at = std::lower_bound(allRows.begin(), allRows.end(), std::make_pair(static_cast<long long>(t0 - kAlign), -1LL));
        for (; at != allRows.end() && at->first <= t0 + kAlign; ++at)
            if (at->second != c && !residuals.contains(at->second)) pairs.push_back(Pair2{at->second, c, std::llabs(at->first - t0)});
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair2& a, const Pair2& b) { return a.row != b.row ? a.row < b.row : a.gap < b.gap; });
    pairs.erase(std::unique(pairs.begin(), pairs.end(), [](const Pair2& a, const Pair2& b) { return a.row == b.row; }), pairs.end());

    // ── which of them the recording does not hold (in the shown method) ──
    const std::shared_ptr<const nf::SpkxFile> already = extendedRecords(shownMethod);
    std::vector<Pair2> rows;
    {
        FILE* fil = std::fopen(recording.toLocal8Bit().constData(), "rb");
        FILE* spk = std::fopen(spkOf.at(shownMethod).toLocal8Bit().constData(), "rb");
        if (!fil || !spk) {
            if (fil) std::fclose(fil);
            if (spk) std::fclose(spk);
            X.reason = tr("Could not open the recording or the .spk.");
            return X;
        }
        std::vector<int16_t> stored(rec);
        for (std::size_t c0 = 0; c0 < pairs.size(); c0 += kChunk) {
            const std::size_t c1 = std::min(pairs.size(), c0 + kChunk);
            std::vector<std::vector<qint64>> times(c1 - c0);
            for (std::size_t j = c0; j < c1; ++j) times[j - c0].push_back(timeOf(pairs[j].row));
            WindowSet ws;
            int64_t outOfRange = 0;
            cutWindows(fil, cutOf.at(shownMethod)->window, rec, times, ws, &outOfRange);
            for (std::size_t j = c0; j < c1; ++j) {
                if (already && nf::spkxFind(*already, pairs[j].row) >= 0) { ++X.had; continue; }
                if (neurosuite::core::fseek64(spk, pairs[j].row * static_cast<qint64>(rec * sizeof(int16_t)), SEEK_SET) != 0
                    || std::fread(stored.data(), sizeof(int16_t), rec, spk) != rec) continue;
                const int16_t* cut = &ws.windows[ws.first[j - c0] * rec];
                bool same = true;
                for (std::size_t i = static_cast<std::size_t>(nChan); i < rec && same; ++i)      // (sample 0: the seed convention)
                    same = std::abs(static_cast<int>(cut[i]) - static_cast<int>(stored[i])) <= 1;
                if (same) { ++X.inRecording; continue; }
                rows.push_back(pairs[j]);
            }
        }
        std::fclose(fil);
        std::fclose(spk);
    }
    X.found = static_cast<qint64>(rows.size());

    // ── their neighbours: the source row's own unit, displaced as the row is ──
    struct Job { Pair2 p; std::vector<int> neighbours; };
    std::vector<Job> jobs;
    for (const Pair2& p : rows) {
        Job j{p, residualNeighbours(p.source, cleanOf.value(clu[static_cast<std::size_t>(p.source)]))};
        if (static_cast<int>(j.neighbours.size()) < kMinNeighbours) { ++X.withoutNeighbours; continue; }
        jobs.push_back(std::move(j));
    }

    // ── the records, per method; the middle the row's own ──
    std::vector<double> mismatch;
    for (const QString& m : X.methods) {
        neurosuite::core::SpikeWindowSpec wide = cutOf.at(m)->window;
        wide.nSamp      += 2 * X.margin;
        wide.peakSample += X.margin;
        nf::SpkxFile x;
        x.nSpikes = nSpikes; x.nSamples = nSamp; x.nChannels = nChan; x.margin = X.margin;
        x.group = electrodeGroupID.toInt();
        std::vector<std::pair<qint64, std::size_t>> order;              // (row, entry) for the ascending index
        std::vector<int64_t> times, sources;
        std::vector<int16_t> body;
        const std::shared_ptr<const nf::SpkxFile> had = extendedRecords(m);
        if (had && had->margin == X.margin)
            for (std::size_t k = 0; k < had->rows.size(); ++k) {
                order.emplace_back(had->rows[k], times.size());
                times.push_back(had->times[k]);
                sources.push_back(had->sources[k]);
                body.insert(body.end(), had->records.begin() + static_cast<std::ptrdiff_t>(k * extRec),
                            had->records.begin() + static_cast<std::ptrdiff_t>((k + 1) * extRec));
            }
        FILE* fil = std::fopen(recording.toLocal8Bit().constData(), "rb");
        FILE* spk = std::fopen(spkOf.at(m).toLocal8Bit().constData(), "rb");
        if (!fil || !spk) {
            if (fil) std::fclose(fil);
            if (spk) std::fclose(spk);
            X.methodsSkipped << tr("%1: could not open the recording or the .spk").arg(m);
            continue;
        }
        std::vector<int16_t> ext(extRec), stored(rec);
        for (std::size_t c0 = 0; c0 < jobs.size(); c0 += kChunk) {
            const std::size_t c1 = std::min(jobs.size(), c0 + kChunk);
            std::vector<std::vector<qint64>> wt(c1 - c0);
            for (std::size_t j = c0; j < c1; ++j) {
                const qint64 t = timeOf(jobs[j].p.row), d = t - timeOf(jobs[j].p.source);
                wt[j - c0].push_back(t);
                for (const int nb : jobs[j].neighbours) wt[j - c0].push_back(timeOf(nb) + d);
            }
            WindowSet ws;
            int64_t outOfRange = 0;
            cutWindows(fil, wide, extRec, wt, ws, &outOfRange);
            for (std::size_t j = c0; j < c1; ++j) {
                if (had && nf::spkxFind(*had, jobs[j].p.row) >= 0) continue;
                if (neurosuite::core::fseek64(spk, jobs[j].p.row * static_cast<qint64>(rec * sizeof(int16_t)), SEEK_SET) != 0
                    || std::fread(stored.data(), sizeof(int16_t), rec, spk) != rec) continue;
                targetLessMedian(ws, j - c0, extRec, ext.data());
                int16_t* middle = ext.data() + static_cast<std::size_t>(X.margin) * nChan;
                if (m == shownMethod) {
                    double d2 = 0.0, s2 = 0.0;
                    for (std::size_t i = 0; i < rec; ++i) {
                        const double v = static_cast<double>(middle[i]) - stored[i];
                        d2 += v * v;
                        s2 += static_cast<double>(stored[i]) * stored[i];
                    }
                    mismatch.push_back(s2 > 0.0 ? d2 / s2 : 0.0);
                }
                std::copy(stored.begin(), stored.end(), middle);         // the row as it is
                order.emplace_back(jobs[j].p.row, times.size());
                times.push_back(timeOf(jobs[j].p.row));
                sources.push_back(jobs[j].p.source);
                body.insert(body.end(), ext.begin(), ext.end());
            }
        }
        std::fclose(fil);
        std::fclose(spk);
        std::sort(order.begin(), order.end());
        for (const auto& [row, k] : order) {
            x.rows.push_back(row);
            x.times.push_back(times[k]);
            x.sources.push_back(sources[k]);
            x.records.insert(x.records.end(), body.begin() + static_cast<std::ptrdiff_t>(k * extRec),
                             body.begin() + static_cast<std::ptrdiff_t>((k + 1) * extRec));
        }
        if (write && !x.rows.empty() && !nf::writeSpkx(spkxPathFor(m).toStdString(), x)) {
            X.reason = tr("Could not write %1.").arg(QFileInfo(spkxPathFor(m)).fileName());
            return X;
        }
    }
    for (const double v : mismatch) X.unlike += v > 0.2 * 0.2;
    X.medianMismatch = std::sqrt(medianOf(mismatch));
    X.ok = true;
    qInfo().noquote() << "[extended records]" << X.found << "row(s) not in the recording at" << X.residuals << "residual(s);"
                      << X.inRecording << "in it," << X.withoutNeighbours << "without neighbours," << X.had << "had one;"
                      << "rebuilt against the rows: median" << X.medianMismatch << "," << X.unlike << "more than 0.2 off;"
                      << (write ? "written for" : "for") << X.methods.join(QStringLiteral(", "));
    return X;
}
