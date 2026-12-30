/***************************************************************************
 * klustersdoc_spkc.cpp -- collision rows shown as their own unit's spike
 *
 * A spike row whose .eap row names two (or more) template classes holds two
 * units' spikes.  Here each such row gets a CORRECTED record -- the raw record
 * less its partners' fitted templates (core/decollide_fit.hpp) -- which both
 * Data layers serve in place of the .spk's (Data::setSpkcOverlay): the
 * waveform view, the mean and median waveforms and everything else that reads
 * a record through a snapshot then see the row as its own unit's spike.
 *
 * The .spk is never touched.  It stays the raw cut of the recording, so realign
 * and nudge re-cut it as before and a row cannot be subtracted twice; the
 * corrected rows are rebuilt from it (rebuildCollisionRows) and written out as
 * the sparse .spkc for other tools (writeSpkc).
 *
 * What the .eap gives is which partners and about where.  The amplitudes and
 * the exact shifts are fitted here, each time, from the records and the
 * templates as they now are.
 *
 * Whether a partner is subtracted, and at what shift, is fitted in the group's
 * standard .spk; a stderiv space shown follows those fits (decollide_fit::
 * correctRow's `decided`), fitting only the amplitude, so a row is corrected
 * in every space or in none (as fiber_spkc since fiber-kit 0.85.0).
 *
 *   own unit     the class whose home cluster is the row's cluster
 *                (decollide_fit::homeClusters / splitRow -- read off the
 *                membership, so a renumbering changes nothing; a class with no
 *                row of its own falls back on the cluster the .tcl says it was
 *                made from, while that cluster exists)
 *   templates    the mean record of the unit's rows that are NOT collisions,
 *                the kTemplateSpikes of them nearest in time to the row (in
 *                steps of half that, so neighbouring rows share one)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "klustersdoc.h"
#include <neurosuite/core/fileops.hpp>

#include "configuration.h"
#include "data.h"
#include "klustersdoc_internal.h"
#include "pca_row_projection.h"
#include "spkoverlay.h"

#include "neurosuite/core/custody.hpp"
#include "neurosuite/core/decollide_fit.hpp"
#include "neurosuite/core/neurofileio.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QDate>
#include <QDebug>
#include <cmath>
#include <cstring>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace {

constexpr int kTemplateSpikes = 300;     ///< non-collision rows a template is the mean of

/** <base>.<type>[.<method>].<group>[.<stage>] next to the open .clu; false when its name does not parse. */
bool sessionAnchor(const QString& cluPath, std::string& base, int& group, std::string& stage)
{
    if (cluPath.isEmpty()) return false;
    const auto a = neurosuite::custody::parseAnchor(QFileInfo(cluPath).fileName().toStdString());
    if (!a.ok) return false;
    base  = (QFileInfo(cluPath).absolutePath() + QLatin1Char('/') + QString::fromStdString(a.base)).toStdString();
    group = a.group;
    stage = a.suffix;
    return true;
}

} // namespace

QString KlustersDoc::stageEapPath(bool* inherited) const
{
    if (inherited) *inherited = false;
    std::string base, stage; int group = 0;
    if (!sessionAnchor(url(), base, group, stage)) return QString();
    const std::string plain = neurosuite::custody::untaggedPath(base, "eap", group);
    if (stage.empty()) return QString::fromStdString(plain);
    const QString staged = QString::fromStdString(plain + "." + stage);
    if (QFileInfo::exists(staged)) return staged;
    if (inherited) *inherited = true;                 // a stage without its own .eap reads the base one
    return QString::fromStdString(plain);
}

QString KlustersDoc::groupTclPath() const
{
    std::string base, stage; int group = 0;
    if (!sessionAnchor(url(), base, group, stage)) return QString();
    return QString::fromStdString(neurosuite::custody::untaggedPath(base, "tcl", group));
}

neurofileio::EapFile KlustersDoc::currentEap(const QString& path, qint64 nSpikes) const
{
    namespace nf = neurofileio;
    nf::EapFile eap = path.isEmpty() ? nf::EapFile{} : nf::readEap(path.toStdString());
    if (pendingMarks.empty()) return eap;
    int columns = 0;
    for (const PendingCell& c : pendingMarks.cells) columns = std::max(columns, c.col + 1);
    for (const PendingClass& c : pendingMarks.classes) columns = std::max(columns, c.col + 1);
    if (!eap.ok) {                                    // no file yet: a table that names nobody
        std::string base, stage; int group = 0;
        sessionAnchor(url(), base, group, stage);
        eap = nf::EapFile{};
        eap.nSpikes = nSpikes;
        eap.nClasses = std::max(128, columns);
        eap.group = group;
        eap.cells.assign(static_cast<std::size_t>(nSpikes) * eap.nClasses, nf::EAP_ABSENT);
        eap.ok = true;
    }
    if (eap.nSpikes != nSpikes) return eap;           // not this session's rows: the caller says so
    if (eap.nClasses < columns) eap = nf::growEap(eap, columns);
    for (const PendingCell& c : pendingMarks.cells)
        if (c.row >= 0 && c.row < eap.nSpikes && c.col >= 0 && c.col < eap.nClasses)
            eap.cells[static_cast<std::size_t>(c.row) * eap.nClasses + c.col] =
                c.value <= -128 ? nf::EAP_ABSENT                  // a class taken out of the row
                                : static_cast<int8_t>(std::clamp(c.value, -127, 127));
    return eap;
}

std::vector<int> KlustersDoc::collisionClassHomes(const neurofileio::EapFile& eap, const std::vector<int>& clu) const
{
    namespace nf = neurofileio;
    namespace df = neurosuite::decollide_fit;
    std::vector<int> home = df::homeClusters(eap, clu);
    QSet<int> exists;
    for (const int c : clu) exists.insert(c);
    const QString tclPath = groupTclPath();
    const nf::TclRegistry tcl = tclPath.isEmpty() ? nf::TclRegistry{} : nf::readTcl(tclPath.toStdString());
    std::string base, stage; int group = 0;
    sessionAnchor(url(), base, group, stage);
    // What the .tcl on disk says.  Every entry may be preferred below, where the membership is
    // asked too; taken on its word -- for a class with no row of its own -- only an entry made
    // in THIS stage: the .tcl is the group's, and another sort's cluster 8 is not this one's.
    std::vector<int> provenance = df::statedProvenance(tcl, home.size());
    std::vector<int> stated = df::statedProvenance(tcl, home.size(), &stage);
    for (std::vector<int>* v : {&provenance, &stated})
        for (int& c : *v) if (c > 1 && !exists.contains(c)) c = -1;
    // A class made by a mark not yet saved is in no .tcl: the cluster it was made for.
    for (const PendingClass& c : pendingMarks.classes)
        if (c.col >= 0 && c.col < static_cast<int>(home.size()) && c.cluster > 1 && exists.contains(c.cluster))
            provenance[static_cast<std::size_t>(c.col)] = c.cluster;
    // The cluster a class was made from, while it still holds the class's rows -- even when a
    // larger, mixed cluster holds more of them; and for a class of the .tcl with no row of its
    // own, while that cluster exists.
    df::preferProvenance(home, eap, clu, provenance);
    for (std::size_t j = 0; j < home.size(); ++j)
        if (home[j] < 0) home[j] = stated[j];
    return home;
}

bool KlustersDoc::pendingClassesTcl(int eapColumns, const QString& cluUrl, neurofileio::TclRegistry& reg,
                                    std::string& path, QString* error) const
{
    namespace nf = neurofileio;
    auto fail = [&](const QString& why) { if (error) *error = why; return false; };
    std::string base, stage; int group = 0;
    if (!sessionAnchor(cluUrl, base, group, stage)) return fail(QStringLiteral("the session's name does not parse"));
    path = neurosuite::custody::untaggedPath(base, "tcl", group);
    reg = nf::readTcl(path);
    if (!reg.ok && QFileInfo::exists(QString::fromStdString(path)))
        return fail(QStringLiteral("%1 is not a valid .tcl registry").arg(QString::fromStdString(path)));
    // As wide as the .eap it goes with (formats/eap.md: the two are widened together), and
    // never narrower than it was.
    int columns = std::max(128, eapColumns);
    for (const PendingClass& c : pendingMarks.classes) columns = std::max(columns, c.col + 1);
    if (!reg.ok) reg = nf::initTcl(columns);
    while (static_cast<int>(reg.entries.size()) < columns) {
        nf::TclEntry t; t.col = static_cast<int>(reg.entries.size()); t.status = nf::TclStatus::Free;
        reg.entries.push_back(t);
    }
    reg.nClasses = static_cast<int>(reg.entries.size());
    for (const PendingClass& c : pendingMarks.classes)
        if (reg.entries[static_cast<std::size_t>(c.col)].status != nf::TclStatus::Free)
            return fail(QStringLiteral("class %1 of %2 was taken since the collisions were marked")
                            .arg(c.col).arg(QString::fromStdString(path)));
    const std::string today = QDate::currentDate().toString(Qt::ISODate).toStdString();
    for (const PendingClass& c : pendingMarks.classes) {
        nf::TclEntry& t = reg.entries[static_cast<std::size_t>(c.col)];
        t.status = nf::TclStatus::Active;
        t.provenanceClu = c.cluster;
        t.provenanceStage = stage;
        t.created = today;
        t.mergedInto = -1;
    }
    return true;
}

bool KlustersDoc::rebuildCollisionRows(CollisionRowsReport* report)
{
    namespace nf = neurofileio;
    namespace df = neurosuite::decollide_fit;
    CollisionRowsReport rep;
    auto finish = [&](bool ok) {
        lastCollisionReport = rep;
        ++collisionRowBuilds;
        collisionRowsFollowedFlag = false;            // every row is fitted for the times as they are
        // What was built holds for this membership; a later edit replaces the table.
        collisionRowsBuiltOn = clusteringData ? clusteringData->currentSnapshot()->spikesByCluster : nullptr;
        collisionRowsBuiltSpikes = clusteringData ? static_cast<qint64>(clusteringData->totalNbOfSpikes()) : -1;
        if (report) *report = rep;
        return ok;
    };

    // The clusters that hold a corrected row now: their caches go whatever happens next.
    QList<int> touched = collisionRowClusters;
    auto publish = [&](std::shared_ptr<const SpkOverlay> overlay, const QList<int>& clusters) {
        applyCollisionFeatures(overlay, rep);
        QList<int> all = touched;
        for (const int c : clusters) if (!all.contains(c)) all.append(c);
        collisionRowClusters = clusters;
        clusteringData->setSpkcOverlay(overlay, all);
        if (childData) {
            // The child layer reads the same .spk: the same records, its own clusters' caches.
            QList<int> kids;
            for (const dataType id : childData->clusterIds()) kids.append(static_cast<int>(id));
            childData->setSpkcOverlay(overlay, kids);
        }
    };

    if (!clusteringData) return finish(false);
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const int nSamp = clusteringData->nbSamplesPerWaveform();
    const int nChan = clusteringData->nbOfChannels();
    rep.eapPath = stageEapPath();
    if (clusteringData->supersampleFactor() != 1) {
        rep.skipped = QStringLiteral("a super-sampled waveform space is shown: collision rows are not corrected there");
        publish(nullptr, {});
        return finish(false);
    }
    const nf::EapFile eap = currentEap(rep.eapPath, nSpikes);   // the file, with the marks not yet saved
    if (!eap.ok || eap.nClasses <= 0) {
        publish(nullptr, {});
        return finish(false);                         // no .eap: nothing to correct
    }
    rep.eapFound = true;
    if (eap.nSpikes != nSpikes || nSamp < 4 || nChan < 1) {
        rep.skipped = QStringLiteral("the .eap holds %1 rows, the session %2 spikes").arg(eap.nSpikes).arg(nSpikes);
        publish(nullptr, {});
        return finish(false);
    }
    QElapsedTimer timer; timer.start();
    // How long each part takes, for the log: the next thing to make faster is the largest.
    QStringList parts;
    QElapsedTimer phase; phase.start();
    auto timed = [&](const char* what) { parts << QStringLiteral("%1 %2").arg(QLatin1String(what)).arg(phase.restart()); };

    // ── the cluster of every row, and each cluster's rows in time order ──
    const std::shared_ptr<const Data::ClusteringSnapshot> snap = clusteringData->currentSnapshot();
    std::vector<int> clu(static_cast<std::size_t>(nSpikes), 0);
    QHash<int, QVector<int>> rowsOf;
    for (const dataType id : clusteringData->clusterIds()) {
        QVector<int> rows = clusteringData->clusterSpkIndices(static_cast<int>(id));
        std::sort(rows.begin(), rows.end());
        for (const int r : rows)
            if (r >= 0 && r < nSpikes) clu[static_cast<std::size_t>(r)] = static_cast<int>(id);
        rowsOf.insert(static_cast<int>(id), rows);
    }

    // ── the times the .eap's offsets hold for, and how far each row is from them now ──
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeNow = [&](qint64 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row + 1), timeDim)); };
    if (collisionRefEap != rep.eapPath || static_cast<qint64>(collisionRefTimes.size()) != nSpikes) {
        collisionRefTimes.resize(static_cast<std::size_t>(nSpikes));
        for (qint64 i = 0; i < nSpikes; ++i) collisionRefTimes[static_cast<std::size_t>(i)] = timeNow(i);
        collisionRefEap = rep.eapPath;
    }
    auto moved = [&](qint64 row) { return timeNow(row) - collisionRefTimes[static_cast<std::size_t>(row)]; };

    timed("rows");
    // ── which cluster each class is ──
    const std::vector<int> home = collisionClassHomes(eap, clu);
    timed("classes");

    // ── the collision rows ──
    std::vector<char> isCollision(static_cast<std::size_t>(nSpikes), 0);
    std::vector<qint64> collisions;
    for (qint64 i = 0; i < nSpikes; ++i) {
        const int8_t* row = &eap.cells[static_cast<std::size_t>(i) * eap.nClasses];
        int n = 0;
        for (int j = 0; j < eap.nClasses && n < 2; ++j) if (nf::eapPresent(row[j])) ++n;
        if (n >= 2) { isCollision[static_cast<std::size_t>(i)] = 1; collisions.push_back(i); }
    }
    rep.collisionRows = static_cast<qint64>(collisions.size());

    // ── templates: per class, per stretch of its home cluster's non-collision rows ──
    const qint64 recBytes = static_cast<qint64>(nSamp) * nChan * static_cast<qint64>(sizeof(int16_t));
    const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
    QHash<int, QVector<int>> cleanRowsOf;             // class -> its home cluster's non-collision rows, ascending
    QHash<qint64, std::shared_ptr<std::vector<float>>> templateCache;   // (class, stretch) -> mean record
    std::vector<int16_t> buf(rec);
    std::mutex cacheLock;                             // the template caches, while the rows are fitted side by side
    auto cleanRows = [&](int cls) -> const QVector<int>& {
        auto it = cleanRowsOf.find(cls);
        if (it != cleanRowsOf.end()) return it.value();
        QVector<int> out;
        const int h = (cls >= 0 && cls < static_cast<int>(home.size())) ? home[static_cast<std::size_t>(cls)] : -1;
        if (h > 1)
            for (const int r : rowsOf.value(h))
                if (!isCollision[static_cast<std::size_t>(r)]) out.append(r);
        return cleanRowsOf.insert(cls, out).value();
    };
    // A template of class `cls` near `row`, from the records `read` returns (the shown space's, or the
    // raw ones that decide -- below), cached per (class, stretch) in `cache`.
    using Reader = std::function<bool(qint64 row, int16_t* out)>;
    using Cache = QHash<qint64, std::shared_ptr<std::vector<float>>>;
    // Called from several threads at once: the clean rows of every class asked for are known by
    // then (the pass before the fit), the caches are behind cacheLock, and a template two threads
    // miss together is made twice, the same -- it is the mean of the same records in the same order.
    const QVector<int> noRows;
    auto templateIn = [&](const Reader& read, Cache& cache, int cls, qint64 row) -> std::shared_ptr<std::vector<float>> {
        const auto known = cleanRowsOf.constFind(cls);
        const QVector<int>& rows = known != cleanRowsOf.constEnd() ? known.value() : noRows;
        if (rows.size() < 30) return nullptr;         // too few for a template
        const int step = kTemplateSpikes / 2;
        const int pos = static_cast<int>(std::lower_bound(rows.begin(), rows.end(), static_cast<int>(row)) - rows.begin());
        const int stretch = pos / step;
        const qint64 key = (static_cast<qint64>(cls) << 32) | static_cast<qint64>(stretch);
        {
            const std::lock_guard<std::mutex> hold(cacheLock);
            const auto it = cache.constFind(key);
            if (it != cache.constEnd()) return it.value();
        }
        std::vector<int16_t> buf(rec);                // the caller's thread's own
        int lo = std::max(0, stretch * step + step / 2 - kTemplateSpikes / 2);
        int hi = std::min(static_cast<int>(rows.size()), lo + kTemplateSpikes);
        lo = std::max(0, hi - kTemplateSpikes);
        auto t = std::make_shared<std::vector<float>>(rec, 0.0f);
        int used = 0;
        for (int k = lo; k < hi; ++k) {
            if (!read(static_cast<qint64>(rows[k]), buf.data())) continue;
            for (std::size_t q = 0; q < rec; ++q) (*t)[q] += buf[q];
            ++used;
        }
        if (used < 30) t.reset();
        else for (float& v : *t) v /= static_cast<float>(used);
        const std::lock_guard<std::mutex> hold(cacheLock);
        const auto it = cache.constFind(key);
        if (it != cache.constEnd()) return it.value();
        cache.insert(key, t);
        return t;
    };
    const Reader readShown = [&](qint64 row, int16_t* out) {
        return snap->readSpkRaw(out, recBytes, row * recBytes);
    };
    auto templateFor = [&](int cls, qint64 row) { return templateIn(readShown, templateCache, cls, row); };

    // ── the raw records decide (fiber_spkc, since fiber-kit 0.85.0) ──
    // Whether a partner is subtracted, and at what shift, is fitted once, in the standard .spk;
    // another space shown (a stderiv .spk) follows: only the amplitude is fitted there, at that
    // shift.  So a row is corrected in every space or in none.  With no standard .spk of these
    // rows the shown space decides, as before.
    int nThreads = 1;
#ifdef _OPENMP
    nThreads = std::max(1, omp_get_max_threads());
#endif
    QFile rawFile;
    std::vector<std::unique_ptr<QFile>> rawFiles;     // a cursor into the raw .spk for each thread
    Cache rawCache;
    {
        const QString shown = isBorrowedSpace() ? activeSpkPath : origSpkPath;
        const bool shownIsRaw = neurosuite::custody::parseMethodToken(klustersdoc_internal::featureMethod(shown).toStdString()).family
                                == neurosuite::custody::kDefaultMethod();
        if (!shownIsRaw) {
            for (const FeatureSpace& fs : availableFeatureSpaces()) {
                if (!fs.usable || fs.spkPath.isEmpty()) continue;
                const QString m = fs.spkMethod.isEmpty() ? klustersdoc_internal::featureMethod(fs.spkPath) : fs.spkMethod;
                if (m != QLatin1String(neurosuite::custody::kDefaultMethod())) continue;
                if (!ensureStageFile(fs.spkPath) || QFileInfo(fs.spkPath).size() != nSpikes * recBytes) continue;
                rawFile.setFileName(fs.spkPath);
                if (rawFile.open(QIODevice::ReadOnly)) { rep.decidedIn = fs.spkPath; break; }
            }
        }
        for (int k = 0; rawFile.isOpen() && k < nThreads; ++k) {
            auto f = std::make_unique<QFile>(rawFile.fileName());
            if (!f->open(QIODevice::ReadOnly)) break;
            rawFiles.push_back(std::move(f));
        }
        if (static_cast<int>(rawFiles.size()) < nThreads) nThreads = 1;      // not a cursor each: one thread, rawFile
    }
    const Reader readRaw = [&](qint64 row, int16_t* out) {
        QFile* f = &rawFile;
#ifdef _OPENMP
        if (nThreads > 1) f = rawFiles[static_cast<std::size_t>(omp_get_thread_num()) % rawFiles.size()].get();
#endif
        // reinterpret_cast: the .spk's native int16 records.
        return f->seek(row * recBytes) && f->read(reinterpret_cast<char*>(out), recBytes) == recBytes;
    };
    const bool rawDecides = rawFile.isOpen();

    // How far a class's unit has moved since the .eap was written: the median time change of
    // (up to 301 of) its rows that are not collisions.  Its template moved the other way in the
    // window, so a partner of that class is that much LATER relative to an unmoved row.
    QHash<int, qint64>& classShift = collisionClassShift;
    classShift.clear();
    auto shiftOf = [&](int cls) -> qint64 {
        auto it = classShift.find(cls);
        if (it != classShift.end()) return it.value();
        const QVector<int>& rows = cleanRows(cls);
        qint64 med = 0;
        if (!rows.isEmpty()) {
            std::vector<qint64> d;
            const int step = std::max<int>(1, static_cast<int>(rows.size()) / 301);
            for (int k = 0; k < rows.size(); k += step) d.push_back(moved(rows[k]));
            std::nth_element(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(d.size() / 2), d.end());
            med = d[d.size() / 2];
        }
        if (med != 0) ++rep.classesMoved;
        return classShift.insert(cls, med).value();
    };
    collisionFits.clear();

    // ── fit and subtract ──
    // First, in row order and on this thread, what the rows share: where each partner is looked
    // for now (the rows' and the units' moves), and the clean rows of every class a template is
    // asked of.  Then the rows are fitted side by side -- each needs only its own records and the
    // templates -- and what they give is put together afterwards, in row order again.
    struct Todo { qint64 row; int cluster; df::Member own; std::vector<df::Member> partners; };
    std::vector<Todo> todo;
    {
        df::Member own; std::vector<df::Member> partners;
        for (const qint64 i : collisions) {
            const int c = clu[static_cast<std::size_t>(i)];
            if (!df::splitRow(eap, i, c, home, own, partners)) continue;
            // Where to look for each partner NOW: the row moved, and so may the partner's unit have.
            const qint64 rowMoved = moved(i);
            if (rowMoved != 0) ++rep.rowsMoved;
            for (df::Member& p : partners)
                p.offset = static_cast<int>(std::clamp<qint64>(p.offset - rowMoved + shiftOf(p.classId), -127, 127));
            cleanRows(own.classId);
            todo.push_back(Todo{i, c, own, partners});
        }
    }
    timed("search offsets");
    struct Done {
        bool notFittedInRaw = false, noOwnTemplate = false;
        int partnersWithoutTemplate = 0, partnersFitted = 0, refusedHere = 0, partnersSubtracted = 0, offsetsDiffer = 0;
        int deltas[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
        std::vector<CollisionFit> fits;
        std::shared_ptr<const QByteArray> record;      // the corrected record; null when nothing was subtracted
    };
    std::vector<Done> done(todo.size());
    const long long nTodo = static_cast<long long>(todo.size());
#ifdef _OPENMP
#pragma omp parallel num_threads(nThreads)
#endif
    {
        std::vector<float> w(rec), wr(rec);
        std::vector<int16_t> rowBuf(rec), rawBuf(rec);
        std::vector<df::Fit> fits, rawFits;
#ifdef _OPENMP
#pragma omp for schedule(dynamic, 64)
#endif
        for (long long q = 0; q < nTodo; ++q) {
            const Todo& t = todo[static_cast<std::size_t>(q)];
            Done& d = done[static_cast<std::size_t>(q)];
            const qint64 i = t.row;
            const df::Member& own = t.own;
            const std::vector<df::Member>& partners = t.partners;
            if (rawDecides) {                                         // the raw records' fit of this row
                if (!readRaw(i, rawBuf.data())) { d.notFittedInRaw = true; continue; }
                std::map<int, std::vector<float>> rawT;
                if (const auto tp = templateIn(readRaw, rawCache, own.classId, i)) rawT.emplace(own.classId, *tp);
                else { d.notFittedInRaw = true; continue; }
                for (const df::Member& p : partners)
                    if (const auto tp = templateIn(readRaw, rawCache, p.classId, i)) rawT.emplace(p.classId, *tp);
                for (std::size_t k = 0; k < rec; ++k) wr[k] = static_cast<float>(rawBuf[k]);
                df::correctRow(wr, nSamp, nChan, own, partners, rawT, rawFits);
            }
            if (!snap->readSpkRaw(rowBuf.data(), recBytes, i * recBytes)) continue;
            for (std::size_t k = 0; k < rec; ++k) w[k] = static_cast<float>(rowBuf[k]);
            std::map<int, std::vector<float>> templates;
            if (const auto tp = templateFor(own.classId, i)) templates.emplace(own.classId, *tp);
            else { d.noOwnTemplate = true; continue; }             // nothing is subtracted without it (correctRow)
            for (const df::Member& p : partners) {
                const auto tp = templateFor(p.classId, i);
                if (tp) templates.emplace(p.classId, *tp);
                else ++d.partnersWithoutTemplate;
            }
            const int subtracted = df::correctRow(w, nSamp, nChan, own, partners, templates, fits, {},
                                                  rawDecides ? &rawFits : nullptr);
            for (std::size_t k = 0; k < fits.size(); ++k) {
                if (templates.count(partners[k].classId)) ++d.partnersFitted;
                if (rawDecides && rawFits[k].accepted && templates.count(partners[k].classId) && !fits[k].accepted)
                    ++d.refusedHere;
                if (fits[k].accepted) {
                    ++d.partnersSubtracted;
                    if (fits[k].tau != partners[k].offset) ++d.offsetsDiffer;
                    const int delta = fits[k].tau - partners[k].offset;
                    if (delta >= -4 && delta <= 4) ++d.deltas[delta + 4];
                    CollisionFit f{i, partners[k].classId, fits[k].tau};
                    f.shift = fits[k].shift; f.amp = fits[k].amp; f.cluster = t.cluster;
                    f.partnerCluster = partners[k].classId >= 0 && partners[k].classId < static_cast<int>(home.size())
                                           ? home[static_cast<std::size_t>(partners[k].classId)] : -1;
                    f.partner = templateFor(partners[k].classId, i);         // the cached one it was fitted with
                    d.fits.push_back(std::move(f));
                }
            }
            if (subtracted == 0) continue;
            df::toInt16(w, rowBuf.data());
            // reinterpret_cast: the int16 record as the bytes the overlay serves.
            d.record = std::make_shared<const QByteArray>(reinterpret_cast<const char*>(rowBuf.data()), static_cast<int>(recBytes));
        }
    }
    timed("fit");
    auto overlay = std::make_shared<SpkOverlay>();
    QList<int> clusters;
    QSet<int> seen;
    for (std::size_t q = 0; q < todo.size(); ++q) {
        const Done& d = done[q];
        rep.notFittedInRaw += d.notFittedInRaw ? 1 : 0;
        rep.rowsWithoutOwnTemplate += d.noOwnTemplate ? 1 : 0;
        rep.partnersWithoutTemplate += d.partnersWithoutTemplate;
        rep.partnersFitted += d.partnersFitted;
        rep.refusedHere += d.refusedHere;
        rep.partnersSubtracted += d.partnersSubtracted;
        rep.offsetsDiffer += d.offsetsDiffer;
        for (int k = 0; k < 9; ++k) rep.offsetDeltas[k] += d.deltas[k];
        for (CollisionFit f : d.fits) { f.time = timeNow(todo[q].row); collisionFits.push_back(std::move(f)); }
        if (!d.record) continue;
        overlay->records.insert(todo[q].row * recBytes, d.record);
        ++rep.corrected;
        if (!seen.contains(todo[q].cluster)) { seen.insert(todo[q].cluster); clusters.append(todo[q].cluster); }
    }
    timed("put together");
    publish(overlay, clusters);
    timed("features and caches");
    rep.milliseconds = timer.elapsed();
    qInfo().noquote() << "[collision rows]" << QFileInfo(rep.eapPath).fileName() << ":" << rep.collisionRows
                      << "rows with two or more classes," << rep.corrected << "corrected ("
                      << rep.partnersSubtracted << "of" << rep.partnersFitted << "partners subtracted,"
                      << rep.partnersWithoutTemplate << "without a template;" << rep.rowsWithoutOwnTemplate
                      << "rows left as they are, their own unit having none),"
                      << rep.offsetsDiffer << "fitted offsets differ from where the search started;"
                      << rep.rowsMoved << "rows and" << rep.classesMoved << "partner units moved since the .eap was written;"
                      << (rep.decidedIn.isEmpty() ? QStringLiteral("decided in the shown space;")
                          : QStringLiteral("decided in %1 (%2 rows it did not fit, %3 partners with no positive "
                                           "amplitude here);").arg(QFileInfo(rep.decidedIn).fileName())
                                .arg(rep.notFittedInRaw).arg(rep.refusedHere))
                      << rep.milliseconds << "ms (" + parts.join(QStringLiteral(", ")) + ")";
    return finish(true);
}

void KlustersDoc::collisionRowsMoved()
{
    const bool follow = configuration().getFollowCollisionRows() || configuration().getFitCollisionRowsOnDemand();
    if (follow && configuration().getCorrectCollisionRows() && followCollisionRows() >= 0)
        return;
    markCollisionRowsOutdated();                     // on demand too: rows that could not be followed are fitted
}

qint64 KlustersDoc::followCollisionRows()
{
    namespace df = neurosuite::decollide_fit;
    if (!clusteringData || !lastCollisionReport.eapFound || collisionRowsOutdated()) return -1;
    if (clusteringData->supersampleFactor() != 1) return -1;
    const std::shared_ptr<const Data::ClusteringSnapshot> snap = clusteringData->currentSnapshot();
    if (!snap->spkcOverlay) return collisionFits.empty() ? 0 : -1;    // not served now (another .spk is read): rebuild
    const int nSamp = clusteringData->nbSamplesPerWaveform(), nChan = clusteringData->nbOfChannels();
    const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
    const qint64 recBytes = static_cast<qint64>(rec * sizeof(int16_t));
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeNow = [&](qint64 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row + 1), timeDim)); };
    QElapsedTimer timer; timer.start();

    // The fits are in row order, a row's together.
    std::shared_ptr<SpkOverlay> overlay;                 // a copy, made at the first row that moved
    QList<int> clusters;
    QSet<int> seen;
    std::vector<int16_t> buf(rec);
    std::vector<float> w(rec), q;
    qint64 followed = 0;
    std::vector<qint64> movedRows;
    for (std::size_t a = 0; a < collisionFits.size();) {
        std::size_t b = a;
        while (b < collisionFits.size() && collisionFits[b].row == collisionFits[a].row) ++b;
        const qint64 row = collisionFits[a].row;
        const qint64 moved = timeNow(row) - collisionFits[a].time;
        if (moved == 0) { a = b; continue; }
        if (moved < -nSamp || moved > nSamp || !snap->readSpkRaw(buf.data(), recBytes, row * recBytes)) return -1;
        for (std::size_t i = 0; i < rec; ++i) w[i] = static_cast<float>(buf[i]);
        for (std::size_t k = a; k < b; ++k) {
            CollisionFit& f = collisionFits[k];
            if (!f.partner || f.partner->size() != rec) return -1;
            f.shift -= static_cast<double>(moved);           // the partner did not move: it lies that much earlier in the window
            f.tau = static_cast<int>(std::lround(f.shift));
            f.time += moved;
            df::shifted(f.partner->data(), nSamp, nChan, f.shift, q);
            const float amp = static_cast<float>(f.amp);
            for (std::size_t i = 0; i < rec; ++i) w[i] -= amp * q[i];
        }
        df::toInt16(w, buf.data());
        if (!overlay) overlay = std::make_shared<SpkOverlay>(*snap->spkcOverlay);
        // reinterpret_cast: the int16 record as the bytes the overlay serves.
        overlay->records.insert(row * recBytes, std::make_shared<const QByteArray>(reinterpret_cast<const char*>(buf.data()),
                                                                                   static_cast<int>(recBytes)));
        ++followed;
        movedRows.push_back(row);
        const int c = collisionFits[a].cluster;
        if (!seen.contains(c)) { seen.insert(c); clusters.append(c); }
        a = b;
    }
    if (followed == 0) return 0;
    if (snap->spikesByCluster != collisionRowsBuiltOn) {
        // On demand, the clustering has been edited since the fit: a row may be in another cluster
        // now than the one it was fitted in, and that one is the cluster whose views show it.
        std::sort(movedRows.begin(), movedRows.end());
        for (const dataType id : clusteringData->clusterIds()) {
            if (seen.contains(static_cast<int>(id))) continue;
            for (const int r : clusteringData->clusterSpkIndices(static_cast<int>(id)))
                if (std::binary_search(movedRows.begin(), movedRows.end(), static_cast<qint64>(r))) {
                    seen.insert(static_cast<int>(id)); clusters.append(static_cast<int>(id));
                    break;
                }
        }
    }
    CollisionRowsReport rep = lastCollisionReport;
    applyCollisionFeatures(overlay, rep);
    clusteringData->setSpkcOverlay(overlay, clusters);
    if (childData) childData->setSpkcOverlay(overlay, childrenOf(clusters));
    collisionRowsFollowedFlag = true;
    collisionRowsFollowedCount += followed;
    for (const int c : clusters) forceClusterRefresh(c);
    qInfo().noquote() << "[collision rows]" << followed << "moved rows corrected again with their fitted partner, in"
                      << clusters.size() << "cluster(s); none fitted"
                      << (collisionFitOnDemand() ? "(fitted on demand: Clusters > Fit Collision Rows Now);" : "(the next Save fits them all);")
                      << timer.elapsed() << "ms";
    return followed;
}

void KlustersDoc::carryEapToSavedName()
{
    const QString from = eapBeforeSaveAs;
    eapBeforeSaveAs.clear();
    if (from.isEmpty() || !QFileInfo::exists(from)) return;
    if (stageEapPath() == from) return;                // the new name reads the same file
    std::string base, stage; int group = 0;
    if (!sessionAnchor(url(), base, group, stage)) return;
    std::string own = neurosuite::custody::untaggedPath(base, "eap", group);
    if (!stage.empty()) own += "." + stage;
    const QString target = QString::fromStdString(own);
    if (target == from) return;
    // Beside the target first, then swapped in: a reader never sees half a table.
    const QString tmp = target + QStringLiteral(".saveas.tmp");
    QFile::remove(tmp);
    if (!QFile::copy(from, tmp)
        || !neurosuite::core::replaceFile(tmp.toLocal8Bit().constData(), target.toLocal8Bit().constData())) {
        QFile::remove(tmp);
        qWarning().noquote() << "[collision rows] could not copy" << QFileInfo(from).fileName()
                             << "to" << QFileInfo(target).fileName();
        return;
    }
    qInfo().noquote() << "[collision rows]" << QFileInfo(from).fileName() << "copied to" << QFileInfo(target).fileName();
    if (collisionRefEap == from) collisionRefEap = target;   // the same table, the same times
}

void KlustersDoc::resetCollisionRows()
{
    collisionFeatureRows.clear();
    collisionRefTimes.clear();
    collisionRefEap.clear();
    collisionClassShift.clear();
    collisionFits.clear();
    pendingMarks.clear();
    forgetEapRows();
    collisionsOnlyOn = false;                        // the flags are indexed by that document's rows
    collisionsOnlyCount = 0;
    if (clusteringData && clusteringData->shownRows()) clusteringData->setShownRows(nullptr);
    if (childData && childData->shownRows()) childData->setShownRows(nullptr);
    residuals.clear();
    residualsOn = false;
    residualsRead = false;
    ++residualsEpoch;
    fetrEpochs.clear();
    collisionRowsBuiltOn.reset();
    lastCollisionReport = CollisionRowsReport();
}

void KlustersDoc::applyCollisionFeatures(const std::shared_ptr<const SpkOverlay>& overlay, CollisionRowsReport& rep)
{
    if (!clusteringData) return;
    const QString method = activeFeatureMethod();
    QHash<qint64, CollisionFeatureRow>& held = collisionFeatureRows[method];
    const int nSamp = clusteringData->nbSamplesPerWaveform(), nChan = clusteringData->nbOfChannels();
    const int nFeat = clusteringData->nbOfDimensionsTotal() - 1;          // every column but the time
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const qint64 recBytes = static_cast<qint64>(nSamp) * nChan * static_cast<qint64>(sizeof(int16_t));

    auto readRow = [&](qint64 row) {
        QVector<dataType> v(nFeat);
        for (int d = 0; d < nFeat; ++d) v[d] = clusteringData->featureValue(static_cast<dataType>(row + 1), d + 1);
        return v;
    };
    QList<int> clusters;
    auto writeRow = [&](qint64 row, const QVector<dataType>& v) {
        const QList<dataType> values(v.begin(), v.end());
        clusteringData->updateFeatureRow(static_cast<dataType>(row + 1), values);
        if (childData) childData->updateFeatureRow(static_cast<dataType>(row + 1), values);
    };

    // The basis of the shown space; without one no feature row is projected (the ones held are put back).
    neurosuite::core::PcaBasis pca;
    bool usable = false;
    if (overlay && !overlay->records.isEmpty()) {
        const QString pcaPath = klustersdoc_internal::resolveFeature(documentDirectory() + QLatin1Char('/') + documentBaseName(),
                                               QStringLiteral("pca"), currentElectrodeGroupID(), method);
        if (!QFileInfo::exists(pcaPath) || !neurosuite::core::loadPca(pcaPath.toStdString(), pca) || !pca.valid())
            rep.featuresSkipped = QStringLiteral("no PCA basis for the shown space");
        else if (pca.nCh > nChan || pca.recShift < 0 || pca.recShift + pca.data2use > nSamp || pca.nCh * pca.nComp > nFeat)
            rep.featuresSkipped = QStringLiteral("the PCA basis does not fit the shown records");
        else
            usable = true;
    }

    // Rows whose features someone else has rewritten since (a realign, a nudge, a reject): what
    // they hold now is their new uncorrected value.
    for (auto it = held.begin(); it != held.end(); ++it) {
        if (it.key() < 0 || it.key() >= nSpikes) continue;
        const QVector<dataType> now = readRow(it.key());
        if (now != it.value().written) it.value().original = now;
    }
    // Rows no longer corrected: their own features back.
    std::vector<qint64> gone;
    for (auto it = held.constBegin(); it != held.constEnd(); ++it)
        if (!usable || !overlay->records.contains(it.key() * recBytes)) gone.push_back(it.key());
    QSet<qint64> touchedRows;
    for (const qint64 row : gone) {
        if (row >= 0 && row < nSpikes && static_cast<int>(held[row].original.size()) == nFeat) {
            writeRow(row, held[row].original);
            touchedRows.insert(row);
            ++rep.featuresRestored;
        }
        held.remove(row);
    }
    // Corrected rows: the projection of the corrected record; the other feature columns as they are.
    // The projections are made side by side (they need the record and the basis alone); a row whose
    // projection is the one written last time is left as it is -- after an edit that is nearly all
    // of them, and neither its feature row nor its cluster's extrema are touched.
    if (usable) {
        const int nPca = pca.nCh * pca.nComp;
        struct Row { qint64 row; const int16_t* rec; };
        std::vector<Row> rows;
        rows.reserve(static_cast<std::size_t>(overlay->records.size()));
        for (auto it = overlay->records.constBegin(); it != overlay->records.constEnd(); ++it) {
            if (it.key() % recBytes != 0 || static_cast<qint64>(it.value()->size()) != recBytes) continue;
            const qint64 row = it.key() / recBytes;
            if (row < 0 || row >= nSpikes) continue;
            // reinterpret_cast: the overlay's bytes are the int16 record.
            rows.push_back(Row{row, reinterpret_cast<const int16_t*>(it.value()->constData())});
        }
        std::sort(rows.begin(), rows.end(), [](const Row& x, const Row& y) { return x.row < y.row; });
        std::vector<int64_t> coefs(rows.size() * static_cast<std::size_t>(nPca));
        const long long nRows = static_cast<long long>(rows.size());
#ifdef _OPENMP
#pragma omp parallel for schedule(static)
#endif
        for (long long k = 0; k < nRows; ++k) {
            const int16_t* rec = rows[static_cast<std::size_t>(k)].rec;
            klusters::projectSpikeOntoPca(pca, [&](int ch, int j) {
                return static_cast<double>(rec[static_cast<std::size_t>(pca.recShift + j) * nChan + ch]);
            }, &coefs[static_cast<std::size_t>(k) * nPca]);
        }
        for (std::size_t k = 0; k < rows.size(); ++k) {
            const qint64 row = rows[k].row;
            const int64_t* coef = &coefs[k * static_cast<std::size_t>(nPca)];
            CollisionFeatureRow& h = held[row];
            if (h.original.isEmpty()) h.original = readRow(row);
            QVector<dataType> v = h.original;
            for (int q = 0; q < nPca; ++q) v[q] = static_cast<dataType>(coef[q]);
            ++rep.featuresProjected;
            if (v == h.written && readRow(row) == v) continue;      // what the row holds already
            h.written = v;
            writeRow(row, v);
            touchedRows.insert(row);
        }
    }
    if (touchedRows.isEmpty()) return;
    // The clusters those rows are in: their extrema, and the views that draw them.
    QHash<qint64, int> clusterOfRow;
    for (const dataType id : clusteringData->clusterIds())
        for (const int r : clusteringData->clusterSpkIndices(static_cast<int>(id)))
            if (touchedRows.contains(r)) clusterOfRow.insert(r, static_cast<int>(id));
    for (auto it = clusterOfRow.constBegin(); it != clusterOfRow.constEnd(); ++it)
        if (!clusters.contains(it.value())) clusters.append(it.value());
    refeaturizeRealignedClusters(clusters);
    for (const int c : clusters) notifyClusterFeaturesReprojected(c);
}

bool KlustersDoc::collisionTableToSave(const QString& cluUrl, bool marksOnly, CollisionSave& out, QString* error) const
{
    namespace nf = neurofileio;
    out = CollisionSave();
    auto fail = [&](const QString& why) { if (error) *error = why; return false; };
    if (!clusteringData || collisionRefEap.isEmpty()) return true;      // no table read: nothing to hold
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const bool marks = !pendingMarks.empty();
    if (marksOnly && !marks) return true;
    nf::EapFile eap = currentEap(collisionRefEap, nSpikes);   // the file, with the marks not yet saved
    if (!eap.ok || eap.nSpikes != nSpikes) return fail(QStringLiteral("%1 no longer fits the session").arg(collisionRefEap));
    int n = 0;
    for (const CollisionFit& f : collisionFits) {
        if (marksOnly) break;                        // the fits are of a rebuild the preference has since turned off
        if (f.row < 0 || f.row >= nSpikes || f.classId < 0 || f.classId >= eap.nClasses) continue;
        int8_t& cell = eap.cells[static_cast<std::size_t>(f.row) * eap.nClasses + f.classId];
        const int8_t v = static_cast<int8_t>(std::clamp(f.tau, -127, 127));
        if (nf::eapPresent(cell) && cell != v) { cell = v; ++n; }
    }
    // The stage's own file: a stage that read the base .eap gets its own, as the template
    // classes do (TemplateClassStore::save).  Of the clustering being saved (Save As: the new name).
    std::string base, stage; int group = 0;
    if (!sessionAnchor(cluUrl, base, group, stage)) return fail(QStringLiteral("the session's name does not parse"));
    std::string target = neurosuite::custody::untaggedPath(base, "eap", group);
    if (!stage.empty()) target += "." + stage;
    // A partner no fit placed still has its offset for the OLD times: bring it to the times being
    // saved, the way a rebuild looks for it -- less the row's move, plus its unit's.
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeNow = [&](qint64 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row + 1), timeDim)); };
    std::vector<char> fitted(static_cast<std::size_t>(nSpikes), 0);
    for (const CollisionFit& f : collisionFits) if (f.row >= 0 && f.row < nSpikes) fitted[static_cast<std::size_t>(f.row)] = 1;
    if (!marksOnly && static_cast<qint64>(collisionRefTimes.size()) == nSpikes) {
        for (qint64 i = 0; i < nSpikes; ++i) {
            if (fitted[static_cast<std::size_t>(i)]) continue;
            const qint64 moved = timeNow(i) - collisionRefTimes[static_cast<std::size_t>(i)];
            int8_t* row = &eap.cells[static_cast<std::size_t>(i) * eap.nClasses];
            int present = 0, own = -1;
            for (int j = 0; j < eap.nClasses; ++j)
                if (nf::eapPresent(row[j])) {
                    ++present;
                    if (own < 0 || std::abs(row[j]) < std::abs(row[own])) own = j;   // the class nearest the row's own time
                }
            if (present < 2) continue;                       // a row with one class: its own, at its own time
            for (int j = 0; j < eap.nClasses; ++j) {
                if (j == own || !nf::eapPresent(row[j])) continue;
                const qint64 delta = collisionClassShift.value(j, 0) - moved;
                if (delta == 0) continue;
                row[j] = static_cast<int8_t>(std::clamp<qint64>(row[j] + delta, -127, 127));
                ++n;
            }
        }
    }
    // The offsets on disk hold for the times as they are -- unless only the marks are written:
    // those were stored for the times the file already holds for.
    if (!marksOnly) {
        out.refTimes.resize(static_cast<std::size_t>(nSpikes));
        for (qint64 i = 0; i < nSpikes; ++i) out.refTimes[static_cast<std::size_t>(i)] = timeNow(i);
    }
    out.eapTarget = target;
    // Nothing differs from the file: it is left alone (a stage reading the base .eap does not get
    // a copy for nothing), and the times it holds for stay the ones it was read at.
    if (n == 0 && !marks) { out.refTimes.clear(); return true; }
    // The classes the marks made go to the .tcl in the same commit: a table naming a class the
    // registry does not hold is never on disk.
    if (marks && !pendingMarks.classes.empty()
        && !pendingClassesTcl(eap.nClasses, cluUrl, out.tcl, out.tclTarget, error))
        return false;
    out.writeTcl = marks && !pendingMarks.classes.empty();
    out.eap = std::move(eap);
    out.write = true;
    out.marks = marks;
    out.marksOnly = marksOnly;
    out.changed = n;
    out.markedRows = static_cast<qint64>(pendingMarks.rows.size());
    out.markedCells = static_cast<qint64>(pendingMarks.cells.size());
    return true;
}

void KlustersDoc::applySavedCollisionTable(const CollisionSave& saved)
{
    if (!saved.write) return;
    forgetEapRows();                                  // the table on disk is another now
    const QString target = QString::fromStdString(saved.eapTarget);
    if (saved.changed > 0)
        qInfo().noquote() << "[collision rows]" << saved.changed << "fitted offsets written to" << QFileInfo(target).fileName();
    if (saved.marks) {
        qInfo().noquote() << "[collision rows] membership changes written to" << QFileInfo(target).fileName()
                          << "(" << saved.markedRows << "rows marked," << saved.markedCells << "cells in all )";
        pendingMarks.clear();
    }
    if (!saved.marksOnly && static_cast<qint64>(saved.refTimes.size()) == static_cast<qint64>(clusteringData ? clusteringData->totalNbOfSpikes() : 0))
        collisionRefTimes = saved.refTimes;
    collisionRefEap = target;
}

void KlustersDoc::refreshCollisionRows()
{
    if (!clusteringData) return;
    QList<int> before = collisionRowClusters;
    if (configuration().getCorrectCollisionRows()) {
        rebuildCollisionRows();
    } else if (!collisionRowClusters.isEmpty() || clusteringData->spkcIsStale()
               || clusteringData->spkcActiveRecordCount() > 0) {
        const QList<int> held = collisionRowClusters;
        collisionRowClusters.clear();
        lastCollisionReport = CollisionRowsReport();
        applyCollisionFeatures(nullptr, lastCollisionReport);
        clusteringData->setSpkcOverlay(nullptr, held);
        if (childData) {
            QList<int> kids;
            for (const dataType id : childData->clusterIds()) kids.append(static_cast<int>(id));
            childData->setSpkcOverlay(nullptr, kids);
        }
    }
    for (const int c : collisionRowClusters) if (!before.contains(c)) before.append(c);
    QElapsedTimer views; views.start();
    for (const int c : before) forceClusterRefresh(c);
    if (views.elapsed() > 50)
        qInfo().noquote() << "[collision rows] views of" << before.size() << "clusters refreshed in" << views.elapsed() << "ms";
    // The residuals are of the partners just fitted: while they are shown, they follow.
    if (residualsOn) { rebuildResiduals(); pushResiduals(); }
}

bool KlustersDoc::collisionRowsOutdated() const
{
    if (!clusteringData || !lastCollisionReport.eapFound || !configuration().getCorrectCollisionRows()) return false;
    if (!configuration().getFitCollisionRowsOnDemand())
        return clusteringData->currentSnapshot()->spikesByCluster != collisionRowsBuiltOn;
    // On demand an edit of the clustering does not outdate the rows.  What does: rows that could not
    // be followed (markCollisionRowsOutdated()), and rows added to the session -- the fits are by row.
    return !collisionRowsBuiltOn || static_cast<qint64>(clusteringData->totalNbOfSpikes()) != collisionRowsBuiltSpikes;
}

bool KlustersDoc::collisionFitOnDemand() const
{
    return clusteringData && lastCollisionReport.eapFound && configuration().getCorrectCollisionRows()
        && configuration().getFitCollisionRowsOnDemand();
}

bool KlustersDoc::collisionFitDrawable() const
{
    if (!clusteringData || supersampleFactor() != 1) return false;
    const QString m = activeFeatureMethod();
    return m == QLatin1String("standard") || (m.startsWith(QLatin1String("standard_")) && !m.contains(QLatin1String("_D")));
}

// ── the stage's .eap reduced to rows, classes and offsets: what the displays read ──
std::shared_ptr<const KlustersDoc::EapRows> KlustersDoc::eapRows() const
{
    namespace nf = neurofileio;
    if (eapRowsCache) return eapRowsCache;
    auto t = std::make_shared<EapRows>();
    if (clusteringData) {
        const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
        const nf::EapFile eap = currentEap(stageEapPath(), nSpikes);
        if (eap.ok && eap.nSpikes == nSpikes && eap.nClasses > 0) {
            t->single.assign(static_cast<std::size_t>(nSpikes), -1);
            for (qint64 i = 0; i < nSpikes; ++i) {
                const int8_t* row = &eap.cells[static_cast<std::size_t>(i) * eap.nClasses];
                int n = 0, only = -1;
                for (int j = 0; j < eap.nClasses; ++j) if (nf::eapPresent(row[j])) { ++n; only = j; }
                if (n == 1) t->single[static_cast<std::size_t>(i)] = only;
                if (n < 2) continue;
                t->rows.push_back(static_cast<qint32>(i));
                t->first.push_back(static_cast<qint32>(t->cls.size()));
                for (int j = 0; j < eap.nClasses; ++j)
                    if (nf::eapPresent(row[j])) { t->cls.push_back(j); t->off.push_back(static_cast<qint8>(row[j])); }
            }
            t->first.push_back(static_cast<qint32>(t->cls.size()));
        }
    }
    eapRowsCache = t;
    return eapRowsCache;
}

void KlustersDoc::forgetEapRows()
{
    eapRowsCache.reset();
    eapHomeFor.reset();
    ++eapRowsGeneration;
}

void KlustersDoc::eapHomes(const EapRows& t, const std::vector<int>*& home, const std::vector<int>*& clu) const
{
    const std::shared_ptr<const void> now = clusteringData->currentSnapshot()->spikesByCluster;
    if (eapHomeFor != now || eapCluCache.size() != t.single.size()) {
        const std::size_t n = t.single.size();
        eapCluCache.assign(n, 0);
        for (const dataType id : clusteringData->clusterIds())
            for (const int r : clusteringData->clusterSpkIndices(static_cast<int>(id)))
                if (r >= 0 && static_cast<std::size_t>(r) < n) eapCluCache[static_cast<std::size_t>(r)] = static_cast<int>(id);
        int nClasses = 0;
        for (const qint32 c : t.single) nClasses = std::max(nClasses, c + 1);
        for (const qint32 c : t.cls) nClasses = std::max(nClasses, c + 1);
        std::vector<std::map<int, qint64>> votes(static_cast<std::size_t>(nClasses));
        for (std::size_t i = 0; i < n; ++i)
            if (t.single[i] >= 0 && eapCluCache[i] > 1) ++votes[static_cast<std::size_t>(t.single[i])][eapCluCache[i]];
        eapHomeCache.assign(static_cast<std::size_t>(nClasses), -1);
        for (std::size_t j = 0; j < votes.size(); ++j) {
            qint64 most = 0;
            for (const auto& kv : votes[j]) if (kv.second > most) { most = kv.second; eapHomeCache[j] = kv.first; }
        }
        eapHomeFor = now;
    }
    home = &eapHomeCache; clu = &eapCluCache;
}

int KlustersDoc::eapOwnOf(const EapRows& t, std::size_t k, int cluster, const std::vector<int>& home) const
{
    const int lo = t.first[k], hi = t.first[k + 1];
    int pick = -1;
    for (int q = lo; q < hi; ++q)
        if (cluster > 1 && static_cast<std::size_t>(t.cls[q]) < home.size() && home[static_cast<std::size_t>(t.cls[q])] == cluster
            && (pick < 0 || std::abs(t.off[q]) < std::abs(t.off[pick]))) pick = q;
    if (pick < 0) {
        pick = lo;
        for (int q = lo + 1; q < hi; ++q) if (std::abs(t.off[q]) < std::abs(t.off[pick])) pick = q;
    }
    return pick;
}

std::vector<KlustersDoc::CollisionPartnerMark> KlustersDoc::collisionPartnersBetween(qint64 start, qint64 end, bool withFit) const
{
    // From the collision table itself, so that a partner shows whether or not its row was fitted
    // (Correct collision rows off, or fitted on demand and not yet); a fitted row adds where the
    // fit put the partner, and what it took out.
    std::vector<CollisionPartnerMark> out;
    if (!clusteringData) return out;
    const std::shared_ptr<const EapRows> t = eapRows();
    if (t->rows.empty()) return out;
    const std::vector<int>* home = nullptr; const std::vector<int>* clu = nullptr;
    eapHomes(*t, home, clu);
    if (eapFitIndexBuild != collisionRowBuilds) {
        eapFitIndex.clear();
        for (int i = 0; i < static_cast<int>(collisionFits.size()); ++i)
            eapFitIndex.insert((static_cast<qint64>(collisionFits[static_cast<std::size_t>(i)].row) << 20) | collisionFits[static_cast<std::size_t>(i)].classId, i);
        eapFitIndexBuild = collisionRowBuilds;
    }
    const int nSamp = clusteringData->nbSamplesPerWaveform(), nChan = clusteringData->nbOfChannels();
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    const bool fit = withFit && collisionFitDrawable();
    auto timeOf = [&](qint32 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row) + 1, timeDim)); };
    // Rows are in time order but for the few samples a realign moves one: a margin covers both
    // that and the offset of a partner (an int8).
    const qint64 margin = 400;
    std::size_t k = static_cast<std::size_t>(std::lower_bound(t->rows.begin(), t->rows.end(), start - margin,
                        [&](qint32 row, qint64 v) { return timeOf(row) < v; }) - t->rows.begin());
    std::vector<float> moved;
    for (; k < t->rows.size(); ++k) {
        const qint32 row = t->rows[k];
        const qint64 rt = timeOf(row);
        if (rt > end + margin) break;
        const int cluster = static_cast<std::size_t>(row) < clu->size() ? (*clu)[static_cast<std::size_t>(row)] : 0;
        const int own = eapOwnOf(*t, k, cluster, *home);
        for (int q = t->first[k]; q < t->first[k + 1]; ++q) {
            if (q == own) continue;
            const int cls = t->cls[q];
            const auto fi = eapFitIndex.constFind((static_cast<qint64>(row) << 20) | cls);
            const CollisionFit* f = fi != eapFitIndex.constEnd() ? &collisionFits[static_cast<std::size_t>(fi.value())] : nullptr;
            CollisionPartnerMark m;
            m.time = f ? f->time + f->tau : rt + t->off[q];
            if (m.time < start || m.time > end) continue;
            m.rowTime = f ? f->time : rt; m.rowCluster = cluster; m.fitted = f != nullptr;
            m.partnerCluster = f ? f->partnerCluster : (static_cast<std::size_t>(cls) < home->size() ? (*home)[static_cast<std::size_t>(cls)] : -1);
            if (f && fit && f->partner && f->partner->size() == static_cast<std::size_t>(nSamp) * nChan) {
                neurosuite::decollide_fit::shifted(f->partner->data(), nSamp, nChan, f->shift, moved);
                const float a = static_cast<float>(f->amp);
                m.part.resize(moved.size());
                for (std::size_t i = 0; i < moved.size(); ++i) m.part[i] = a * moved[i];
                m.nSamp = nSamp; m.nChan = nChan; m.peak = clusteringData->peakSampleIndex() - 1;
            }
            out.push_back(std::move(m));
        }
    }
    std::sort(out.begin(), out.end(), [](const CollisionPartnerMark& a, const CollisionPartnerMark& b) { return a.time < b.time; });
    return out;
}

qint64 KlustersDoc::nextCollisionTime(qint64 from, bool forward, const QList<int>& clusters) const
{
    if (!clusteringData) return -1;
    const std::shared_ptr<const EapRows> t = eapRows();
    if (t->rows.empty()) return -1;
    const std::vector<int>* home = nullptr; const std::vector<int>* clu = nullptr;
    eapHomes(*t, home, clu);
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    auto timeOf = [&](qint32 row) { return static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(row) + 1, timeDim)); };
    auto wanted = [&](std::size_t k) {
        if (clusters.isEmpty()) return true;
        const qint32 row = t->rows[k];
        if (static_cast<std::size_t>(row) < clu->size() && clusters.contains((*clu)[static_cast<std::size_t>(row)])) return true;
        for (int q = t->first[k]; q < t->first[k + 1]; ++q)
            if (static_cast<std::size_t>(t->cls[q]) < home->size() && clusters.contains((*home)[static_cast<std::size_t>(t->cls[q])])) return true;
        return false;
    };
    const std::size_t n = t->rows.size();
    // The first row at or after `from` in row order; rows a realign put a few samples out of
    // order are caught by starting a little before (after) it.
    std::size_t at = static_cast<std::size_t>(std::lower_bound(t->rows.begin(), t->rows.end(), from,
                         [&](qint32 row, qint64 v) { return timeOf(row) < v; }) - t->rows.begin());
    if (forward) {
        for (std::size_t k = at >= 8 ? at - 8 : 0; k < n; ++k)
            if (timeOf(t->rows[k]) > from && wanted(k)) return timeOf(t->rows[k]);
    } else {
        for (std::size_t k = std::min(n, at + 8); k-- > 0; )
            if (timeOf(t->rows[k]) < from && wanted(k)) return timeOf(t->rows[k]);
    }
    return -1;
}

bool KlustersDoc::collisionRowsBehindTimes() const
{
    if (!clusteringData || collisionFits.empty()) return false;
    const qint64 nSpikes = static_cast<qint64>(clusteringData->totalNbOfSpikes());
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    for (const CollisionFit& f : collisionFits) {
        if (f.row < 0 || f.row >= nSpikes) return true;
        if (static_cast<qint64>(clusteringData->featureValue(static_cast<dataType>(f.row + 1), timeDim)) != f.time) return true;
    }
    return false;
}

bool KlustersDoc::collisionRowsDeferred() const
{
    if (!collisionFitOnDemand()) return false;
    return collisionRowsFollowedFlag || clusteringData->currentSnapshot()->spikesByCluster != collisionRowsBuiltOn;
}

qint64 KlustersDoc::collisionRowsActive() const
{
    return clusteringData ? clusteringData->spkcActiveRecordCount() : 0;
}

bool KlustersDoc::collisionRowsStale() const
{
    return clusteringData && clusteringData->spkcIsStale();
}

bool KlustersDoc::writeSpkc(const QString& path, QString* error) const
{
    namespace nf = neurofileio;
    auto fail = [&](const QString& why) { if (error) *error = why; return false; };
    if (!clusteringData) return fail(QStringLiteral("no session"));
    const std::shared_ptr<const Data::ClusteringSnapshot> snap = clusteringData->currentSnapshot();
    const int nSamp = clusteringData->nbSamplesPerWaveform(), nChan = clusteringData->nbOfChannels();
    const qint64 recBytes = static_cast<qint64>(nSamp) * nChan * static_cast<qint64>(sizeof(int16_t));
    nf::SpkcFile f;
    f.nSpikes = static_cast<int64_t>(clusteringData->totalNbOfSpikes());
    f.nSamples = nSamp; f.nChannels = nChan;
    f.group = currentElectrodeGroupID().toInt();
    if (snap->spkcOverlay) {
        std::vector<qint64> offsets;
        offsets.reserve(static_cast<std::size_t>(snap->spkcOverlay->records.size()));
        for (auto it = snap->spkcOverlay->records.constBegin(); it != snap->spkcOverlay->records.constEnd(); ++it)
            if (static_cast<qint64>(it.value()->size()) == recBytes && it.key() % recBytes == 0) offsets.push_back(it.key());
        std::sort(offsets.begin(), offsets.end());
        const std::size_t rec = static_cast<std::size_t>(nSamp) * nChan;
        f.rows.reserve(offsets.size());
        f.waveforms.resize(offsets.size() * rec);
        for (std::size_t k = 0; k < offsets.size(); ++k) {
            f.rows.push_back(offsets[k] / recBytes);
            std::memcpy(&f.waveforms[k * rec], snap->spkcOverlay->records.value(offsets[k])->constData(),
                        static_cast<std::size_t>(recBytes));
        }
    }
    if (!nf::writeSpkc(path.toStdString(), f)) return fail(QStringLiteral("could not write %1").arg(path));
    return true;
}

bool KlustersDoc::spikeRecord(qint64 row, std::vector<int16_t>& served, std::vector<int16_t>& raw) const
{
    if (!clusteringData || row < 0 || row >= static_cast<qint64>(clusteringData->totalNbOfSpikes())) return false;
    const std::shared_ptr<const Data::ClusteringSnapshot> snap = clusteringData->currentSnapshot();
    const std::size_t rec = static_cast<std::size_t>(clusteringData->nbSamplesPerWaveform()) * clusteringData->nbOfChannels();
    const qint64 recBytes = static_cast<qint64>(rec * sizeof(int16_t));
    served.resize(rec); raw.resize(rec);
    return snap->readSpk(served.data(), recBytes, row * recBytes) && snap->readSpkRaw(raw.data(), recBytes, row * recBytes);
}

QVector<double> KlustersDoc::spikeFeatures(qint64 row) const
{
    QVector<double> v;
    if (!clusteringData || row < 0 || row >= static_cast<qint64>(clusteringData->totalNbOfSpikes())) return v;
    const int nFeat = clusteringData->nbOfDimensionsTotal() - 1;
    for (int d = 0; d < nFeat; ++d)
        v.append(static_cast<double>(clusteringData->featureValue(static_cast<dataType>(row + 1), d + 1)));
    return v;
}

QString KlustersDoc::spkcPathFor(const QString& method) const
{
    std::string base, stage; int group = 0;
    if (!sessionAnchor(url(), base, group, stage)) return QString();
    return QString::fromStdString(neurosuite::custody::stagePath(base, "spkc", method.toStdString(), group, stage));
}
