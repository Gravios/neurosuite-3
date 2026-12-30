#include "klusters.h"
#include "compute/mergeshape.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <neurosuite/core/custody.hpp>
#include <neurosuite/core/fileio64.hpp>
#include <functional>
#include <limits>
#include <memory>
#include <QThread>
#include "threadhandoff.h"
/***************************************************************************
                          data.cpp  -  description
                             -------------------
    begin                : Wed Sep 17 2003
    copyright            : (C) 2003 by Lynn Hazan
    email                : lynn.hazan@myrealbox.com
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/
//Application include files
#include "data.h"
#include "waveformquality.h"
#include "reservedclusters.h"
#include "clusterlabel.h"
#include "spkmemory.h"
#include <neurosuite/core/waveformiou.hpp>
#include "binfile.h"
#include "minmaxthread.h"
#include "waveformview.h"
#include "klustersyamlreader.h"

//C include files
//#define _LARGEFILE_SOURCE already defined in /usr/include/features.h
#define _FILE_OFFSET_BITS 64
#include <cstring>

//Qt include files
#include <QTextStream>
#include <QStringList>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QRegularExpression>

#include <QList>
#include <QDebug>

// (no KDE includes; Qt6-only build)


#include <iomanip> // Required for formated I/O.


#include <neurosuite/core/neurofileio.h>
#include <queue>

extern int nbUndo;

Data::Data()
    :nbSpikes(0),
      traceViewVariablesAvailable(false),
      undoRedoInProcess(false),
      clusterZeroJustModified(false)
{

    minMaxThread = minMaxCalculator();
    spikesByCluster = std::make_shared<SortableTable>();
    clusterInfoMap = std::make_shared<ClusterInfoMap>();
    spkReaderInstance = std::make_shared<SpkReader>();
    //Publish the (empty) epoch 1 so currentSnapshot() is never null.
    publishSnapshot();
}

void Data::installSpkReader(const QString& path, bool inMemory){
    auto reader = std::make_shared<SpkReader>();
    reader->setPath(path);
    //The eager open binds the reader to the inode behind the path NOW, so
    //snapshots that pin it keep this file version across later renames.
    reader->prime();
    //While SpkMemoryCache holds this file version, reads come from memory.
    //The reader only watches those bytes (weakly): once the cache moves to a
    //newer version, an older reader -- kept alive by an undo snapshot, say --
    //falls back to its descriptor instead of pinning a whole stale copy.
    if (inMemory)
        if (std::shared_ptr<const QByteArray> bytes = SpkMemoryCache::instance().get(path))
            reader->setMemory(bytes);
    //Under the mutex: the save thread installs readers (commit, re-extract)
    //while the GUI thread publishes snapshots that read this member.
    QMutexLocker lk(&mutex);
    spkReaderInstance = std::move(reader);
}

void Data::setSpkFileName(const QString& path){
    spkFileName = path;
    installSpkReader(path);
    //The layer reads a different FILE now: that is an epoch change even
    //though the membership is unchanged.
    publishSnapshot();
}

bool Data::replaceFeatureSpace(const QString& fetPath, const QString& spkPath,
                               QString& errorInformation){
    const neurofileio::FetBinaryFile fet = neurofileio::readFetBinary(fetPath.toStdString());
    return replaceFeatureSpace(fet, fetPath, spkPath, errorInformation);
}

std::shared_ptr<neurofileio::FetBinaryFile> Data::featureTableCopy() const{
    auto fet = std::make_shared<neurofileio::FetBinaryFile>();
    fet->nFeatures = nbDimensions;
    fet->nSpikes   = static_cast<int64_t>(nbSpikes);
    const int64_t total = static_cast<int64_t>(nbSpikes) * nbDimensions;
    fet->values.resize(static_cast<size_t>(total));
    for(int64_t i = 0; i < total; ++i)
        fet->values[static_cast<size_t>(i)] = static_cast<int64_t>(features[static_cast<size_t>(i)]);
    fet->ok = true;
    return fet;
}

bool Data::replaceFeatureSpace(const neurofileio::FetBinaryFile& fet, const QString& fetPath,
                               const QString& spkPath, QString& errorInformation){
    //Let a running extrema recompute finish: it reads the feature table.
    if(minMaxThread) minMaxThread->wait();

    if(!fet.ok || fet.nFeatures < 2 || fet.nFeatures > 65536){
        errorInformation = QObject::tr("Invalid, missing, or unreadable feature file: %1").arg(fetPath);
        return false;
    }
    if(fet.nSpikes != static_cast<int64_t>(nbSpikes)){
        errorInformation = QObject::tr("Spike count mismatch: %1 has %2 spikes, the open .clu has %3.")
                           .arg(fetPath).arg(fet.nSpikes).arg(nbSpikes);
        return false;
    }
    const qint64 sampleSize = isTwoBytesRecording ? 2 : 4;
    // A super-sampled space (.spk token _U<factor>) holds factor x nSamples per waveform.
    const int newFactor = std::max(1, neurosuite::custody::supersampleOf(
                                          neurosuite::custody::methodOfLive(spkPath.toStdString())));
    const int base = baseNbSamplesInWaveform > 0 ? baseNbSamplesInWaveform : nbSamplesInWaveform;
    const qint64 expectedSpk = static_cast<qint64>(nbSpikes) * nbChannels
                             * (static_cast<qint64>(base) * newFactor) * sampleSize;
    const qint64 spkSize = QFileInfo(spkPath).size();
    if(spkSize != expectedSpk){
        errorInformation = QObject::tr("Waveform file %1 does not match this group: %2 bytes, "
                                       "expected %3 (%4 spikes x %5 channels x %6 samples%7).")
                           .arg(spkPath).arg(spkSize).arg(expectedSpk).arg(nbSpikes)
                           .arg(nbChannels).arg(base * newFactor)
                           .arg(newFactor > 1 ? QObject::tr(", super-sampled x%1").arg(newFactor) : QString());
        return false;
    }
    applyWaveformSpaceGeometry(spkPath);

    //Validated: from here on the layer changes.  Clear the cluster-0 flag, as
    //restartDimensionExtrema does: a stale value (e.g. left by an empty
    //createNewCluster) would make the rescan below return early and keep
    //extrema sized for the OLD dimension count.  Only now, so a refused
    //switch leaves the flag as it was.
    clusterZeroJustModified = false;

    //Spike times are method-independent (one shared .res), and only the .clu
    //space's .fet follows a realign/nudge.  Keep the times the session already
    //holds — the in-memory time column tracks the pending .res — rather than
    //the incoming file's, which may predate this session's nudges.
    std::vector<dataType> times(static_cast<size_t>(nbSpikes));
    for(long s = 1; s <= nbSpikes; ++s)
        times[static_cast<size_t>(s - 1)] = features(s, nbDimensions);

    nbDimensions = fet.nFeatures;
    features.setSize(nbSpikes, nbDimensions);
    const int64_t total = static_cast<int64_t>(nbSpikes) * nbDimensions;
    for(int64_t i = 0; i < total; ++i)
        features[static_cast<size_t>(i)] = static_cast<dataType>(fet.values[static_cast<size_t>(i)]);
    for(long s = 1; s <= nbSpikes; ++s)
        features(s, nbDimensions) = times[static_cast<size_t>(s - 1)];

    //The extrema bookkeeping is sized per dimension and only (re)sized when
    //empty: clear it so the rescan below starts from the new dimension count.
    rowsGivingMinimum.clear();
    rowsGivingMaximum.clear();

    //Overlay records and cluster templates were computed from the old .spk.
    clearSpkOverlay();
    invalidateAllClusterTemplates();
    setSpkFileName(spkPath);            //fresh reader + republish: no cache carries over

    minMaxDimensionCalculation(QList<int>());
    return true;
}

void Data::reopenSpkReader(){
    installSpkReader(spkFileName);
    publishSnapshot();
}

bool Data::waveformEntryStatus(int clusterId, bool sampleMode, qint64& epoch, int& spikes, int& mean) const{
    const std::shared_ptr<const ClusteringSnapshot> snap = currentSnapshot();
    epoch = static_cast<qint64>(snap->epoch);
    QMutexLocker lk(&snap->waveforms->m);
    if(!snap->waveforms->status.contains(clusterId)) return false;
    const WaveformStatus st = snap->waveforms->status.value(clusterId);
    spikes = static_cast<int>(sampleMode ? st.sampleStatus() : st.timeFrameStatus());
    mean   = static_cast<int>(sampleMode ? st.sampleMeanStatus() : st.timeFrameMeanStatus());
    return true;
}

void Data::publishSnapshot(){
    auto snap      = std::make_shared<ClusteringSnapshot>();
    auto store     = std::make_shared<WaveformCacheStore>();
    auto corrStore = std::make_shared<CorrelationCacheStore>();

    //Carry the previous epoch's waveform and correlogram entries whose
    //backing is unchanged (epoch-snapshot steps 3b and 4).  Two guards: the
    //READER — a fresh reader means the FILE changed (pending-copy redirect,
    //re-extract), so every cached waveform is suspect; and the MEMBERSHIP —
    //per cluster, the spike rows must be identical on both sides of the edit
    //(compared by content, so a renumber that repacks positions still
    //carries the clusters whose spike sets are untouched).  A correlogram
    //pair carries when BOTH its clusters pass.  This one equality test
    //replaces the old caches' whole invalidation vocabulary: the
    //delete-or-flag walks in the edit committers, the clusterModified flag,
    //the CorrelationsInProcess process counts, the re-keying at renumber.
    //What it cannot see is a writer that changes the DATA behind an
    //unchanged membership — waveform bytes (the realign nudge), spike
    //timestamps (the realign) — which is what dropWaveformEntry() and
    //dropCorrelationEntries() are for.
    //
    //In-flight entries stay behind: their owner is still filling the
    //object, in the epoch it captured.  Waveform waiters are never carried:
    //they belong to computations running in the previous epoch, whose owners
    //complete them there.
    std::shared_ptr<const ClusteringSnapshot> prev;
    std::shared_ptr<SpkReader> currentReader;
    {
        QMutexLocker lk(&mutex);
        prev = snapshot;
        currentReader = spkReaderInstance;
    }
    if(prev && prev->spk == currentReader){
        //Fast path: the tables themselves are unchanged (a republish after a
        //metadata-only change), so every settled entry carries.
        //RULE: no committer may mutate a published table in place — both
        //compare paths would then read new-against-new for the touched
        //clusters and wrongly carry their entries.  moveSpikeSubset was the
        //last such committer; step 6a moved its placeholder into a local
        //iteration copy and deleted its dead post-publish cleanup, so every
        //published table is immutable from publication on.
        const bool sameTables = (prev->spikesByCluster == spikesByCluster) &&
                                (prev->clusterInfoMap  == clusterInfoMap);
        //Memoized per-cluster verdict, shared by both carry loops (the new
        //epoch's positions come from the tables about to publish — const,
        //non-detaching reads, see Data::nbOfSpikes).
        QHash<int,bool> verdicts;
        auto clusterUnchanged = [&](int cid) -> bool {
            if(sameTables) return true;
            const auto seen = verdicts.constFind(cid);
            if(seen != verdicts.constEnd()) return seen.value();
            bool same = false;
            SortableTable oldPositions;
            if(prev->spikePositions(cid, oldPositions) &&
               clusterInfoMap->contains(static_cast<dataType>(cid))){
                ClusterInfo info = clusterInfoMap->value(static_cast<dataType>(cid));
                SortableTable newPositions;
                spikesByCluster->subset(newPositions,1,info.firstSpikePosition(),
                                        info.firstSpikePosition() + info.nbSpikes() - 1);
                const dataType n = oldPositions.nbOfColumns();
                if(newPositions.nbOfColumns() == n){
                    same = true;
                    for(dataType i = 1; i <= n; ++i)
                        if(oldPositions(1,i) != newPositions(1,i)){ same = false; break; }
                }
            }
            verdicts.insert(cid, same);
            return same;
        };

        if(prev->waveforms){
            WaveformCacheStore& prevStore = *prev->waveforms;
            QMutexLocker prevLk(&prevStore.m);
            for(auto it = prevStore.status.constBegin(); it != prevStore.status.constEnd(); ++it){
                const int cid = it.key();
                if(it.value().isInProcess()) continue;
                if(!clusterUnchanged(cid)) continue;
                store->status.insert(cid, it.value());
                store->byCluster.insert(cid, prevStore.byCluster.value(cid));
            }
        }

        if(prev->correlations){
            CorrelationCacheStore& prevCorr = *prev->correlations;
            QMutexLocker prevLk(&prevCorr.m);
            for(auto it = prevCorr.byPair.constBegin(); it != prevCorr.byPair.constEnd(); ++it){
                const Pair& p = it.key();
                if(!clusterUnchanged(p.first) || !clusterUnchanged(p.second)) continue;
                //Carry the pair's settled parameter entries; one still in
                //flight stays with its owner's epoch.
                QHash<QString, std::shared_ptr<Correlation>> carried;
                for(auto pit = it.value().constBegin(); pit != it.value().constEnd(); ++pit)
                    if(pit.value() && pit.value()->getStatus() != IN_PROCESS)
                        carried.insert(pit.key(), pit.value());
                if(!carried.isEmpty()) corrStore->byPair.insert(p, carried);
            }
        }
    }
    snap->waveforms    = store;
    snap->correlations = corrStore;

    QMutexLocker lk(&mutex);
    snap->epoch = ++snapshotEpochCounter;
    snap->spikesByCluster = spikesByCluster;
    snap->clusterInfoMap  = clusterInfoMap;
    snap->spk             = spkReaderInstance;
    snap->spkOverlay      = spkOverlayLive;
    snap->spkcOverlay     = spkcForSnapshot();
    snapshot = std::move(snap);
}

void Data::applySpkOverlayBatch(const QHash<qint64, std::shared_ptr<const QByteArray>>& batch,
                                bool revertible){
    if(batch.isEmpty()) return;
    auto next = std::make_shared<SpkOverlay>();
    {
        QMutexLocker lk(&mutex);
        if(spkOverlayLive) next->records = spkOverlayLive->records;   // shallow: shared records
        if(revertible)
            spkOverlayHistory.append(spkOverlayLive);                 // null marks the empty state
    }
    for(auto it = batch.constBegin(); it != batch.constEnd(); ++it)
        next->records.insert(it.key(), it.value());
    {
        QMutexLocker lk(&mutex);
        spkOverlayLive = std::move(next);
    }
    publishSnapshot();
}

void Data::revertLastSpkOverlayBatch(){
    {
        QMutexLocker lk(&mutex);
        if(spkOverlayHistory.isEmpty()) return;
        spkOverlayLive = spkOverlayHistory.takeLast();
    }
    publishSnapshot();
}

void Data::clearSpkOverlay(){
    {
        QMutexLocker lk(&mutex);
        if(!spkOverlayLive && spkOverlayHistory.isEmpty()) return;
        spkOverlayLive.reset();
        spkOverlayHistory.clear();
    }
    publishSnapshot();
}

void Data::setSpkcOverlay(std::shared_ptr<const SpkOverlay> overlay, const QList<int>& clusters){
    {
        QMutexLocker lk(&mutex);
        spkcLive = (overlay && !overlay->records.isEmpty()) ? std::move(overlay) : nullptr;
        spkcReader = spkReaderInstance;
    }
    publishSnapshot();
    for(const int id : clusters) invalidateWaveformCache(id);
}

void Data::setResidualRecords(std::shared_ptr<const SpkOverlay> overlay){
    {
        QMutexLocker lk(&mutex);
        residualShown = (overlay && !overlay->records.isEmpty()) ? std::move(overlay) : nullptr;
    }
    // The tables hold records read under the previous setting: every cluster's is dropped.
    for(const dataType id : clusterIds()) dropWaveformEntry(static_cast<int>(id));
}

std::shared_ptr<const SpkOverlay> Data::residualRecords() const{
    QMutexLocker lk(&mutex);
    return residualShown;
}

void Data::setShownRows(std::shared_ptr<const std::vector<char>> rows){
    {
        QMutexLocker lk(&mutex);
        shownRowFlags = std::move(rows);
    }
    // The tables hold the spikes chosen under the previous setting: every cluster's is dropped.
    for(const dataType id : clusterIds()) dropWaveformEntry(static_cast<int>(id));
}

std::shared_ptr<const std::vector<char>> Data::shownRows() const{
    QMutexLocker lk(&mutex);
    return shownRowFlags;
}

void Data::keepShownRows(SortableTable& positions) const{
    const std::shared_ptr<const std::vector<char>> shown = shownRows();
    if(!shown) return;
    const dataType n = positions.nbOfColumns();
    std::vector<dataType> kept;
    kept.reserve(static_cast<std::size_t>(n));
    for(dataType i = 1; i <= n; ++i){
        const dataType row = positions(1,i);
        const std::size_t r0 = static_cast<std::size_t>(row) - 1;
        if(row >= 1 && r0 < shown->size() && (*shown)[r0]) kept.push_back(row);
    }
    if(static_cast<dataType>(kept.size()) == n) return;
    SortableTable out;
    out.setSize(static_cast<dataType>(kept.size()),false);
    for(std::size_t i = 0; i < kept.size(); ++i) out(1,static_cast<dataType>(i) + 1) = kept[i];
    positions = out;
}

namespace {
/**With the residual display on, a row that has a residual record is shown as it: @p dst (one
 * record already read at @p offset) is overwritten.*/
inline void serveResidual(const SpkOverlay* residual, void* dst, qint64 bytes, qint64 offset){
    if(!residual) return;
    const auto it = residual->records.constFind(offset);
    if(it != residual->records.constEnd() && static_cast<qint64>((*it)->size()) == bytes)
        memcpy(dst, (*it)->constData(), static_cast<size_t>(bytes));
}
}

qint64 Data::spkcActiveRecordCount() const{
    QMutexLocker lk(&mutex);
    const std::shared_ptr<const SpkOverlay> o = spkcForSnapshot();
    return o ? static_cast<qint64>(o->records.size()) : 0;
}

bool Data::spkcIsStale() const{
    QMutexLocker lk(&mutex);
    return spkcLive && spkcReader != spkReaderInstance;
}

void Data::publishSnapshotAdopting(const std::shared_ptr<const ClusteringSnapshot>& source){
    //Adopt the popped epoch's caches wholesale when its byte context is
    //still the live one: its stores describe exactly the tables being
    //re-adopted, so the undo restores its cached waveforms and correlograms
    //instantly — including everything the carry-forward's per-cluster
    //equality would have recomputed only because an id changed and changed
    //back.  Sharing a store between the popped epoch and the new one is
    //sound for the same reason: identical tables over identical bytes.  A
    //byte context that moved since that epoch (a realign/nudge batch, a
    //pending reseed or re-extract redirect) makes its waveform bytes and
    //correlogram timestamps suspect, so it falls back to the ordinary
    //publish and its carry-forward from the CURRENT epoch.
    bool adoptable = false;
    if(source){
        QMutexLocker lk(&mutex);
        adoptable = (source->spk == spkReaderInstance) &&
                    (source->spkOverlay == spkOverlayLive) &&
                    (source->spkcOverlay == spkcForSnapshot());
    }
    if(!adoptable){
        publishSnapshot();
        return;
    }
    auto snap = std::make_shared<ClusteringSnapshot>();
    snap->waveforms    = source->waveforms;
    snap->correlations = source->correlations;
    QMutexLocker lk(&mutex);
    snap->epoch = ++snapshotEpochCounter;
    snap->spikesByCluster = spikesByCluster;
    snap->clusterInfoMap  = clusterInfoMap;
    snap->spk             = spkReaderInstance;
    snap->spkOverlay      = spkOverlayLive;
    snap->spkcOverlay     = spkcForSnapshot();
    snapshot = std::move(snap);
}

std::shared_ptr<const Data::ClusteringSnapshot> Data::currentSnapshot() const{
    QMutexLocker lk(&mutex);
    return snapshot;
}

QSet<int> Data::changedClustersBetween(const std::shared_ptr<const Data::ClusteringSnapshot>& from,
                                       const std::shared_ptr<const Data::ClusteringSnapshot>& to,
                                       QHash<int,int>* renamedFromTo){
    QSet<int> changed;
    if(renamedFromTo) renamedFromTo->clear();
    if(!to) return changed;
    if(!from){
        for(dataType id : to->clusterIds()) changed.insert(static_cast<int>(id));
        return changed;
    }
    //Fast path: the very same tables — nothing changed, nothing renamed.
    if(from->spikesByCluster == to->spikesByCluster &&
       from->clusterInfoMap  == to->clusterInfoMap)
        return changed;

    auto sameRows = [](SortableTable& a, SortableTable& b) -> bool {
        const dataType n = a.nbOfColumns();
        if(b.nbOfColumns() != n) return false;
        for(dataType i = 1; i <= n; ++i)
            if(a(1,i) != b(1,i)) return false;
        return true;
    };

    //Pass 1: id-stable clusters — the overwhelmingly common case.
    QList<int> unmatchedTo;
    QSet<int>  matchedFrom;
    for(dataType idT : to->clusterIds()){
        const int id = static_cast<int>(idT);
        SortableTable rowsTo;
        to->spikePositions(id, rowsTo);
        SortableTable rowsFrom;
        if(from->spikePositions(id, rowsFrom) && sameRows(rowsFrom, rowsTo)){
            matchedFrom.insert(id);
            continue;
        }
        unmatchedTo.append(id);
    }
    if(unmatchedTo.isEmpty()) return changed;

    //Pass 2: content matching for moved ids — a renumber (or its undo/redo)
    //relabels clusters without touching their rows.  Hash the row content of
    //every from-side cluster no to-side id claimed, then probe with an exact
    //compare: the hash only narrows the candidates, equality decides.
    auto rowHash = [](SortableTable& rows) -> quint64 {
        const dataType n = rows.nbOfColumns();
        quint64 h = 1469598103934665603ull;                       // FNV-1a
        auto mix = [&h](quint64 v){ h ^= v; h *= 1099511628211ull; };
        mix(static_cast<quint64>(n));
        for(dataType i = 1; i <= n; ++i) mix(static_cast<quint64>(rows(1,i)));
        return h;
    };
    QMultiHash<quint64,int> fromByContent;
    for(dataType idF : from->clusterIds()){
        const int id = static_cast<int>(idF);
        if(matchedFrom.contains(id)) continue;
        SortableTable rowsFrom;
        if(from->spikePositions(id, rowsFrom))
            fromByContent.insert(rowHash(rowsFrom), id);
    }
    QSet<int> claimedFrom;
    for(int id : unmatchedTo){
        SortableTable rowsTo;
        to->spikePositions(id, rowsTo);
        bool renamed = false;
        const quint64 h = rowHash(rowsTo);
        for(auto it = fromByContent.constFind(h);
            it != fromByContent.constEnd() && it.key() == h; ++it){
            const int fromId = it.value();
            if(claimedFrom.contains(fromId)) continue;
            SortableTable rowsFrom;
            if(from->spikePositions(fromId, rowsFrom) && sameRows(rowsFrom, rowsTo)){
                if(renamedFromTo) renamedFromTo->insert(fromId, id);
                claimedFrom.insert(fromId);
                renamed = true;
                break;
            }
        }
        if(!renamed) changed.insert(id);
    }
    return changed;
}

Data::~Data(){
    //If the minMaxThread has not finish, wait until it is done
    minMaxThread->wait();
    delete minMaxThread;

    //The tables and maps are shared_ptr-owned (with the snapshots and the
    //undo/redo histories); clearing the references releases whatever nothing
    //else still holds.
    spikesByCluster.reset();
    clusterInfoMap.reset();

    undoSnapshots.clear();
    redoSnapshots.clear();

    //The waveform and correlogram stores die with their snapshots (their
    //objects are shared_ptr-held); parked waiters die with their tickets,
    //and their views are gone too, so the unposted completions are moot.
}

MinMaxThread* Data::minMaxCalculator(){
    return new MinMaxThread(*this);
}


bool Data::configure(QFile& parFile,int electrodeGroupID,QString& errorInformation){

    // Helper lambda to load fields from any reader that exposes the
    // KlustersYamlReader-compatible API (both KlustersYamlReader and SessionYamlReader).
    auto loadFromReader = [&](auto& reader) -> bool {
        nbBits = reader.getResolution();
        samplingRate = reader.getSamplingRate();
        QList<int> channels = reader.getNbChannelsByGroup(electrodeGroupID);

        QList<int>::iterator it;
        for(it = channels.begin(); it != channels.end(); ++it) currentChannels.append(*it);
        nbChannels = currentChannels.size();
        nbSamplesInWaveform = reader.getNbSamples(electrodeGroupID);
        peakPositionInWaveform = reader.getPeakSampleIndex(electrodeGroupID);
        nbFeaturesbyChannel = reader.getNbFeatures(electrodeGroupID);
        totalNbChannels = reader.getNbChannels();

        voltageRange = reader.getVoltageRange();
        amplification = reader.getAmplification();
        initialOffset = reader.getOffset();
        if(voltageRange != 0 && amplification != 0 && totalNbChannels != 0)
            traceViewVariablesAvailable = true;

        reader.getClusterUserInformation(electrodeGroupID, clusterUserInformationMap);
        reader.closeFile();
        return true;
    };

    const QString filePath = parFile.fileName();
    const bool isYaml = filePath.endsWith(QLatin1String(".yaml"), Qt::CaseInsensitive)
                     || filePath.endsWith(QLatin1String(".yml"),  Qt::CaseInsensitive);

    bool parsed = false;
    if (isYaml) {
        KlustersYamlReader reader;
        if (reader.parseFile(filePath))
            parsed = loadFromReader(reader);
    } else {
        // Legacy XML parameter files (.xml) are not supported in neurosuite-3.
        // Convert to YAML using the migration tool or open the .yaml file directly.
        errorInformation = QObject::tr(
            "Legacy XML parameter files are not supported. "
            "Please use the YAML parameter file (.yaml) instead.");
        return false;
    }

    if (!parsed) {
        errorInformation = QObject::tr("The parameter file could not be parsed.");
        return false;
    }

    // Validate that required fields were present
    if(nbBits == 0){
        errorInformation = QObject::tr("In the parameter file, the number of bits is missing.");
        return false;
    }
    if(samplingRate == 0){
        errorInformation = QObject::tr("In the parameter file, the sampling rate is missing.");
        return false;
    }
    if(currentChannels.isEmpty()){
        errorInformation = QObject::tr("There is no channels defined for this electrode group.");
        return false;
    }
    if(nbChannels == 0){
        errorInformation = QObject::tr("In the parameter file, the number of channels could not be determined.");
        return false;
    }
    if(nbSamplesInWaveform == 0){
        errorInformation = QObject::tr("In the parameter file, the number of samples per waveform is missing.");
        return false;
    }
    if(peakPositionInWaveform == 0){
        errorInformation = QObject::tr("In the parameter file, the position of the waveform peak is missing.");
        return false;
    }
    if(nbFeaturesbyChannel == 0){
        errorInformation = QObject::tr("In the parameter file, the number of features per channel is missing.");
        return false;
    }

    // Sampling rate is in Hz; sampling interval used in Klusters is in microseconds.
    samplingInterval = 1000000.0 / samplingRate;

    // The group's own geometry; a super-sampled .spk (token _U<factor>) scales it.
    baseNbSamplesInWaveform = nbSamplesInWaveform;
    basePeakPositionInWaveform = peakPositionInWaveform;
    applyWaveformSpaceGeometry(spkFileName);
    return true;
}

void Data::applyWaveformSpaceGeometry(const QString& spkPath){
    if(baseNbSamplesInWaveform <= 0){            // configure() not run yet (legacy .par path)
        baseNbSamplesInWaveform = nbSamplesInWaveform;
        basePeakPositionInWaveform = peakPositionInWaveform;
    }
    int factor = 1;
    if(!spkPath.isEmpty()){
        // The live .spk is the session's .pending working copy: the token is the
        // file's it stands for (methodOfLive), never "" for the suffix.
        const std::string token = neurosuite::custody::methodOfLive(spkPath.toStdString());
        factor = neurosuite::custody::supersampleOf(token);
    }
    if(factor < 1) factor = 1;
    supersampleFactorInUse = factor;
    nbSamplesInWaveform = baseNbSamplesInWaveform * factor;
    // 1-based: the peak's 0-based index scales, so tick (peak - 1) * factor is the peak
    peakPositionInWaveform = (basePeakPositionInWaveform - 1) * factor + 1;
}

bool Data::configure(QFile& parXFile,QFile& parFile,QString& errorInformation){
    QTextStream parX(&parXFile);
    QTextStream par(&parFile);
    QList <QStringList> parXData;
    QList <QStringList> parData;

    int lineCounter = 0;
    QString line;
    for(line = parX.readLine(); !line.isNull();line = parX.readLine()){
        parXData.append(line.split(" ",Qt::SkipEmptyParts));
        lineCounter ++;
    }
    //The parX file must contain exactly 9 lines; fewer or more indicates a corrupt/unsupported format.
    if(lineCounter != 9){
        errorInformation = QObject::tr("In the general parameter file (base.par), the number of lines should be 9.");
        return false;
    }

    //get the parameters
    totalNbChannels = parXData[0][0].toInt();

    nbChannels = parXData[0][1].toInt();
    for (int i=0; i<nbChannels;++i){
        channelIds.append(parXData[1][i].toInt());
    }
    nbRefactorySample = parXData[2][0].toInt();
    RMSIntWindowLength = parXData[2][1].toInt();
    firingRate = parXData[3][0].toFloat();
    nbSamplesInWaveform = parXData[4][0].toInt();
    peakPositionInWaveform = parXData[4][1].toInt();
    windowLengthToRealign = parXData[5][0].toInt();
    peakPositionToRealign = parXData[5][1].toInt();
    nbSampleBeforePeak = parXData[6][0].toInt();
    nbSampleAfterPeak = parXData[6][1].toInt();
    nbFeaturesbyChannel = parXData[7][0].toInt();
    nbSamplesByPCA = parXData[7][1].toInt();
    HighPassFilterFreq = parXData[8][0].toFloat();

    lineCounter = 0;
    for(line = par.readLine(); !line.isNull();line = par.readLine()){
        parData.append(line.split(" ",Qt::SkipEmptyParts));
        lineCounter ++;
    }

    //The par file must contain at least 3 lines, otherwise there is a problem
    if(lineCounter < 3){
        errorInformation = QObject::tr("In the specific parameter file (base.par.n), there are less than 3 lines.");
        return false;
    }

    nbBits = parData[0][1].toInt();
    samplingInterval = (parData[1][0].toDouble());
    nbTotalElectrodes = parData[2][0].toInt();

    return true;
}

bool Data::loadClusters(QFile& clusterFile, long spkFileLength, QString& errorInformation)
{
    // Determine nbSpikes from the .spk file length
    int sampleSize;
    switch (nbBits) {
    case 12: case 14: case 16: sampleSize = 2; isTwoBytesRecording = true;  break;
    case 32:                   sampleSize = 4; isTwoBytesRecording = false; break;
    default:
        errorInformation = QObject::tr("The number of bits is not supported.");
        return false;
    }
    nbSpikes = spkFileLength /
               (static_cast<long>(nbChannels) * static_cast<long>(nbSamplesInWaveform) * static_cast<long>(sampleSize));

    // Binary .clu format (shared neurofileio::readCluBinary):
    //   int32_t  nClusters
    //   nSpikes x int32_t  cluster ids in timestamp order
    const QString path = clusterFile.fileName();
    clusterFile.close();

    const neurofileio::CluFile clu =
        neurofileio::readCluBinary(path.toStdString(), nbSpikes);
    if (!clu.ok) {
        // nInFile >= 0 means the file was readable but holds a different number of ids than the .spk
        // implies -- i.e. a .clu from another run / group / variant.  Say so rather than "cannot read".
        errorInformation = (clu.nInFile >= 0 && clu.nInFile != nbSpikes)
            ? QObject::tr(
                  "Cluster file does not match this electrode group: it holds %1 entries but the "
                  "spike file implies %2.  This .clu belongs to a different run, group or variant:\n%3")
                  .arg(clu.nInFile).arg(nbSpikes).arg(path)
            : QObject::tr(
                  "Cannot open or fully read cluster file (expected %1 entries): %2")
                  .arg(nbSpikes).arg(path);
        return false;
    }
    if (clu.nClusters < 0 || clu.nClusters > 65536) {
        errorInformation = QObject::tr(
            "Invalid or missing .clu header (nClusters=%1) in: %2")
            .arg(clu.nClusters).arg(path);
        return false;
    }

    spikesByCluster->setSize(nbSpikes);

    for (long k = 0; k < nbSpikes; ++k)
        (*spikesByCluster)(2, k + 1) =
            static_cast<dataType>(clu.ids[static_cast<size_t>(k)]);

    return true;
}


bool Data::loadFeatures(QFile& featureFile, QString& errorInformation)
{
    // Binary .fet format (shared neurofileio::readFetBinary):
    //   int32_t  nDimensions
    //   nSpikes x nDimensions x int64_t  (row-major, last column = timestamp)
    const QString path = featureFile.fileName();
    featureFile.close();

    const neurofileio::FetBinaryFile fet =
        neurofileio::readFetBinary(path.toStdString());
    if (!fet.ok || fet.nFeatures <= 0 || fet.nFeatures > 65536) {
        errorInformation = QObject::tr(
            "Invalid, missing, or unreadable feature file: %1").arg(path);
        return false;
    }
    nbDimensions = fet.nFeatures;

    if (fet.nSpikes != static_cast<int64_t>(nbSpikes)) {
        errorInformation = QObject::tr(
            "Spike count mismatch: .fet has %1 spikes, expected %2")
            .arg(fet.nSpikes).arg(nbSpikes);
        return false;
    }

    features.setSize(nbSpikes, nbDimensions);

    // Stage through int64_t -> dataType, correct whether or not dataType == int64_t.
    const int64_t total = static_cast<int64_t>(nbSpikes) * nbDimensions;
    for (int64_t i = 0; i < total; ++i)
        features[static_cast<size_t>(i)] =
            static_cast<dataType>(fet.values[static_cast<size_t>(i)]);
    return true;
}

// ---------------------------------------------------------------------------
QVector<double> Data::featureVariancesForCluster(int clusterId) const
{
    const int nDim  = nbDimensions;   // last column is timestamp
    const int nFeat = nDim - 1;       // feature columns only
    const int nSpk  = static_cast<int>(nbSpikes);

    // 1. Collect feature-file row indices for spikes in this cluster.
    // spikesByCluster is the sort map: row1 = feature-file row (1-based),
    // row2 = cluster id. The features array uses the feature-file row as its
    // row index, NOT the sorted position s.
    //
    // Skip stale feature rows (see computeAllCentroids / computeSnapshot): a
    // realign or recluster can leave a spikesByCluster row index pointing past
    // the feature matrix, and features(row,f) with an out-of-range row reads raw
    // past the buffer -> SIGSEGV in release (Array::operator()'s bounds check is a
    // compiled-out Q_ASSERT_X).  Dropping the stale spike degrades the variance
    // estimate instead of crashing the recluster setup that calls this.
    const long featRows  = features.nbOfRows();
    const long featCols  = features.nbOfColumns();
    const int  nReadFeat = static_cast<int>(std::min<long>(nFeat, featCols));
    QVector<int> rows;   // 1-based rows into the features array
    rows.reserve(256);
    bool warnedRow = false;
    for (int s = 1; s <= nSpk; ++s){
        if (static_cast<int>((*spikesByCluster)(2, s)) == clusterId) {
            const int row = static_cast<int>((*spikesByCluster)(1, s));
            if (row < 1 || row > featRows) {
                if (!warnedRow) {
                    qWarning() << "Data::featureVariancesForCluster: cluster" << clusterId
                               << "feature row" << row << "outside [1," << featRows
                               << "] — skipping (stale spikesByCluster?)";
                    warnedRow = true;
                }
                continue;
            }
            rows.append(row);
        }
    }

    if (rows.size() < 2)
        return QVector<double>();

    const double n = static_cast<double>(rows.size());

    // 2. Per-feature mean (read span clamped to the real column count)
    QVector<double> mean(nFeat, 0.0);
    for (int row : rows)
        for (int f = 1; f <= nReadFeat; ++f)
            mean[f - 1] += static_cast<double>(features(row, f));
    for (int f = 0; f < nReadFeat; ++f)
        mean[f] /= n;

    // 3. Sample variance (n-1 denominator)
    QVector<double> var(nFeat, 0.0);
    for (int row : rows) {
        for (int f = 1; f <= nReadFeat; ++f) {
            double d = static_cast<double>(features(row, f)) - mean[f - 1];
            var[f - 1] += d * d;
        }
    }
    for (int f = 0; f < nReadFeat; ++f)
        var[f] /= (n - 1.0);

    return var;
}

QVector<double> Data::featureVariancesForClusters(const QList<int>& clusterIds) const
{
    if (clusterIds.isEmpty())
        return QVector<double>();

    const int nDim  = nbDimensions;
    const int nFeat = nDim - 1;
    const int nSpk  = static_cast<int>(nbSpikes);

    // Build a fast lookup set
    QSet<int> idSet(clusterIds.begin(), clusterIds.end());

    // Collect feature-file row indices for spikes in the listed clusters.
    // spikesByCluster row1 = feature-file row (1-based), row2 = cluster id.
    // Skip stale feature rows the same way featureVariancesForCluster does — an
    // out-of-range row would read past the feature matrix and SIGSEGV in release.
    const long featRows  = features.nbOfRows();
    const long featCols  = features.nbOfColumns();
    const int  nReadFeat = static_cast<int>(std::min<long>(nFeat, featCols));
    QVector<int> rows;
    rows.reserve(256);
    bool warnedRow = false;
    for (int s = 1; s <= nSpk; ++s)
        if (idSet.contains(static_cast<int>((*spikesByCluster)(2, s)))) {
            const int row = static_cast<int>((*spikesByCluster)(1, s));
            if (row < 1 || row > featRows) {
                if (!warnedRow) {
                    qWarning() << "Data::featureVariancesForClusters: feature row" << row
                               << "outside [1," << featRows << "] — skipping (stale spikesByCluster?)";
                    warnedRow = true;
                }
                continue;
            }
            rows.append(row);
        }

    if (rows.size() < 2)
        return QVector<double>();

    const double n = static_cast<double>(rows.size());

    // Per-feature mean (read span clamped to the real column count)
    QVector<double> mean(nFeat, 0.0);
    for (int row : rows)
        for (int f = 1; f <= nReadFeat; ++f)
            mean[f - 1] += static_cast<double>(features(row, f));
    for (int f = 0; f < nReadFeat; ++f)
        mean[f] /= n;

    // Sample variance (n-1 denominator)
    QVector<double> var(nFeat, 0.0);
    for (int row : rows) {
        for (int f = 1; f <= nReadFeat; ++f) {
            double d = static_cast<double>(features(row, f)) - mean[f - 1];
            var[f - 1] += d * d;
        }
    }
    for (int f = 0; f < nReadFeat; ++f)
        var[f] /= (n - 1.0);

    return var;
}

// ---------------------------------------------------------------------------
// firstSpikeTimes — earliest spike timestamp per cluster, one pass.
// The timestamp is read from the feature-file time column (min(nbDimensions,
// featCols)); its units don't matter to the caller, only that it is monotonic
// in real time.  A spike whose feature row is out of range is skipped, mirroring
// the reader guards in computeSnapshot / computeAllCentroids.
// ---------------------------------------------------------------------------
QHash<int,double> Data::firstSpikeTimes() const
{
    QHash<int,double> out;
    if (!spikesByCluster) return out;

    const int  nSpk     = static_cast<int>(nbSpikes);
    const long featRows = features.nbOfRows();
    const long tsCol    = std::min<long>(nbDimensions, features.nbOfColumns());
    if (tsCol < 1) return out;

    for (int s = 1; s <= nSpk; ++s) {
        const int cid = static_cast<int>((*spikesByCluster)(2, s));
        const int row = static_cast<int>((*spikesByCluster)(1, s));
        if (row < 1 || row > featRows) continue;
        const double ts = static_cast<double>(features(row, tsCol));
        auto it = out.find(cid);
        if (it == out.end() || ts < it.value())
            out[cid] = ts;
    }
    return out;
}

// ---------------------------------------------------------------------------
// refractoryViolationFractions — per-cluster refractory ISI-violation fraction.
// One pass buckets each cluster's spike timestamps (feature-file time column),
// then per cluster sorts and counts consecutive ISIs shorter than refractoryMs,
// divided by the number of ISIs.  Used by "Sort Clusters by Contamination".
// Robust to a stale feature row (skipped) and to samplingRate<=0 (returns {}).
// ---------------------------------------------------------------------------
QHash<int,double> Data::refractoryViolationFractions(double refractoryMs) const
{
    QHash<int,double> out;
    if (!spikesByCluster || samplingRate <= 0.0) return out;

    const int  nSpk     = static_cast<int>(nbSpikes);
    const long featRows = features.nbOfRows();
    const long tsCol    = std::min<long>(nbDimensions, features.nbOfColumns());
    if (tsCol < 1) return out;
    const double refractorySamples = (refractoryMs / 1000.0) * samplingRate;

    // Bucket timestamps per cluster (one pass over all spikes).
    QHash<int, QVector<double>> tsByCluster;
    for (int s = 1; s <= nSpk; ++s) {
        const int cid = static_cast<int>((*spikesByCluster)(2, s));
        const int row = static_cast<int>((*spikesByCluster)(1, s));
        if (row < 1 || row > featRows) continue;
        tsByCluster[cid].append(static_cast<double>(features(row, tsCol)));
    }

    // Per cluster: sort, count ISIs below the refractory threshold.
    for (auto it = tsByCluster.begin(); it != tsByCluster.end(); ++it) {
        QVector<double>& ts = it.value();
        if (ts.size() < 2) { out[it.key()] = 0.0; continue; }
        std::sort(ts.begin(), ts.end());
        int viol = 0;
        for (int i = 1; i < ts.size(); ++i)
            if ((ts[i] - ts[i - 1]) < refractorySamples) ++viol;
        out[it.key()] = static_cast<double>(viol) / static_cast<double>(ts.size() - 1);
    }
    return out;
}

// ---------------------------------------------------------------------------
// clusterWaveformSnrs — per-cluster mean-waveform SNR from the waveform cache.
// Mirrors computeSnapshot section H's SNR: best channel = max peak-to-trough,
// SNR = that amplitude / (2 x baseline RMS over the first samples).  Only
// clusters with a READY sample-mean cache are included; the rest are absent and
// sort last in the caller.
// ---------------------------------------------------------------------------
// clusterBestChannelAmplitude — peak-to-trough of a cluster's mean waveform on
// the channel where it is largest.  Extracted so the SNR, amplitude and
// peak-channel accessors share one definition of "best channel"; three copies of
// this loop would be three chances to disagree.
bool Data::clusterBestChannelAmplitude(int clusterId, double& amplitude,
                                       int& channel) const
{
    const int nSamp = nbSamplesInWaveform;
    const int nChan = nbChannels;
    if (nSamp < 1 || nChan < 1) return false;

    // Read the template cache, NOT the waveform display cache, which only holds
    // the clusters the waveform view is currently drawing, so reading it here made
    // every amplitude/SNR/peak-channel answer depend on what happened to be
    // selected -- the sorts silently ranked a handful of clusters and skipped the
    // rest.  The template cache covers every cluster.
    const auto it = clusterTemplates.constFind(clusterId);
    if (it == clusterTemplates.constEnd()) return false;
    const ClusterTemplate& t = it.value();
    if (static_cast<int>(t.mean.size()) != nSamp * nChan) return false;

    // Layout: index = sample * nChan + channel.
    double bestAmp = -1.0;
    int    bestCh  = 0;
    for (int ch = 0; ch < nChan; ++ch) {
        double chMax = t.mean[static_cast<size_t>(ch)];               // sample 0
        double chMin = chMax;
        for (int smp = 1; smp < nSamp; ++smp) {
            const double v = t.mean[static_cast<size_t>(smp * nChan + ch)];
            if (v > chMax) chMax = v;
            if (v < chMin) chMin = v;
        }
        const double amp = chMax - chMin;
        if (amp > bestAmp) { bestAmp = amp; bestCh = ch; }
    }
    amplitude = bestAmp;
    channel   = bestCh;
    return true;
}

QHash<int,double> Data::clusterWaveformAmplitudes() const
{
    QHash<int,double> out;
    for (auto it = clusterTemplates.constBegin(); it != clusterTemplates.constEnd(); ++it) {
        double amp = 0.0; int ch = 0;
        if (clusterBestChannelAmplitude(it.key(), amp, ch))
            out[it.key()] = amp;
    }
    return out;
}

bool Data::clusterEnvelopeOverlap(int clusterA, int clusterB, double& iou,
                                  int maxShift, int* bestShift) const
{
    const int nSamp = nbSamplesInWaveform;
    const int nChan = nbChannels;
    if (nSamp < 1 || nChan < 1) return false;

    // Read the template cache, NOT the waveform display cache, which only holds
    // the clusters the waveform view is currently showing, which is why the overlap
    // used to demand that every cluster be selected before a pair could be
    // scored.  The template cache covers every cluster and does not care what is
    // selected.
    const auto ita = clusterTemplates.constFind(clusterA);
    const auto itb = clusterTemplates.constFind(clusterB);
    if (ita == clusterTemplates.constEnd()) return false;
    if (itb == clusterTemplates.constEnd()) return false;

    const ClusterTemplate& ta = ita.value();
    const ClusterTemplate& tb = itb.value();
    const int nTotal = nSamp * nChan;
    if (static_cast<int>(ta.mean.size()) != nTotal) return false;
    if (static_cast<int>(tb.mean.size()) != nTotal) return false;

    iou = neurosuite::merge::wfEnvelopeIouBestShift(
        [&ta](int i){ return ta.mean[static_cast<size_t>(i)]; },
        [&ta](int i){ return ta.sd  [static_cast<size_t>(i)]; },
        [&tb](int i){ return tb.mean[static_cast<size_t>(i)]; },
        [&tb](int i){ return tb.sd  [static_cast<size_t>(i)]; },
        nSamp, nChan, maxShift, 1.0, bestShift);
    return true;
}

void Data::invalidateClusterTemplate(int clusterId)
{
    clusterTemplates.remove(clusterId);
}

void Data::invalidateAllClusterTemplates()
{
    clusterTemplates.clear();
}

//////////////////////////////////////////////////////////////////////////////
// buildMissingClusterTemplates
//
// One sequential pass over the .spk file, accumulating each record into its own
// cluster's running sums.  Deliberately NOT a seek per cluster: the file is read
// front to back, so the cost is the file size rather than the cluster count, and
// on a session with a thousand-plus clusters that is the difference between one
// streamed read and a thousand scattered ones.
//
// Only clusters WITHOUT a current template are accumulated, so the first call
// after a session opens pays the read and an edit costs only what it touched.
//////////////////////////////////////////////////////////////////////////////
int Data::buildMissingClusterTemplates(const std::function<void(int,int)>& progress)
{
    const int nSamp  = nbSamplesInWaveform;
    const int nChan  = nbChannels;
    const int nTotal = nSamp * nChan;
    if (nTotal < 1 || nbSpikes < 1) return 0;

    // Collect (record, cluster) for the clusters that still need a template, by
    // walking only THEIR spans -- not every spike in the session.  That is what
    // makes the incremental case cheap: after an edit only the touched clusters
    // lack a template, so this walks a few thousand entries rather than millions.
    std::vector<std::pair<long,int>> recs;
    for (auto it = clusterInfoMap->constBegin(); it != clusterInfoMap->constEnd(); ++it) {
        const int cid = static_cast<int>(it.key());
        if (clusterTemplates.contains(cid)) continue;
        const dataType f  = it.value().firstSpikePosition();
        const dataType nb = it.value().nbSpikes();
        for (dataType i = f; i < f + nb; ++i)
            recs.push_back({ static_cast<long>((*spikesByCluster)(1, i)), cid });
    }
    if (recs.empty()) return 0;

    // Read in FILE order.  The records of one cluster are scattered through the
    // .spk (it is in spike-time order), so reading cluster by cluster would seek
    // backwards constantly; sorting first turns the whole build into one
    // forward sweep.
    std::sort(recs.begin(), recs.end(),
              [](const std::pair<long,int>& a, const std::pair<long,int>& b){
                  return a.first < b.first;
              });

    FILE* spikeFile = fopen(qPrintable(spkFileName), "rb");
    if (spikeFile == nullptr) return 0;

    // Running sums.  Doubles throughout: the samples are small integers, so the
    // naive sum / sum-of-squares is exact enough (verified against a two-pass
    // reference) and a second pass would cost another read of the file.
    QHash<int, std::vector<double>> sum, sumsq;
    QHash<int, long>               count;

    const bool twoBytes = isTwoBytesRecording;
    const size_t elemSize = twoBytes ? sizeof(short) : sizeof(long);
    std::vector<short> bufS(twoBytes ? static_cast<size_t>(nTotal) : 0);
    std::vector<long>  bufL(twoBytes ? 0 : static_cast<size_t>(nTotal));

    // Report every 1/200th of the work rather than per spike: the callback pumps
    // the event loop, which costs far more than reading one record, so calling it
    // per spike would make the progress bar the dominant cost of the build.
    const size_t total    = recs.size();
    const size_t reportEvery = std::max<size_t>(1, total / 200);
    size_t done = 0;

    for (const auto& rc : recs) {
        if (progress && (done % reportEvery) == 0)
            progress(static_cast<int>(done), static_cast<int>(total));
        ++done;

        const long rec = rc.first;
        const int  cid = rc.second;
        if (rec < 1 || rec > static_cast<long>(nbSpikes)) continue;

        if (!sum.contains(cid)) {
            sum.insert(cid,   std::vector<double>(static_cast<size_t>(nTotal), 0.0));
            sumsq.insert(cid, std::vector<double>(static_cast<size_t>(nTotal), 0.0));
            count.insert(cid, 0);
        }

        const long long off = static_cast<long long>(rec - 1)
                            * static_cast<long long>(nTotal)
                            * static_cast<long long>(elemSize);
        if (neurosuite::core::fseek64(spikeFile, off, SEEK_SET) != 0) continue;

        std::vector<double>& sm = sum[cid];
        std::vector<double>& sq = sumsq[cid];
        if (twoBytes) {
            if (fread(bufS.data(), sizeof(short), static_cast<size_t>(nTotal), spikeFile)
                != static_cast<size_t>(nTotal)) continue;
            for (int k = 0; k < nTotal; ++k) {
                const double v = static_cast<double>(bufS[static_cast<size_t>(k)]);
                sm[static_cast<size_t>(k)] += v;
                sq[static_cast<size_t>(k)] += v * v;
            }
        } else {
            if (fread(bufL.data(), sizeof(long), static_cast<size_t>(nTotal), spikeFile)
                != static_cast<size_t>(nTotal)) continue;
            for (int k = 0; k < nTotal; ++k) {
                const double v = static_cast<double>(bufL[static_cast<size_t>(k)]);
                sm[static_cast<size_t>(k)] += v;
                sq[static_cast<size_t>(k)] += v * v;
            }
        }
        ++count[cid];
    }
    fclose(spikeFile);
    if (progress) progress(static_cast<int>(total), static_cast<int>(total));

    int built = 0;
    for (auto it = count.constBegin(); it != count.constEnd(); ++it) {
        const int  cid = it.key();
        const long n   = it.value();
        if (n < 1) continue;                                // nothing read: no template
        ClusterTemplate t;
        t.nSpikes = n;
        t.mean.resize(static_cast<size_t>(nTotal));
        t.sd.resize(static_cast<size_t>(nTotal));
        const std::vector<double>& sm = sum[cid];
        const std::vector<double>& sq = sumsq[cid];
        for (int k = 0; k < nTotal; ++k) {
            const double m = sm[static_cast<size_t>(k)] / static_cast<double>(n);
            // max(0,...): rounding can push a zero variance slightly negative and
            // sqrt of that is NaN, which would silently poison every overlap this
            // cluster appears in.
            const double var = std::max(0.0, sq[static_cast<size_t>(k)]
                                             / static_cast<double>(n) - m * m);
            t.mean[static_cast<size_t>(k)] = m;
            t.sd  [static_cast<size_t>(k)] = std::sqrt(var);
        }
        clusterTemplates.insert(cid, t);
        ++built;
    }
    return built;
}

QHash<int,int> Data::clusterWaveformPeakChannels() const
{
    QHash<int,int> out;
    for (auto it = clusterTemplates.constBegin(); it != clusterTemplates.constEnd(); ++it) {
        double amp = 0.0; int ch = 0;
        if (clusterBestChannelAmplitude(it.key(), amp, ch))
            out[it.key()] = ch;
    }
    return out;
}

QHash<int,double> Data::clusterWaveformSnrs() const
{
    QHash<int,double> out;
    const int nSamp = nbSamplesInWaveform;
    const int nChan = nbChannels;
    if (nSamp < 1 || nChan < 1) return out;

    for (auto it = clusterTemplates.constBegin(); it != clusterTemplates.constEnd(); ++it) {
        const int cid = it.key();
        double bestAmp = 0.0;
        int    bestCh  = 0;
        if (!clusterBestChannelAmplitude(cid, bestAmp, bestCh)) continue;

        const ClusterTemplate& t = it.value();
        if (static_cast<int>(t.mean.size()) != nSamp * nChan) continue;

        // SNR = peak-to-trough / (2 x baseline RMS over the first samples).
        const int nBase = std::min(4, nSamp);
        double baseRms = 0.0;
        for (int smp = 0; smp < nBase; ++smp) {
            const double v = t.mean[static_cast<size_t>(smp * nChan + bestCh)];
            baseRms += v * v;
        }
        baseRms = std::sqrt(baseRms / static_cast<double>(nBase));
        out[cid] = (baseRms > 0.0) ? (bestAmp / (2.0 * baseRms)) : 0.0;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Chi-squared survival function — used for L-ratio computation
// Schmitzer-Torbert et al. (2005): L = Σ chi2_sf(d²_mahal, D) / n_cluster
//
// Implementation: regularized upper incomplete gamma Q(a, x) via the
// Lanczos lnGamma + Lentz continued fraction / series method.
// Accurate to ~1e-10 for all a > 0, x >= 0 within 200 iterations.
// ---------------------------------------------------------------------------
static double lnGamma_impl(double z)
{
    // Lanczos approximation (Numerical Recipes g=5, n=6)
    static const double c[6] = {
         76.18009172947146, -86.50532032941677,
         24.01409824083091,  -1.231739572450155,
          0.1208650973866179e-2, -0.5395239384953e-5
    };
    double y = z, x = z;
    double tmp = x + 5.5 - (x + 0.5) * std::log(x + 5.5);
    double ser = 1.000000000190015;
    for (int j = 0; j < 6; ++j) ser += c[j] / ++y;
    return -tmp + std::log(2.5066282746310005 * ser / x);
}

// Series representation of P(a, x)
static double gammaP_series(double a, double x)
{
    if (x <= 0.0) return 0.0;
    double ap = a, del = 1.0 / a, sum = del;
    for (int n = 1; n <= 300; ++n) {
        ap  += 1.0;
        del *= x / ap;
        sum += del;
        if (std::abs(del) < std::abs(sum) * 1e-10) break;
    }
    return sum * std::exp(-x + a * std::log(x) - lnGamma_impl(a));
}

// Continued-fraction representation of Q(a, x) via Lentz method
static double gammaQ_cf(double a, double x)
{
    constexpr double FPMIN = 1e-300;
    double b = x + 1.0 - a, c = 1.0 / FPMIN, d = 1.0 / b, h = d;
    for (int i = 1; i <= 300; ++i) {
        double an = -i * (i - a);
        b += 2.0;
        d = an * d + b;  if (std::abs(d) < FPMIN) d = FPMIN;
        c = b + an / c;  if (std::abs(c) < FPMIN) c = FPMIN;
        d = 1.0 / d;
        double del = d * c;
        h *= del;
        if (std::abs(del - 1.0) < 1e-10) break;
    }
    return std::exp(-x + a * std::log(x) - lnGamma_impl(a)) * h;
}

/** chi2_sf(x, df) = P(chi²_df > x)  [survival / complementary CDF] */
static double chi2_sf(double x, int df)
{
    if (x <= 0.0) return 1.0;
    if (df <= 0)  return 0.0;
    const double a = 0.5 * df;
    const double y = 0.5 * x;
    return (y < a + 1.0) ? (1.0 - gammaP_series(a, y)) : gammaQ_cf(a, y);
}

// ---------------------------------------------------------------------------
// checkSpikeFeatureInvariant — read-only diagnostic (see header)
// ---------------------------------------------------------------------------
bool Data::candidateSpikeTableValid(const SortableTable* candidate) const
{
    if (candidate == nullptr) return false;
    const long featRows = features.nbOfRows();
    const long nSpk     = static_cast<long>(nbSpikes);
    // Cannot judge if the feature matrix is not loaded (e.g. early init) — do
    // not block those installs.
    if (featRows < 1) return true;
    // A correctly built table has one column per spike; a short/zeroed tail
    // (the recluster/basin undercount) shows up as too few columns and/or as
    // feature-row indices of 0 (never-written positions).
    if (candidate->nbOfColumns() < nSpk) {
        qWarning() << "Data::candidateSpikeTableValid: SHORT table — columns"
                   << candidate->nbOfColumns() << "< nbSpikes" << nSpk
                   << "— the committer left an undercounted / zeroed tail"
                   << "(recluster / basin-integrate class).";
        return false;
    }

    // Feature row 1 must be a PERMUTATION of the feature rows: every index in
    // [1, featRows] AND each used at most once across the nbSpikes spikes.  The
    // range test alone misses an in-range DUPLICATE — two spikes claiming the
    // same .fet row — which still corrupts the sort (a merge/split rebuild that
    // double-writes a source block leaves one spike's row copied over another)
    // even though no single read goes out of bounds.  `seen` is one bit per
    // feature row, so this stays a single O(nbSpikes) pass: a bounds test plus a
    // bit test per spike, ~featRows/8 bytes transient.
    std::vector<bool> seen(static_cast<size_t>(featRows) + 1, false);
    for (long s = 1; s <= nSpk; ++s) {
        const long row = static_cast<long>((*candidate)(1, s));
        if (row < 1 || row > featRows) {                  // out of range
            qWarning() << "Data::candidateSpikeTableValid: feature-row" << row
                       << "at spike" << s << "outside [1," << featRows
                       << "] — the committer wrote an out-of-range / zeroed row.";
            return false;
        }
        if (seen[static_cast<size_t>(row)]) {             // duplicate .fet row
            qWarning() << "Data::candidateSpikeTableValid: feature-row" << row
                       << "re-used at spike" << s
                       << "— the committer double-wrote a source block"
                       << "(merge / split rebuild class).";
            return false;
        }
        seen[static_cast<size_t>(row)] = true;
    }
    return true;
}

bool Data::checkSpikeFeatureInvariant(const char* where) const
{
    const long featRows = features.nbOfRows();
    const long featCols = features.nbOfColumns();
    const long nSpk     = static_cast<long>(nbSpikes);
    bool ok = true;

    // (A) one feature row per spike.
    if (featRows != nSpk) {
        qWarning().nospace() << "[spike-invariant] " << where
            << ": features rows=" << featRows << " != nbSpikes=" << nSpk
            << "  (feature cols=" << featCols << ", nbDimensions=" << nbDimensions << ")";
        ok = false;
    }

    // (B) every spikesByCluster feature-row index must be in [1, featRows].
    if (spikesByCluster != nullptr) {
        const long sbcCols = spikesByCluster->nbOfColumns();
        if (sbcCols < nSpk) {
            qWarning().nospace() << "[spike-invariant] " << where
                << ": spikesByCluster columns=" << sbcCols << " < nbSpikes=" << nSpk;
            ok = false;
        }
        const long lim = std::min(nSpk, sbcCols);
        for (long s = 1; s <= lim; ++s) {
            const long row = static_cast<long>((*spikesByCluster)(1, s));
            if (row < 1 || row > featRows) {
                qWarning().nospace() << "[spike-invariant] " << where
                    << ": spikesByCluster(1," << s << ")=" << row
                    << " outside feature rows [1," << featRows << "]  (nbSpikes="
                    << nSpk << ") — first offending spike";
                ok = false;
                break;                       // one example pins the op; don't flood
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// computeAllCentroids — one pass over all spikes, amortised across snapshots
// ---------------------------------------------------------------------------
QMap<int, QVector<double>> Data::computeAllCentroids() const
{
    const int nSpk  = static_cast<int>(nbSpikes);
    const int nFeat = nbDimensions - 1;     // timestamp is last column

    // Feature-matrix extent.  A realign/recluster that resizes or reorders the
    // feature matrix can leave a spikesByCluster row index pointing past it (and, in
    // principle, nbDimensions ahead of the column count).  Array::operator()'s only
    // guard is a Q_ASSERT_X, compiled out in release, so an out-of-range access reads
    // raw past the buffer -> SIGSEGV.  Clamp every access to the real extent.
    const long featRows = features.nbOfRows();
    const long featCols = features.nbOfColumns();
    const int  nReadFeat = static_cast<int>(std::min<long>(nFeat, featCols));
    bool warnedRow = false;

    // Accumulate sum and count per cluster
    QMap<int, QVector<double>> sumMap;
    QMap<int, int>             cntMap;

    for (int s = 1; s <= nSpk; ++s) {
        const int cid = static_cast<int>((*spikesByCluster)(2, s));
        const int row = static_cast<int>((*spikesByCluster)(1, s));

        // A stale feature-row index cannot contribute a valid centroid; skip it
        // rather than dereference past the feature matrix and crash the whole
        // snapshot/curation-log pass.
        if (row < 1 || row > featRows) {
            if (!warnedRow) {
                qWarning() << "Data::computeAllCentroids: spike" << s << "feature row" << row
                           << "outside [1," << featRows << "] — skipping (stale spikesByCluster?)";
                warnedRow = true;
            }
            continue;
        }

        if (!sumMap.contains(cid)) {
            sumMap[cid] = QVector<double>(nFeat, 0.0);
            cntMap[cid] = 0;
        }
        QVector<double>& acc = sumMap[cid];
        for (int f = 1; f <= nReadFeat; ++f)
            acc[f - 1] += static_cast<double>(features(row, f));
        ++cntMap[cid];
    }

    QMap<int, QVector<double>> result;
    for (auto it = sumMap.begin(); it != sumMap.end(); ++it) {
        const int cid = it.key();
        const int cnt = cntMap[cid];
        if (cnt == 0) continue;
        QVector<double> centroid = it.value();
        for (double& v : centroid) v /= static_cast<double>(cnt);
        result[cid] = std::move(centroid);
    }
    return result;
}

// ---------------------------------------------------------------------------
// ClusterSnapshot — single-call summary for curation logging
// ---------------------------------------------------------------------------
ClusterSnapshot Data::computeSnapshot(int clusterId,
                                       double isiThreshMs,
                                       const QMap<int, QVector<double>>* allCentroids,
                                       bool liteIsolation) const
{
    ClusterSnapshot snap;
    snap.clusterId      = clusterId;
    snap.isiThreshMs    = isiThreshMs;
    snap.samplingRateHz = samplingRate;
    snap.nChannels      = nbChannels;
    snap.nPcaDims       = totalNbOfPCAs();

    const int nSpkTotal = static_cast<int>(nbSpikes);
    if (nSpkTotal == 0)
        return snap;

    // ── F. Global context ─────────────────────────────────────────────────
    snap.nClustersInGroup = clusterInfoMap->count();
    const double totalSpikes = static_cast<double>(nSpkTotal);

    // ── Pass 1: collect (timestamp, row) pairs for this cluster ───────────
    // spikesByCluster row1 = feature-file row (1-based), row2 = cluster id.
    // We keep rows and timestamps paired so we can split by time for drift.
    struct SpikeRef { double ts; int row; };
    QVector<SpikeRef> spikes;
    spikes.reserve(256);

    const double invFs = (samplingRate > 0.0) ? (1.0 / samplingRate) : 0.0;

    // Feature-matrix extent (see computeAllCentroids): skip spikes whose feature row
    // is stale and never read past the last column, so a realign/recluster desync
    // degrades the log snapshot instead of segfaulting.  Every later pass that reads
    // THIS cluster's spikes reads only rows collected here.  The one exception is the
    // L-ratio / isolation-distance pass below, which walks NON-cluster spikes
    // straight from spikesByCluster and is guarded separately at its own read.
    const long featRows = features.nbOfRows();
    const long tsCol    = std::min<long>(nbDimensions, features.nbOfColumns());
    bool warnedRow = false;

    for (int s = 1; s <= nSpkTotal; ++s) {
        if (static_cast<int>((*spikesByCluster)(2, s)) == clusterId) {
            const int row = static_cast<int>((*spikesByCluster)(1, s));
            if (row < 1 || row > featRows || tsCol < 1) {
                if (!warnedRow) {
                    qWarning() << "Data::computeSnapshot: cluster" << clusterId << "feature row" << row
                               << "outside [1," << featRows << "] — skipping (stale spikesByCluster?)";
                    warnedRow = true;
                }
                continue;
            }
            const double ts = static_cast<double>(features(row, tsCol)) * invFs;
            spikes.append({ ts, row });
        }
    }

    const int n = spikes.size();
    snap.nSpikes      = static_cast<qint64>(n);
    snap.spikeFraction = (totalSpikes > 0.0) ? (static_cast<double>(n) / totalSpikes) : 0.0;

    if (n == 0)
        return snap;

    // Sort by timestamp (needed for ISI, temporal drift, rate CV)
    std::sort(spikes.begin(), spikes.end(),
              [](const SpikeRef& a, const SpikeRef& b){ return a.ts < b.ts; });

    // ── A. Firing rate ─────────────────────────────────────────────────────
    if (n >= 2) {
        const double span = spikes.last().ts - spikes.first().ts;
        snap.firingRateHz = (span > 0.0) ? (static_cast<double>(n) / span) : 0.0;
    }

    // ── B. ISI distribution ───────────────────────────────────────────────
    if (n >= 2) {
        const int nPairs = n - 1;
        QVector<double> isi(nPairs);            // ISI in ms
        for (int i = 0; i < nPairs; ++i)
            isi[i] = (spikes[i + 1].ts - spikes[i].ts) * 1000.0;

        int nViol3 = 0, nViol1 = 0, nViol2 = 0, nBurst = 0;
        double sumIsi = 0.0, sumSqIsi = 0.0;
        for (double v : isi) {
            if (v < 1.0)  ++nViol1;
            if (v < 2.0)  ++nViol2;
            if (v < isiThreshMs) ++nViol3;
            if (v < 10.0) ++nBurst;
            sumIsi   += v;
            sumSqIsi += v * v;
        }

        snap.isiViolPct    = 100.0 * nViol3 / nPairs;
        snap.isiViolPct1ms = 100.0 * nViol1 / nPairs;
        snap.isiViolPct2ms = 100.0 * nViol2 / nPairs;
        snap.isiBurstPct   = 100.0 * nBurst  / nPairs;

        const double meanIsi = sumIsi / static_cast<double>(nPairs);
        snap.isiMeanMs = meanIsi;

        // Median: partial sort on a copy
        QVector<double> isiSorted = isi;
        const int mid = nPairs / 2;
        std::nth_element(isiSorted.begin(), isiSorted.begin() + mid, isiSorted.end());
        // Even count: average the two central order statistics.  After
        // nth_element(mid), isiSorted[mid] is the upper central value and every
        // element in [begin, begin+mid) is <= it, so the lower central value is
        // the max of that prefix (mid >= 1 in the even branch, so the range is
        // never empty).  The previous code took
        // min_element(begin+mid+1, end): it both averaged the wrong pair AND, when
        // mid+1 == nPairs (nPairs == 2, i.e. a 3-spike cluster), dereferenced
        // end() -- the heap-buffer-overflow read at data.cpp:737 that aborted
        // Clusters > Realign while snapshotting for the curation log.
        snap.isiMedianMs = (nPairs % 2 == 1)
            ? isiSorted[mid]
            : 0.5 * (isiSorted[mid]
                     + *std::max_element(isiSorted.begin(), isiSorted.begin() + mid));

        // CV = std / mean
        if (meanIsi > 0.0) {
            const double varIsi = sumSqIsi / nPairs - meanIsi * meanIsi;
            snap.isiCv = (varIsi > 0.0) ? (std::sqrt(varIsi) / meanIsi) : 0.0;
        }

        // Refractory ratio with power, and the burst index: both count pairs of
        // ANY two spikes at a lag, not consecutive ones -- one forward sweep over
        // the sorted times per window (O(n) with a moving lower bound).
        const double span = spikes.last().ts - spikes.first().ts;
        auto pairsIn = [&](double loS, double hiS) -> qint64 {   // pairs with lag in (lo, hi]
            qint64 cnt = 0;
            int lo = 0, hi = 0;
            for (int i = 0; i < n; ++i) {
                while (lo < n && spikes[lo].ts - spikes[i].ts <= loS) ++lo;
                if (hi < lo) hi = lo;
                while (hi < n && spikes[hi].ts - spikes[i].ts <= hiS) ++hi;
                cnt += hi - lo;
            }
            return cnt;
        };
        if (span > 0.0) {
            const double loR = 0.6e-3, hiR = 1.5e-3;
            const double expected = static_cast<double>(n) * static_cast<double>(n - 1) * (hiR - loR) / span;
            snap.refracExpected = expected;
            snap.refracRatio = (expected >= 3.0)
                ? static_cast<double>(pairsIn(loR, hiR)) / expected
                : std::numeric_limits<double>::quiet_NaN();
            const double burst = static_cast<double>(pairsIn(3e-3, 10e-3)) / 7.0;      // per ms
            const double base  = static_cast<double>(pairsIn(40e-3, 50e-3)) / 10.0;    // per ms
            snap.burstIndex = (base > 0.0) ? (burst / base) : std::numeric_limits<double>::quiet_NaN();
        } else {
            snap.refracRatio = snap.burstIndex = std::numeric_limits<double>::quiet_NaN();
        }
    }

    // ── E-prep. Temporal rate CV (10 equal-time bins) ─────────────────────
    if (n >= 2) {
        const double t0   = spikes.first().ts;
        const double tEnd = spikes.last().ts;
        const double span = tEnd - t0;
        constexpr int kBins = 10;
        if (span > 0.0) {
            int counts[kBins] = {};
            for (const SpikeRef& sr : spikes) {
                int bin = static_cast<int>((sr.ts - t0) / span * kBins);
                if (bin >= kBins) bin = kBins - 1;
                ++counts[bin];
            }
            double sumC = 0.0, sumSqC = 0.0;
            for (int b = 0; b < kBins; ++b) {
                sumC   += counts[b];
                sumSqC += counts[b] * counts[b];
            }
            const double meanC = sumC / kBins;
            if (meanC > 0.0) {
                const double varC = sumSqC / kBins - meanC * meanC;
                snap.temporalRateCv = (varC > 0.0) ? (std::sqrt(varC) / meanC) : 0.0;
            }
            // Rate over the bins the cluster occupies (>= 2% of its spikes each).
            int occ = 0; double occSpikes = 0.0;
            for (int b = 0; b < kBins; ++b)
                if (counts[b] >= std::max(1.0, 0.02 * n)) { ++occ; occSpikes += counts[b]; }
            const double binS = span / kBins;
            snap.occupiedRateHz = (occ > 0 && binS > 0.0) ? occSpikes / (occ * binS) : snap.firingRateHz;
        } else {
            snap.occupiedRateHz = snap.firingRateHz;
        }
    }

    // ── Pass 2: per-feature statistics (mean, variance, skewness, kurtosis)
    //           and temporal drift ─────────────────────────────────────────
    const int nFeat = nbDimensions - 1;
    if (n >= 2 && nFeat > 0) {
        const double nd = static_cast<double>(n);

        // ── 2a. Feature means ─────────────────────────────────────────────
        QVector<double> mean(nFeat, 0.0);
        for (const SpikeRef& sr : spikes)
            for (int f = 1; f <= nFeat; ++f)
                mean[f - 1] += static_cast<double>(features(sr.row, f));
        for (int f = 0; f < nFeat; ++f)
            mean[f] /= nd;

        // ── 2b. Central moments: 2nd (variance), 3rd (skewness), 4th (kurtosis)
        QVector<double> m2(nFeat, 0.0), m3(nFeat, 0.0), m4(nFeat, 0.0);
        for (const SpikeRef& sr : spikes) {
            for (int f = 1; f <= nFeat; ++f) {
                const double d  = static_cast<double>(features(sr.row, f)) - mean[f - 1];
                const double d2 = d * d;
                m2[f - 1] += d2;
                m3[f - 1] += d2 * d;
                m4[f - 1] += d2 * d2;
            }
        }
        const double nMinus1 = static_cast<double>(n - 1);
        for (int f = 0; f < nFeat; ++f) {
            m2[f] /= nMinus1;   // sample variance
            m3[f] /= nd;        // population 3rd central moment
            m4[f] /= nd;        // population 4th central moment
        }

        // ── 2c. Aggregate variance metrics ────────────────────────────────
        double sumVar = 0.0, sumVarSq = 0.0;
        double vMax = m2[0], vMin = m2[0];
        for (double v : m2) {
            sumVar   += v;
            sumVarSq += v * v;
            if (v > vMax) vMax = v;
            if (v < vMin) vMin = v;
        }
        snap.featVarMean      = sumVar / static_cast<double>(nFeat);
        snap.featVarFrobenius = std::sqrt(sumVarSq);
        snap.driftRatio       = (vMin > 0.0) ? (vMax / vMin) : 0.0;

        QVector<double> sortedVar = m2;
        std::sort(sortedVar.begin(), sortedVar.end(), std::greater<double>());
        const int top = std::min(3, static_cast<int>(sortedVar.size()));
        double topSum = 0.0;
        for (int i = 0; i < top; ++i) topSum += sortedVar[i];
        snap.featVarTop3Mean = topSum / static_cast<double>(top);

        const int nLog = std::min(nFeat, ClusterSnapshot::kMaxLoggedDims);
        snap.featVarDims.resize(nLog);
        for (int f = 0; f < nLog; ++f) snap.featVarDims[f] = m2[f];

        // ── 2d. Skewness and kurtosis per dimension ────────────────────────
        double maxAbsSkew = 0.0, sumKurt = 0.0, maxKurt = -std::numeric_limits<double>::max();
        for (int f = 0; f < nFeat; ++f) {
            const double sigma2 = m2[f];
            if (sigma2 > 0.0) {
                const double sigma  = std::sqrt(sigma2);
                const double sigma3 = sigma2 * sigma;
                const double skew   = m3[f] / sigma3;
                const double kurt   = m4[f] / (sigma2 * sigma2) - 3.0; // excess
                if (std::abs(skew) > maxAbsSkew) maxAbsSkew = std::abs(skew);
                sumKurt += kurt;
                if (kurt > maxKurt) maxKurt = kurt;
            }
        }
        snap.featSkewnessMax  = maxAbsSkew;
        snap.featKurtosisMean = sumKurt / static_cast<double>(nFeat);
        snap.featKurtosisMax  = (maxKurt > -std::numeric_limits<double>::max()) ? maxKurt : 0.0;

        // ── 2e. Temporal drift: first-half vs second-half centroid distance
        if (n >= 4) {
            const int half = n / 2;
            // First-half centroid
            QVector<double> cEarly(nFeat, 0.0);
            for (int i = 0; i < half; ++i)
                for (int f = 1; f <= nFeat; ++f)
                    cEarly[f - 1] += static_cast<double>(features(spikes[i].row, f));
            for (double& v : cEarly) v /= static_cast<double>(half);

            // Second-half centroid
            QVector<double> cLate(nFeat, 0.0);
            const int nLate = n - half;
            for (int i = half; i < n; ++i)
                for (int f = 1; f <= nFeat; ++f)
                    cLate[f - 1] += static_cast<double>(features(spikes[i].row, f));
            for (double& v : cLate) v /= static_cast<double>(nLate);

            // L2 distance between centroids
            double distSq = 0.0;
            for (int f = 0; f < nFeat; ++f) {
                const double d = cLate[f] - cEarly[f];
                distSq += d * d;
            }
            const double dist = std::sqrt(distSq);
            snap.temporalDriftIndex = (snap.featVarFrobenius > 0.0)
                                      ? (dist / snap.featVarFrobenius)
                                      : 0.0;
        }
    }

    // ── G. Nearest-cluster isolation ──────────────────────────────────────
    if (allCentroids && allCentroids->size() > 1) {
        // Own centroid — recompute cheaply from mean (already have it above,
        // but it's local; recompute from allCentroids which is already O(1) lookup)
        const QVector<double>* ownCentroid = nullptr;
        auto it = allCentroids->constFind(clusterId);
        if (it != allCentroids->constEnd())
            ownCentroid = &it.value();

        if (ownCentroid && !ownCentroid->isEmpty()) {
            const int D = ownCentroid->size();
            double minDist = std::numeric_limits<double>::max();
            int    nearId  = -1;

            for (auto jt = allCentroids->constBegin();
                       jt != allCentroids->constEnd(); ++jt) {
                if (jt.key() == clusterId) continue;
                const QVector<double>& other = jt.value();
                if (other.size() != D) continue;
                double distSq = 0.0;
                for (int f = 0; f < D; ++f) {
                    const double d = (*ownCentroid)[f] - other[f];
                    distSq += d * d;
                }
                if (distSq < minDist) {
                    minDist = distSq;
                    nearId  = jt.key();
                }
            }
            if (nearId >= 0) {
                const double dist = std::sqrt(minDist);
                snap.nearestClusterId        = nearId;
                snap.nearestCentroidDist     = dist;
                snap.nearestCentroidDistNorm = (snap.featVarFrobenius > 0.0)
                                               ? (dist / snap.featVarFrobenius)
                                               : 0.0;
            }
        }
    }

    // ── H. Waveform morphology (conditional — only if mean is cached) ──────
    {
        const int clusterIdInt = clusterId;

        //Read through the current epoch's store (epoch-snapshot step 3b): the
        //status check under the store mutex, the object pinned by shared_ptr
        //across the reads below.  (The pre-store version read the live maps
        //with no lock at all.)
        const std::shared_ptr<const ClusteringSnapshot> epochSnap = currentSnapshot();
        std::shared_ptr<Waveforms> wfShared;
        {
            QMutexLocker storeLk(&epochSnap->waveforms->m);
            if (epochSnap->waveforms->status.contains(clusterIdInt) &&
                epochSnap->waveforms->status.value(clusterIdInt).sampleMeanStatus() == READY)
                wfShared = epochSnap->waveforms->byCluster.value(clusterIdInt);
        }

        if (wfShared)
        {
            const Waveforms* wf    = wfShared.get();
            const int        nSamp = nbSamplesInWaveform;
            const int        nChan = nbChannels;
            const int        peak0 = peakPositionInWaveform - 1;  // 0-based
            // Mean waveform layout: index = sample * nChan + channel
            // getSampleMean returns dataType (long int); values are in ADC units.

            // Per-channel peak-to-trough amplitudes
            QVector<double> chanAmp(nChan, 0.0);
            QVector<int>    chanPeakIdx(nChan, peak0);
            QVector<int>    chanTroughIdx(nChan, peak0);

            for (int ch = 0; ch < nChan; ++ch) {
                double chMax = static_cast<double>(wf->getSampleMean(0 * nChan + ch));
                double chMin = chMax;
                int    maxI  = 0, minI = 0;
                for (int s = 1; s < nSamp; ++s) {
                    const double v = static_cast<double>(wf->getSampleMean(s * nChan + ch));
                    if (v > chMax) { chMax = v; maxI = s; }
                    if (v < chMin) { chMin = v; minI = s; }
                }
                chanAmp[ch]       = chMax - chMin;
                chanPeakIdx[ch]   = maxI;
                chanTroughIdx[ch] = minI;
            }

            // Best channel = maximum peak-to-trough
            int    bestCh  = 0;
            double bestAmp = chanAmp[0];
            for (int ch = 1; ch < nChan; ++ch)
                if (chanAmp[ch] > bestAmp) { bestAmp = chanAmp[ch]; bestCh = ch; }

            snap.waveformAvailable = true;
            snap.waveformPeakAmp   = bestAmp;
            snap.waveformChanSpread = 0;
            if (bestAmp > 0.0)
                for (int ch = 0; ch < nChan; ++ch)
                    if (chanAmp[ch] >= 0.25 * bestAmp)
                        ++snap.waveformChanSpread;

            // Trough-to-repolarisation width on best channel
            snap.waveformWidthSamp = std::abs(chanPeakIdx[bestCh] - chanTroughIdx[bestCh]);
            snap.waveformDomChan   = bestCh;
            snap.waveformChanAmp   = chanAmp;

            // Polarity-aware trough-to-peak width in ms on the dominant channel:
            // the median-referenced trace is inverted when its peak outweighs its
            // trough, the trough is its minimum, the peak the maximum AFTER it.
            {
                QVector<double> tr(nSamp);
                for (int s = 0; s < nSamp; ++s)
                    tr[s] = static_cast<double>(wf->getSampleMean(s * nChan + bestCh));
                QVector<double> srt = tr; std::sort(srt.begin(), srt.end());
                const double med = srt[nSamp / 2];
                double mx = -std::numeric_limits<double>::max(), mn = std::numeric_limits<double>::max();
                for (double& v : tr) { v -= med; mx = std::max(mx, v); mn = std::min(mn, v); }
                if (mx > -mn) for (double& v : tr) v = -v;          // positive-going: flip
                int trough = 0;
                for (int s = 1; s < nSamp; ++s) if (tr[s] < tr[trough]) trough = s;
                int peak = trough;
                for (int s = trough; s < nSamp; ++s) if (tr[s] > tr[peak]) peak = s;
                snap.waveformWidthMs = (samplingRate > 0.0)
                    ? static_cast<double>(peak - trough) / samplingRate * 1000.0 : 0.0;
            }

            // Asymmetry: (posPeak + negTrough) / (posPeak − negTrough)
            // Extract actual signed peak and trough for the best channel.
            double posVal = static_cast<double>(wf->getSampleMean(chanPeakIdx[bestCh]   * nChan + bestCh));
            double negVal = static_cast<double>(wf->getSampleMean(chanTroughIdx[bestCh] * nChan + bestCh));
            const double denom = posVal - negVal;
            if (std::abs(denom) > 1e-9)
                snap.waveformAsymmetry = (posVal + negVal) / denom;

            // SNR: peak-to-trough / (2 × baseline RMS)
            // Baseline = first 4 samples (pre-spike window, before any deflection)
            const int nBase = std::min(4, nSamp);
            double baseRms = 0.0;
            for (int s = 0; s < nBase; ++s) {
                const double v = static_cast<double>(wf->getSampleMean(s * nChan + bestCh));
                baseRms += v * v;
            }
            baseRms = std::sqrt(baseRms / static_cast<double>(nBase));
            if (baseRms > 0.0)
                snap.waveformSnr = bestAmp / (2.0 * baseRms);
        }
    }

    // ── J. L-ratio and isolation distance ────────────────────────────────
    // Diagonal Mahalanobis approximation — valid because PCA features are
    // by construction uncorrelated, so the off-diagonal covariance is zero.
    // Reference: Schmitzer-Torbert et al. (2005) Neuroscience 131(1).
    //
    // This is an O(nSpikes) Mahalanobis pass over EVERY spike in the group, per
    // cluster.  During a Clusters > Realign (thousands of clusters, each doing
    // a before+after snapshot) it dominates the whole run — the other realign
    // phases measure ~0 ms while this is ~95 ms/snapshot.  In batch mode the
    // caller passes liteIsolation to skip it: the realign only shifts spikes
    // within a cluster, so these spike-level isolation metrics barely move from
    // their batch-start values.  -1 marks them "not computed" in the log (both
    // are >= 0 when computed), rather than a misleading 0.
    if (liteIsolation) {
        snap.lRatio        = -1.0;
        snap.isolationDist = -1.0;
    } else if (n >= 2 && nFeat > 0 && snap.featVarFrobenius > 0.0) {
        // Build inverse-variance vector (1/σ²_f) with epsilon guard.
        QVector<double> invVar(nFeat);
        bool anyNonzero = false;
        for (int f = 0; f < nFeat; ++f) {
            const double v = (f < snap.featVarDims.size()) ? snap.featVarDims[f] : snap.featVarMean;
            invVar[f] = (v > 1e-12) ? (1.0 / v) : 0.0;
            if (invVar[f] > 0.0) anyNonzero = true;
        }

        if (anyNonzero) {
            // Centroid of this cluster (reuse the mean we computed above —
            // retrieve it from allCentroids if available, else recompute).
            QVector<double> centroid(nFeat, 0.0);
            if (allCentroids && allCentroids->contains(clusterId)) {
                centroid = allCentroids->value(clusterId);
            } else {
                for (const SpikeRef& sr : spikes)
                    for (int f = 1; f <= nFeat; ++f)
                        centroid[f - 1] += static_cast<double>(features(sr.row, f));
                for (double& v : centroid) v /= static_cast<double>(n);
            }

            // Pass over ALL spikes: accumulate L-ratio from non-cluster spikes
            // and collect their Mahalanobis distances for isolation distance.
            QVector<double> nonClusterDists;
            nonClusterDists.reserve(std::max(0, nSpkTotal - n));

            double lSum = 0.0;
            for (int s = 1; s <= nSpkTotal; ++s) {
                if (static_cast<int>((*spikesByCluster)(2, s)) == clusterId)
                    continue;   // skip own spikes

                const int row = static_cast<int>((*spikesByCluster)(1, s));
                // This pass reads feature rows for NON-cluster spikes, which are
                // exactly the spikes excluded from the validated `spikes` list
                // above — so the 0068 guard, which only vets rows collected into
                // that list, does not cover them.  Guard the same Class A stale-row
                // desync here (features(row,f) with an out-of-range row reads past
                // the matrix and segfaults — the move-to-end snapshot crash, in a
                // reader 0068 missed).  A stale non-cluster spike is dropped from
                // the L-ratio / isolation-distance accumulation (diagnostic
                // metrics) instead of crashing; the desync is surfaced by the
                // checkSpikeFeatureInvariant probe.
                if (row < 1 || row > featRows) continue;
                double d2 = 0.0;
                for (int f = 1; f <= nFeat; ++f) {
                    const double d = static_cast<double>(features(row, f)) - centroid[f - 1];
                    d2 += d * d * invVar[f - 1];
                }
                lSum += chi2_sf(d2, nFeat);
                nonClusterDists.append(d2);
            }

            snap.lRatio = (n > 0) ? (lSum / static_cast<double>(n)) : 0.0;

            // Isolation distance: Mahalanobis distance to the K-th nearest
            // non-cluster spike (K = n_cluster_spikes).
            if (static_cast<int>(nonClusterDists.size()) >= n) {
                std::nth_element(nonClusterDists.begin(),
                                 nonClusterDists.begin() + n - 1,
                                 nonClusterDists.end());
                snap.isolationDist = std::sqrt(nonClusterDists[n - 1]);
            }
        }
    }

    // ── K. Recording-relative temporal position ───────────────────────────
    if (n >= 1) {
        const double maxTs = static_cast<double>(maxDimension(nbDimensions));
        if (maxTs > 0.0) {
            // spikes is sorted by timestamp; first/last are already computed.
            snap.tFirstRel = (spikes.first().ts * samplingRate) / maxTs;
            snap.tLastRel  = (spikes.last().ts  * samplingRate) / maxTs;
        }
    }

    return snap;
}



QMap<QString, QVariant> Data::pairEvidence(int a, int b, const QList<PairShapeSource>& more) const
{
    QMap<QString, QVariant> out;
    out.insert(QStringLiteral("cluster_a"), a);
    out.insert(QStringLiteral("cluster_b"), b);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    // ── spike times of each cluster, sorted ──
    const long featRows = features.nbOfRows();
    const long tsCol    = std::min<long>(nbDimensions, features.nbOfColumns());
    const double invFs  = (samplingRate > 0.0) ? (1.0 / samplingRate) : 0.0;
    std::vector<double> ta, tb;
    std::vector<std::pair<double, long>> rowsA, rowsB;     // (time, .spk row 0-based) for the shape below
    for (int s = 1; s <= static_cast<int>(nbSpikes); ++s) {
        const int c = static_cast<int>((*spikesByCluster)(2, s));
        if (c != a && c != b) continue;
        const int row = static_cast<int>((*spikesByCluster)(1, s));
        if (row < 1 || row > featRows || tsCol < 1) continue;
        const double t = static_cast<double>(features(row, tsCol)) * invFs;
        (c == a ? ta : tb).push_back(t);
        (c == a ? rowsA : rowsB).emplace_back(t, static_cast<long>(row) - 1);
    }
    std::sort(ta.begin(), ta.end()); std::sort(tb.begin(), tb.end());
    out.insert(QStringLiteral("n_a"), static_cast<qlonglong>(ta.size()));
    out.insert(QStringLiteral("n_b"), static_cast<qlonglong>(tb.size()));
    double ratio = nan, expected = 0.0, overlap = 0.0, coactive = 0.0;
    qint64 observed = 0;
    if (!ta.empty() && !tb.empty()) {
        // Share of the one-minute bins of the cluster occupying FEWER of them in which
        // the other fires too.  time_overlap compares first-to-last extents, so two
        // cells that alternate over the session read 1 there and near 0 here.
        {
            auto bins = [](const std::vector<double>& t) {
                std::vector<qint64> b2; b2.reserve(t.size());
                for (double x : t) b2.push_back(static_cast<qint64>(std::floor(x / 60.0)));
                b2.erase(std::unique(b2.begin(), b2.end()), b2.end());
                return b2;
            };
            const std::vector<qint64> ba = bins(ta), bb = bins(tb);
            std::vector<qint64> both;
            std::set_intersection(ba.begin(), ba.end(), bb.begin(), bb.end(), std::back_inserter(both));
            const std::size_t fewer = std::min(ba.size(), bb.size());
            coactive = fewer ? static_cast<double>(both.size()) / static_cast<double>(fewer) : 0.0;
        }
        const double t0 = std::max(ta.front(), tb.front()), t1 = std::min(ta.back(), tb.back());
        const double shorter = std::min(ta.back() - ta.front(), tb.back() - tb.front());
        overlap = (shorter > 0.0) ? std::max(0.0, t1 - t0) / shorter : 0.0;
        if (t1 > t0) {
            const double lo = 0.6e-3, hi = 1.5e-3;
            // pairs with |ta - tb| in (lo, hi]: sweep b for each a in both directions
            qint64 obs = 0; std::size_t na = 0, nb = 0;
            for (double x : ta) if (x >= t0 && x <= t1) ++na;
            for (double x : tb) if (x >= t0 && x <= t1) ++nb;
            for (double x : ta) {
                if (x < t0 || x > t1) continue;
                obs += std::upper_bound(tb.begin(), tb.end(), x + hi) - std::upper_bound(tb.begin(), tb.end(), x + lo);
                obs += std::lower_bound(tb.begin(), tb.end(), x - lo) - std::lower_bound(tb.begin(), tb.end(), x - hi);
            }
            expected = static_cast<double>(na) * static_cast<double>(nb) * 2.0 * (hi - lo) / (t1 - t0);
            ratio = (expected >= 3.0) ? static_cast<double>(obs) / expected : nan;
            observed = obs;
        }
    }
    out.insert(QStringLiteral("cross_refrac_ratio"), ratio);
    out.insert(QStringLiteral("cross_refrac_expected"), expected);
    // The count the ratio is over: with it a reader can pool pairs, or judge a ratio
    // that was withheld (null) for too few expected pairs.
    out.insert(QStringLiteral("cross_refrac_observed"), observed);
    out.insert(QStringLiteral("time_overlap"), overlap);
    out.insert(QStringLiteral("coactive_overlap"), coactive);
    // ── template cosine from the cached means (NaN when either is cold) ──
    double cosv = nan, cos0 = nan, profCos = nan, ampRatio = nan;
    int bestLag = 0;
    {
        const std::shared_ptr<const ClusteringSnapshot> snap = currentSnapshot();
        std::shared_ptr<Waveforms> wa, wb;
        {
            QMutexLocker lk(&snap->waveforms->m);
            auto ready = [&](int c) {
                return snap->waveforms->status.contains(c) &&
                       snap->waveforms->status.value(c).sampleMeanStatus() == READY;
            };
            if (ready(a) && ready(b)) {
                wa = snap->waveforms->byCluster.value(a);
                wb = snap->waveforms->byCluster.value(b);
            }
        }
        if (wa && wb) {
            const int nS = nbSamplesInWaveform, nC = nbChannels;
            std::vector<double> A(nS * nC), B(nS * nC);
            for (int s = 0; s < nS; ++s)
                for (int c = 0; c < nC; ++c) {
                    A[s * nC + c] = static_cast<double>(wa->getSampleMean(s * nC + c));
                    B[s * nC + c] = static_cast<double>(wb->getSampleMean(s * nC + c));
                }
            auto demean = [&](std::vector<double>& W) {
                for (int c = 0; c < nC; ++c) {
                    double m = 0; for (int s = 0; s < nS; ++s) m += W[s * nC + c];
                    m /= nS;     for (int s = 0; s < nS; ++s) W[s * nC + c] -= m;
                }
            };
            demean(A); demean(B);
            double nA = 0; for (double v : A) nA += v * v; nA = std::sqrt(nA);
            double best = -1.0;
            for (int sh = -4; sh <= 4; ++sh) {
                double dot = 0, nB = 0;
                for (int s = 0; s < nS; ++s) {
                    const int sb = ((s + sh) % nS + nS) % nS;      // circular, as Klusters' roll-cosine
                    for (int c = 0; c < nC; ++c) {
                        dot += A[s * nC + c] * B[sb * nC + c];
                        nB  += B[sb * nC + c] * B[sb * nC + c];
                    }
                }
                const double den = nA * std::sqrt(nB);
                if (den > 1e-12) {
                    if (sh == 0) cos0 = dot / den;
                    if (dot / den > best) { best = dot / den; bestLag = sh; }
                }
            }
            if (best > -1.0) cosv = best;
            // WHERE each is on the shank and how large: the per-channel peak-to-peak
            // vectors.  template_cos mixes position, size-independent shape and lag;
            // these separate them.
            std::vector<double> pa(nC), pb(nC);
            for (int c = 0; c < nC; ++c) {
                double lo1 = A[c], hi1 = A[c], lo2 = B[c], hi2 = B[c];
                for (int s = 1; s < nS; ++s) {
                    lo1 = std::min(lo1, A[s * nC + c]); hi1 = std::max(hi1, A[s * nC + c]);
                    lo2 = std::min(lo2, B[s * nC + c]); hi2 = std::max(hi2, B[s * nC + c]);
                }
                pa[c] = hi1 - lo1; pb[c] = hi2 - lo2;
            }
            double dab = 0, daa = 0, dbb = 0;
            for (int c = 0; c < nC; ++c) { dab += pa[c] * pb[c]; daa += pa[c] * pa[c]; dbb += pb[c] * pb[c]; }
            if (daa > 1e-12 && dbb > 1e-12) profCos = dab / std::sqrt(daa * dbb);
            const double ma = *std::max_element(pa.begin(), pa.end()), mb = *std::max_element(pb.begin(), pb.end());
            if (ma > 1e-12 && mb > 1e-12) ampRatio = std::min(ma, mb) / std::max(ma, mb);
        }
    }
    out.insert(QStringLiteral("template_cos"), cosv);
    out.insert(QStringLiteral("template_cos_lag0"), cos0);     // before the lag search
    out.insert(QStringLiteral("template_lag"), bestLag);       // samples; != 0: the two are misaligned
    out.insert(QStringLiteral("profile_cos"), profCos);        // per-channel peak-to-peak vectors
    out.insert(QStringLiteral("amp_ratio"), ampRatio);         // smaller / larger largest-channel peak-to-peak
    // ── the waveforms behind the decision, after alignment (compute/mergeshape.h) ──
    // Up to kShapeSpikes spikes of each, evenly spread in time, read from the .spk the
    // view shows.  The matrices travel under "_matrices" (float32, names() order); the
    // curation logger moves them to its .mat sidecar and logs where they are.
    {
        constexpr size_t kShapeSpikes = 1000;
        const std::shared_ptr<const ClusteringSnapshot> snap = currentSnapshot();
        const int nS = nbSamplesInWaveform, nC = nbChannels;
        const size_t nPts = static_cast<size_t>(nS) * static_cast<size_t>(nC);
        auto pick = [&](std::vector<std::pair<double, long>>& r) {
            std::sort(r.begin(), r.end());
            if (r.size() <= kShapeSpikes) return r;
            std::vector<std::pair<double, long>> o; o.reserve(kShapeSpikes);
            for (size_t i = 0; i < kShapeSpikes; ++i) o.push_back(r[i * r.size() / kShapeSpikes]);
            return o;
        };
        auto read = [&](const std::vector<std::pair<double, long>>& r, std::vector<float>& W, std::vector<double>& T) {
            std::vector<int16_t> raw(nPts);
            for (const auto& [t, row] : r) {
                if (!snap || !snap->readSpk(raw.data(), static_cast<qint64>(nPts * sizeof(int16_t)),
                                            static_cast<qint64>(row) * static_cast<qint64>(nPts * sizeof(int16_t))))
                    continue;
                for (int c = 0; c < nC; ++c)            // .spk is sample-major; mergeshape wants channel-major
                    for (int s = 0; s < nS; ++s) W.push_back(static_cast<float>(raw[static_cast<size_t>(s) * nC + c]));
                T.push_back(t);
            }
        };
        const std::vector<std::pair<double, long>> pickA = pick(rowsA), pickB = pick(rowsB);
        std::vector<double> allT(ta); allT.insert(allT.end(), tb.begin(), tb.end());
        std::sort(allT.begin(), allT.end());
        std::vector<float> WA, WB; std::vector<double> TA, TB;
        if (nPts > 0) {
            read(pickA, WA, TA);
            read(pickB, WB, TB);
        }
        const mergeshape::Result R = mergeshape::compute(WA, TA, WB, TB, allT, nS, nC);
        if (R.ok) {
            out.insert(QStringLiteral("aligned_cos"), R.alignedCos);
            out.insert(QStringLiteral("merge_spread_a"), R.spreadA);
            out.insert(QStringLiteral("merge_spread_b"), R.spreadB);
            out.insert(QStringLiteral("align_shift_mean_a"), R.shiftMeanA);
            out.insert(QStringLiteral("align_shift_sd_a"), R.shiftSdA);
            out.insert(QStringLiteral("align_shift_mean_b"), R.shiftMeanB);
            out.insert(QStringLiteral("align_shift_sd_b"), R.shiftSdB);
            out.insert(QStringLiteral("shape_n_a"), static_cast<qlonglong>(R.usedA));
            out.insert(QStringLiteral("shape_n_b"), static_cast<qlonglong>(R.usedB));
            QVariantList nm;                            // QVariantList: the logger writes it as a JSON array
            for (const auto& x : mergeshape::names()) nm << QString::fromStdString(x);
            out.insert(QStringLiteral("mat_names"), nm);
            out.insert(QStringLiteral("mat_shape"), QVariantList{static_cast<int>(nm.size()), nS, nC});
            // What the axes are: the channels in column order (global ADC numbers, placed on the
            // probe by the log's SESSION_CONTEXT "probe" record), the samples' rate (super-sampled
            // when such a space is shown), the peak sample (0-based), and raw .spk units.
            QVariantList chs;
            for (int c : currentChannels) chs << c;
            out.insert(QStringLiteral("mat_channels"), chs);
            out.insert(QStringLiteral("mat_sample_rate"), samplingRate * std::max(1, supersampleFactorInUse));
            out.insert(QStringLiteral("mat_peak_index"), peakPositionInWaveform - 1);
            out.insert(QStringLiteral("mat_units"), QStringLiteral("adc"));
            QByteArray blob(reinterpret_cast<const char*>(R.mats.data()),
                            static_cast<qsizetype>(R.mats.size() * sizeof(float)));
            // The same spikes in every other waveform file of the group: one block each, after
            // the shown space's, described in "mat_spaces" (offsets relative to mat_offset).
            QVariantList spaces;
            spaces << QVariantMap{
                { QStringLiteral("space"), QStringLiteral("shown") },
                { QStringLiteral("rel_offset"), 0 },
                { QStringLiteral("shape"), QVariantList{static_cast<int>(nm.size()), nS, nC} },
                { QStringLiteral("sample_rate"), samplingRate * std::max(1, supersampleFactorInUse) },
                { QStringLiteral("peak_index"), peakPositionInWaveform - 1 },
                { QStringLiteral("aligned_cos"), R.alignedCos },
                { QStringLiteral("merge_spread_a"), R.spreadA },
                { QStringLiteral("merge_spread_b"), R.spreadB },
            };
            for (const PairShapeSource& src : more) {
                const int mS = src.nSamples;
                const size_t mPts = static_cast<size_t>(mS) * static_cast<size_t>(nC);
                QFile f(src.path);
                if (mS <= 0 || !f.open(QIODevice::ReadOnly)) continue;
                const qint64 recBytes = static_cast<qint64>(mPts * sizeof(int16_t));
                std::vector<int16_t> raw(mPts);
                auto readFile = [&](const std::vector<std::pair<double, long>>& r,
                                    std::vector<float>& W, std::vector<double>& T) {
                    for (const auto& [t, row] : r) {
                        if (!f.seek(static_cast<qint64>(row) * recBytes)
                                || f.read(reinterpret_cast<char*>(raw.data()), recBytes) != recBytes)
                            continue;
                        for (int c = 0; c < nC; ++c)
                            for (int s2 = 0; s2 < mS; ++s2)
                                W.push_back(static_cast<float>(raw[static_cast<size_t>(s2) * nC + c]));
                        T.push_back(t);
                    }
                };
                std::vector<float> XA, XB; std::vector<double> UA, UB;
                readFile(pickA, XA, UA);
                readFile(pickB, XB, UB);
                const mergeshape::Result Q = mergeshape::compute(XA, UA, XB, UB, allT, mS, nC);
                if (!Q.ok) continue;
                spaces << QVariantMap{
                    { QStringLiteral("space"), src.method },
                    { QStringLiteral("spk_method"), src.spkMethod },
                    { QStringLiteral("spk_file"), QFileInfo(src.path).fileName() },
                    { QStringLiteral("rel_offset"), static_cast<qlonglong>(blob.size()) },
                    { QStringLiteral("shape"), QVariantList{static_cast<int>(nm.size()), mS, nC} },
                    { QStringLiteral("sample_rate"), samplingRate * std::max(1, mS / std::max(1, baseNbSamplesInWaveform)) },
                    { QStringLiteral("peak_index"), src.peakIndex },
                    { QStringLiteral("aligned_cos"), Q.alignedCos },
                    { QStringLiteral("merge_spread_a"), Q.spreadA },
                    { QStringLiteral("merge_spread_b"), Q.spreadB },
                };
                blob.append(reinterpret_cast<const char*>(Q.mats.data()),
                            static_cast<qsizetype>(Q.mats.size() * sizeof(float)));
            }
            out.insert(QStringLiteral("mat_spaces"), spaces);
            out.insert(QStringLiteral("_matrices"), blob);
        }
    }
    return out;
}


bool Data::initialize(QFile& featureFile,QFile& clusterFile,long spkFileLength,QString& errorInformation){
    if(!loadClusters(clusterFile,spkFileLength,errorInformation))
        return false;
    if(!loadFeatures(featureFile,errorInformation))
        return false;

    //Fill the first row of spikesByCluster with the row index of the spike,
    //knowing that for the moment the elements of the table are sorted by spike order.
    for(dataType i = 1; i <= nbSpikes; ++ i) (*spikesByCluster)(1,i) = i;

    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);
    QMap<dataType,dataType> clusters;
    dataType max = nbSpikes + 1;
    //Count the number of spikes for each cluster.
    for(dataType i = 1; i < max; ++i) {
        dataType clusterId = (*spikesByCluster)(2,i);
        clusters[clusterId]++;
    }

    //Initialize positions, for each clusterId the value is set to the position of the first spike.
    //Add the cluster user information.
    //The clusters will be sorted by clusterId in spikesByCluster. Initialize clusterInfoMap.
    QMap<dataType,dataType> positions;
    QMap<dataType,dataType>::Iterator iterator;
    int index = 1;
    for(iterator = clusters.begin(); iterator != clusters.end(); ++iterator){
        dataType clusterId = iterator.key();
        positions[clusterId] =  index;
        ClusterUserInformation vClusterUserInformation = clusterUserInformationMap[static_cast<int>(clusterId)];

        clusterInfoMap->insert(clusterId,ClusterInfo(index,iterator.value(),vClusterUserInformation.annotation()));

        index += iterator.value();
    }

    //Reset the clusterUserInformationMap, which is only needed to store the information before writing it to the YAML parameter file.
    clusterUserInformationMap.clear();

    //Fill tmp with the data sorted by cluster and by time (<=> position in the fet file)
    for(dataType i = 1; i < max; ++i){
        dataType clusterId = (*spikesByCluster)(2,i);
        dataType position = positions[clusterId];
        dataType positionInFet = (*spikesByCluster)(1,i);
        (*spikesByClusterTemp)(1,position) = positionInFet;
        (*spikesByClusterTemp)(2,position) = clusterId;
        positions[clusterId] ++;
    }

    //Hand ownership of the freshly built table to the shared pointer; the
    //previous (spike-order) table is released with its last reference.
    spikesByCluster = std::shared_ptr<SortableTable>(spikesByClusterTemp);
    publishSnapshot();


    //Calculate the minimum and maximum for each dimension and store them in
    //dimensionMinima and dimensionMaxima respectively
    QList<int> modifiedClusters;
    minMaxDimensionCalculation(modifiedClusters);
    return true;
}



// ---------------------------------------------------------------------------
// checkClusterInfoMapInvariant — read-only diagnostic.  Verifies that the
// cluster map (clusterInfoMap) agrees with the row table (spikesByCluster, the
// source of truth): every map entry's nbSpikes equals the actual row-table
// count for that id, and every id that has spikes in the row table has a map
// entry.  A partial-commit merge/split/reorder/undo that updates the row table
// but leaves the map stale trips this, and calling it at the common commit
// point (prepareUndo) makes the desync surface at the editing op that caused
// it — named via @p where — instead of much later in a recluster abort.
// Returns true when consistent; warns the first violation and returns false.
bool Data::checkClusterInfoMapInvariant(const char* where) const
{
    if (spikesByCluster == nullptr || clusterInfoMap == nullptr) return true;
    bool ok = true;

    // Actual per-cluster counts from the row table.  QHash, not QMap: this is a
    // per-SPIKE insertion loop, so the ordered map's log(k) comparison chain is
    // paid 574k times on the reference session and dominates the whole check --
    // 66 ms a pass at 574,121 spikes / 8,736 clusters, against 3 ms hashed.  The
    // function runs three times per committed edit (the committer's entry heal
    // plus prepareUndo's input and post-install probes), so that is ~200 ms of
    // pure bookkeeping on the GUI thread for every edit, and it scales with
    // cluster count exactly where the sessions this tool exists for are worst.
    QHash<dataType,dataType> actual;
    const long nSpk = static_cast<long>(nbSpikes);
    const long sbcCols = spikesByCluster->nbOfColumns();
    const long lim = std::min(nSpk, sbcCols);
    actual.reserve(static_cast<int>(clusterInfoMap->size()) * 2 + 16);
    for (long s = 1; s <= lim; ++s)
        ++actual[(*spikesByCluster)(2, s)];

    // (A) every map entry's count must match the row-table count for that id.
    for (ClusterInfoMap::ConstIterator it = clusterInfoMap->constBegin();
         it != clusterInfoMap->constEnd(); ++it) {
        const long mapN  = static_cast<long>(it.value().nbSpikes());
        const long realN = static_cast<long>(actual.value(it.key(), 0));
        if (mapN != realN) {
            qWarning().nospace() << "[clustermap-invariant] " << where
                << ": cluster " << it.key() << " map count=" << mapN
                << " != row-table count=" << realN << " — first mismatch";
            ok = false;
            break;
        }
    }

    // (B) every id with row-table spikes must have a map entry.
    //
    // `actual` is now unordered, so unlike the QMap this cannot report "the first"
    // offender by walking in id order.  Take the LOWEST offending id instead of
    // whichever the bucket layout happens to yield first: the message is otherwise
    // nondeterministic between runs on identical data, which is precisely the
    // property you need when comparing two runs of a corruption you are chasing.
    if (ok) {
        dataType worst = 0; dataType worstCount = 0; bool found = false;
        for (QHash<dataType,dataType>::ConstIterator it = actual.constBegin();
             it != actual.constEnd(); ++it) {
            if (clusterInfoMap->contains(it.key())) continue;
            if (!found || it.key() < worst) { worst = it.key(); worstCount = it.value(); found = true; }
        }
        if (found) {
            qWarning().nospace() << "[clustermap-invariant] " << where
                << ": cluster " << worst << " has " << worstCount
                << " row-table spikes but no clusterInfoMap entry";
            ok = false;
        }
    }
    return ok;
}


// ---------------------------------------------------------------------------
// resyncClusterInfoMapFromRowTable — in-memory repair of a row-table/cluster-
// map desync, equivalent to a save+reopen round-trip but without touching disk.
//
// spikesByCluster (the row table) is the source of truth; clusterInfoMap is
// derived from it.  A partially-committed merge/split/reorder/undo can leave a
// cluster present in the row table but with a stale 0 count (or no entry) in
// the map, which makes createFeatureFile size a recluster from an empty
// ClusterInfo and write a header-only .fet.  This rebuilds the map from the row
// table exactly the way initialize() does: count per cluster, assign each a
// contiguous ascending-id span, and stable bucket-sort the row table into that
// layout (preserving within-cluster time/fet order — an in-place sort(2) would
// not be stable).  User info (structure/type/id/quality/notes) is kept from the
// existing ClusterInfo where present; a cluster that exists only in the row
// table gets an empty one (clusterUserInformationMap is cleared after load, so
// there is no other source — same as it would have after a reopen).
//
// Dimension minima/maxima are NOT recomputed: the spikes and their feature
// values are unchanged, only the per-cluster bookkeeping, and the display
// ranges self-correct on the next view refresh.
bool Data::healClusterInfoMapIfDesynced(const char* where)
{
    if(checkClusterInfoMapInvariant(where)) return true;   // already consistent — no-op
    qWarning().nospace() << "[clustermap-selfheal] " << where
        << ": clusterInfoMap disagrees with the row table on entry — rebuilding the "
           "map and normalising the row-table layout from the authoritative per-spike "
           "cluster assignments before this edit builds its table.";
    resyncClusterInfoMapFromRowTable();
    const bool ok = checkClusterInfoMapInvariant(where);
    if(ok)
        qWarning().nospace() << "[clustermap-selfheal] " << where
            << ": repaired — map now consistent with the row table; edit proceeds.";
    else
        qWarning().nospace() << "[clustermap-selfheal] " << where
            << ": STILL inconsistent after rebuild (the row table itself is corrupt) — "
               "prepareUndo will refuse the edit to protect the sort.";
    return ok;
}

void Data::resyncClusterInfoMapFromRowTable()
{
    if (spikesByCluster == nullptr || clusterInfoMap == nullptr) return;

    // Count spikes per cluster from the row table.
    QMap<dataType,dataType> counts;
    for (dataType i = 1; i <= nbSpikes; ++i)
        ++counts[(*spikesByCluster)(2, i)];

    // Assign contiguous spans in ascending cluster-id order; preserve user info.
    QMap<dataType,dataType> positions;
    ClusterInfoMap rebuilt;
    dataType index = 1;
    for (QMap<dataType,dataType>::ConstIterator it = counts.constBegin();
         it != counts.constEnd(); ++it) {
        const dataType id = it.key();
        const dataType n  = it.value();
        positions.insert(id, index);
        if (clusterInfoMap->contains(id)) {
            ClusterInfo ci = clusterInfoMap->value(id);   // keeps user info
            ci.setFirstSpikePosition(index);
            ci.setNbSpikes(n);
            rebuilt.insert(id, ci);
        } else {
            rebuilt.insert(id, ClusterInfo(index, n));    // row-table-only cluster
        }
        index += n;
    }

    // Stable bucket-sort the row table into the new layout.
    SortableTable* tmp = new SortableTable();
    tmp->setSize(nbSpikes);
    for (dataType i = 1; i <= nbSpikes; ++i) {
        const dataType id  = (*spikesByCluster)(2, i);
        const dataType pos = positions[id];
        (*tmp)(1, pos) = (*spikesByCluster)(1, i);
        (*tmp)(2, pos) = id;
        ++positions[id];
    }

    {
        QMutexLocker lk(&mutex);
        spikesByCluster = std::shared_ptr<SortableTable>(tmp);
        //A fresh map rather than assigning into the current one: the current
        //map is shared with the published snapshot, which must not change
        //behind the epoch it was published under.
        clusterInfoMap = std::make_shared<ClusterInfoMap>(rebuilt);
    }
    publishSnapshot();
}


bool Data::initialize(QFile& featureFile,QFile& clusterFile,long spkFileLength,const QString& spkName,QFile& parXFile,QFile& parFile,QString& errorInformation){
    this->spkFileName = spkName;
    //Descriptor only: the document redirects to its pending copy right after
    //opening, and that is the version worth holding in memory.
    installSpkReader(spkName, /*inMemory*/ false);
    if(!configure(parXFile, parFile,errorInformation))
        return false;

    if(!initialize(featureFile,clusterFile,spkFileLength,errorInformation))
        return false;

    return true;
}

bool Data::initialize(QFile& featureFile,QFile& clusterFile,long spkFileLength,const QString& spkName,QFile& parFile,int electrodeGroupID,QString& errorInformation){
    this->spkFileName = spkName;
    //Descriptor only: the document redirects to its pending copy right after
    //opening, and that is the version worth holding in memory.
    installSpkReader(spkName, /*inMemory*/ false);

    if(!configure(parFile,electrodeGroupID,errorInformation))
        return false;
    if(!initialize(featureFile,clusterFile,spkFileLength,errorInformation))
        return false;

    return true;
}

bool Data::initialize(QFile& featureFile,long spkFileLength,QString& errorInformation){

    //Determine the number of spikes using the length of the binary spike file
    int sampleSize;
    switch(nbBits){
    case 12:
        sampleSize = 2;
        isTwoBytesRecording = true;
        break;
    case 14:
        sampleSize = 2;
        isTwoBytesRecording = true;
        break;
    case 16:
        sampleSize = 2;
        isTwoBytesRecording = true;
        break;
    case 32:
        sampleSize = 4;
        isTwoBytesRecording = false;
        break;
    default:   //not implemented
        errorInformation = QObject::tr("The number of bits is not supported.");
        return false;
    }
    nbSpikes =  spkFileLength / static_cast<long>(static_cast<long>(nbChannels) * static_cast<long>(nbSamplesInWaveform) * static_cast<long>(sampleSize));
    spikesByCluster->setSize(nbSpikes);

    //As the cluster file does not exist assign all the spikes to cluster 1.
    for(dataType i = 1; i <= nbSpikes; ++ i)
        (*spikesByCluster)(2,i) = 1;

    if(!loadFeatures(featureFile,errorInformation))
        return false;

    //Fill the first row of spikesByCluster with the row index of the spike,
    //knowing that for the moment the elements of the table are sorted by spike order.
    for(dataType i = 1; i <= nbSpikes; ++ i)
        (*spikesByCluster)(1,i) = i;

    clusterInfoMap->insert(1, ClusterInfo(1,nbSpikes));
    publishSnapshot();

    //Calculate the minimum and maximum for each dimension and store them in
    //dimensionMinima and dimensionMaxima respectively
    QList<int> modifiedClusters;
    minMaxDimensionCalculation(modifiedClusters);
    return true;
}

bool Data::initialize(QFile& featureFile,long spkFileLength,const QString& spkName,QFile& parXFile,QFile& parFile,QString& errorInformation){
    this->spkFileName = spkName;
    //Descriptor only: the document redirects to its pending copy right after
    //opening, and that is the version worth holding in memory.
    installSpkReader(spkName, /*inMemory*/ false);
    if(!configure(parXFile, parFile,errorInformation))
        return false;
    if(!initialize(featureFile,spkFileLength,errorInformation)){
        return false;
    }

    return true;
}

bool Data::initialize(QFile& featureFile,long spkFileLength,const QString& spkName,QFile& parFile,int electrodeGroupID,QString& errorInformation){
    this->spkFileName = spkName;
    //Descriptor only: the document redirects to its pending copy right after
    //opening, and that is the version worth holding in memory.
    installSpkReader(spkName, /*inMemory*/ false);

    if(!configure(parFile,electrodeGroupID,errorInformation))
        return false;
    if(!initialize(featureFile,spkFileLength,errorInformation))
        return false;

    return true;
}

void Data::minMaxDimensionCalculation(const QList<int>& modifiedClusters, bool featureValuesChanged){
    //If an undo or redo has started or the cluster 0 has been changed again, do not do any calculation, it will be done on the new data.
    if(undoRedoInProcess || clusterZeroJustModified) return;

    //The mutex protects spikesByCluster and clusterInfoMap so that only one thread can
    //access them at the time.  Both the spike table AND the cluster map are
    //snapshotted here, under the lock, and the long scan below reads ONLY the
    //snapshots.  This matters because the GUI thread can replace the live
    //spikesByCluster / clusterInfoMap pointers (prepareUndo on a cluster
    //reassignment, or undo / redo) while this scan is running.  The previous
    //code snapshotted the spike table into a block-scoped local that was
    //destroyed immediately, then read the live (*spikesByCluster) in the inner
    //loop using offsets taken from the clusterInfoMap snapshot — so after a
    //concurrent pointer swap the offsets and the data came from different
    //tables, giving a stale result or an out-of-bounds read (the swapped-in
    //table generally has a different size/layout).  The undoRedoInProcess /
    //clusterZeroJustModified early-returns only narrow that window; they are
    //never checked inside the per-spike loop, which is long for a high-rate
    //cluster.  Reading a private copy closes the race regardless of timing.
    ClusterInfoMap clusterInfoMapTemp;
    ClusterInfoMap::ConstIterator iterator;
    std::unique_ptr<SortableTable> spikesSnapshot;
    {
        QMutexLocker lk(&mutex);
        spikesSnapshot = std::make_unique<SortableTable>(*spikesByCluster);
        for(iterator = clusterInfoMap->constBegin(); iterator != clusterInfoMap->constEnd(); ++iterator){
            clusterInfoMapTemp.insert(iterator.key(),iterator.value());
        }
    }
    const SortableTable& spikesByClusterTemp = *spikesSnapshot;

    Array<dataType> dimensionMaximaTemp(nbDimensions,1);
    Array<dataType> dimensionMinimaTemp(nbDimensions,1);
    dataType max,min;

    bool init = false;
    if(rowsGivingMinimum.isEmpty()){
        init = true;
        for(int i = 0; i<nbDimensions; ++i){
            rowsGivingMinimum.append(0);
            rowsGivingMaximum.append(0);
        }
    }

    // The givers are FEATURE ROWS, not cluster ids.  Ids made the skip below
    // unsound: any relabel without a recompute -- a plain merge, a renumber --
    // stranded the stored id, and a later edit that removed the renamed
    // cluster's spikes from consideration matched nothing in its modified
    // list, skipped the dimension, and kept an extremum no considered spike
    // attains.  A row survives every relabel; the only question the skip has
    // to answer is whether the extremal spikes THEMSELVES are still outside
    // cluster 0, which one pass over the snapshot answers for all dimensions
    // at once.  Unresolved rows (row 0 placeholders from init) resolve to
    // cluster 0 and conservatively force the rescan.
    QHash<dataType,dataType> giverRowCluster;
    if(!init){
        for(int d = 0; d < nbDimensions; ++d){
            giverRowCluster.insert(rowsGivingMinimum[d], 0);
            giverRowCluster.insert(rowsGivingMaximum[d], 0);
        }
        for(dataType i = 1; i <= nbSpikes; ++i){
            auto it = giverRowCluster.find(spikesByClusterTemp(1,i));
            if(it != giverRowCluster.end()) it.value() = spikesByClusterTemp(2,i);
        }
    }

    //Calculate the minimum and maximum for each dimension and store them in
    //dimensionMinima and dimensionMaxima respectively. The cluster 0 is not taken into account.
    for(int dimension = 1; dimension<nbDimensions; ++dimension){
        //If an undo or redo has started or the cluster 0 has been changed again, stop the calculation.
        if(undoRedoInProcess || clusterZeroJustModified) return;

        max = min = features(1,dimension);

        dataType rowMin = 0;
        dataType rowMax = 0;

        // Skip iff this is a membership-only recompute (a non-empty, 0-free
        // list; an empty list is the callers' request for an unconditional
        // full rescan) AND both extremal spikes are still outside cluster 0 --
        // then no considered value was added or removed, so the stored bounds
        // still hold whatever ids the edit shuffled.
        const dataType gminCluster = init ? 0 : giverRowCluster.value(rowsGivingMinimum[dimension - 1], 0);
        const dataType gmaxCluster = init ? 0 : giverRowCluster.value(rowsGivingMaximum[dimension - 1], 0);
        if(!init && !modifiedClusters.isEmpty() && !modifiedClusters.contains(0)
                && gminCluster != 0 && gmaxCluster != 0
                && !(featureValuesChanged
                     && (modifiedClusters.contains(static_cast<int>(gminCluster))
                         || modifiedClusters.contains(static_cast<int>(gmaxCluster))))){
            // Membership-only edits cannot grow the bounds; a value-changing
            // edit (nudge/realign reprojection) can push a NON-giver cluster's
            // features beyond them.  Scan just the listed clusters and widen.
            // A giver whose own values changed refuses the skip above and falls
            // through to the rescan, which covers the shrink direction.
            dataType keepMin = dimensionMinima(dimension,1);
            dataType keepMax = dimensionMaxima(dimension,1);
            if(featureValuesChanged){
                for(int modified : modifiedClusters){
                    ClusterInfoMap::ConstIterator mi =
                            clusterInfoMapTemp.constFind(static_cast<dataType>(modified));
                    if(mi == clusterInfoMapTemp.constEnd() || mi.key() == 0) continue;
                    const dataType first = mi.value().firstSpikePosition();
                    const dataType last  = first + mi.value().nbSpikes();
                    for(dataType i = first; i < last; ++i){
                        const dataType spikePosition = spikesByClusterTemp(1,i);
                        const dataType v = features(spikePosition,dimension);
                        if(v < keepMin){ keepMin = v; rowsGivingMinimum[dimension - 1] = spikePosition; }
                        if(v > keepMax){ keepMax = v; rowsGivingMaximum[dimension - 1] = spikePosition; }
                    }
                }
            }
            dimensionMinimaTemp(dimension,1) = keepMin;
            dimensionMaximaTemp(dimension,1) = keepMax;
            continue;
        }

        //NB: the iterator iterates on the items sorted by their key
        for(iterator = clusterInfoMapTemp.begin(); iterator != clusterInfoMapTemp.end(); ++iterator){
            dataType clusterId = iterator.key();

            if(clusterId == 0)
                continue;
            dataType firstSpikePosition = iterator.value().firstSpikePosition();
            dataType nbSpikesOfCluster = iterator.value().nbSpikes();
            dataType lastPosition =  firstSpikePosition + nbSpikesOfCluster;

            for(dataType i = firstSpikePosition; i < (lastPosition);++i){
                dataType spikePosition = spikesByClusterTemp(1,i);
                dataType currentSpike = features(spikePosition,dimension);

                if(currentSpike < min){
                    min = currentSpike;
                    rowMin = spikePosition;
                }
                if(currentSpike > max){
                    rowMax = spikePosition;
                    max = currentSpike;
                }

            }

            //If an undo or redo has started or the cluster 0 has been changed again, stop the calculation.
            if(undoRedoInProcess || clusterZeroJustModified) return;
        }
        dimensionMinimaTemp(dimension,1) = min;
        dimensionMaximaTemp(dimension,1) = max;
        rowsGivingMinimum[dimension - 1] = rowMin;
        rowsGivingMaximum[dimension - 1] = rowMax;
    }

    // Time dimension: scan all spikes for the true min and max timestamp.
    // The old shortcut used features(1,...) and features(nbSpikes,...) which
    // are the globally first/last spikes by feature-table index, not by
    // timestamp — causing stale world-window bounds after a nudge.
    {
        dataType tsMin = features(1, nbDimensions);
        dataType tsMax = tsMin;
        for (long k = 2; k <= nbSpikes; ++k) {
            const dataType ts = features(k, nbDimensions);
            if (ts < tsMin) tsMin = ts;
            if (ts > tsMax) tsMax = ts;
        }
        dimensionMinimaTemp(nbDimensions, 1) = tsMin;
        dimensionMaximaTemp(nbDimensions, 1) = tsMax;
    }

    //Update dimensionMinima and dimensionMaxima
    {
        QMutexLocker lk(&mutex);
    dimensionMaxima.setSize(nbDimensions,1);
    dimensionMinima.setSize(nbDimensions,1);
    for(int i = 1; i<=nbDimensions;++i){
        dimensionMinima(i,1) = dimensionMinimaTemp(i,1);
        dimensionMaxima(i,1) = dimensionMaximaTemp(i,1);
    }
    }


}


QList<int> Data::clustersInTimeWindow(long t0, long t1, int minSpikes) const {
    QMutexLocker lk(&mutex);
    QMap<int,int> count;                              // cluster id -> #spikes in [t0,t1]
    const int td = nbDimensions;                      // timestamp = last feature dimension
    const long nSpk = static_cast<long>(nbSpikes);
    for (long s = 1; s <= nSpk; ++s) {
        const long t = static_cast<long>(features(static_cast<int>((*spikesByCluster)(1, s)), td));
        if (t >= t0 && t <= t1)
            count[static_cast<int>((*spikesByCluster)(2, s))] += 1;
    }
    QList<int> out;
    for (QMap<int,int>::const_iterator it = count.constBegin(); it != count.constEnd(); ++it)
        if (it.value() >= minSpikes)
            out.append(it.key());
    return out;
}

bool Data::spikeTimesInRecordingUnits(int clusterId, std::vector<long>& out) const {
    QMutexLocker lk(&mutex);
    out.clear();
    if (!clusterInfoMap->contains(static_cast<dataType>(clusterId))) return false;
    const ClusterInfo info = clusterInfoMap->value(static_cast<dataType>(clusterId));
    const dataType first = info.firstSpikePosition();
    const dataType n     = info.nbSpikes();
    const int td = nbDimensions;                      // timestamp = last feature dimension
    out.reserve(static_cast<size_t>(n));
    for (dataType s = first; s < first + n; ++s)
        out.push_back(static_cast<long>(features(static_cast<int>((*spikesByCluster)(1, s)), td)));
    return true;
}

bool Data::spikeRowsAndTimes(int clusterId, std::vector<int64_t>& rows, std::vector<int64_t>& times) const {
    QMutexLocker lk(&mutex);
    rows.clear();
    times.clear();
    if (!clusterInfoMap->contains(static_cast<dataType>(clusterId))) return false;
    const ClusterInfo info = clusterInfoMap->value(static_cast<dataType>(clusterId));
    const dataType first = info.firstSpikePosition();
    const dataType n     = info.nbSpikes();
    const int td = nbDimensions;                      // timestamp = last feature dimension
    rows.reserve(static_cast<size_t>(n));
    times.reserve(static_cast<size_t>(n));
    for (dataType s = first; s < first + n; ++s) {
        const dataType row = (*spikesByCluster)(1, s);
        rows.push_back(static_cast<int64_t>(row));
        times.push_back(static_cast<int64_t>(features(static_cast<int>(row), td)));
    }
    return true;
}

dataType Data::createNewCluster(const SpikeSelection& selection, const QList <int>& clustersOfOrigin, QList <int>& fromClusters,QList <int>& emptyClusters){
    // Entry self-heal: this builder tiles spikesByClusterTemp straight from the
    // current clusterInfoMap ranges, so a map that already disagrees with the row
    // table on entry would propagate a gap and get the edit dropped by prepareUndo.
    // Repair the map (loudly) from the authoritative per-spike assignments FIRST so
    // the edit builds a consistent table and proceeds.
    healClusterInfoMapIfDesynced("createNewCluster");
    //Set the new cluster number to the biggest existing number plus one
    dataType newClusterId = nextFreeClusterId();
    dataType nbSpikesInNewCluster = 0;

    //Create the variables to store the number of spikes and the position of the last spike
    //for each cluster contributing to the new cluster. This will be used to sort the new cluster.
    QList<dataType> lastPositions;
    QList<dataType> nbOfspikes;

    //The new information about the cluster will be inserted in the table pointed by spikesByClusterTemp
    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);

    //Create a new map which will contain the new information about the position of the clusters
    ClusterInfoMap* clusterInfoMapTemp = new ClusterInfoMap();

    //Iteration on the clusters
    ClusterInfoMap::ConstIterator iterator;
    dataType upperInsertionIndex = 1;
    dataType lowerInsertionIndex = nbSpikes;

    //NB: the iterator iterates on the items sorted by their key
    for(iterator = clusterInfoMap->constBegin(); iterator != clusterInfoMap->constEnd(); ++iterator){
        dataType firstSpikePosition = iterator.value().firstSpikePosition();
        dataType nbSpikesOfCluster = iterator.value().nbSpikes();
        dataType clusterId = iterator.key();

        //if clustersOfOrigin does not contains the current cluster, this cluster is let unchanged
        //and its information is simply copy as is from spikesByCluster to spikesByClusterTemp
        if(!clustersOfOrigin.contains(static_cast<int>(clusterId))){
            //copy the 2 rows of spikesByCluster for the given cluster
            memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            //Construct the new clusterInfoMap
            clusterInfoMapTemp->insert(clusterId,ClusterInfo(upperInsertionIndex,nbSpikesOfCluster,iterator.value().annotation()));
            upperInsertionIndex += nbSpikesOfCluster;
        }
        //Now deal with the clusters which may contain spikes to add to the new cluster
        //<=> spike in the region.
        else{
            //Store the last spike position for the current cluster
            lastPositions.append(nbSpikesInNewCluster + 1);

            dataType updatedClusterPosition = 0;
            bool existUntouchSpike = true;
            dataType newNbSpikesOfCluster = nbSpikesOfCluster;
            dataType lastPosition =  firstSpikePosition + nbSpikesOfCluster;
            dataType lastPositionLessOne =  lastPosition -1;

            for(dataType i = firstSpikePosition; i < lastPosition;++i){
                dataType featuresRowIndex = static_cast<dataType>((*spikesByCluster)(1,i));
                if(selectionContains(selection,featuresRowIndex)){
                    //Add the spike to the new cluster <=> add the row index at the end of spikesByCluster at the lowerInsertionIndex
                    (*spikesByClusterTemp)(1,lowerInsertionIndex) = featuresRowIndex;
                    --lowerInsertionIndex;
                    ++nbSpikesInNewCluster;
                    --newNbSpikesOfCluster;
                }
                else{
                    //Update the position of this cluster
                    if(existUntouchSpike){
                        existUntouchSpike = false;
                        updatedClusterPosition = upperInsertionIndex;
                    }
                    //Keep the spike in the current cluster <=> add the row index and the cluster number at the top of spikesByCluster at the upperInsertionIndex
                    (*spikesByClusterTemp)(1,upperInsertionIndex) = featuresRowIndex;
                    (*spikesByClusterTemp)(2,upperInsertionIndex) = (*spikesByCluster)(2,i);
                    ++upperInsertionIndex;
                }

                if(i == (lastPositionLessOne)){
                    if(newNbSpikesOfCluster < nbSpikesOfCluster){
                        //Store the number of spikes coming from the current cluster
                        nbOfspikes.append(nbSpikesOfCluster - newNbSpikesOfCluster);

                        //update fromClusters if at least one spike from that cluster was in the region
                        fromClusters.append(static_cast<int>(clusterId));
                    }
                    //No spike has been move to the new cluster, remove the last entry in lastPositions.
                    else lastPositions.pop_back();

                    //Construct the insertion of the current cluster in the new clusterInfoMap if
                    // the number of spikes is more than zero
                    if(newNbSpikesOfCluster >0)clusterInfoMapTemp->insert(clusterId,ClusterInfo(updatedClusterPosition,newNbSpikesOfCluster,iterator.value().annotation()));
                    else emptyClusters.append(static_cast<int>(clusterId));
                }
            }
        }
    }

    //If some spikes have been taken from the cluster 0, the max and min
    // dimensions have to be recalculated. If minMaxThread is running, clusterZeroJustModified will
    //inform it that it has to stop (the computation will be done again on the new data).
    if(fromClusters.contains(0)) clusterZeroJustModified = true;

    //For the new cluster, only the row index has been inserted in spikesByClusterTemp,
    //now the cluster number is updated at once for all the spikes of the new cluster
    dataType startInsertion =  lowerInsertionIndex + 1;
    for(dataType i = 0; i<nbSpikesInNewCluster;++i) (*spikesByClusterTemp)(2,startInsertion + i) = newClusterId;

    if(nbSpikesInNewCluster > 0){
        //Construct the insertion of the new cluster in the new clusterInfoMap
        clusterInfoMapTemp->insert(newClusterId,ClusterInfo(lowerInsertionIndex + 1,nbSpikesInNewCluster));

        //Sort the spikes of the newly created cluster.
        sortCluster(clusterInfoMapTemp,spikesByClusterTemp,newClusterId,lastPositions,nbOfspikes,-1);


        //Deal with the undo mechanism
        bool dimChanged = fromClusters.contains(0);
        prepareUndo(spikesByClusterTemp,clusterInfoMapTemp,dimChanged);

        //If some spikes have been taken from the cluster 0, the max and min
        // dimensions have to be recalculated. If minMaxThread is running, the call
        //will wait until it finishes before starting the thread again.
        if(dimChanged){
            restartDimensionExtrema(fromClusters);
        }

        //No source-cluster cache walk (epoch-snapshot step 8): prepareUndo()
        //above already published the post-edit epoch, and its carry-forward is
        //content-exact — the clusters that lost spikes were never carried, so
        //the historical drop re-removed entries the new stores did not hold.

        return newClusterId;
    }
    //return 0 if no new cluster have been created
    //safe as cluster 0 (artifact) can never be created that way
    //(prepareUndo took no ownership of the temporary tables: free them.)
    delete spikesByClusterTemp;
    delete clusterInfoMapTemp;
    return 0;
}

QMap<int,int> Data::createNewClusters(const SpikeSelection& selection, const QList <int>& clustersOfOrigin,QList <int>& emptyClusters){
    // Entry self-heal (see createNewCluster): repair a pre-existing map/row-table
    // desync before the multi-cluster split tiles its table, so the edit proceeds.
    healClusterInfoMapIfDesynced("createNewClusters");
    QMap<int,int> fromToClusterIds;
    QMap<int,int> fromToNewClusterIds;
    ClusterInfoMap clusterInfoMapTemp; //used in the first part of the function
    int nbNewClusters = 0;
    int nbMaxNewClusters = clustersOfOrigin.size();

    //Set the new cluster number to the biggest existing number plus nbMaxNewClusters.
    //The number will be decremented before being used, and the number will be corrected at the end once the
    //number of really created clusters will be known (the biggest clusterId is store at the bottom of spikesByClusterTemp).
    dataType newClusterId = highestIdForAllocation() + nbMaxNewClusters;

    //Create the variables to store the number of spikes and the position of the first spike
    //for each cluster contributing to a new cluster. This will be used to sort the new clusters.
    QList< QList<dataType> > firstPositions;
    QList< QList<dataType> > nbOfspikes;

    //The new information about the cluster will be inserted in the table pointed by spikesByClusterTemp
    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);

    //Iteration on the clusters
    ClusterInfoMap::ConstIterator iterator;
    dataType upperInsertionIndex = 1;
    dataType lowerInsertionIndex = nbSpikes;

    //NB: the iterator iterates on the items sorted by their key
    for(iterator = clusterInfoMap->constBegin(); iterator != clusterInfoMap->constEnd(); ++iterator){
        dataType firstSpikePosition = iterator.value().firstSpikePosition();
        dataType nbSpikesOfCluster = iterator.value().nbSpikes();
        dataType clusterId = iterator.key();

        //if clustersOfOrigin does not contains the current cluster, this cluster is let unchanged
        //and its information is simply copy as is from spikesByCluster to spikesByClusterTemp
        if(!clustersOfOrigin.contains(static_cast<int>(clusterId))){
            //copy the 2 rows of spikesByCluster for the given cluster
            memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            //Construct the new clusterInfoMap
            clusterInfoMapTemp.insert(clusterId,ClusterInfo(upperInsertionIndex,nbSpikesOfCluster,iterator.value().annotation()));
            upperInsertionIndex += nbSpikesOfCluster;
        }
        //Now deal with the clusters which may contain spikes to add to a new cluster <=> spike in the region.
        //If a cluster contain spikes in the region, a new cluster is created
        else{
            dataType nbSpikesInNewCluster = 0;
            dataType updatedClusterPosition = 0;
            bool existUntouchSpike = true;
            dataType newNbSpikesOfCluster = nbSpikesOfCluster;
            dataType lastPosition =  firstSpikePosition + nbSpikesOfCluster;
            dataType lastPositionLessOne =  lastPosition -1;

            //Create the variables to store the number of spikes and the position of the last spike
            //for the new cluster contributing to the new cluster. This will be used to sort the new cluster.
            QList<dataType> currentFirstPositions;
            QList<dataType> currentNbOfspikes;

            //Store the last spike position for the current cluster.
            currentFirstPositions.append(1);

            for(dataType i = firstSpikePosition; i < lastPosition;++i){
                dataType featuresRowIndex = (*spikesByCluster)(1,i);
                if(selectionContains(selection,featuresRowIndex)){
                    //Add the spike to the new cluster <=> add the row index at the end of spikesByCluster at the lowerInsertionIndex
                    (*spikesByClusterTemp)(1,lowerInsertionIndex) = featuresRowIndex;

                    --lowerInsertionIndex;
                    ++nbSpikesInNewCluster;
                    newNbSpikesOfCluster --;
                }
                else{
                    //Update the position of this cluster
                    if(existUntouchSpike){
                        existUntouchSpike = false;
                        updatedClusterPosition = upperInsertionIndex;
                    }
                    //Keep the spike in the current cluster <=> add the row index and the cluster number at the top of spikesByCluster at the upperInsertionIndex
                    (*spikesByClusterTemp)(1,upperInsertionIndex) = featuresRowIndex;
                    (*spikesByClusterTemp)(2,upperInsertionIndex) = (*spikesByCluster)(2,i);
                    ++upperInsertionIndex;
                }

                if(i == (lastPositionLessOne)){
                    //Construct the insertion of the current cluster in the new clusterInfoMap if
                    // the number of spikes is more than zero.
                    //Copy the spikes back to spikesByCluster.
                    if(newNbSpikesOfCluster > 0){
                        clusterInfoMapTemp.insert(clusterId,ClusterInfo(updatedClusterPosition,newNbSpikesOfCluster,iterator.value().annotation()));
                    }
                    else emptyClusters.append(static_cast<int>(clusterId));

                    //If at least one spike from that cluster was in the region, a new cluster will be created
                    if(nbSpikesInNewCluster > 0){
                        //Store the number of spikes of the new cluster.
                        currentNbOfspikes.append(nbSpikesInNewCluster);
                        //Store the information to later sort the new cluster.
                        firstPositions.append(currentFirstPositions);
                        nbOfspikes.append(currentNbOfspikes);


                        ++nbNewClusters;
                        //update fromToClusterIds
                        fromToClusterIds.insert(static_cast<int>(clusterId),static_cast<int>(newClusterId));
                        //Construct the insertion of the newly created cluster with a temporarily clusterId
                        clusterInfoMapTemp.insert(newClusterId,ClusterInfo(lowerInsertionIndex + 1,nbSpikesInNewCluster));
                        //decrement the cluster id for the next cluster to be created
                        --newClusterId;
                    }
                }
            }
        }
    }

    //If some spikes have been taken from the cluster 0, the max and min
    // dimensions have to be recalculated. If minMaxThread is running, clusterZeroJustModified will
    //inform it that it has to stop (the computation will be done again on the new data).
    if(fromToClusterIds.contains(0)) clusterZeroJustModified = true;


    //Create a new map which will contain the new information about the position of the clusters
    ClusterInfoMap* clusterInfoMapTemp2 = new ClusterInfoMap(clusterInfoMapTemp);

    //Update the information on the new clusters,renumber them with the good number now that
    //we know how many clusters have been created.
    if(nbNewClusters > 0){
        int shift =  nbMaxNewClusters - nbNewClusters;

        QList<int> keys = fromToClusterIds.keys();

        //Iteration on the fromToClusterIds
        for(int i = keys.size() - 1; i >= 0; --i){
            int oldCluster = keys[i];
            int clusterToCreate = fromToClusterIds[oldCluster];

            int renumberedId = clusterToCreate - shift;
            fromToNewClusterIds.insert(oldCluster,renumberedId);
            ClusterInfo clusterInfo = clusterInfoMapTemp[clusterToCreate];
            dataType firstSpikePosition = clusterInfo.firstSpikePosition();
            dataType nbSpikesOfCluster = clusterInfo.nbSpikes();

            clusterInfoMapTemp2->remove(clusterToCreate);
            clusterInfoMapTemp2->insert(renumberedId,clusterInfo);

            //For the new cluster, only the row index has been inserted in spikesByClusterTemp,
            //now the cluster number is updated at once for all the spikes of the new cluster
            for(dataType s = 0; s<nbSpikesOfCluster;++s)
                (*spikesByClusterTemp)(2,firstSpikePosition + s) = renumberedId;
        }


        //Sort the spikes of the newly created clusters, the information to do so have been store in the 2 lists
        //firstPositions and nbOfspikes by increasing Id of the cluster of origin.
        //NB: the iterator iterates on the items sorted by their key, here from fromToNewClusterIds
        QMap<int,int>::Iterator newIdIterator;
        int i = 0;
        for(newIdIterator = fromToNewClusterIds.begin(); newIdIterator != fromToNewClusterIds.end(); ++newIdIterator){
            sortCluster(clusterInfoMapTemp2,spikesByClusterTemp,newIdIterator.value(),firstPositions[i],nbOfspikes[i],-1);
            ++i;
        }


        //Deal with the undo mechanism.
        bool dimChanged = fromToNewClusterIds.contains(0);
        prepareUndo(spikesByClusterTemp,clusterInfoMapTemp2,dimChanged);

        //If some spikes have been taken from the cluster 0, the max and min
        // dimensions have to be recalculated. If minMaxThread is running, the call
        //will wait until it finishes before starting the thread again.
        if(dimChanged){
            //If the minMaxThread has not finish, wait until it is done
            minMaxThread->wait();
            //Reset the flag to false so the minMaxThread can do the computation
            // (restartDimensionExtrema keeps setModifiedClusters before start(),
            // which this site's comment was there to guarantee.)
            restartDimensionExtrema(fromToNewClusterIds.keys());
        }

        //No cache walk anymore (epoch-snapshot steps 3b and 4): these
        //clusters' spike rows changed, so publishSnapshot's carry-forward
        //already left their waveform entries and correlogram pairs behind
        //in the previous epoch.
    } else {
        //Nothing created: prepareUndo took no ownership of the temporaries.
        delete spikesByClusterTemp;
        delete clusterInfoMapTemp2;
    }
    return fromToNewClusterIds;
}


// ---------------------------------------------------------------------------
// Data::integrateBasinLabeling
//
// Refactor target: mirrors the recluster pipeline.  All spikes from
// `clustersToRecluster` are expected to have a basin label in
// `featureRowToBasin` (>= 1).  Internally we populate the same
// `reclusteringSpikesByCluster` table that createFeatureFile uses, then
// rewrite its second column with `basinLabel + highestClusterId` (the
// same offsetting `loadReclusteredClusters` does for KlustaKwik output),
// and finally hand off to `integrateReclusteredClusters` which rebuilds
// the spike table and pushes the undo entry.
//
// Side-effects: same as recluster — source clusters are dissolved
// (their old IDs disappear), new IDs land strictly after the previous
// highest cluster ID, single undo step covers the whole operation.
// ---------------------------------------------------------------------------
bool Data::integrateBasinLabeling(QList<int>& clustersToRecluster,
                                   const QHash<dataType,int>& featureRowToBasin,
                                   QList<int>& newClusterList)
{
    // Entry self-heal (see createNewCluster): repair a pre-existing map/row-table
    // desync before watershed integration rebuilds its table.  The per-cluster
    // presence check below still guards a missing input id.
    healClusterInfoMapIfDesynced("integrateBasinLabeling");

    // 1. Mirror createFeatureFile's first half: bucket all spikes from
    //    clustersToRecluster into reclusteringSpikesByCluster.

    // Sanity check: every input cluster must be present in clusterInfoMap.
    // Without this, default-constructed ClusterInfo's nbSpikes=0 would
    // silently drop the cluster from basin labeling — the bucket loop
    // would skip its spikes (memcpy 0 bytes), the basin map would still
    // contain row indices for those skipped spikes, and the column-2
    // rewrite at step 2 would either find no entry for the skipped row
    // (triggering the "no basin label" qWarning + abort) or, worse,
    // assign labels to rows belonging to a still-existing cluster.
    // Catch the desync at the entry instead of letting it cascade.
    for (int cid : clustersToRecluster) {
        if (!clusterInfoMap->contains(static_cast<dataType>(cid))) {
            qWarning("integrateBasinLabeling: cluster %d is in the input "
                     "list but absent from clusterInfoMap "
                     "(spikesByCluster ↔ clusterInfoMap desync) — "
                     "aborting basin labeling.  Save the session and "
                     "re-open to resync.", cid);
            return false;
        }
    }

    dataType reclusteringNbSpikes = 0;
    for (int cid : clustersToRecluster) {
        ClusterInfo info = clusterInfoMap->value(static_cast<dataType>(cid));
        reclusteringNbSpikes += info.nbSpikes();
    }
    reclusteringSpikesByCluster.setSize(reclusteringNbSpikes);

    dataType upperInsertionIndex = 1;
    for (int cid : clustersToRecluster) {
        ClusterInfo info             = clusterInfoMap->value(static_cast<dataType>(cid));
        const dataType firstSpikePos = info.firstSpikePosition();
        const dataType nbSpikesOfCl  = info.nbSpikes();
        memcpy(&(reclusteringSpikesByCluster)(1, upperInsertionIndex),
               &(*spikesByCluster)(1, firstSpikePos),
               nbSpikesOfCl * sizeof(dataType));
        // Don't bother memcpy'ing column 2 — we're going to rewrite it
        // from the basin map below.
        upperInsertionIndex += nbSpikesOfCl;
    }

    // 2. Rewrite column 2 with `basin + highestId`, mirroring
    //    loadReclusteredClusters' offsetting of KlustaKwik output.
    const dataType highestId = highestIdForAllocation();
    for (dataType i = 1; i <= reclusteringNbSpikes; ++i) {
        const dataType row = reclusteringSpikesByCluster(1, i);
        const auto it      = featureRowToBasin.find(row);
        if (it == featureRowToBasin.end()) {
            qWarning("integrateBasinLabeling: feature row %lld has no basin "
                     "label — caller must label every spike (use a residual "
                     "label for unassigned points)",
                     static_cast<long long>(row));
            reclusteringSpikesByCluster.setSize(0, true);
            return false;
        }
        reclusteringSpikesByCluster(2, i) =
            static_cast<dataType>(it.value()) + highestId;
    }

    // 3. Hand off to the existing integrate path.  This reads
    //    reclusteringSpikesByCluster, rebuilds the spike table,
    //    populates `newClusterList` with the freshly-allocated IDs, and
    //    calls prepareUndo internally.  We pass an empty QFile because
    //    integrateReclusteredClusters' first action would have been to
    //    call loadReclusteredClusters — but we've already done that
    //    work in step 2.  Refactor TODO: split integrateReclusteredClusters
    //    into a "load" stage and a "commit" stage so this dummy QFile
    //    isn't needed.  For now, inline the post-load body.
    //
    // We essentially duplicate the post-loadReclusteredClusters portion
    // of integrateReclusteredClusters.  The duplication is regrettable
    // but bounded — if the original ever changes, this needs to track.

    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);
    ClusterInfoMap* clusterInfoMapTemp = new ClusterInfoMap();

    // 3a. Copy untouched clusters.
    upperInsertionIndex = 1;
    for (auto it = clusterInfoMap->constBegin(); it != clusterInfoMap->constEnd(); ++it) {
        const dataType firstSpikePos = it.value().firstSpikePosition();
        const dataType nbSpikesOfCl  = it.value().nbSpikes();
        const dataType clusterId     = it.key();
        if (!clustersToRecluster.contains(static_cast<int>(clusterId))) {
            memcpy(&(*spikesByClusterTemp)(1, upperInsertionIndex),
                   &(*spikesByCluster)(1, firstSpikePos),
                   nbSpikesOfCl * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2, upperInsertionIndex),
                   &(*spikesByCluster)(2, firstSpikePos),
                   nbSpikesOfCl * sizeof(dataType));
            clusterInfoMapTemp->insert(clusterId,
                ClusterInfo(upperInsertionIndex, nbSpikesOfCl));
            upperInsertionIndex += nbSpikesOfCl;
        }
    }

    // 3b. Sort reclustering table by feature-row index for time order
    //     (matches integrateReclusteredClusters line 4717).
    reclusteringSpikesByCluster.sort(1);

    // 3c. Count new clusters; allocate positions; populate
    //     clusterInfoMapTemp with new entries.
    QMap<dataType, dataType> clusters;
    for (dataType i = 1; i <= reclusteringNbSpikes; ++i) {
        const dataType clusterId = reclusteringSpikesByCluster(2, i);
        clusters[clusterId]++;
    }

    QMap<dataType, dataType> positions;
    int index = upperInsertionIndex;
    for (auto cIt = clusters.begin(); cIt != clusters.end(); ++cIt) {
        const dataType clusterId = cIt.key();
        newClusterList.append(static_cast<int>(clusterId));
        positions[clusterId] = index;
        clusterInfoMapTemp->insert(clusterId,
            ClusterInfo(index, cIt.value()));
        index += cIt.value();
    }

    // 3d. Fill the new clusters' spikes.
    for (dataType i = 1; i <= reclusteringNbSpikes; ++i) {
        const dataType clusterId    = reclusteringSpikesByCluster(2, i);
        const dataType position     = positions[clusterId];
        const dataType positionInFet = reclusteringSpikesByCluster(1, i);
        (*spikesByClusterTemp)(1, position) = positionInFet;
        (*spikesByClusterTemp)(2, position) = clusterId;
        positions[clusterId]++;
    }

    reclusteringSpikesByCluster.setSize(0, true);

    const bool dimChanged = clustersToRecluster.contains(0);
    prepareUndo(spikesByClusterTemp, clusterInfoMapTemp, dimChanged);

    if (dimChanged) {
        minMaxThread->wait();
        clusterZeroJustModified = false;
        // The thread reads its modifiedClusters list; without setting it here it
        // re-ran with whatever list the PREVIOUS launch left behind.  A stale
        // list that lacks 0 lets the incremental skip keep old extrema for every
        // dimension whose giver is not in that list -- while this integration
        // just moved cluster 0's spikes INTO consideration, which is exactly the
        // case that demands a full rescan (the list containing 0 forces it).
        restartDimensionExtrema(clustersToRecluster);
    }

    return true;
}


// ---------------------------------------------------------------------------
// Data::splitClusterByKnnVsReferences
// ---------------------------------------------------------------------------
// KNN-classifier-driven N-way split.  For each spike in sourceCluster,
// find its K nearest neighbours in feature space — restricted to the
// reference pool (well-isolated existing clusters, nbSpikes >= minRef).
// Majority-vote the neighbours' cluster IDs.  Spikes sharing the same
// majority-vote reference become one new cluster.  Spikes that fail the
// majority threshold form the "residual" new cluster.
//
// Brute-force KNN (Euclidean over dims 1..nbDimensions-1, OMP-parallel
// over source spikes) — fast enough for typical sessions (source size
// up to ~5k spikes, reference pool ~10k-50k spikes, 20-30 dims).  For
// very large sessions a kd-tree would help; not implemented here.
//
// Source cluster is REMOVED if all its spikes get reassigned to new
// clusters; otherwise it keeps whatever spikes ended up below the
// per-label minimum size AND below the residual minimum size.
// ---------------------------------------------------------------------------
bool Data::splitClusterByKnnVsReferences(int sourceCluster,
                                          int K,
                                          double majorityThreshold,
                                          int minNewClusterSize,
                                          int minRefClusterSize,
                                          QList<int>& newClusters,
                                          QList<int>& matchedReferences,
                                          QList<int>& emptiedClusters,
                                          QString& errorMessage,
                                          const QList<int>* allowedReferences)
{
    // Entry self-heal (see createNewCluster): repair a pre-existing clusterInfoMap /
    // row-table desync before this builder tiles its table, so the edit proceeds
    // rather than being dropped by prepareUndo's net.
    healClusterInfoMapIfDesynced("splitClusterByKnnVsReferences");
    newClusters.clear();
    matchedReferences.clear();
    emptiedClusters.clear();
    errorMessage.clear();

    // ── Validation ──────────────────────────────────────────────────────
    if (!clusterInfoMap->contains(static_cast<dataType>(sourceCluster))) {
        errorMessage = QStringLiteral("source cluster %1 is not registered "
            "in clusterInfoMap").arg(clusterLabel(sourceCluster));
        return false;
    }
    if (K < 2) {
        errorMessage = QStringLiteral("K must be >= 2 (got %1)").arg(K);
        return false;
    }
    if (majorityThreshold < 0.0 || majorityThreshold > 1.0) {
        errorMessage = QStringLiteral("majorityThreshold must be in [0, 1] "
            "(got %1)").arg(majorityThreshold);
        return false;
    }
    if (nbDimensions < 2) {
        errorMessage = QStringLiteral("feature table has < 2 dimensions");
        return false;
    }

    const dataType srcFirst = clusterInfoMap->value(sourceCluster).firstSpikePosition();
    const dataType srcN     = clusterInfoMap->value(sourceCluster).nbSpikes();
    if (srcN < static_cast<dataType>(K + 1)) {
        errorMessage = QStringLiteral("source cluster has %1 spikes, need "
            "at least K+1 = %2").arg(srcN).arg(K + 1);
        return false;
    }

    // ── Build reference pool: well-isolated clusters only ───────────────
    QVector<dataType> refRows;
    QVector<int>      refRowCluster;
    QList<int>        refClusterIds;
    for (auto it = clusterInfoMap->constBegin(); it != clusterInfoMap->constEnd(); ++it) {
        const int cid = static_cast<int>(it.key());
        if (cid == sourceCluster) continue;
        if (cid <= 1) continue;                       // skip artifact + MUA
        if (protectsReserved && isReservedClusterId(it.key())) continue;  // a reserved chunk cluster is no unit
        // Caller-restricted pool: a null list means every cluster of this
        // layer is eligible (the historical behaviour); a list restricts the
        // classifiers to its members -- the child scope passes its children so
        // a child split votes against the scope, not the whole session.
        if (allowedReferences && !allowedReferences->contains(cid)) continue;
        const dataType nSpk = it.value().nbSpikes();
        if (nSpk < minRefClusterSize) continue;
        refClusterIds.append(cid);
        const dataType fp = it.value().firstSpikePosition();
        for (dataType i = fp; i < fp + nSpk; ++i) {
            const dataType r = (*spikesByCluster)(1, i);
            if (r >= 1 && r <= nbSpikes) {
                refRows.append(r);
                refRowCluster.append(cid);
            }
        }
    }
    if (refClusterIds.isEmpty()) {
        errorMessage = QStringLiteral("no reference clusters meet "
            "minRefClusterSize = %1 (excluding source, artifact, MUA). "
            "Lower the threshold or label more clusters first.")
            .arg(minRefClusterSize);
        return false;
    }
    if (refRows.size() < K) {
        errorMessage = QStringLiteral("reference pool has %1 spikes "
            "across %2 clusters, fewer than K = %3")
            .arg(refRows.size()).arg(refClusterIds.size()).arg(K);
        return false;
    }

    // ── Extract feature vectors into a flat float buffer ────────────────
    // Cache-friendly layout: row r's features at &featBuf[(r-1)*nDims].
    const int nDimsForKnn = nbDimensions - 1;          // exclude timestamp
    QVector<float> featBuf(static_cast<qsizetype>(nbSpikes) * nDimsForKnn);
    for (dataType r = 1; r <= nbSpikes; ++r) {
        float* dst = &featBuf[(r - 1) * nDimsForKnn];
        for (int d = 0; d < nDimsForKnn; ++d)
            dst[d] = static_cast<float>(features(r, d + 1));
    }

    // ── Collect source spike feature-row indices ────────────────────────
    QVector<dataType> srcRows;
    srcRows.reserve(srcN);
    for (dataType i = srcFirst; i < srcFirst + srcN; ++i)
        srcRows.append((*spikesByCluster)(1, i));

    // ── KNN search per source spike (OMP-parallel over source) ──────────
    QVector<int> spikeLabel(srcRows.size(), -1);       // -1 = ambiguous
    const int    voteMinCount = static_cast<int>(
        std::ceil(majorityThreshold * static_cast<double>(K)));

    #pragma omp parallel for schedule(dynamic, 16)
    for (qsizetype si = 0; si < srcRows.size(); ++si) {
        const dataType targetRow = srcRows[si];
        const float*   tFeat     = &featBuf[(targetRow - 1) * nDimsForKnn];

        typedef std::pair<float, int> HeapEntry;
        std::priority_queue<HeapEntry> heap;

        const qsizetype nRef = refRows.size();
        for (qsizetype ri = 0; ri < nRef; ++ri) {
            const dataType refRow = refRows[ri];
            const float*   rFeat  = &featBuf[(refRow - 1) * nDimsForKnn];
            float d = 0.0f;
            for (int j = 0; j < nDimsForKnn; ++j) {
                const float diff = tFeat[j] - rFeat[j];
                d += diff * diff;
            }
            if (static_cast<int>(heap.size()) < K) {
                heap.push({d, static_cast<int>(ri)});
            } else if (d < heap.top().first) {
                heap.pop();
                heap.push({d, static_cast<int>(ri)});
            }
        }

        QHash<int, int> tally;
        while (!heap.empty()) {
            tally[refRowCluster[heap.top().second]]++;
            heap.pop();
        }

        int bestId = -1, bestCount = 0;
        for (auto it = tally.begin(); it != tally.end(); ++it) {
            if (it.value() > bestCount) {
                bestCount = it.value();
                bestId    = it.key();
            }
        }
        spikeLabel[si] = (bestCount >= voteMinCount) ? bestId : -1;
    }

    // ── Partition source spikes by label ────────────────────────────────
    // QMap (not QHash) — deterministic ascending iteration order so the
    // resulting new clusters get matched to references in refId order.
    QMap<int, QList<dataType>> partitions;
    for (qsizetype si = 0; si < srcRows.size(); ++si)
        partitions[spikeLabel[si]].append(srcRows[si]);

    // Per-label minimum-size: small per-label partitions fold into the
    // ambiguous residual.  If the residual itself doesn't meet the
    // threshold, its spikes stay in the source cluster.
    QList<dataType> ambiguousFloor;
    if (partitions.contains(-1)) {
        ambiguousFloor = partitions.take(-1);
    }
    for (auto it = partitions.begin(); it != partitions.end(); ) {
        if (it.value().size() < minNewClusterSize) {
            ambiguousFloor.append(it.value());
            it = partitions.erase(it);
        } else {
            ++it;
        }
    }
    QSet<dataType> keepInSource;
    if (ambiguousFloor.size() >= minNewClusterSize) {
        partitions[-1] = ambiguousFloor;
    } else {
        for (dataType r : ambiguousFloor)
            keepInSource.insert(r);
    }

    if (partitions.isEmpty()) {
        errorMessage = QStringLiteral("no new clusters meet "
            "minNewClusterSize = %1 — try a smaller K, lower "
            "majorityThreshold, or lower minNewClusterSize")
            .arg(minNewClusterSize);
        return false;
    }

    // ── Allocate new cluster IDs ────────────────────────────────────────
    int nextId = static_cast<int>(highestIdForAllocation()) + 1;
    // Real-reference labels first (ascending refId), residual (-1) last
    QList<int> labelsInOrder;
    for (auto it = partitions.constBegin(); it != partitions.constEnd(); ++it)
        if (it.key() != -1) labelsInOrder.append(it.key());
    std::sort(labelsInOrder.begin(), labelsInOrder.end());
    if (partitions.contains(-1)) labelsInOrder.append(-1);

    QHash<int, int> labelToNewId;
    for (int lbl : labelsInOrder) {
        const int nid = nextId++;
        labelToNewId.insert(lbl, nid);
        newClusters.append(nid);
        matchedReferences.append(lbl);                 // -1 for residual
    }

    // ── Build new spikesByCluster + clusterInfoMap ──────────────────────
    SortableTable*  newSpk  = new SortableTable();
    ClusterInfoMap* newInfo = new ClusterInfoMap();
    newSpk->setSize(nbSpikes);

    dataType pos = 1;

    for (auto it = clusterInfoMap->constBegin(); it != clusterInfoMap->constEnd(); ++it) {
        const dataType cid      = it.key();
        const dataType firstPos = it.value().firstSpikePosition();
        const dataType nSpk     = it.value().nbSpikes();

        if (cid == static_cast<dataType>(sourceCluster)) {
            const dataType clStart = pos;
            dataType kept = 0;
            for (dataType i = firstPos; i < firstPos + nSpk; ++i) {
                const dataType row1 = (*spikesByCluster)(1, i);
                if (keepInSource.contains(row1)) {
                    (*newSpk)(1, pos) = row1;
                    (*newSpk)(2, pos) = cid;
                    ++pos;
                    ++kept;
                }
            }
            if (kept > 0) {
                newInfo->insert(cid,
                    ClusterInfo(clStart, kept,
                                it.value().annotation()));
            } else {
                emptiedClusters.append(sourceCluster);
            }
        } else {
            // Other clusters: copy unchanged.
            const dataType clStart = pos;
            for (dataType i = firstPos; i < firstPos + nSpk; ++i) {
                (*newSpk)(1, pos) = (*spikesByCluster)(1, i);
                (*newSpk)(2, pos) = cid;
                ++pos;
            }
            if (nSpk > 0) {
                newInfo->insert(cid,
                    ClusterInfo(clStart, nSpk,
                                it.value().annotation()));
            }
        }
    }

    // Append new clusters at the tail, in label-order.  Within each
    // cluster, sort the spike feature-row indices ascending — that
    // matches the time-ordered convention used everywhere else
    // (features are loaded time-sorted; row 1 of spikesByCluster
    // therefore stores .fet row indices in time order).
    for (int lbl : labelsInOrder) {
        const int             newId = labelToNewId[lbl];
        const QList<dataType>& rows = partitions[lbl];
        const dataType clStart = pos;
        std::vector<dataType> rowsSorted(rows.begin(), rows.end());
        std::sort(rowsSorted.begin(), rowsSorted.end());
        for (dataType row : rowsSorted) {
            (*newSpk)(1, pos) = row;
            (*newSpk)(2, pos) = static_cast<dataType>(newId);
            ++pos;
        }
        newInfo->insert(static_cast<dataType>(newId),
                        ClusterInfo(clStart,
                                    static_cast<dataType>(rowsSorted.size())));
    }

    // ── Commit via prepareUndo ──────────────────────────────────────────
    // The reference pool excludes the reserve ids, but nothing at this layer
    // stops cluster 0 arriving as the SOURCE (the doc-side caller only checks
    // clusterHasMembers).  Splitting 0 admits its spikes into the dimension
    // extrema, so gate exactly like splitClusterTwoWays instead of assuming.
    const bool dimChanged = (sourceCluster == 0);
    prepareUndo(newSpk, newInfo, dimChanged);

    if (dimChanged) {
        restartDimensionExtrema(QList<int>{sourceCluster});
    }

    return true;
}





/*
  The deletion of spikes from a cluster means moving those spikes from a given cluster
  to either the cluster 0 or the cluster one.
  The main algorithm is the following:
  Create a temporarily spikesByClusterTemp and clusterInfoMapTemp where the new configuration will be store
  If possible copy the cluster 0 and the destination cluster into the temporarily variables.
  Loop on all the clusters id in decreasing order, except the cluster 0 and the destination cluster (if it is the cluster 1).
  If the cluster is not concern (not currently in the view) copy it as it is. Otherwise loop on each of its spike
  to test if it is in the region, if so copy it a the top of spikesByClusterTemp (where the destination cluster is beeing build)
  otherwise, copy it at the bottom. Create the entry of the current cluster into clusterInfoMapTemp
  Create the entry of the new cluster destination into clusterInfoMapTemp
  There are special cases which have to be taken into account:
  Cluster 0 or cluster 1 does not exist.
  Cluster one is the destination and cluster 0 can contain spikes to be deleted.
 */
void Data::deleteSpikesFromClusters(const SpikeSelection& selection, const QList <int>& clustersOfOrigin, int destinationCluster, QList <int>& fromClusters,QList <int>& emptyClusters){
    // Entry self-heal (see createNewCluster): repair a pre-existing clusterInfoMap /
    // row-table desync before this builder tiles its table, so the edit proceeds
    // rather than being dropped by prepareUndo's net.
    healClusterInfoMapIfDesynced("deleteSpikesFromClusters");
    //The new information about the cluster will be inserted in the table pointed by spikesByClusterTemp
    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);

    //Create the variables to store the number of spikes and the position of the last spike
    //for each cluster contributing to the new cluster and the position of the first spike and the number
    //of spikes for the current cluster destination (cluster 0 or cluster 1).
    //This will be used to sort the new cluster.
    QList<dataType> positions;
    QList<dataType> nbOfspikes;
    dataType firstPosition = 0;
    dataType number = 0;

    //Create a new map which will contain the new information about the position of the clusters
    ClusterInfoMap* clusterInfoMapTemp = new ClusterInfoMap();

    dataType upperInsertionIndex = 1;
    dataType lowerInsertionIndex = nbSpikes + 1;
    dataType nbSpikesInNewCluster = 0;
    dataType nbNewSpikesInNewCluster = 0;
    dataType lastSpikePositionForCurrentClusterPlus1 = 1;
    dataType firstSpikePositionForNewCluster = 1;

    //First process the case of cluster zero and one
    //Zero has to be take care of

    if(destinationCluster == 0){
        //Copy cluster 0 as it is if exists
        if(clusterInfoMap->contains(0)){
            ClusterInfo currentClusterInfo = clusterInfoMap->value(0);
            dataType nbSpikesOfCluster = currentClusterInfo.nbSpikes();
            dataType firstSpikePosition = currentClusterInfo.firstSpikePosition();

            memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));

            //Store the first spike position for the cluster 0
            firstPosition = 1;
            //Store the number of spikes coming from the cluster 0
            number = nbSpikesOfCluster;

            upperInsertionIndex += nbSpikesOfCluster;

            //Initialize the number of spikes for the new cluster one with the information coming
            //from the current one
            firstSpikePositionForNewCluster = firstSpikePosition;
            nbSpikesInNewCluster = nbSpikesOfCluster;
            lastSpikePositionForCurrentClusterPlus1 = upperInsertionIndex;
        }
    }
    if(destinationCluster == 1){
        if(clusterInfoMap->contains(0)){
            ClusterInfo currentClusterInfo = clusterInfoMap->value(0);
            dataType nbSpikesOfCluster = currentClusterInfo.nbSpikes();
            dataType firstSpikePosition = currentClusterInfo.firstSpikePosition();

            //Copy the cluster 0 as it is
            if(!clustersOfOrigin.contains(0)){
                memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
                       &(*spikesByCluster)(1,firstSpikePosition),
                       nbSpikesOfCluster * sizeof(dataType));
                memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
                       &(*spikesByCluster)(2,firstSpikePosition),
                       nbSpikesOfCluster * sizeof(dataType));

                //Construct the new clusterInfoMap
                clusterInfoMapTemp->insert(0,ClusterInfo(upperInsertionIndex,nbSpikesOfCluster));
                upperInsertionIndex += nbSpikesOfCluster;
                //assign the position of the first spike of cluster 1
                firstSpikePositionForNewCluster = nbSpikesOfCluster + 1;
            }
            else{
                //copy the points which are not in the region at the top and
                //copy the points which are in the region at a lower index starting at the number of spikes of the cluster 0
                dataType newNbSpikesOfCluster = nbSpikesOfCluster;
                dataType zeroLowerInsertionIndex =  nbSpikesOfCluster;
                dataType lastPosition =  firstSpikePosition + nbSpikesOfCluster;
                dataType lastPositionLessOne =  lastPosition -1;

                for(dataType i = firstSpikePosition; i < lastPosition;++i){
                    dataType featuresRowIndex = (*spikesByCluster)(1,i);
                    if(selectionContains(selection,featuresRowIndex)){
                        //Add the spike to the new cluster <=> add the row index at the end of spikesByCluster at the lowerInsertionIndex
                        (*spikesByClusterTemp)(1,zeroLowerInsertionIndex) = featuresRowIndex;
                        --zeroLowerInsertionIndex;
                        ++nbSpikesInNewCluster;
                        ++nbNewSpikesInNewCluster;
                        --newNbSpikesOfCluster;
                    }
                    else{
                        //Keep the spike in the current cluster <=> add the row index and the cluster number at the bottom of spikesByCluster at the lowerInsertionIndex
                        (*spikesByClusterTemp)(1,upperInsertionIndex) = featuresRowIndex;
                        (*spikesByClusterTemp)(2,upperInsertionIndex) = (*spikesByCluster)(2,i);
                        ++upperInsertionIndex;
                    }

                    if(i == (lastPositionLessOne)){
                        if(newNbSpikesOfCluster < nbSpikesOfCluster){
                            //Store the last spike position for the cluster 0
                            positions.append(nbSpikesOfCluster - newNbSpikesOfCluster);
                            //Store the number of spikes coming from the cluster 0
                            nbOfspikes.append(nbSpikesOfCluster - newNbSpikesOfCluster);

                            //update fromClusters if at least one spike from cluster 0 was in the region
                            fromClusters.append(0);
                        }
                        //Construct the insertion of the current cluster in the new clusterInfoMap if
                        // the number of spikes is more than zero
                        if(newNbSpikesOfCluster >0)clusterInfoMapTemp->insert(0,ClusterInfo(1,newNbSpikesOfCluster));
                        else emptyClusters.append(0);
                    }
                }
                //For the new cluster, only the row index has been inserted in spikesByClusterTemp,
                //now the cluster number is updated at once for all the spikes of the new cluster coming from cluster 0
                for(dataType i = 0; i<nbNewSpikesInNewCluster;++i) (*spikesByClusterTemp)(2,upperInsertionIndex + i) = destinationCluster;
                firstSpikePositionForNewCluster =  upperInsertionIndex;//when the last spike has been tested upperInsertionIndex =  zeroLowerInsertionIndex+1
                lastSpikePositionForCurrentClusterPlus1 = upperInsertionIndex = firstSpikePositionForNewCluster + nbSpikesInNewCluster;
                //reset nbNewSpikesInNewCluster
                nbNewSpikesInNewCluster = 0;
            }//else
        } //end of exists cluster 0

        if(clusterInfoMap->contains(1)){
            ClusterInfo currentClusterInfo = clusterInfoMap->value(1);
            dataType nbSpikesOfCluster = currentClusterInfo.nbSpikes();
            dataType firstSpikePosition = currentClusterInfo.firstSpikePosition();

            memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));

            //Store the first spike position for the cluster 1
            firstPosition = nbSpikesInNewCluster + 1;
            //Store the number of spikes coming from the cluster 1
            number = nbSpikesOfCluster;

            upperInsertionIndex += nbSpikesOfCluster;

            //Initialize the number of spikes and the starting position for the new cluster one with the information coming
            //from the current one.
            nbSpikesInNewCluster += nbSpikesOfCluster;
            lastSpikePositionForCurrentClusterPlus1 = upperInsertionIndex;
        }
    }

    //process all the other clusters

    //Iteration on the clusters in decreasing order
    QList<dataType> clusters = clusterInfoMap->keys();
    std::sort(clusters.begin(), clusters.end());
    int nbClusters = clusters.size();

    for(int i = nbClusters - 1; i >=0 ; --i){
        dataType clusterId = clusters[i];

        if(clusterId == destinationCluster || clusterId == 0) continue;

        // Single const, non-detaching read (value()); operator[] would
        // copy-on-write-detach the shared map, racing worker-thread reads.
        ClusterInfo currentClusterInfo = clusterInfoMap->value(clusterId);
        dataType firstSpikePosition = currentClusterInfo.firstSpikePosition();
        dataType nbSpikesOfCluster = currentClusterInfo.nbSpikes();
        //The user information of the different clusters.
        const UnitAnnotation annotation = currentClusterInfo.annotation();


        //if clustersOfOrigin does not contains the current cluster, this cluster is let unchanged
        //and its information is simply copy as is from spikesByCluster to spikesByClusterTemp
        if(!clustersOfOrigin.contains(static_cast<int>(clusterId))){
            lowerInsertionIndex -= nbSpikesOfCluster;
            //copy the 2 rows of spikesByCluster for the given cluster
            memcpy(&(*spikesByClusterTemp)(1,lowerInsertionIndex),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,lowerInsertionIndex),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            //Construct the new clusterInfoMap
            clusterInfoMapTemp->insert(clusterId,ClusterInfo(lowerInsertionIndex,nbSpikesOfCluster,annotation));
        }
        //Now deal with the clusters which may contain spikes to add to the new cluster
        //<=> spike in the region. Look up the spikes starting from the last one.
        else{
            dataType newNbSpikesOfCluster = nbSpikesOfCluster;
            dataType lastPosition =  firstSpikePosition - 1;

            for(dataType spikePos = firstSpikePosition + nbSpikesOfCluster - 1; spikePos > lastPosition;--spikePos){
                dataType featuresRowIndex = (*spikesByCluster)(1,spikePos);
                if(selectionContains(selection,featuresRowIndex)){
                    //Add the spike to the new cluster <=> add the row index at the end of spikesByCluster at the lowerInsertionIndex
                    (*spikesByClusterTemp)(1,upperInsertionIndex) = featuresRowIndex;
                    ++upperInsertionIndex;
                    ++nbSpikesInNewCluster;
                    ++nbNewSpikesInNewCluster;
                    --newNbSpikesOfCluster;
                }
                else{
                    //Keep the spike in the current cluster <=> add the row index and the cluster number at the bottom of spikesByCluster at the lowerInsertionIndex
                    --lowerInsertionIndex;
                    (*spikesByClusterTemp)(1,lowerInsertionIndex) = featuresRowIndex;
                    (*spikesByClusterTemp)(2,lowerInsertionIndex) = (*spikesByCluster)(2,spikePos);
                }

                if(spikePos == (firstSpikePosition)){
                    if(newNbSpikesOfCluster < nbSpikesOfCluster){
                        //Store the last spike position for the current cluster
                        positions.append(nbSpikesInNewCluster);
                        //Store the number of spikes coming from the current cluster
                        nbOfspikes.append(nbSpikesOfCluster - newNbSpikesOfCluster);

                        //If the destination cluster is cluster 0,the max and min dimensions have to
                        //be recalculated. If minMaxThread is running, clusterZeroJustModified will
                        //inform it that it has to stop (the computation will be done again on the new data).
                        if(destinationCluster == 0) clusterZeroJustModified = true;

                        //update fromClusters if at least one spike from that cluster was in the region
                        fromClusters.append(static_cast<int>(clusterId));
                    }
                    //Construct the insertion of the current cluster in the new clusterInfoMap if
                    // the number of spikes is more than zero
                    if(newNbSpikesOfCluster >0)clusterInfoMapTemp->insert(clusterId,ClusterInfo(lowerInsertionIndex,newNbSpikesOfCluster,annotation));
                    else emptyClusters.append(static_cast<int>(clusterId));
                }
            }
        }
    }

    //For the new cluster, only the row index has been inserted in spikesByClusterTemp,
    //now the cluster number is updated at once for all the spikes of the new cluster
    for(dataType i = 0; i<nbNewSpikesInNewCluster;++i) (*spikesByClusterTemp)(2,lastSpikePositionForCurrentClusterPlus1 + i) = destinationCluster;

    if(nbSpikesInNewCluster > 0){
        if(clustersOfOrigin.contains(destinationCluster)){
            //update fromClusters for the cluster destination
            fromClusters.append(destinationCluster);
        }
        //Construct the insertion of the new cluster in the new clusterInfoMap
        clusterInfoMapTemp->insert(destinationCluster,ClusterInfo(firstSpikePositionForNewCluster,nbSpikesInNewCluster));

        //Sort the spikes of the newly created cluster.
        sortCluster(clusterInfoMapTemp,spikesByClusterTemp,destinationCluster,positions,nbOfspikes,firstPosition,number);


        //Deal with the undo mechanism.  Spikes crossing the cluster-0 boundary
        //in EITHER direction change the dimension extrema: destination 0 removes
        //spikes from consideration (the sources in the list catch the shrink),
        //and cluster 0 among the ORIGINS -- a lasso over artifact spikes sent to
        //noise -- admits spikes, which the list containing 0 turns into the full
        //rescan they require.  The old gate only looked at the destination.
        bool dimChanged = (destinationCluster == 0) || fromClusters.contains(0);
        prepareUndo(spikesByClusterTemp,clusterInfoMapTemp,dimChanged);

        //If the spikes have been sent to the cluster 0, the max and min
        // dimensions have to be recalculated. If minMaxThread is running, the call
        //will wait until it finishes before starting the thread again.
        if(dimChanged){
            restartDimensionExtrema(fromClusters);
        }

        //No source-cluster cache walk (epoch-snapshot step 8): the publish in
        //prepareUndo() above carried forward only content-identical clusters,
        //so the changed sources and destination already recompute on demand.
    } else {
        //Nothing moved: prepareUndo took no ownership of the temporaries.
        delete spikesByClusterTemp;
        delete clusterInfoMapTemp;
    }
}

void Data::moveClustersToArtifact(QList <int>& clustersToDelete){
    // Entry self-heal (see createNewCluster): repair a pre-existing clusterInfoMap /
    // row-table desync before this builder tiles its table, so the edit proceeds
    // rather than being dropped by prepareUndo's net.
    healClusterInfoMapIfDesynced("moveClustersToArtifact");
    //If clustersToDelete is not empty, the cluster 0 will be modified and the max and min dimensions
    //have to be recalculated. If minMaxThread is running, clusterZeroJustModified will
    //inform it that it has to stop (the computation will be done again on the new data).
    if(clustersToDelete.size() != 0) clusterZeroJustModified = true;

    //The new information about the cluster will be inserted in the table pointed by spikesByClusterTemp
    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);

    //Create a new map which will contain the new information about the position of the clusters
    ClusterInfoMap* clusterInfoMapTemp = new ClusterInfoMap();

    //Create the variables to store the number of spikes and the position of the first spike
    //for each cluster contributing to the new cluster. This will be used to sort the new cluster.
    QList<dataType> positions;
    QList<dataType> nbOfspikes;

    dataType upperInsertionIndex = 1;

    //If the cluster 0 exits copy the the 2 rows of spikesByCluster
    dataType nbSpikesInNewClusterZero;
    dataType nbSpikesInCurrentClusterZero;
    dataType lastSpikePositionForCurrentClusterZeroPlus1;

    if(clusterInfoMap->contains(0)){
        ClusterInfo currentClusterInfo = clusterInfoMap->value(0);
        dataType nbSpikesOfCluster = currentClusterInfo.nbSpikes();
        dataType firstSpikePosition = currentClusterInfo.firstSpikePosition();

        memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
               &(*spikesByCluster)(1,firstSpikePosition),
               nbSpikesOfCluster * sizeof(dataType));
        memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
               &(*spikesByCluster)(2,firstSpikePosition),
               nbSpikesOfCluster * sizeof(dataType));

        upperInsertionIndex += nbSpikesOfCluster;

        //Initialize the number of spikes for the new cluster 0 with the information coming
        //from the current one if it exists
        nbSpikesInNewClusterZero = nbSpikesInCurrentClusterZero = nbSpikesOfCluster;
        lastSpikePositionForCurrentClusterZeroPlus1 = upperInsertionIndex;

        //Store the first spike position for the original cluster 0
        positions.append(1);
        //Store the number of spikes coming from the original cluster 0v
        nbOfspikes.append(nbSpikesOfCluster);
    }
    //cluster 0 does not exist
    else{
        nbSpikesInNewClusterZero = nbSpikesInCurrentClusterZero = 0;
        lastSpikePositionForCurrentClusterZeroPlus1 = upperInsertionIndex;
    }

    //Move the clusters contain in clustersToDelete to cluster 0 and leave the others as they are
    moveClusters(clustersToDelete,spikesByClusterTemp,clusterInfoMapTemp,upperInsertionIndex,nbSpikesInNewClusterZero,0,positions,nbOfspikes);

    //For the new cluster 0, only the row index has been inserted in spikesByClusterTemp,
    //now the cluster number is updated at once for all the new spikes of the new cluster 0
    dataType nbNewSpikesInClusterZero = nbSpikesInNewClusterZero - nbSpikesInCurrentClusterZero;
    for(dataType i = 0; i<nbNewSpikesInClusterZero;++i) (*spikesByClusterTemp)(2,lastSpikePositionForCurrentClusterZeroPlus1 + i) = 0;

    //Construct the entry for cluster 0 in clusterInfoMap
    clusterInfoMapTemp->insert(0,ClusterInfo(1,nbSpikesInNewClusterZero));

    //Sort the spikes of the newly created cluster.
    sortCluster(clusterInfoMapTemp,spikesByClusterTemp,0,positions,nbOfspikes,1,true);


    //Deal with the undo mechanism (dimension always changes when deleting to cluster 0)
    prepareUndo(spikesByClusterTemp,clusterInfoMapTemp,true);

    //The max and min dimensions have to be recalculated.
    restartDimensionExtrema(clustersToDelete);

    //No cache walk at all anymore (epoch-snapshot steps 3b, 4 and 8): the
    //deleted clusters' rows changed exactly like cluster 0's, so the publish
    //in prepareUndo() above left every affected entry behind — the historical
    //per-cluster drop had nothing left to remove.
}


void Data::moveClustersToNoise(QList<int>& clustersToDelete){
    // Entry self-heal (see createNewCluster): repair a pre-existing clusterInfoMap /
    // row-table desync before this builder tiles its table, so the edit proceeds
    // rather than being dropped by prepareUndo's net.
    healClusterInfoMapIfDesynced("moveClustersToNoise");
    //If clustersToDelete contains the cluster 0, the max and min dimensions
    //have to be recalculated. If minMaxThread is running, clusterZeroJustModified will
    //inform it that it has to stop (the computation will be done again on the new data).
    if(clustersToDelete.contains(0)) clusterZeroJustModified = true;

    //The new information about the cluster will be inserted in the table pointed by spikesByClusterTemp
    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);

    //Create a new map which will contain the new information about the position of the clusters
    ClusterInfoMap* clusterInfoMapTemp = new ClusterInfoMap();

    //Create the variables to store the number of spikes and the position of the first spike
    //for each cluster contributing to the new cluster. This will be used to sort the new cluster.
    QList<dataType> positions;
    QList<dataType> nbOfspikes;

    dataType upperInsertionIndex = 1;

    //If the cluster 0 exists and is not a cluster to delete, copy the 2 rows of spikesByCluster.
    // If cluster 1 exists copy the the 2 rows of spikesByCluster
    int i, max;
    if(clusterInfoMap->contains(0) && !clustersToDelete.contains(0)) i = 0;
    else i = 1;
    if(clusterInfoMap->contains(1)) max = 2;
    else max = 1;
    dataType nbSpikesOfCluster = 0;
    dataType firstSpikePosition;
    for(;i<max;++i){
        ClusterInfo currentClusterInfo = clusterInfoMap->value(i);
        nbSpikesOfCluster = currentClusterInfo.nbSpikes();
        firstSpikePosition = currentClusterInfo.firstSpikePosition();

        memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
               &(*spikesByCluster)(1,firstSpikePosition),
               nbSpikesOfCluster * sizeof(dataType));
        memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
               &(*spikesByCluster)(2,firstSpikePosition),
               nbSpikesOfCluster * sizeof(dataType));

        //Construct the new clusterInfoMap, the entry for cluster 1 will be updated later
        clusterInfoMapTemp->insert(i,ClusterInfo(upperInsertionIndex,nbSpikesOfCluster));

        upperInsertionIndex += nbSpikesOfCluster;

        //Store the information on the spikes of the original cluster 1
        if(i == 1){
            //Store the first spike position for the the original cluster 1
            positions.append(1);
            //Store the number of spikes coming from the original cluster 1
            nbOfspikes.append(nbSpikesOfCluster);
        }
    }

    //Initialize the number of spikes for the new cluster one with the information coming
    //from the current one if it exists
    dataType nbSpikesInNewClusterOne;
    dataType nbSpikesInCurrentClusterOne;
    dataType lastSpikePositionForCurrentClusterOnePlus1;
    if(max == 2){
        nbSpikesInNewClusterOne = nbSpikesInCurrentClusterOne = nbSpikesOfCluster; //nbSpikesOfCluster currently contents the info for cluster 1
        lastSpikePositionForCurrentClusterOnePlus1 = upperInsertionIndex; //upperInsertionIndex currently contents the info for cluster 1
    }
    //max == 1 <=> cluster 1 does not exist
    else{
        nbSpikesInNewClusterOne = nbSpikesInCurrentClusterOne = 0;
        lastSpikePositionForCurrentClusterOnePlus1 = upperInsertionIndex;

        //Construct the new clusterInfoMap, the entry for cluster 1 will be updated later
        clusterInfoMapTemp->insert(1,ClusterInfo(upperInsertionIndex,nbSpikesInNewClusterOne));
    }

    //Move the clusters contain in clustersToDelete to cluster 1 and leave the others as they are
    moveClusters(clustersToDelete,spikesByClusterTemp,clusterInfoMapTemp,upperInsertionIndex,nbSpikesInNewClusterOne,1,positions,nbOfspikes);

    //For the new cluster 1, only the row index has been inserted in spikesByClusterTemp,
    //now the cluster number is updated at once for all the new spikes of the new cluster 1
    dataType nbNewSpikesInClusterOne = nbSpikesInNewClusterOne - nbSpikesInCurrentClusterOne;
    for(dataType s = 0; s<nbNewSpikesInClusterOne;++s) (*spikesByClusterTemp)(2,lastSpikePositionForCurrentClusterOnePlus1 + s) = 1;

    //Update the new clusterInfoMap for the cluster 1
    ClusterInfo clusterOneInfo = (*clusterInfoMapTemp)[1];
    clusterOneInfo.setNbSpikes(nbSpikesInNewClusterOne);
    clusterInfoMapTemp->insert(1,clusterOneInfo);

    //Sort the spikes of the newly created cluster.
    sortCluster(clusterInfoMapTemp,spikesByClusterTemp,1,positions,nbOfspikes,1,true);


    //Deal with the undo mechanism
    bool dimChanged = clustersToDelete.contains(0);
    prepareUndo(spikesByClusterTemp,clusterInfoMapTemp,dimChanged);

    //The max and min dimensions have to be recalculated.
    //If the minMaxThread has not finish, wait until it is done
    if(dimChanged){
        // Empty list: the established request for an unconditional full rescan.
        restartDimensionExtrema(QList<int>());
    }


    //No cache walk at all anymore (epoch-snapshot steps 3b, 4 and 8): the
    //deleted clusters' rows changed exactly like cluster 1's, so the publish
    //in prepareUndo() above left every affected entry behind — the historical
    //per-cluster drop had nothing left to remove.
}

dataType Data::groupClusters(QList<int>& clustersToGroup){
    // Entry self-heal (see createNewCluster): repair a pre-existing clusterInfoMap /
    // row-table desync before this builder tiles its table, so the edit proceeds
    // rather than being dropped by prepareUndo's net.
    healClusterInfoMapIfDesynced("groupClusters");
    //If the clusters to group contain the cluster 0, the max and min
    // dimensions have to be recalculated. If minMaxThread is running, clusterZeroJustModified will
    //inform it that it has to stop (the computation will be done again on the new data).
    if(clustersToGroup.contains(0)) clusterZeroJustModified = true;

    //Set the new cluster number to the biggest existing number plus one
    dataType newClusterId = nextFreeClusterId();
    dataType nbSpikesInNewCluster = 0;

    //Create the variables to store the number of spikes and the position of the first spike
    //for each cluster contributing to the new cluster. This will be used to sort the new cluster.
    QList<dataType> positions;
    QList<dataType> nbOfspikes;

    //The user information of the different clusters to be grouped will be concatenated.
    UnitAnnotation newAnnotation;

    //The new information about the cluster will be inserted in the table pointed by spikesByClusterTemp
    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);

    //Create a new map which will contain the new information about the position of the clusters
    ClusterInfoMap* clusterInfoMapTemp = new ClusterInfoMap();

    dataType upperInsertionIndex = 1;
    dataType lowerInsertionIndex = nbSpikes + 1;

    //Iteration on the clusters
    ClusterInfoMap::ConstIterator iterator;

    //Variable used to determined
    bool first = true;

    //NB: the iterator iterates on the items sorted by their key
    for(iterator = clusterInfoMap->constBegin(); iterator != clusterInfoMap->constEnd(); ++iterator) {
        dataType firstSpikePosition = iterator.value().firstSpikePosition();
        dataType nbSpikesOfCluster = iterator.value().nbSpikes();
        dataType clusterId = iterator.key();

        //if clustersToGroup does not contains the current cluster, this cluster is let unchanged
        //and its information is simply copy as is from spikesByCluster to spikesByClusterTemp
        if(!clustersToGroup.contains(static_cast<int>(clusterId))){
            //copy the 2 rows of spikesByCluster for the given cluster
            memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));

            //Construct the new clusterInfoMap
            clusterInfoMapTemp->insert(clusterId,ClusterInfo(upperInsertionIndex,nbSpikesOfCluster,iterator.value().annotation()));
            upperInsertionIndex += nbSpikesOfCluster;
        }
        //Now deal with the clusters which are to be grouped and need to be added to the new cluster
        else{
            memcpy(&(*spikesByClusterTemp)(1,lowerInsertionIndex - nbSpikesOfCluster),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));

            nbSpikesInNewCluster += nbSpikesOfCluster;
            lowerInsertionIndex -= nbSpikesOfCluster;

            //Store the first spike position for the current cluster
            positions.append(nbSpikesInNewCluster);
            //Store the number of spikes coming from the current cluster
            nbOfspikes.append(nbSpikesOfCluster);

            //Take care of the user information about the current cluster:
            //each field's values joined with "--", each once (UnitAnnotation::mergedField).
            if(first){
                newAnnotation = iterator.value().annotation();
                first = false;
            }
            else{
                newAnnotation = newAnnotation.mergedWith(iterator.value().annotation());
            }
        }
    }

    //For the new cluster, only the row index has been inserted in spikesByClusterTemp,
    //now the cluster number is updated at once for all the spikes of the new cluster
    for(dataType i = 0; i<nbSpikesInNewCluster;++i) (*spikesByClusterTemp)(2,lowerInsertionIndex + i) = newClusterId;

    //Construct the insertion of the new cluster in the new clusterInfoMap
    clusterInfoMapTemp->insert(newClusterId,ClusterInfo(lowerInsertionIndex,nbSpikesInNewCluster,newAnnotation));

    //Sort the spikes of the newly created cluster.
    sortCluster(clusterInfoMapTemp,spikesByClusterTemp,newClusterId,positions,nbOfspikes,1);


    //Deal with the undo mechanism
    bool dimChanged = clustersToGroup.contains(0);
    prepareUndo(spikesByClusterTemp,clusterInfoMapTemp,dimChanged);

    //If the clusters to group contain the cluster 0, the max and min
    // dimensions have to be recalculated.
    if(dimChanged){
        restartDimensionExtrema(clustersToGroup);
    }

    //No source-cluster cache walk (epoch-snapshot step 8): the grouped
    //clusters vanished from the published tables, so carry-forward already
    //dropped their entries; the walk was a no-op on the new stores.

    return newClusterId;
}


void Data::moveSpikeSubset(int fromCluster, const QSet<dataType>& featureRowSet,
                            int toCluster,
                            QList<int>& fromClusters, QList<int>& emptiedClusters)
{
    // Entry self-heal (see createNewCluster): repair a pre-existing clusterInfoMap /
    // row-table desync before this builder tiles its table, so the edit proceeds
    // rather than being dropped by prepareUndo's net.
    healClusterInfoMapIfDesynced("moveSpikeSubset");
    if (featureRowSet.isEmpty()) return;
    if (!clusterInfoMap->contains(static_cast<dataType>(fromCluster))) return;

    // Iterate a LOCAL COPY of the map, with an empty placeholder for a
    // toCluster that does not exist yet, so the rebuild loop hits the
    // toCluster branch at its sorted position and creates it.  The copy is
    // what unblocks plan step 6: the placeholder used to be inserted into —
    // and, on the empty-move early-out, removed from — the CURRENT map,
    // which the published snapshot shares and which therefore mutated
    // behind the epoch it was published under (the SNAPSHOT-ALIASING
    // blocker).  The copy is O(nbClusters), noise next to the O(nbSpikes)
    // rebuild below.
    ClusterInfoMap iterationMap = *clusterInfoMap;
    if (!iterationMap.contains(static_cast<dataType>(toCluster)))
        iterationMap.insert(static_cast<dataType>(toCluster), ClusterInfo(0, 0));

    // Collect feature-row indices that are actually in fromCluster.
    QList<dataType> movedRows;
    {
        const ClusterInfo& fi = clusterInfoMap->value(static_cast<dataType>(fromCluster));
        for (dataType i = fi.firstSpikePosition();
             i < fi.firstSpikePosition() + fi.nbSpikes(); ++i) {
            dataType row1 = (*spikesByCluster)(1, i);
            if (featureRowSet.contains(row1))
                movedRows.append(row1);
        }
    }
    if (movedRows.isEmpty()) return;

    // Count total spikes retained to size the new table.
    SortableTable* newSpk  = new SortableTable();
    ClusterInfoMap* newInfo = new ClusterInfoMap();
    newSpk->setSize(nbSpikes);
    // Every entry below carries the cluster's information (structure, type, quality,
    // notes) over.  They were built from position and count alone, so ONE move wiped
    // the information of every cluster of the layer -- the source, the destination and
    // all the untouched ones.

    dataType pos = 1;  // 1-based insertion cursor

    for (auto it = iterationMap.constBegin(); it != iterationMap.constEnd(); ++it) {
        const dataType cid      = it.key();
        const dataType firstPos = it.value().firstSpikePosition();
        const dataType nSpk     = it.value().nbSpikes();

        if (cid == static_cast<dataType>(fromCluster)) {
            const dataType clStart = pos;
            dataType kept = 0;
            for (dataType i = firstPos; i < firstPos + nSpk; ++i) {
                const dataType row1 = (*spikesByCluster)(1, i);
                if (!featureRowSet.contains(row1)) {
                    (*newSpk)(1, pos) = row1;
                    (*newSpk)(2, pos) = static_cast<dataType>(fromCluster);
                    ++pos; ++kept;
                }
            }
            if (kept > 0) {
                newInfo->insert(cid, ClusterInfo(clStart, kept, it.value().annotation()));
                fromClusters.append(fromCluster);
            } else {
                emptiedClusters.append(fromCluster);
                fromClusters.append(fromCluster);
            }

        } else if (cid == static_cast<dataType>(toCluster)) {
            const dataType clStart = pos;
            const dataType total   = nSpk + static_cast<dataType>(movedRows.size());

            // Copy existing toCluster spikes
            for (dataType i = firstPos; i < firstPos + nSpk; ++i) {
                (*newSpk)(1, pos) = (*spikesByCluster)(1, i);
                (*newSpk)(2, pos) = static_cast<dataType>(toCluster);
                ++pos;
            }
            // Append moved spikes
            for (dataType row1 : movedRows) {
                (*newSpk)(1, pos) = row1;
                (*newSpk)(2, pos) = static_cast<dataType>(toCluster);
                ++pos;
            }
            // Sort this block by time (row1)
            std::vector<dataType> tmp(static_cast<size_t>(total));
            for (dataType j = 0; j < total; ++j)
                tmp[static_cast<size_t>(j)] = (*newSpk)(1, clStart + j);
            std::sort(tmp.begin(), tmp.end());
            for (dataType j = 0; j < total; ++j)
                (*newSpk)(1, clStart + j) = tmp[static_cast<size_t>(j)];

            // (a destination created by this move has none: iterationMap's placeholder)
            newInfo->insert(cid, ClusterInfo(clStart, total, it.value().annotation()));

        } else {
            // Copy cluster unchanged
            const dataType clStart = pos;
            for (dataType i = firstPos; i < firstPos + nSpk; ++i) {
                (*newSpk)(1, pos) = (*spikesByCluster)(1, i);
                (*newSpk)(2, pos) = cid;
                ++pos;
            }
            if (nSpk > 0)
                newInfo->insert(cid, ClusterInfo(clStart, nSpk, it.value().annotation()));
        }
    }

    // The dimension extrema exclude cluster 0, so they can only change when
    // spikes cross the 0 boundary -- in EITHER direction.  Out of 0: newly
    // considered spikes may exceed every stored extremum (the list containing 0
    // forces the full rescan).  Into 0: a moved spike may have BEEN an extremum
    // (the source in the list lets the incremental path catch the shrink).  The
    // old test only looked at the source side, and the computed flag was handed
    // to prepareUndo alone -- so the UNDO of the move recomputed while the move
    // itself never did.
    const bool dimChanged = fromClusters.contains(0) || toCluster == 0;

    // Hand off the new tables to Data::prepareUndo, which:
    //   1. pushes the OLD spikesByCluster + clusterInfoMap onto the undo
    //      stack (essential — the previous version delete'd them outright,
    //      so Ctrl+Z after a moveSpikeSubset replayed an older snapshot
    //      instead of the pre-move state);
    //   2. swaps in the new tables under the data mutex;
    //   3. trims the undo list and clears the redo lists.
    prepareUndo(newSpk, newInfo, dimChanged);

    // No post-publish cleanup: an emptied source was never inserted into
    // newInfo (the kept == 0 branch above skips it), so the historical
    // remove-emptied walk here — the other SNAPSHOT-ALIASING site, mutating
    // the map the epoch prepareUndo had just published — was a no-op, and
    // the republish that papered over it is gone with it.  prepareUndo's
    // publish IS this edit's epoch.

    // Same wait/flag/list/start sequence as every sibling committer.
    if (dimChanged) {
        restartDimensionExtrema(fromClusters);
    }

    // Belt-and-braces cache drops for the two touched clusters.  With the
    // aliasing gone, publishSnapshot's carry-forward already excluded them
    // (their spike rows changed), so these are ordinarily no-ops — kept as
    // this committer's explicit statement of what it touched, and as the
    // safety net should a future change reintroduce a carried entry.  An
    // emptied source is dropped all the same; a dead id's drop is a no-op.
    invalidateWaveformCache(fromCluster);
    invalidateCorrelogramCache(fromCluster);
    if (toCluster != fromCluster) {
        invalidateWaveformCache(toCluster);
        invalidateCorrelogramCache(toCluster);
    }
}

static int undoLevelsNeeded = 0;      // by the document's undo history (KlustersDoc::pushUndoEntry)
int  Data::maxUndoLevels() { return undoLevelsPerStep * qMax(1, nbUndo); }
int  Data::undoLevelCap() { return qMin(maxUndoLevels(), qMax(qMax(1, nbUndo), undoLevelsNeeded)); }
void Data::setUndoLevelsNeeded(int levels) { undoLevelsNeeded = levels; }

QVector<dataType> Data::labelsOfLastUndoLevel() const
{
    if (undoSnapshots.isEmpty() || !undoSnapshots.first() || !undoSnapshots.first()->spikesByCluster)
        return QVector<dataType>();
    const SortableTable& t = *undoSnapshots.first()->spikesByCluster;
    QVector<dataType> labels(static_cast<int>(nbSpikes) + 1, 0);
    for (dataType pos = 1; pos <= nbSpikes; ++pos) {
        const dataType row = t(1, pos);
        if (row >= 1 && row <= nbSpikes) labels[static_cast<int>(row)] = t(2, pos);
    }
    return labels;
}

void Data::restoreClusterLabels(const QVector<dataType>& labels)
{
    // Inverse of labelByFeatureRow(): group every feature row by its target
    // cluster (ascending row order == time order within a cluster, since we
    // iterate rows ascending) and rebuild the two tables in one pass.
    if (labels.size() < static_cast<int>(nbSpikes) + 1) return;   // size guard

    QMap<dataType, QList<dataType>> rowsByCluster;
    for (dataType r = 1; r <= nbSpikes; ++r)
        rowsByCluster[labels[static_cast<int>(r)]].append(r);

    SortableTable*  newSpk  = new SortableTable();
    ClusterInfoMap* newInfo = new ClusterInfoMap();
    newSpk->setSize(nbSpikes);
    dataType pos = 1;
    for (auto it = rowsByCluster.constBegin(); it != rowsByCluster.constEnd(); ++it) {
        const dataType cid     = it.key();
        const QList<dataType>& rows = it.value();   // ascending
        const dataType clStart = pos;
        for (dataType row1 : rows) {
            (*newSpk)(1, pos) = row1;
            (*newSpk)(2, pos) = cid;
            ++pos;
        }
        // The information of a cluster that exists on both sides is carried over, as
        // setClusterLabels does: this is the undo of the child layer, and it wiped it.
        const auto old = clusterInfoMap->constFind(cid);
        newInfo->insert(cid, old != clusterInfoMap->constEnd()
                                 ? ClusterInfo(clStart, static_cast<dataType>(rows.size()), old.value().annotation())
                                 : ClusterInfo(clStart, static_cast<dataType>(rows.size())));
    }

    // Clusters that existed before OR exist now may have changed membership.
    QList<dataType> before = clusterIds();

    {
        QMutexLocker lk(&mutex);
        spikesByCluster = std::shared_ptr<SortableTable>(newSpk);
        clusterInfoMap  = std::shared_ptr<ClusterInfoMap>(newInfo);
    }
    publishSnapshot();

    QSet<dataType> touched(before.begin(), before.end());
    for (auto it = newInfo->constBegin(); it != newInfo->constEnd(); ++it)
        touched.insert(it.key());
    for (dataType cid : touched) {
        invalidateWaveformCache(static_cast<int>(cid));
        invalidateCorrelogramCache(static_cast<int>(cid));
    }
}

bool Data::setClusterLabels(const QVector<dataType>& labels)
{
    if (labels.size() < static_cast<int>(nbSpikes) + 1) return false;   // size guard

    // Unlike every other tiling committer, this one takes a FULL labelling and
    // writes every row.  Callers build that labelling from labelByFeatureRow(),
    // which reports 0 for any row the derived clusterInfoMap fails to account for.
    // On a desynced map that 0 does not mean "artifact", it means "unknown" — and
    // committing it would silently move those spikes into cluster 0.
    //
    // The subset committers heal on entry and proceed, because a stale read can
    // only make them skip a row they meant to move (moveSpikeSubset only touches
    // rows genuinely in the source cluster), which fails safe.  This one cannot
    // heal-and-proceed: the caller's labels predate the repair, so they would still
    // carry the zeros.  Repair the map and refuse, so the caller can rebuild its
    // labelling against a consistent view.  Refusing costs one dropped edit;
    // proceeding costs spikes silently relabelled to artifact.
    if (!checkClusterInfoMapInvariant("setClusterLabels-input")) {
        healClusterInfoMapIfDesynced("setClusterLabels");
        qWarning() << "Data::setClusterLabels: REFUSING — the clusterInfoMap disagreed"
                   << "with the row table on entry, so the caller's labelling was derived"
                   << "from an incomplete view and would relabel unaccounted spikes to"
                   << "cluster 0.  The map has been repaired; retry the operation.";
        return false;
    }

    // Bucket rows by target id.  QMap iterates ascending, so writing in this
    // order leaves the spike table physically sorted by cluster id -- the
    // invariant highestClusterId() / nextFreeClusterId() depend on (they read
    // row 2 at the last physical position).  Row order within a cluster stays
    // ascending == time order, since we walk rows ascending.
    QMap<dataType, QList<dataType>> rowsByCluster;
    for (dataType r = 1; r <= nbSpikes; ++r)
        rowsByCluster[labels[static_cast<int>(r)]].append(r);

    SortableTable*  spikesByClusterTemp = new SortableTable();
    ClusterInfoMap* clusterInfoMapTemp  = new ClusterInfoMap();
    spikesByClusterTemp->setSize(nbSpikes);

    dataType pos = 1;
    for (auto it = rowsByCluster.constBegin(); it != rowsByCluster.constEnd(); ++it) {
        const dataType cid = it.key();
        const QList<dataType>& rows = it.value();
        const dataType clStart = pos;
        for (dataType row1 : rows) {
            (*spikesByClusterTemp)(1, pos) = row1;
            (*spikesByClusterTemp)(2, pos) = cid;
            ++pos;
        }
        // Carry the surviving cluster's user information (structure / type / id /
        // quality / notes) across the rebuild; a target id that did not exist
        // before starts with the default payload.
        if (clusterInfoMap->contains(cid)) {
            const ClusterInfo old = clusterInfoMap->value(cid);
            clusterInfoMapTemp->insert(cid,
                ClusterInfo(clStart, static_cast<dataType>(rows.size()),
                            old.annotation()));
        } else {
            clusterInfoMapTemp->insert(cid,
                ClusterInfo(clStart, static_cast<dataType>(rows.size())));
        }
    }

    // Every cluster that existed before or exists now may have changed
    // membership, so its cached waveforms / correlograms are stale.
    {
        QList<dataType> before = clusterIds();
        QSet<dataType> touched(before.begin(), before.end());
        for (auto it = clusterInfoMapTemp->constBegin(); it != clusterInfoMapTemp->constEnd(); ++it)
            touched.insert(it.key());
        for (dataType cid : touched) {
            invalidateWaveformCache(static_cast<int>(cid));
            invalidateCorrelogramCache(static_cast<int>(cid));
        }
    }

    // Cluster 0's MEMBERSHIP decides the dimension extrema, and this committer
    // takes an arbitrary relabelling, so compare per-row 0-membership rather
    // than presence/size: a relabel that swaps one spike into 0 and another out
    // keeps the count equal while both the admitted and the removed spike can
    // carry an extremum.  Rows of the old cluster-0 span come from the still-
    // live pre-swap tables.
    bool dimChanged = false;
    {
        QSet<dataType> oldZeroRows;
        if (clusterInfoMap->contains(0)) {
            const ClusterInfo& zi = clusterInfoMap->value(0);
            for (dataType i = zi.firstSpikePosition();
                 i < zi.firstSpikePosition() + zi.nbSpikes(); ++i)
                oldZeroRows.insert((*spikesByCluster)(1, i));
        }
        for (dataType r = 1; r <= nbSpikes && !dimChanged; ++r)
            if ((labels[static_cast<int>(r)] == 0) != oldZeroRows.contains(r))
                dimChanged = true;
    }

    // Pushes the previous tables onto the undo stack and swaps in the new ones.
    prepareUndo(spikesByClusterTemp, clusterInfoMapTemp, dimChanged);

    // An arbitrary relabelling has no meaningful per-cluster source list; the
    // EMPTY list is the established request for an unconditional full rescan
    // (undo/redo use the same convention).
    if (dimChanged) {
        restartDimensionExtrema(QList<int>());
    }

    return true;
}


// ---------------------------------------------------------------------------
// Data::splitClusterTwoWays
//
// Atomic two-way split: takes one source cluster and partitions ALL its
// spikes into TWO new clusters according to two disjoint row-sets, in a
// single rebuild of spikesByCluster + clusterInfoMap.  The source is
// emptied and dropped from the cluster list; both new IDs land at the
// tail of the palette (assuming the caller chose them as
// nextFreeClusterId() and nextFreeClusterId()+1).
//
// dipSplit's commit primitive.  Pushes a SINGLE Data-side undo entry
// covering the whole operation.
//
// Preconditions:
//   - leftRows ∪ rightRows must cover every spike of @p sourceCluster
//     exactly once.  No validation here; dipSplit guarantees it by
//     construction (every member spike has exactly one label, 0 or 1).
//   - leftId and rightId must not already exist.
//   - leftId != rightId.
//   - sourceCluster must exist.
// ---------------------------------------------------------------------------
void Data::splitClusterTwoWays(int sourceCluster,
                                const QSet<dataType>& leftRows,
                                int leftId,
                                const QSet<dataType>& rightRows,
                                int rightId,
                                QList<int>& fromClusters,
                                QList<int>& emptiedClusters,
                                QList<int>& newClusters)
{
    // Entry self-heal (see createNewCluster): repair a pre-existing clusterInfoMap /
    // row-table desync before this builder tiles its table, so the edit proceeds
    // rather than being dropped by prepareUndo's net.
    healClusterInfoMapIfDesynced("splitClusterTwoWays");
    if (!clusterInfoMap->contains(static_cast<dataType>(sourceCluster))) return;
    if (leftId == rightId) return;
    if (clusterInfoMap->contains(static_cast<dataType>(leftId)))  return;
    if (clusterInfoMap->contains(static_cast<dataType>(rightId))) return;

    // First pass: walk the source's spikes (in temporal order via the
    // existing spikesByCluster) and partition by label set.  Reads from
    // current state, writes to local lists — does NOT mutate
    // clusterInfoMap.  Watershed's integrateBasinLabeling uses this same
    // discipline; pre-mutating the current map pollutes the undo
    // snapshot when prepareUndo prepends the (now-corrupted) pointer.
    QList<dataType> leftMoved;
    QList<dataType> rightMoved;
    {
        const ClusterInfo& fi = clusterInfoMap->value(static_cast<dataType>(sourceCluster));
        for (dataType i = fi.firstSpikePosition();
             i < fi.firstSpikePosition() + fi.nbSpikes(); ++i) {
            const dataType row1 = (*spikesByCluster)(1, i);
            if (leftRows.contains(row1))
                leftMoved.append(row1);
            else if (rightRows.contains(row1))
                rightMoved.append(row1);
            // else: row not labelled — should not happen given dipSplit's
            // construction.  Drop silently.
        }
    }
    if (leftMoved.isEmpty() || rightMoved.isEmpty()) {
        // Degenerate split — one side empty.  Bail without touching
        // anything.  Caller treats this as small_child.
        return;
    }

    // Second pass: build temp tables.  Three-stage construction matching
    // integrateBasinLabeling:
    //   2a. Copy untouched clusters (every cluster except the source).
    //       Source is NOT copied — it dissolves.
    //   2b. Append the leftId block.
    //   2c. Append the rightId block.
    SortableTable*  newSpk  = new SortableTable();
    ClusterInfoMap* newInfo = new ClusterInfoMap();
    newSpk->setSize(nbSpikes);

    dataType pos = 1;

    // 2a. Untouched clusters.
    for (auto it = clusterInfoMap->constBegin(); it != clusterInfoMap->constEnd(); ++it) {
        const dataType cid      = it.key();
        const dataType firstPos = it.value().firstSpikePosition();
        const dataType nSpk     = it.value().nbSpikes();

        if (cid == static_cast<dataType>(sourceCluster)) continue;

        const dataType clStart = pos;
        for (dataType i = firstPos; i < firstPos + nSpk; ++i) {
            (*newSpk)(1, pos) = (*spikesByCluster)(1, i);
            (*newSpk)(2, pos) = cid;
            ++pos;
        }
        if (nSpk > 0)
            newInfo->insert(cid, ClusterInfo(clStart, nSpk));
    }

    // 2b. leftId block at the tail.  leftMoved is already in temporal
    // order from the first-pass scan (we walked the source in ascending
    // spikesByCluster position).
    {
        const dataType clStart = pos;
        for (dataType row1 : leftMoved) {
            (*newSpk)(1, pos) = row1;
            (*newSpk)(2, pos) = static_cast<dataType>(leftId);
            ++pos;
        }
        newInfo->insert(static_cast<dataType>(leftId),
            ClusterInfo(clStart, static_cast<dataType>(leftMoved.size())));
    }

    // 2c. rightId block — appended after leftId so rightId > leftId in
    // the spikesByCluster layout, matching the ascending-key order
    // QMap will iterate over newInfo.
    {
        const dataType clStart = pos;
        for (dataType row1 : rightMoved) {
            (*newSpk)(1, pos) = row1;
            (*newSpk)(2, pos) = static_cast<dataType>(rightId);
            ++pos;
        }
        newInfo->insert(static_cast<dataType>(rightId),
            ClusterInfo(clStart, static_cast<dataType>(rightMoved.size())));
    }

    // Source as cluster 0 (noise) would change dim min/max; not a normal
    // dipsplit target, but mirror moveSpikeSubset's criterion for safety.
    const bool dimChanged = (sourceCluster == 0);

    // Single Data-side undo entry covering the whole operation.  The
    // pre-mutation clusterInfoMap is what gets pushed onto the undo
    // stack as the "before" state — it's intact (we never modified it).
    prepareUndo(newSpk, newInfo, dimChanged);

    // Splitting cluster 0 moves its spikes INTO consideration; the list
    // containing 0 forces the full rescan the admitted spikes require.  The
    // flag used to reach only prepareUndo, so undoing the split recomputed
    // while the split itself never did.
    if (dimChanged) {
        restartDimensionExtrema(QList<int>{sourceCluster});
    }

    // Output bookkeeping for the caller.
    fromClusters.append(sourceCluster);
    emptiedClusters.append(sourceCluster);
    newClusters.append(leftId);
    newClusters.append(rightId);
}

dataType Data::reservedClusterGaining(const SortableTable& spikesByClusterTemp,
                                      const ClusterInfoMap& clusterInfoMapTemp) const
{
    // Only an edit with a reserved cluster on one side or the other can give one a
    // spike: a session without any (every session that is not a fiber-kit chunk run)
    // costs two lookups.
    const auto hasReserved = [](const ClusterInfoMap& m) {
        const auto it = m.lowerBound(kReservedClusterLo);
        return it != m.constEnd() && it.key() <= kReservedClusterHi;
    };
    if (!hasReserved(*clusterInfoMap) && !hasReserved(clusterInfoMapTemp)) return -1;

    // The row tables decide, position by position, not the maps' spans: a committer
    // can build a valid table with a wrong map (prepareUndo re-derives the map then).
    const SortableTable& before = *spikesByCluster;
    const std::size_t nOld = static_cast<std::size_t>(std::min<dataType>(before.nbOfColumns(), nbSpikes));
    const std::size_t nNew =
        static_cast<std::size_t>(std::min<dataType>(spikesByClusterTemp.nbOfColumns(), nbSpikes));
    const dataType nbRows = std::max<dataType>(features.nbOfRows(), nbSpikes);   // 1-based .fet rows
    std::vector<unsigned char> scratch;
    return reservedclusters::firstReservedGain(
        nOld, [&before](std::size_t i) { return before(1, static_cast<long>(i) + 1); },
              [&before](std::size_t i) { return before(2, static_cast<long>(i) + 1); },
        nNew, [&spikesByClusterTemp](std::size_t i) { return spikesByClusterTemp(1, static_cast<long>(i) + 1); },
              [&spikesByClusterTemp](std::size_t i) { return spikesByClusterTemp(2, static_cast<long>(i) + 1); },
        nbRows, scratch);
}

void Data::prepareUndo(SortableTable* spikesByClusterTemp,ClusterInfoMap* clusterInfoMapTemp, bool dimensionChanged){
    // ── CHOKEPOINT ENFORCEMENT (Class A: feature-row / row-table integrity) ──
    // prepareUndo is the single point through which EVERY forward edit installs
    // its rebuilt (spikesByCluster, clusterInfoMap) pair.  Historically it trusted
    // whatever the caller built; a committer that produced an internally-
    // inconsistent row table — a zeroed/short tail from a short recluster or basin
    // integrate (index-1 < nbSpikes), those positions reading as feature-row 0 —
    // got installed here and then SAVED, corrupting the sort, while its garbage
    // feature-row values later segfaulted a dozen unrelated readers.
    //
    // This class is UNREPAIRABLE from inside Data (the original .fet row indices
    // for the zeroed positions are gone), so the only safe response is to refuse:
    // drop the edit and keep the current, valid tables.  Refusing costs the user
    // one dropped edit; installing costs them a corrupted, saved sort.  The check
    // is a no-op on every well-formed edit (their tables have one in-range column
    // per spike), so healthy editing is unaffected; it only ever fires on a table
    // that would otherwise crash or corrupt.  This is the net that makes the
    // per-builder accounting guards (e.g. integrateReclusteredClusters) and the
    // per-reader feature-row clamps defence-in-depth rather than load-bearing.

    // INPUT-desync probe.  Before judging the candidate table, report whether the
    // CURRENT (pre-install) clusterInfoMap already disagrees with the current
    // spikesByCluster — i.e. whether this edit was handed an inconsistent state.
    // prepareUndo is the one commit point EVERY forward edit funnels through, so a
    // single check here covers all committers, including group/split/move/delete,
    // which (unlike createNewCluster / createNewClusters / integrateBasinLabeling)
    // have no per-builder "…-entry" probe.  Reading the pair together classifies
    // the next occurrence unambiguously:
    //   * "prepareUndo-input" fires AND the refusal below fires  -> the input was
    //     already desynced; a PRIOR op (or a non-prepareUndo mutation) is the root
    //     and the committer merely tiled the bad map into a bad table.
    //   * "prepareUndo-input" is silent but the refusal fires    -> the committer
    //     built an inconsistent table from a CONSISTENT input; the root is in that
    //     committer's build.
    // The end-of-prepareUndo invariant only runs on ACCEPTED installs, so the
    // refusal path (early return below) would otherwise leave this class unclassified.
    checkClusterInfoMapInvariant("prepareUndo-input");

    if(!candidateSpikeTableValid(spikesByClusterTemp)){
        qWarning() << "Data::prepareUndo: REFUSING to install an internally-inconsistent"
                   << "row table (wrong column count or feature-row index out of"
                   << "[1," << features.nbOfRows() << "]) — edit dropped, previous"
                   << "state kept.  A committer built a table that does not account"
                   << "for all" << nbSpikes << "spikes; this is the safety net that"
                   << "prevents corrupting and saving the sort.";
        delete spikesByClusterTemp;
        delete clusterInfoMapTemp;
        return;
    }

    // Reserved clusters (the chunks a fiber-kit chunk run left unsorted) lose
    // spikes, never gain them.  The operations keep them out of the clusters they
    // work on; this is the net for one that does not.
    const dataType gaining = protectsReserved
        ? reservedClusterGaining(*spikesByClusterTemp, *clusterInfoMapTemp) : -1;
    if (gaining >= 0) {
        qWarning() << "Data::prepareUndo: REFUSING an edit that would move spikes into the"
                   << "reserved cluster" << gaining << "-- reserved clusters may lose spikes,"
                   << "never gain them.  Edit dropped, previous state kept.";
        delete spikesByClusterTemp;
        delete clusterInfoMapTemp;
        return;
    }

    //Push the PRE-edit epoch onto the undo history (epoch-snapshot step 8):
    //the snapshot carries the current tables — publishSnapshot mirrors the
    //live members at every publication — plus that epoch's stores, reader
    //and overlay, which is what lets undo restore its caches wholesale.
    undoSnapshots.prepend(currentSnapshot());
    //Record whether this operation changed the min/max dimensions.
    //Must be prepended HERE (not by the caller after returning) so the trim below
    //keeps it in sync with the history.
    dimensionChangedUndo.prepend(dimensionChanged);

    {
        QMutexLocker lk(&mutex);
    clusterInfoMap = std::shared_ptr<ClusterInfoMap>(clusterInfoMapTemp);
    spikesByCluster = std::shared_ptr<SortableTable>(spikesByClusterTemp);
    }
    //prepareUndo is the single commit point every forward edit funnels
    //through: publish the new membership epoch here.
    publishSnapshot();

    //if the number of undo has been reached, remove the oldest element
    //(the shared_ptr releases the epoch — tables, stores — with its last reference)
    //(levels, not steps: see undoLevelCap().  A loop, since the cap also falls.)
    while(undoSnapshots.count() > undoLevelCap()){
        undoSnapshots.removeLast();
        if(!dimensionChangedUndo.isEmpty()) dimensionChangedUndo.removeLast();
    }

    //Clear the redo history (including dimensionChangedRedo which must stay in sync)
    redoSnapshots.clear();
    dimensionChangedRedo.clear();

    // Active consistency guarantee.  prepareUndo is the single commit point every
    // forward edit (merge/split/reorder/move/basin) funnels through, installing the
    // new row table and cluster map together.  The row table has already passed
    // candidateSpikeTableValid (a valid 1..nbSpikes permutation), so if the just-
    // installed clusterInfoMap disagrees with it, the map is the wrong half of the
    // pair — a committer built a valid table but a miscounted map.  Rather than only
    // logging that (which would let the desync persist until the next tiling edit
    // trips the net), re-derive clusterInfoMap from the committed row table's
    // authoritative per-spike assignments (resync preserves user info and
    // within-cluster order).  This makes it structurally impossible for a commit to
    // leave the two out of sync — preventing the desync at its source rather than
    // healing it at the next edit (the committer-entry self-heal) or downstream (the
    // recluster pre-launch resync).
    if (!checkClusterInfoMapInvariant("prepareUndo")) {
        qWarning() << "Data::prepareUndo: the committed clusterInfoMap disagreed with"
                   << "the row table — re-deriving it from the row table so the commit"
                   << "stays consistent (a committer built a valid table but a wrong map).";
        resyncClusterInfoMapFromRowTable();
    }
}

void Data::nbUndoChangedCleaning(int newNbUndo){
    //if the new number of possible undo is smaller than the current one,
    // clean the undo/redo related variables.
    if(newNbUndo < nbUndo){
        int currentNbUndo = undoSnapshots.count();
        //if the current number of undo is bigger than the new number of undo,
        // remove the last elements in the undo history (first ones inserted).
        if(currentNbUndo > newNbUndo){
            while(currentNbUndo > newNbUndo){
                undoSnapshots.removeAt(currentNbUndo - 1);
                if(!dimensionChangedUndo.isEmpty()) dimensionChangedUndo.removeLast();
                currentNbUndo = undoSnapshots.count();
            }
            //Clear the redo history
            redoSnapshots.clear();
            dimensionChangedRedo.clear();
        }
        //currentNbUndo < newNbUndo, check the redo history.
        else{
            //number of undo and redo must be <= new number of undo. Remove redo elements if need it.
            int currentNbRedo = redoSnapshots.count();
            if((currentNbRedo + currentNbUndo) > newNbUndo){
                while((currentNbRedo + currentNbUndo) > newNbUndo){
                    redoSnapshots.removeAt(currentNbRedo - 1);
                    if(!dimensionChangedRedo.isEmpty()) dimensionChangedRedo.removeLast();
                    currentNbRedo = redoSnapshots.count();
                }
            }
        }
    }
}

void Data::moveClusters(QList<int>& clustersToDelete,SortableTable* spikesByClusterTemp,ClusterInfoMap* clusterInfoMapTemp,long upperInsertionIndex,long& nbSpikesInNewCluster,int destinationId,QList<long>& positions,QList<long>& nbOfspikes){

    //For all the clusters to delete, copy the first row of spikesByCluster into spikesByClusterTemp
    //right after the data coming from the current cluster destination (0 or 1)
    QList<int>::iterator clustersToDeleteIterator;
    for(clustersToDeleteIterator = clustersToDelete.begin(); clustersToDeleteIterator != clustersToDelete.end(); ++clustersToDeleteIterator ){
        dataType clusterId = static_cast<dataType>(*clustersToDeleteIterator);
        if(clusterId == destinationId) continue;
        // Desync guard: a missing key here would default-construct a
        // ClusterInfo (firstPos=0, nbSpikes=0), making the memcpy below
        // a 0-byte no-op AND still appending a (bogus) entry to
        // positions/nbOfspikes — the caller (moveClustersToArtifact /
        // moveClustersToNoise) would then operate on a list with extra
        // zero-spike entries, producing wrong totals and an
        // inconsistent destination cluster.  Skip with a warning so
        // the user can see something went wrong, and the
        // positions/nbOfspikes lists stay self-consistent.
        if (!clusterInfoMap->contains(clusterId)) {
            qWarning("moveClusters: cluster %lld is in the delete list "
                     "but absent from clusterInfoMap (spikesByCluster ↔ "
                     "clusterInfoMap desync) — skipping.  The "
                     "destination bin (cluster %d) will be missing this "
                     "cluster's spikes until the session is saved and "
                     "re-opened.",
                     static_cast<long long>(clusterId), destinationId);
            continue;
        }
        ClusterInfo currentClusterInfo = clusterInfoMap->value(clusterId);
        dataType firstSpikePosition = currentClusterInfo.firstSpikePosition();
        dataType nbSpikesOfCluster = currentClusterInfo.nbSpikes();

        memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
               &(*spikesByCluster)(1,firstSpikePosition),
               nbSpikesOfCluster * sizeof(dataType));

        //Store the first spike position for the current cluster
        positions.append(nbSpikesInNewCluster + 1);
        //Store the number of spikes coming from the current cluster
        nbOfspikes.append(nbSpikesOfCluster);

        upperInsertionIndex += nbSpikesOfCluster;
        nbSpikesInNewCluster += nbSpikesOfCluster;
    }

    //Copy the 2 rows for all the other clusters
    //Iteration on the clusters starting with the cluster following cluster 1
    // A mutable QMap iterator detaches the shared map (copy-on-write); this loop
    // only reads iterator.value(), so a const iterator (constBegin/constEnd) is
    // both correct and safe against concurrent worker-thread reads.
    ClusterInfoMap::ConstIterator iterator;

    //NB: the iterator iterates on the items sorted by their key
    for(iterator = clusterInfoMap->constBegin(); iterator != clusterInfoMap->constEnd(); ++iterator){
        dataType clusterId = iterator.key();
        if(clusterId <= destinationId) continue;
        if(!clustersToDelete.contains(static_cast<int>(clusterId))){
            dataType firstSpikePosition = iterator.value().firstSpikePosition();
            dataType nbSpikesOfCluster = iterator.value().nbSpikes();

            memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));

            //Construct the new clusterInfoMap
            clusterInfoMapTemp->insert(clusterId,ClusterInfo(upperInsertionIndex,nbSpikesOfCluster,iterator.value().annotation()));
            upperInsertionIndex += nbSpikesOfCluster;
        }
    }
}

void Data::undo(){
    //Inform that an undo is in process
    undoRedoInProcess = true;

    //No cache walk (epoch-snapshot step 8).  The historical per-cluster drops
    //for the added/updated ids ran on the CURRENT epoch's stores — the very
    //snapshot the shelving below moves onto the redo history — so they gutted
    //exactly the entries publishSnapshotAdopting() hands back when the user
    //redoes.  Validity never needed them: adoption requires an unchanged byte
    //context, and the fallback publish carries an entry only when the
    //cluster's spike rows are identical across the undo, so changed and
    //vanished clusters recompute either way (steps 3b and 4).

    //Move the current epoch onto the redo history and re-adopt the
    //predecessor epoch's tables (epoch-snapshot step 8).
    if(!undoSnapshots.isEmpty()){
        redoSnapshots.prepend(currentSnapshot());
        std::shared_ptr<const ClusteringSnapshot> popped = undoSnapshots.takeAt(0);

        {
            QMutexLocker lk(&mutex);
            clusterInfoMap  = popped->clusterInfoMap;
            spikesByCluster = popped->spikesByCluster;
        }
        //Undo republishes the predecessor tables as a NEW epoch — with the
        //predecessor's caches adopted wholesale when its byte context is
        //still the live one.
        publishSnapshotAdopting(popped);


        //If the last action implied a changed of the dimension, change the dimension again
        bool dimChanged = !dimensionChangedUndo.isEmpty() && dimensionChangedUndo.takeFirst();
        if(dimChanged){


            //If the minMaxThread has not finish, wait until it is done
            minMaxThread->wait();

            //Reset the flag to false so the minMaxThread can do the computation
            undoRedoInProcess = false;
            QList<int> modifiedClusters;
            minMaxThread->setModifiedClusters(modifiedClusters);
            minMaxThread->start();
            dimensionChangedRedo.prepend(true);
        }
        else{
            // No dimension change: undo/redo is complete; allow minMaxThread to run again.
            undoRedoInProcess = false;
            dimensionChangedRedo.prepend(false);
        }
    }
}


void Data::redo(){
    //Inform that a redo is in process
    undoRedoInProcess = true;

    //No cache walk — the mirror of undo(): the historical drops mutilated the
    //snapshot headed for the UNDO history, degrading the next undo's adopted
    //caches while adding nothing to validity.

    //Move the current epoch onto the undo history and re-adopt the
    //successor epoch's tables (epoch-snapshot step 8).
    if(!redoSnapshots.isEmpty()){
        undoSnapshots.prepend(currentSnapshot());
        std::shared_ptr<const ClusteringSnapshot> popped = redoSnapshots.takeAt(0);

        {
            QMutexLocker lk(&mutex);
            clusterInfoMap  = popped->clusterInfoMap;
            spikesByCluster = popped->spikesByCluster;
        }
        //Redo republishes the successor tables as a NEW epoch — caches
        //adopted as in undo().
        publishSnapshotAdopting(popped);

        //If the last redo implied a changed of the dimension, change the dimension again
        bool dimChanged = !dimensionChangedRedo.isEmpty() && dimensionChangedRedo.takeFirst();
        if(dimChanged){
            //If the minMaxThread has not finish, wait until it is done
            minMaxThread->wait();

            //Reset the flag to false so the minMaxThread can do the computation
            undoRedoInProcess = false;
            QList<int> modifiedClusters;
            minMaxThread->setModifiedClusters(modifiedClusters);
            minMaxThread->start();
            dimensionChangedUndo.prepend(true);
        }
        else{
            // No dimension change: undo/redo is complete; allow minMaxThread to run again.
            undoRedoInProcess = false;
            dimensionChangedUndo.prepend(false);
        }
    }
}

void Data::renumber(QMap<int,int>& clusterIdsOldNew,QMap<int,int>& clusterIdsNewOld){
    // ── ROOT GUARD: validate the row-table / clusterInfoMap pairing before the
    //    memcpy rebuild below ──────────────────────────────────────────────
    // renumber rebuilds spikesByCluster block-by-block, memcpy'ing each cluster's
    // [firstSpikePosition, firstSpikePosition+nbSpikes()) span (from clusterInfoMap)
    // between two nbSpikes-sized tables.  On a consistent map every span is
    // contiguous and within [1, nbSpikes], so this is safe.  But a prior desync
    // (e.g. the recluster zero-tail that inflates a cluster's row-table count over
    // its map count -- now prevented at source by the integrate accounting guard,
    // but still present in sessions saved before that fix) leaves a map span whose
    // firstPosition+count exceeds nbSpikes; the memcpy at data.cpp:3911 then runs
    // off BOTH buffers and SIGSEGVs in memcpy.  renumber fires from autoPostClusterEdit
    // after edits, so a corrupt session hits this on the next auto-renumber.
    //
    // Only repair when actually inconsistent: the probe is a read-only O(nbSpikes)
    // scan (it also names the op in the log if the map arrived stale).  On a healthy
    // session it passes and nothing else runs -- no rebuild, no realloc, no behavioural
    // change.  On a desynced one, resyncClusterInfoMapFromRowTable() rebuilds the map
    // from the row table (the source of truth) and stable-sorts the table into
    // contiguous ascending-id spans, so every memcpy span below is guaranteed
    // in-bounds.  This is the same self-heal already used at the recluster/realign
    // commit points; it repairs the count/position desync, not the individual
    // feature-row-0 tail entries (those remain, and stay covered by the existing
    // computeSnapshot/centroid feature-row clamps).
    if(!checkClusterInfoMapInvariant("renumber/pre"))
        resyncClusterInfoMapFromRowTable();

    // No-op fast path.  If the ids are already canonically compact -- 0 and 1 left
    // as-is, then 2,3,4,... contiguous for the rest -- renumber would relabel every
    // cluster to its current id.  That is the usual state right after a manual split
    // (which appends the next free, already-contiguous id), yet the full path below
    // still rebuilds spikesByCluster and pushes an undo snapshot.  Detect it and
    // return with clusterIdsOldNew / clusterIdsNewOld left EMPTY, so the sole caller
    // (KlustersDoc::renumberClusters) can in turn skip its own undo entry, view churn
    // and -- the point of this -- the full palette rebuild.  Reserved clusters keep
    // their ids (below), so they do not break the run.
    {
        int expected = 2;
        bool compact = true;
        for(auto it = clusterInfoMap->constBegin(); it != clusterInfoMap->constEnd(); ++it){
            const int id = static_cast<int>(it.key());
            if(id == 0 || id == 1 || (protectsReserved && isReservedClusterId(it.key()))) continue;
            if(id != expected){ compact = false; break; }
            ++expected;
        }
        if(compact) return;   // maps stay empty == "nothing renumbered"
    }

    //The new information about the cluster will be inserted in the table pointed by spikesByClusterTemp
    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);

    //Create a new map which will contain the new information about the position of the clusters
    ClusterInfoMap* clusterInfoMapTemp = new ClusterInfoMap();

    //process the clusters 0 and 1 separately as, if they exist, they are never renumber.
    for(int i = 0; i < 2; ++i){
        if(clusterInfoMap->contains(i)){
            ClusterInfo currentClusterInfo = clusterInfoMap->value(i);
            dataType nbSpikesOfCluster = currentClusterInfo.nbSpikes();
            dataType firstSpikePosition = currentClusterInfo.firstSpikePosition();

            //copy the 2 rows of spikesByCluster for the given cluster
            memcpy(&(*spikesByClusterTemp)(1,firstSpikePosition),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,firstSpikePosition),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));

            //Construct the new clusterInfoMap
            clusterInfoMapTemp->insert(i,ClusterInfo(firstSpikePosition,nbSpikesOfCluster));
            clusterIdsOldNew.insert(i,i);
            clusterIdsNewOld.insert(i,i);
        }
    }

    //Iteration on the clusters
    ClusterInfoMap::ConstIterator iterator;
    int clusterNumber = 2;

    //NB: the iterator iterates on the items sorted by their key
    for(iterator = clusterInfoMap->constBegin(); iterator != clusterInfoMap->constEnd(); ++iterator) {
        dataType firstSpikePosition = iterator.value().firstSpikePosition();
        dataType nbSpikesOfCluster = iterator.value().nbSpikes();
        dataType clusterId = iterator.key();

        //The clusters 0 and 1 have been processed separately before
        if(clusterId == 0 || clusterId == 1) continue;

        //A reserved cluster (the chunks a fiber-kit chunk run left unsorted) keeps its
        //id and takes no place in the numbering: copy it as it is.
        if(protectsReserved && isReservedClusterId(clusterId)){
            memcpy(&(*spikesByClusterTemp)(1,firstSpikePosition),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,firstSpikePosition),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            clusterInfoMapTemp->insert(clusterId,ClusterInfo(firstSpikePosition,nbSpikesOfCluster,iterator.value().annotation()));
            clusterIdsOldNew.insert(static_cast<int>(clusterId),static_cast<int>(clusterId));
            clusterIdsNewOld.insert(static_cast<int>(clusterId),static_cast<int>(clusterId));
            continue;
        }

        //Insert into spikesByClusterTemp and clusterInfoMapTemp with the new number

        //copy the first row of spikesByCluster for the given cluster
        memcpy(&(*spikesByClusterTemp)(1,firstSpikePosition),
               &(*spikesByCluster)(1,firstSpikePosition),
               nbSpikesOfCluster * sizeof(dataType));

        if(clusterId == clusterNumber){
            //copy the second row as it is
            memcpy(&(*spikesByClusterTemp)(2,firstSpikePosition),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
        }
        //renumber
        else{
            //Insert the new cluster id in the second row.
            for(long i = 0; i<nbSpikesOfCluster;++i) (*spikesByClusterTemp)(2,firstSpikePosition + i) = clusterNumber;
            //The caches are no longer re-keyed here (epoch-snapshot steps 3b
            //and 4): the stores are keyed per epoch, and prepareUndo's
            //publish carries an id's waveform entry — and a pair's
            //correlograms — only if the id(s) hold the same spikes on both
            //sides.  An id the renumbering moved fails the test and its
            //data recompute in the background (accepted cost; the ids the
            //renumbering left in place keep their caches).
        }
        //Construct the new clusterInfoMap
        clusterInfoMapTemp->insert(clusterNumber,ClusterInfo(firstSpikePosition,nbSpikesOfCluster,iterator.value().annotation()));
        clusterIdsOldNew.insert(static_cast<int>(clusterId),clusterNumber);
        clusterIdsNewOld.insert(clusterNumber,static_cast<int>(clusterId));

        ++clusterNumber;
    }

    //The correlograms are no longer re-keyed either (renumberCorrelation is
    //gone with the live cache): the same carry-forward covers them per pair.

    //Deal with the undo mechanism (renumber does not affect cluster 0 dimensions)
    prepareUndo(spikesByClusterTemp,clusterInfoMapTemp,false);
}

// ---------------------------------------------------------------------------
// Data::renumberPartial
//
// Targeted version of renumber: only the clusters listed in `oldToNew` are
// renamed.  All others retain their current cluster ID and palette position.
// Used by the palette T shortcut.
//
// Implementation notes:
//   - We build fresh spikesByCluster + clusterInfoMap tables (same pattern
//     as the existing full renumber) so the undo snapshot via prepareUndo
//     captures the pre-rename state cleanly.
//   - Spike-table layout (column 1 = original .fet row index, column 2 =
//     cluster ID) is preserved exactly; only column 2 entries belonging to
//     renamed clusters are rewritten.
//   - Neither cache needs re-keying: publishSnapshot's carry-forward
//     decides per id / per pair, exactly as in Data::renumber (see pass 2).
//   - Caller (KlustersDoc) is responsible for matching prepareClusterColorUndo
//     and view-side renumberClusters() calls.
// ---------------------------------------------------------------------------
void Data::renumberPartial(const QMap<int,int>& oldToNew)
{
    if (oldToNew.isEmpty()) return;

    // Sanity: no entry may remap 0 or 1, or a reserved cluster (it keeps its id), or
    // give a cluster a reserved id (that would add spikes to a reserved cluster).
    for (auto it = oldToNew.constBegin(); it != oldToNew.constEnd(); ++it) {
        if (it.key() == 0 || it.key() == 1) return;        // would corrupt artifact/noise
        if (it.value() == 0 || it.value() == 1) return;
        if (protectsReserved && (isReservedClusterId(it.key()) || isReservedClusterId(it.value()))) {
            qWarning() << "Data::renumberPartial: REFUSING to rename" << it.key() << "to" << it.value()
                       << "-- a reserved cluster keeps its id and no cluster takes one.";
            return;
        }
    }

    SortableTable*  spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);
    ClusterInfoMap* clusterInfoMapTemp  = new ClusterInfoMap();

    // ── Pass 1: build the new-ID → (oldId, oldFirstSpikePosition,
    // nbSpikes, ClusterInfo-payload) table.
    //
    // Each old cluster gets a (possibly identity) new ID via the
    // oldToNew map.  We bucket by NEW id so the next pass can write
    // spikes into the temp table in ascending-new-id order — that's
    // what keeps highestClusterId() (which reads row 2 at the last
    // physical position) and the canonical spike-table-is-sorted-by-id
    // invariant honest.  Without this re-sort, a single partial
    // rename leaves the table physically unsorted, and every
    // subsequent nextFreeClusterId() (= last position's id + 1) lies
    // — every later T renames to the same "new" id, producing
    // duplicate IDs and a corrupt clusterInfoMap (last-writer-wins on
    // QMap::insert with the same key).
    struct Bucket {
        dataType oldFirstPos;
        dataType nbSpikesOfCluster;
        dataType oldId;
        // ClusterInfo-payload fields, copied so we can pass them to
        // the new-id-keyed clusterInfoMap entry without re-iterating.
        ClusterInfo info;
    };
    QMap<int, Bucket> bucketsByNewId;          // sorted by new-id (QMap iterates ascending)
    for (ClusterInfoMap::ConstIterator it = clusterInfoMap->constBegin();
         it != clusterInfoMap->constEnd(); ++it)
    {
        const int oldId = static_cast<int>(it.key());
        const int newId = oldToNew.contains(oldId)
                            ? oldToNew.value(oldId)
                            : oldId;
        // Two old ids landing on the same new id is not a renumber, it is a
        // merge — and this loop cannot express one.  QMap::insert is
        // last-writer-wins, so the losing bucket is dropped: its spikes are
        // never written in pass 2, writePos stops short of nbSpikes+1, and the
        // tail of the rebuilt table reads as feature-row 0.  That table then
        // reached prepareUndo(), where candidateSpikeTableValid() refused it —
        // so the damage was contained, but the diagnosis pointed at
        // "the committer" with no way to tell which one, and a caller that
        // builds a colliding map had no signal at all that its map was wrong.
        //
        // Refuse here instead, before building anything, and name the
        // collision.  Refusing is the same outcome the safety net produces
        // (edit dropped, previous state kept) minus the wasted rebuild, and it
        // makes renumberPartial's contract explicit: the map must be injective
        // over the live cluster ids.  A caller that wants a merge has
        // groupClusters() for it.
        if (bucketsByNewId.contains(newId)) {
            qWarning().nospace()
                << "Data::renumberPartial: REFUSING — clusters "
                << static_cast<int>(bucketsByNewId.value(newId).oldId) << " and " << oldId
                << " both map to " << newId << ".  The map is not injective over the live "
                   "cluster ids, so one cluster's spikes would be dropped from the rebuilt "
                   "row table (this is the short/zeroed-tail class prepareUndo refuses).  "
                   "No renumber performed; use groupClusters() to merge.";
            delete spikesByClusterTemp;        // allocated above, never handed to prepareUndo
            delete clusterInfoMapTemp;
            return;
        }
        Bucket b{ it.value().firstSpikePosition(),
                  it.value().nbSpikes(),
                  static_cast<dataType>(oldId),
                  it.value() };
        bucketsByNewId.insert(newId, b);
    }

    // ── Pass 2: write spikes into the temp table in ascending-new-id
    // order, packing them contiguously starting at position 1.  Build
    // clusterInfoMapTemp with the NEW firstSpikePosition for each
    // cluster.
    dataType writePos = 1;
    for (auto it = bucketsByNewId.constBegin();
         it != bucketsByNewId.constEnd(); ++it)
    {
        const int        newId      = it.key();
        const Bucket&    b          = it.value();
        const int        oldId      = static_cast<int>(b.oldId);
        const dataType   nbSp       = b.nbSpikesOfCluster;
        const dataType   oldFirst   = b.oldFirstPos;

        // Row 1 (feature-file row indices) copies verbatim from the
        // old block; quicksort isn't stable so we do this manually
        // instead of using SortableTable::sort.  Within-cluster spike
        // order (== feature-file row order) is preserved.
        memcpy(&(*spikesByClusterTemp)(1, writePos),
               &(*spikesByCluster)(1, oldFirst),
               nbSp * sizeof(dataType));

        if (newId == oldId) {
            // Identity rename — row 2 copies verbatim too.
            memcpy(&(*spikesByClusterTemp)(2, writePos),
                   &(*spikesByCluster)(2, oldFirst),
                   nbSp * sizeof(dataType));
        } else {
            // Rewrite row 2 with the new id.
            for (long i = 0; i < nbSp; ++i)
                (*spikesByClusterTemp)(2, writePos + i) = newId;

            // No waveform-cache re-keying anymore — same story as in
            // Data::renumber: prepareUndo's publish carries an id's entry
            // only if that id holds the same spikes on both sides, so a
            // renamed id recomputes and the identity ids keep their cache
            // (epoch-snapshot step 3b; the repacked firstSpikePosition does
            // not matter — the carry-forward compares spike-row CONTENT).
        }

        // Insert into clusterInfoMapTemp under the NEW id, with the
        // NEW firstSpikePosition (writePos) — not the old one.
        clusterInfoMapTemp->insert(newId,
            ClusterInfo(writePos, nbSp, b.info.annotation()));

        writePos += nbSp;
    }

    // No correlogram re-keying either — carry-forward covers the pairs the
    // same way (see the comment in pass 2 and in Data::renumber).

    // Push the previous tables onto the undo stack and swap in the new ones.
    // renumberPartial does not affect cluster 0, so dimensionChanged = false.
    prepareUndo(spikesByClusterTemp, clusterInfoMapTemp, false);
}


bool Data::spikePositions(int clusterId,SortableTable& subsetTable){

    //Lock the mutex to protect the changes as a whole, including the initial contains check.
    QMutexLocker lk(&mutex);

    if(!clusterInfoMap->contains(static_cast<dataType>(clusterId))){
        return false;
    }

    // Const, non-detaching read (see Data::nbOfSpikes): operator[] would
    // copy-on-write-detach the shared map, racing the other worker threads.
    ClusterInfo clusterInfo  = clusterInfoMap->value(clusterId);
    dataType firstSpikePosition = clusterInfo.firstSpikePosition();
    dataType nbSpikesOfCluster = clusterInfo.nbSpikes();

    spikesByCluster->subset(subsetTable,1,firstSpikePosition,firstSpikePosition + nbSpikesOfCluster - 1);

    return true;
}

void Data::dropWaveformEntry(int clusterId){
    //The one in-epoch removal (epoch-snapshot step 3b): for writers that
    //change the waveform BYTES behind an unchanged membership (the realign
    //nudge), which publishSnapshot's carry-forward equality cannot see.
    //Removes the cluster's entry from the CURRENT store and fails the
    //waiters parked on it: their computation's owner may be filling an
    //entry this drop just orphaned, and its contains-guarded terminals no
    //longer complete them (a waiter arriving after the drop is turned away
    //at subscribeWaveform's contains check instead).  The owner's own
    //Waveforms object survives through its shared_ptr; only the store's
    //reference goes.
    std::shared_ptr<const ClusteringSnapshot> snap = currentSnapshot();
    QList<WaveformWaiter> orphans;
    {
        WaveformCacheStore& store = *snap->waveforms;
        QMutexLocker lk(&store.m);
        store.status.remove(clusterId);
        store.byCluster.remove(clusterId);
        orphans  = store.waiters.take(qMakePair(clusterId, static_cast<int>(SAMPLE)));
        orphans += store.waiters.take(qMakePair(clusterId, static_cast<int>(TIME_FRAME)));
    }
    for(const WaveformWaiter& w : orphans){
        if(w.failMarksTicket) w.ticket->failed.store(true, std::memory_order_release);
        w.ticket->completeOne();
    }
}

// ───────────────────────────────────────────────────────────────────────────
// Subscribe-don't-wait plumbing (epoch-snapshot step 3a).  The four public
// waveform functions are thin wrappers around the historical bodies (…Inner):
// at a terminal they flush the waiters parked on the cluster.  A terminal is
// READY, or a NOT_AVAILABLE that removed the cluster's cache entry (the
// cluster is gone); a NOT_AVAILABLE that KEEPS the entry is transient — the
// early not-computable-yet returns, and the capped yield-timeout — and
// flushes nothing, mirroring what the old pollers saw.
// ───────────────────────────────────────────────────────────────────────────

Data::Status Data::getSampleWaveformPoints(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,int clusterId,dataType nbSpkToDisplay){
    const Status st = getSampleWaveformPointsInner(snap,clusterId,nbSpkToDisplay);
    if(st == READY)
        flushWaveformWaiters(snap, clusterId, SAMPLE, /*meanEvent*/false, /*ok*/true);
    else if(st == NOT_AVAILABLE){
        bool entryGone;
        {
            QMutexLocker lk(&snap->waveforms->m);
            entryGone = !snap->waveforms->status.contains(clusterId);
        }
        if(entryGone) flushWaveformWaiters(snap, clusterId, SAMPLE, false, false);
    }
    return st;
}

Data::Status Data::getTimeFrameWaveformPoints(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,int clusterId,dataType start,dataType end){
    const Status st = getTimeFrameWaveformPointsInner(snap,clusterId,start,end);
    if(st == READY)
        flushWaveformWaiters(snap, clusterId, TIME_FRAME, false, true);
    else if(st == NOT_AVAILABLE){
        bool entryGone;
        {
            QMutexLocker lk(&snap->waveforms->m);
            entryGone = !snap->waveforms->status.contains(clusterId);
        }
        if(entryGone) flushWaveformWaiters(snap, clusterId, TIME_FRAME, false, false);
    }
    return st;
}

Data::Status Data::calculateSampleMean(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,int clusterId,dataType nbSpkToDisplay){
    const Status st = calculateSampleMeanInner(snap,clusterId,nbSpkToDisplay);
    if(st == READY)
        flushWaveformWaiters(snap, clusterId, SAMPLE, /*meanEvent*/true, /*ok*/true);
    else if(st == NOT_AVAILABLE){
        bool entryGone;
        {
            QMutexLocker lk(&snap->waveforms->m);
            entryGone = !snap->waveforms->status.contains(clusterId);
        }
        if(entryGone) flushWaveformWaiters(snap, clusterId, SAMPLE, true, false);
    }
    return st;
}

Data::Status Data::calculateTimeFrameMean(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,int clusterId,dataType start,dataType end){
    const Status st = calculateTimeFrameMeanInner(snap,clusterId,start,end);
    if(st == READY)
        flushWaveformWaiters(snap, clusterId, TIME_FRAME, true, true);
    else if(st == NOT_AVAILABLE){
        bool entryGone;
        {
            QMutexLocker lk(&snap->waveforms->m);
            entryGone = !snap->waveforms->status.contains(clusterId);
        }
        if(entryGone) flushWaveformWaiters(snap, clusterId, TIME_FRAME, true, false);
    }
    return st;
}

Data::WaveformSubscribe Data::subscribeWaveform(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,
                                                int clusterId, WaveformMode mode,
                                                bool wantsMean, dataType p1, dataType p2,
                                                const std::shared_ptr<RequestTicket>& ticket,
                                                bool failMarksTicket){
    WaveformCacheStore& store = *snap->waveforms;
    QMutexLocker lk(&store.m);
    if(!store.status.contains(clusterId))
        return WaveformSubscribe::DoneFail;
    const WaveformStatus st = store.status.value(clusterId);   // value(): const, non-detaching
    const Status spikes = (mode == SAMPLE) ? st.sampleStatus()     : st.timeFrameStatus();
    const Status mean   = (mode == SAMPLE) ? st.sampleMeanStatus() : st.timeFrameMeanStatus();

    if(!wantsMean){
        if(spikes == READY)         return WaveformSubscribe::DoneOk;
        if(spikes == NOT_AVAILABLE) return WaveformSubscribe::DoneFail;
        // spikes IN_PROCESS: park on the owner's terminal
    }
    else{
        if(mean == READY)  return WaveformSubscribe::DoneOk;
        if(mean != IN_PROCESS){
            // Nobody is computing the mean.  If the spikes are in flight,
            // park: the spike owner will compute the mean with OUR
            // parameters before completing us.  If the spikes already
            // landed, the caller should just run the calculate step again.
            if(spikes == READY)         return WaveformSubscribe::Retry;
            if(spikes == NOT_AVAILABLE) return WaveformSubscribe::DoneFail;
        }
        // mean IN_PROCESS (owner's mean terminal completes us), or spikes
        // IN_PROCESS (owner's spike terminal serves us): park either way.
    }

    WaveformWaiter waiter;
    waiter.ticket = ticket;
    waiter.wantsMean = wantsMean;
    waiter.p1 = p1;
    waiter.p2 = p2;
    waiter.failMarksTicket = failMarksTicket;
    //The share is added under the same mutex that parks the waiter, so a
    //concurrent flush can only complete it after both are in place.
    ticket->remaining.fetch_add(1, std::memory_order_acq_rel);
    store.waiters[qMakePair(clusterId, static_cast<int>(mode))].append(waiter);
    return WaveformSubscribe::Parked;
}

void Data::flushWaveformWaiters(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,
                                int clusterId, int mode, bool meanEvent, bool ok){
    WaveformCacheStore& store = *snap->waveforms;
    const QPair<int,int> key(clusterId, mode);
    QList<WaveformWaiter> taken;
    {
        QMutexLocker lk(&store.m);
        if(!store.waiters.contains(key)) return;
        if(ok && meanEvent){
            // Mean terminal: only the mean waiters complete.
            QList<WaveformWaiter>& parked = store.waiters[key];
            for(int i = parked.count() - 1; i >= 0; --i)
                if(parked.at(i).wantsMean)
                    taken.append(parked.takeAt(i));
            if(parked.isEmpty()) store.waiters.remove(key);
        }
        else{
            // Spike terminal (either outcome) or any failure: everything
            // parked here is resolved now, one way or the other.
            taken = store.waiters.take(key);
        }
    }
    if(taken.isEmpty()) return;

    auto complete = [](const WaveformWaiter& w, bool waiterOk){
        if(!waiterOk && w.failMarksTicket)
            w.ticket->failed.store(true, std::memory_order_release);
        w.ticket->completeOne();
    };

    if(!ok){
        for(const WaveformWaiter& w : taken) complete(w, false);
        return;
    }
    if(meanEvent){
        for(const WaveformWaiter& w : taken) complete(w, true);
        return;
    }

    // Spikes just landed.  Plain waiters are done; mean waiters are SERVED
    // here, in the spike owner's context: compute the mean with each
    // waiter's own parameters (grouped, so shared parameters cost one
    // computation).  The calculate call is the public wrapper, so ITS
    // terminal flushes any mean waiters parked meanwhile; the ones taken
    // here are completed from its return value — or re-parked when another
    // job got to the mean first.
    QHash<QPair<dataType,dataType>, QList<WaveformWaiter>> meanGroups;
    for(const WaveformWaiter& w : taken){
        if(!w.wantsMean){ complete(w, true); continue; }
        meanGroups[qMakePair(w.p1, w.p2)].append(w);
    }
    for(auto it = meanGroups.begin(); it != meanGroups.end(); ++it){
        const Status st = (mode == static_cast<int>(SAMPLE))
            ? calculateSampleMean(snap, clusterId, it.key().first)
            : calculateTimeFrameMean(snap, clusterId, it.key().first, it.key().second);
        if(st == IN_PROCESS){
            //Another job owns the mean now; its terminal completes them.
            QMutexLocker lk(&store.m);
            store.waiters[key] += it.value();
        }
        else{
            const bool groupOk = (st == READY);
            for(const WaveformWaiter& w : it.value()) complete(w, groupOk);
        }
    }
}

Data::Status Data::getSampleWaveformPointsInner(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,int clusterId,dataType nbSpkToDisplay){
    //Membership is immutable within the epoch: a cluster either exists at
    //this snapshot or it never will (epoch-snapshot step 3b).  The old
    //cluster-suppressed / cluster-modified re-checks scattered through this
    //body are gone with the live cache they guarded; the only way an entry
    //vanishes mid-epoch is dropWaveformEntry() (a byte-writer), handled by
    //the contains guards on the status writes below.
    if(!snap->hasCluster(static_cast<dataType>(clusterId))) return NOT_AVAILABLE;

    WaveformCacheStore& store = *snap->waveforms;

    //Take a sample of the spikes (displayNbSpikes) evenly distributed on all the recording.
    SortableTable positionOfSpikes = SortableTable();
    std::shared_ptr<Waveforms> waveforms;
    dataType nbSpikesOfCluster = 0;

    //Does this cluster has already been processed?
    //Hold the store mutex across the status check AND the object lookup, and
    //keep the object alive through the shared_ptr: a concurrent
    //dropWaveformEntry() can remove the store's reference at any time.
    bool alreadyProcessed = false;
    Status statusLocked = NOT_AVAILABLE;
    {
        QMutexLocker lk(&store.m);
        alreadyProcessed = store.status.contains(clusterId);
        if (alreadyProcessed) {
            statusLocked = store.status[clusterId].sampleStatus();
            if (statusLocked != IN_PROCESS)
                waveforms = store.byCluster.value(clusterId);
        } else {
            // Claim the slot atomically so concurrent threads see IN_PROCESS
            // immediately, preventing the check-then-act race that allows
            // multiple threads to each allocate a new WaveformData object.
            store.status.insert(clusterId, WaveformStatus(IN_PROCESS));
        }
    }

    if(alreadyProcessed){
        Status status = statusLocked;
        if(status == IN_PROCESS)return IN_PROCESS;
        //The entry was claimed (by the time-frame path) but its Waveforms
        //object is not inserted yet — transient; the next request finds it.
        //(The pre-store code dereferenced the null pointer here.)
        if(!waveforms) return NOT_AVAILABLE;
        //status == READY with the same number of spikes to present
        if((waveforms->nbOfSpikesAsked() == nbSpkToDisplay) && (status == READY))return READY;
        //status == READY with a different number of spikes to present, recollect the data
        {
            QMutexLocker lk(&store.m);
            if(!store.status.contains(clusterId)) return NOT_AVAILABLE;   // dropped meanwhile
            store.status[clusterId].setSampleStatus(IN_PROCESS);
        }
        //Check if there is not a mean calculation in process; if so, wait until it finishes.
        {
            // Spin until the concurrent mean calculation finishes.
            // Cap at 5000 yields so a stuck mean job can't block close() forever;
            // returning NOT_AVAILABLE lets the outer WaveformThread loop recheck
            // its cancellation and exit cleanly.
            bool stillInProcess = true;
            for(int _spinCount = 0; stillInProcess && _spinCount < 5000; ++_spinCount){
                {
                    QMutexLocker lk(&store.m);
                    stillInProcess = store.status.contains(clusterId) &&
                                     (store.status[clusterId].sampleMeanStatus() == IN_PROCESS);
                }
                if(stillInProcess) QThread::yieldCurrentThread();
            }
            if(stillInProcess) return NOT_AVAILABLE;  // timed out — let caller recheck stop flag
        }
        //check if the entry has not been dropped while the mean function was running
        {
            QMutexLocker lk(&store.m);
            if(!store.status.contains(clusterId)) return NOT_AVAILABLE;
            store.status[clusterId].setSampleMeanStatus(NOT_AVAILABLE);
        }

        //Get the spikes positions in a one row SortableTable (this epoch's
        //tables; cannot fail — hasCluster was checked above and the epoch's
        //membership is immutable.  Kept as an invariant guard.)
        if(!snap->spikePositions(clusterId,positionOfSpikes)) return NOT_AVAILABLE;
        keepShownRows(positionOfSpikes);
        waveforms->setNbOfSpikesAsked(nbSpkToDisplay);
        //Get the spikes information
        nbSpikesOfCluster = positionOfSpikes.nbOfColumns();
        waveforms->setSize(nbSpikesOfCluster,SAMPLE);
    }
    else{
        // IN_PROCESS was already inserted atomically in the initial lock above.
        if(isTwoBytesRecording) waveforms = std::make_shared<WaveformData<short>>(*this);
        else waveforms = std::make_shared<WaveformData<long>>(*this);

        //Get the spikes positions (invariant guard, as above; unclaim on the
        //impossible failure so the entry cannot wedge at IN_PROCESS).
        if(!snap->spikePositions(clusterId,positionOfSpikes)){
            QMutexLocker lk(&store.m);
            store.status.remove(clusterId);
            return NOT_AVAILABLE;
        }
        keepShownRows(positionOfSpikes);

        waveforms->setNbOfSpikesAsked(nbSpkToDisplay);
        //Get the spikes information
        nbSpikesOfCluster = positionOfSpikes.nbOfColumns();

        waveforms->setSize(nbSpikesOfCluster,SAMPLE);
        {
            QMutexLocker lk(&store.m);
            //Skip the insert if the entry was dropped since the claim: the
            //store must not hold an object its status map does not know.
            if(store.status.contains(clusterId))
                store.byCluster.insert(clusterId,waveforms);
        }
    }

    //read and store the data through this epoch's snapshot (overlay first,
    //pinned reader otherwise — epoch-snapshot step 7)
    waveforms->read(positionOfSpikes,nbSpikesOfCluster,*snap,nbSpkToDisplay);

    //Terminal.  The entry can have been removed mid-read only by
    //dropWaveformEntry() (a byte-writer): the guard keeps this stale result
    //out of the store — the completion still posts, and the view's next look
    //at the store simply finds nothing there.
    {
        QMutexLocker lk(&store.m);
        if(store.status.contains(clusterId))
            store.status[clusterId].setSampleStatus(READY);
    }
    return READY;
}

Data::Status Data::getTimeFrameWaveformPointsInner(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,int clusterId,dataType start,dataType end){
    //Epoch membership check — see getSampleWaveformPointsInner.
    if(!snap->hasCluster(static_cast<dataType>(clusterId))) return NOT_AVAILABLE;

    WaveformCacheStore& store = *snap->waveforms;

    //Take all the spikes in a given time frame
    SortableTable positionOfSpikes = SortableTable();
    dataType nbSpikesOfCluster = 0;
    dataType startInRecordingUnits = start * static_cast<dataType>(1000000.0 / samplingInterval);
    dataType endInRecordingUnits =  end * static_cast<dataType>(1000000.0 / samplingInterval);
    dataType currentSpikeIndex  = 0;
    std::shared_ptr<Waveforms> waveforms;

    //Does this cluster has already been processed?  One locked section for
    //the check, the object lookup and the claim (the pre-store code checked,
    //released, and re-locked to claim, so two jobs could both allocate).
    bool alreadyProcessed = false;
    Status statusLocked = NOT_AVAILABLE;
    {
        QMutexLocker lk(&store.m);
        alreadyProcessed = store.status.contains(clusterId);
        if(alreadyProcessed){
            statusLocked = store.status[clusterId].timeFrameStatus();
            if(statusLocked != IN_PROCESS)
                waveforms = store.byCluster.value(clusterId);
        }
        else{
            store.status.insert(clusterId,WaveformStatus(NOT_AVAILABLE,IN_PROCESS));
        }
    }

    if(alreadyProcessed){
        Status status = statusLocked;
        if(status == IN_PROCESS)return IN_PROCESS;
        //Claimed by the sample path, object not inserted yet (transient).
        if(!waveforms) return NOT_AVAILABLE;
        dataType timeEndIndex = waveforms->indexOfTimeEnd();
        dataType timeStart = waveforms->startTime();
        dataType timeEnd = waveforms->endTime();

        //status == READY with the time frame
        if(timeStart == start && timeEnd == end && status == READY) return READY;
        {
            QMutexLocker lk(&store.m);
            if(!store.status.contains(clusterId)) return NOT_AVAILABLE;   // dropped meanwhile
            store.status[clusterId].setTimeFrameStatus(IN_PROCESS);
        }
        //Check if there is not a mean calculation in process (capped spin, see the sample variant).
        {
            bool stillInProcess = true;
            for(int _spinCount = 0; stillInProcess && _spinCount < 5000; ++_spinCount){
                {
                    QMutexLocker lk(&store.m);
                    stillInProcess = store.status.contains(clusterId) &&
                                     (store.status[clusterId].timeFrameMeanStatus() == IN_PROCESS);
                }
                if(stillInProcess) QThread::yieldCurrentThread();
            }
            if(stillInProcess) return NOT_AVAILABLE;  // timed out — let caller recheck stop flag
        }
        //check if the entry has not been dropped while the mean function was running
        {
            QMutexLocker lk(&store.m);
            if(!store.status.contains(clusterId)) return NOT_AVAILABLE;
            store.status[clusterId].setTimeFrameMeanStatus(NOT_AVAILABLE);
        }

        //Get the spikes positions (invariant guard — see the sample variant).
        if(!snap->spikePositions(clusterId,positionOfSpikes)) return NOT_AVAILABLE;
        keepShownRows(positionOfSpikes);

        //Get the spikes information
        nbSpikesOfCluster = positionOfSpikes.nbOfColumns();
        waveforms->setSize(nbSpikesOfCluster,TIME_FRAME);
        //status == READY with a different time frame, recollect the data
        //Start from the last position where the spikes have been taken
        //(timeEndIndex is one step after the last spike taken).
        if(start == timeEnd) currentSpikeIndex =  timeEndIndex;
    }
    else{
        //The claim was inserted atomically in the initial lock above.
        if(isTwoBytesRecording) waveforms = std::make_shared<WaveformData<short>>(*this);
        else waveforms = std::make_shared<WaveformData<long>>(*this);

        //Invariant guard with unclaim, as in the sample variant.
        if(!snap->spikePositions(clusterId,positionOfSpikes)){
            QMutexLocker lk(&store.m);
            store.status.remove(clusterId);
            return NOT_AVAILABLE;
        }
        keepShownRows(positionOfSpikes);
        //Get the spikes information
        nbSpikesOfCluster = positionOfSpikes.nbOfColumns();

        waveforms->setSize(nbSpikesOfCluster,TIME_FRAME);
        {
            QMutexLocker lk(&store.m);
            if(store.status.contains(clusterId))
                store.byCluster.insert(clusterId,waveforms);
        }
    }

    //Look for the starting position if not already known
    if(currentSpikeIndex == 0){
        dataType max = nbSpikesOfCluster + 1;
        dataType currentPositionInFeatures = 0;
        dataType currentTime = 0;
        for(currentSpikeIndex = 1; currentSpikeIndex < max; ++currentSpikeIndex){
            currentPositionInFeatures = positionOfSpikes(1,currentSpikeIndex);
            currentTime = features(currentPositionInFeatures,nbDimensions);
            if(currentTime >= startInRecordingUnits) break;
        }
    }

    //read and store the data through this epoch's snapshot (see the sample variant)
    waveforms->read(positionOfSpikes,nbSpikesOfCluster,*snap,currentSpikeIndex,endInRecordingUnits);

    // Store timing info before taking the store mutex (pure local work on the Waveforms object).
    waveforms->setStartTime(start);
    waveforms->setEndTime(end);
    waveforms->setIndexOfTimeEnd(currentSpikeIndex);

    //Terminal (see the sample variant for the drop guard).
    {
        QMutexLocker lk(&store.m);
        if(store.status.contains(clusterId))
            store.status[clusterId].setTimeFrameStatus(READY);
    }
    return READY;
}

template <class T>
void Data::WaveformData<T>::setSize(dataType size,WaveformMode waveformMode){
    if(waveformMode == SAMPLE){
        sampleSpikesTable.assign(static_cast<size_t>(size) * nbPtsBySpike, T{});
        sampleMeanTable.clear();
        sampleStDeviationTable.clear();
        nbSampleSpikes = 0;
    }
    else{
        timeFrameSpikesTable.assign(static_cast<size_t>(size) * nbPtsBySpike, T{});
        timeFrameMeanTable.clear();
        timeFrameStDeviationTable.clear();
        nbTimeFrameSpikes = 0;
    }
}


template <class T>
void Data::WaveformData<T>::read(SortableTable& positionOfSpikes,dataType nbSpikesOfCluster,const Data::ClusteringSnapshot& snap,dataType nbSpkToDisplay){
    // Capacity of sampleSpikesTable in elements (set by setSize() before this call).
    const dataType bufCap = static_cast<dataType>(sampleSpikesTable.size());
    // The residual display (Data::setResidualRecords): rows that have a residual show it.
    const std::shared_ptr<const SpkOverlay> residual = data.residualRecords();
    const qint64 recordBytes = static_cast<qint64>(nbPtsBySpike) * static_cast<qint64>(sizeof(T));

    //Show nbSpkToDisplay spikes or all the spikes if nbSpikesOfCluster < nbSpkToDisplay
    if(nbSpikesOfCluster < nbSpkToDisplay){
        dataType max = nbSpikesOfCluster +1;
        dataType position = 0;
        for(dataType i = 1; i < max; ++i){
            //go to the spike position
            dataType currentSpikePosition = (positionOfSpikes(1,i) - 1) * nbPtsBySpike ;
            // Guard: skip corrupt entries that would write past the buffer.
            if (position + nbPtsBySpike > bufCap) {
                qWarning("WaveformData::read: buffer overrun guard triggered at spike %d"
                         " (position=%d bufCap=%d) — cluster data may be corrupt",
                         static_cast<int>(i), static_cast<int>(position),
                         static_cast<int>(bufCap));
                break;
            }
            if (!snap.readSpk(&(sampleSpikesTable[position]),
                                static_cast<qint64>(nbPtsBySpike) * sizeof(T),
                                static_cast<qint64>(currentSpikePosition) * sizeof(T))) {
                qWarning("WaveformData::read: short read — spike data may be truncated");
                break;
            }
            serveResidual(residual.get(), &(sampleSpikesTable[position]), recordBytes,
                          static_cast<qint64>(currentSpikePosition) * sizeof(T));
            position += nbPtsBySpike;
            ++nbSampleSpikes;
        }
    }
    //If there is only one spike to show, take the first one
    else if(nbSpkToDisplay == 1){
        //go to the spike position
        dataType currentSpikePosition = (positionOfSpikes(1,1) - 1) * nbPtsBySpike ;
        if (snap.readSpk(&(sampleSpikesTable[0]),
                           static_cast<qint64>(nbPtsBySpike) * sizeof(T),
                           static_cast<qint64>(currentSpikePosition) * sizeof(T))){
            serveResidual(residual.get(), &(sampleSpikesTable[0]), recordBytes,
                          static_cast<qint64>(currentSpikePosition) * sizeof(T));
            nbSampleSpikes = 1;
        }
        else
            qWarning("WaveformData::read: short read — spike data may be truncated");
    }
    else{
        float factor = static_cast<float>(static_cast<float>(nbSpikesOfCluster - 1) / static_cast<float>(nbSpkToDisplay - 1));
        dataType position = 0;
        dataType max = nbSpkToDisplay +1;
        float floatSpkIndice = 1;
        dataType spkIndice;
        for(float i = 1; i < max; ++i){
            spkIndice = static_cast<dataType>(floatSpkIndice + 0.5);
            //go to the spike position
            dataType currentSpikePosition = (positionOfSpikes(1,spkIndice) - 1) * nbPtsBySpike ;
            if (position + nbPtsBySpike > bufCap) {
                qWarning("WaveformData::read: buffer overrun guard (sampled path) at i=%d",
                         static_cast<int>(i));
                break;
            }
            if (!snap.readSpk(&(sampleSpikesTable[position]),
                                static_cast<qint64>(nbPtsBySpike) * sizeof(T),
                                static_cast<qint64>(currentSpikePosition) * sizeof(T))) {
                qWarning("WaveformData::read: short read — spike data may be truncated");
                break;
            }
            serveResidual(residual.get(), &(sampleSpikesTable[position]), recordBytes,
                          static_cast<qint64>(currentSpikePosition) * sizeof(T));
            position += nbPtsBySpike;
            ++nbSampleSpikes;
            floatSpkIndice += factor;
        }
    }
}

template <class T>
void Data::WaveformData<T>::read(SortableTable& positionOfSpikes,dataType nbSpikesOfCluster,const Data::ClusteringSnapshot& snap,dataType& currentSpikeIndex,dataType end){
    dataType max = nbSpikesOfCluster +1;
    dataType position = 0;
    dataType startPositionInSpk;
    const std::shared_ptr<const SpkOverlay> residual = data.residualRecords();
    const qint64 recordBytes = static_cast<qint64>(nbPtsBySpike) * static_cast<qint64>(sizeof(T));

    for(; currentSpikeIndex < max; ++currentSpikeIndex){
        dataType currentPositionInFeatures = positionOfSpikes(1,currentSpikeIndex);
        dataType currentTime = data.features(currentPositionInFeatures,data.nbDimensions);

        if(currentTime >= end) break;
        //positionOfSpikes and features take indices starting at 1, so currentPositionInFeatures
        //is already correct regarding the presence of an additional first line (nb of features) in the fet file.
        startPositionInSpk = (currentPositionInFeatures - 1) * nbPtsBySpike * sizeof(T);
        if (!snap.readSpk(&(timeFrameSpikesTable[position]),
                            static_cast<qint64>(nbPtsBySpike) * sizeof(T),
                            static_cast<qint64>(startPositionInSpk))) {
            qWarning("WaveformData::read: short read — spike data may be truncated");
            break;
        }
        serveResidual(residual.get(), &(timeFrameSpikesTable[position]), recordBytes,
                      static_cast<qint64>(startPositionInSpk));
        position += nbPtsBySpike;
        ++nbTimeFrameSpikes;
    }
}

template <class T>
void Data::WaveformData<T>::calculateMean(WaveformMode waveformMode){
    if(waveformMode == SAMPLE){
        sampleMeanTable.assign(static_cast<size_t>(data.nbSamplesInWaveform) * data.nbChannels, T{});
        sampleStDeviationTable.assign(static_cast<size_t>(data.nbSamplesInWaveform) * data.nbChannels, T{});
        for(int i = 0; i < data.nbSamplesInWaveform; ++i){
            for(int j = 0; j < data.nbChannels; ++j){
                dataType sum = 0;
                dataType sumOfSquares = 0;
                for(dataType k = 0; k < nbSampleSpikes; ++k){
                    dataType value = sampleSpikesTable[k * (data.nbSamplesInWaveform * data.nbChannels) + (i * data.nbChannels) + j];
                    sum += value;
                    sumOfSquares += (value * value);
                }
                //The data are store as follow:
                //sample after sample and for each of them the value of channel after channel.
                dataType mean = sum / nbSampleSpikes;
                sampleMeanTable[(i * data.nbChannels) + j] = mean;
                //variance(X) = mean(X^2) - mean(X)^2
                dataType variance =  (sumOfSquares / nbSampleSpikes) - (mean * mean);
                //standard deviation = square root of the variance
                sampleStDeviationTable[(i * data.nbChannels) + j] = static_cast<dataType>(sqrt(static_cast<double>(variance)));
            }
        }
        sampleResidualVariance = waveformquality::normalisedResidualVariance(
            sampleSpikesTable.data(), static_cast<long>(nbSampleSpikes), data.nbSamplesInWaveform, data.nbChannels);
    }
    else{
        timeFrameMeanTable.assign(static_cast<size_t>(data.nbSamplesInWaveform) * data.nbChannels, T{});
        timeFrameStDeviationTable.assign(static_cast<size_t>(data.nbSamplesInWaveform) * data.nbChannels, T{});
        for(int i = 0; i < data.nbSamplesInWaveform; ++i){
            for(int j = 0; j < data.nbChannels; ++j){
                dataType sum = 0;
                dataType sumOfSquares = 0;
                for(dataType k = 0; k < nbTimeFrameSpikes; ++k){
                    dataType value = timeFrameSpikesTable[k * (data.nbSamplesInWaveform * data.nbChannels) + (i * data.nbChannels) + j];
                    sum += value;
                    sumOfSquares += (value * value);
                }
                //The data are store as follow:
                //sample after sample and for each of them the value of channel after channel.
                dataType mean = sum / nbTimeFrameSpikes;
                timeFrameMeanTable[(i * data.nbChannels) + j] = mean;
                //variance(X) = mean(X^2) - mean(X)^2
                dataType variance =  (sumOfSquares / nbTimeFrameSpikes) - (mean * mean);
                //standard deviation = square root of the variance
                timeFrameStDeviationTable[(i * data.nbChannels) + j] = static_cast<dataType>(sqrt(static_cast<double>(variance)));
            }
        }
        timeFrameResidualVariance = waveformquality::normalisedResidualVariance(
            timeFrameSpikesTable.data(), static_cast<long>(nbTimeFrameSpikes), data.nbSamplesInWaveform, data.nbChannels);
    }
}

Data::Status Data::calculateSampleMeanInner(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,int clusterId,dataType nbSpkToDisplay){
    //Calculate the mean and the standard deviation for
    //a sample of the spikes (displayNbSpikes) evenly distributed on all the recording.
    WaveformCacheStore& store = *snap->waveforms;
    std::shared_ptr<Waveforms> waveforms;

    //Does this cluster already processed?
    //Store mutex around both the status checks and the object lookup; the
    //shared_ptr keeps the object alive across a concurrent drop.
    {
        QMutexLocker lk(&store.m);
        if(!store.status.contains(clusterId)) return NOT_AVAILABLE;
        Status status = store.status[clusterId].sampleMeanStatus();
        waveforms = store.byCluster.value(clusterId);
        if(status == IN_PROCESS)return IN_PROCESS;
        //The spike fetch has claimed the entry but not inserted its object
        //yet (transient; the pre-store code dereferenced the null pointer).
        if(!waveforms) return NOT_AVAILABLE;
        if(waveforms->nbOfSpikesAsked() != nbSpkToDisplay) return NOT_AVAILABLE;
        //status == READY with the same number of spikes to present
        if((waveforms->nbOfSpikesAsked() == nbSpkToDisplay) && (status == READY))return READY;
        if(store.status[clusterId].sampleStatus() != READY) return NOT_AVAILABLE;
        if(waveforms->nbOfSpikes(SAMPLE) == 0){
            //Zero-spike quirk kept from the original: the mean is marked
            //unavailable but the call reports success.
            store.status[clusterId].setSampleMeanStatus(NOT_AVAILABLE);
            return READY;
        }
        store.status[clusterId].setSampleMeanStatus(IN_PROCESS);
    } // store mutex released before calculateMean

    //calculate the mean and the standard deviation and store the data
    waveforms->calculateMean(SAMPLE);

    //Terminal.  The entry can have been removed mid-computation only by
    //dropWaveformEntry(); the guard keeps the stale result out of the store
    //(see getSampleWaveformPointsInner).
    {
        QMutexLocker lk(&store.m);
        if(store.status.contains(clusterId))
            store.status[clusterId].setSampleMeanStatus(READY);
    }
    return READY;
}


Data::Status Data::calculateTimeFrameMeanInner(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,int clusterId,dataType start,dataType end){
    //Calculate the mean and the standard deviation for
    //the spikes in the given time frame.
    WaveformCacheStore& store = *snap->waveforms;
    std::shared_ptr<Waveforms> waveforms;

    //Does this cluster already processed?  (See the sample variant.)
    {
        QMutexLocker lk(&store.m);
        if(!store.status.contains(clusterId)) return NOT_AVAILABLE;
        Status status = store.status[clusterId].timeFrameMeanStatus();
        waveforms = store.byCluster.value(clusterId);
        if(status == IN_PROCESS)return IN_PROCESS;
        if(!waveforms) return NOT_AVAILABLE;
        dataType timeStart = waveforms->startTime();
        dataType timeEnd = waveforms->endTime();
        if(timeStart == start && timeEnd == end && status == READY) return READY;
        if(store.status[clusterId].timeFrameStatus() != READY) return NOT_AVAILABLE;
        if(waveforms->nbOfSpikes(TIME_FRAME) == 0){
            //Zero-spike quirk kept from the original (see the sample variant).
            store.status[clusterId].setTimeFrameMeanStatus(NOT_AVAILABLE);
            return READY;
        }
        store.status[clusterId].setTimeFrameMeanStatus(IN_PROCESS);
    } // store mutex released before calculateMean

    //calculate the mean and the standard deviation and store the data
    waveforms->calculateMean(TIME_FRAME);

    //Terminal (see the sample variant for the drop guard).
    {
        QMutexLocker lk(&store.m);
        if(store.status.contains(clusterId))
            store.status[clusterId].setTimeFrameMeanStatus(READY);
    }
    return READY;
}


void Data::sortCluster(ClusterInfoMap* clusterInfoMapTemp,SortableTable* spikesByClusterTemp, dataType clusterId,QList<dataType> positions,
                       QList<dataType> nbOfspikes,int step,bool fromTop){
    uint nbClusters = static_cast<uint>(positions.size());
    uint indice = 0;

    ClusterInfo clusterInfo  = (*clusterInfoMapTemp)[clusterId];
    dataType nbSpikesOfCluster = clusterInfo.nbSpikes();
    dataType firstSpikePosition = clusterInfo.firstSpikePosition();

    //Update positions to set the last spikes position correctly if need it.
    //The positions were counted from the last spike of the new cluster, now
    //they will be counted from the first spike of the new cluster.
    if(!fromTop){
        for(dataType i = 0; i < static_cast<dataType>(nbClusters); ++i){
            positions[i] = nbSpikesOfCluster - positions[i] + 1;
        }
    }

    SortableTable data = SortableTable();
    //Get the spike positions in a one row SortableTable.
    spikesByClusterTemp->subset(data,1,firstSpikePosition,firstSpikePosition + nbSpikesOfCluster - 1);

    SortableTable final = SortableTable();
    final.setSize(nbSpikesOfCluster,false);
    dataType position = 1;
    dataType value = data(1,positions[0]);

    //If step == -1, the spikes for each cluster are sorted from the first one to the last one
    //by decreasing order. They will be read from last one to the first one.
    //If step == 1, the spikes for each cluster are sorted from the first one to the last one
    //by increasing order. They will be read from first one to the last one.
    while(true){
        for(uint i = 1; i < nbClusters; ++i){
            dataType current = data(1,positions[i]);
            if(current < value){
                value = current;
                indice = i;
            }
        }
        final(1,position) = value;
        position ++;
        positions[indice] += step;
        nbOfspikes[indice] --;
        if(nbOfspikes[indice] == 0){
            nbClusters --;
            positions.removeOne(positions.at(indice));
            nbOfspikes.removeOne(nbOfspikes.at(indice));
        }
        if(nbClusters == 0) break;
        indice = 0;
        value = data(1,positions[0]);
    }

    //Copy the sorted data to spikesByClusterTemp
    memcpy(&(*spikesByClusterTemp)(1,firstSpikePosition),
           &final(1,1),
           nbSpikesOfCluster * sizeof(dataType));
}

void Data::sortCluster(ClusterInfoMap* clusterInfoMapTemp,SortableTable* spikesByClusterTemp,dataType clusterId,QList<dataType> lastPositions,QList<dataType> nbOfspikes,dataType firstPosition,dataType number){
    //Initialize the variables concerning the previous data of clusterId (which is 0 or 1).
    dataType originalFirstPosition = firstPosition;
    dataType originalNb = number;
    uint nbClusters = static_cast<uint>(lastPositions.size());
    uint indice = 0;

    ClusterInfo clusterInfo  = (*clusterInfoMapTemp)[clusterId];
    dataType nbSpikesOfCluster = clusterInfo.nbSpikes();
    dataType firstSpikePosition = clusterInfo.firstSpikePosition();

    SortableTable data = SortableTable();
    //Get the spikes positions in a one row SortableTable.
    spikesByClusterTemp->subset(data,1,firstSpikePosition,firstSpikePosition + nbSpikesOfCluster - 1);

    SortableTable final = SortableTable();
    final.setSize(nbSpikesOfCluster,false);
    dataType position = 1;
    dataType value = data(1,lastPositions[0]);

    //The spikes for each cluster are sorted from the last one to the first one
    //by increasing order.
    if(originalNb > 0){
        while(true){
            for(uint i = 1; i < nbClusters; ++i){
                dataType current = data(1,lastPositions[i]);
                if(current < value){
                    value = current;
                    indice = i;
                }
            }
            //work on the original spikes of the new cluster (which is either cluster 0 or cluster 1).
            dataType current = data(1,originalFirstPosition);
            if(current < value){
                final(1,position) = current;
                position ++;
                originalNb --;
                if(originalNb == 0)break;
                originalFirstPosition ++;
            }
            else{
                final(1,position) = value;
                position ++;
                lastPositions[indice]--;
                nbOfspikes[indice] --;
                if(nbOfspikes[indice] == 0){
                    nbClusters --;
                    lastPositions.removeOne(lastPositions.at(indice));
                    nbOfspikes.removeOne(nbOfspikes.at(indice));
                }
                //Copy all the reminding original spikes of the new cluster.
                if(nbClusters == 0){
                    memcpy(&(final(1,position)),
                           &(data(1,originalFirstPosition)),
                           originalNb * sizeof(dataType));
                    break;
                }
                indice = 0;
                value = data(1,lastPositions[0]);
            }
        }
    }
    //All the original spikes have been sort, now deal with the reminding ones coming
    //from the other clusters.
    if(originalNb == 0 && nbClusters != 0){
        indice = 0;
        value = data(1,lastPositions[0]);
        while(true){
            for(uint i = 1; i < nbClusters; ++i){
                dataType current = data(1,lastPositions[i]);
                if(current < value){
                    value = current;
                    indice = i;
                }
            }
            final(1,position) = value;
            position ++;
            lastPositions[indice]--;
            nbOfspikes[indice] --;
            if(nbOfspikes[indice] == 0){
                nbClusters --;
                lastPositions.removeOne(lastPositions.at(indice));
                nbOfspikes.removeOne(nbOfspikes.at(indice));
            }
            if(nbClusters == 0) break;
            indice = 0;
            value = data(1,lastPositions[0]);
        }
    }

    //Copy the sorted data to spikesByClusterTemp
    memcpy(&(*spikesByClusterTemp)(1,firstSpikePosition),
           &final(1,1),
           nbSpikesOfCluster * sizeof(dataType));
}

Data::Status Data::getCorrelograms(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,Pair& pair,int binSize,int timeWindow,double binSizeInRU,float timeWindowInRU,int halfBins){
    const int cluster1 = pair.first;
    const int cluster2 = pair.second;
    const QString params = pairKey(binSize,timeWindow);

    //Membership is immutable within the epoch: the pair's clusters either
    //exist at this snapshot or they never will (epoch-snapshot step 4).  The
    //old cluster-suppressed / cluster-modified re-checks scattered through
    //this body — and the CorrelationsInProcess bookkeeping that served them
    //— are gone with the live cache they guarded; the only way an entry
    //vanishes mid-epoch is dropCorrelationEntries() (a timestamp writer),
    //handled by the identity guard on the terminal below.
    if(!snap->hasCluster(static_cast<dataType>(cluster1)) ||
       !snap->hasCluster(static_cast<dataType>(cluster2))) return NOT_AVAILABLE;

    CorrelationCacheStore& store = *snap->correlations;
    std::shared_ptr<Correlation> correlation;

    //Test if the correlogram is in process or already available, and claim
    //it otherwise — one locked section, so concurrent jobs asking for the
    //same (pair, parameters) see exactly one owner.
    {
        QMutexLocker lk(&store.m);
        std::shared_ptr<Correlation>& slot = store.byPair[pair][params];
        if(slot){
            const Status status = slot->getStatus(binSize,timeWindow);
            if(status == IN_PROCESS) return IN_PROCESS;
            if(status == READY)      return READY;
        }
        //Claim with a FRESH object (the parameters constructor starts it
        //IN_PROCESS), never by resetting the previous one in place: a reader
        //pinning the old object keeps a consistent correlogram.
        correlation = std::make_shared<Correlation>(*this,binSize,timeWindow);
        slot = correlation;
    }

    //Get the spikes positions from this epoch's tables (cannot fail at a
    //fixed epoch — hasCluster was checked above; kept as an invariant guard
    //that unclaims, so nothing wedges at IN_PROCESS).
    const bool autoCorrelogram = (cluster1 == cluster2);
    SortableTable spikesOfCluster1 = SortableTable();
    SortableTable spikesOfCluster2 = SortableTable();
    if(!snap->spikePositions(cluster1,spikesOfCluster1) ||
       (!autoCorrelogram && !snap->spikePositions(cluster2,spikesOfCluster2))){
        {
            QMutexLocker lk(&store.m);
            auto pairIt = store.byPair.find(pair);
            if(pairIt != store.byPair.end() && pairIt.value().value(params) == correlation){
                pairIt.value().remove(params);
                if(pairIt.value().isEmpty()) store.byPair.erase(pairIt);
            }
        }
        //The unclaim ends this computation: complete whoever parked on it.
        flushCorrelationWaiters(store, correlation.get());
        return NOT_AVAILABLE;
    }

    //Compute the correlogram.  The spike times are read through the shared
    //features table (plan step 5's concern, unchanged here).
    if(!autoCorrelogram) correlation->calculateCorrelation(spikesOfCluster1,spikesOfCluster2,binSizeInRU,timeWindowInRU,halfBins,autoCorrelogram);
    else correlation->calculateCorrelation(spikesOfCluster1,spikesOfCluster1,binSizeInRU,timeWindowInRU,halfBins,autoCorrelogram);

    //Terminal.  The identity guard keeps a result whose entry was dropped
    //mid-compute (dropCorrelationEntries) out of the store: the slot is
    //gone or belongs to a newer owner, our object dies with us — the caller
    //still gets its READY, and the view's next look at the store simply
    //finds nothing there.
    {
        QMutexLocker lk(&store.m);
        const auto pairIt = store.byPair.constFind(pair);
        if(pairIt != store.byPair.constEnd() && pairIt.value().value(params) == correlation)
            correlation->setStatus(READY);
    }
    //Complete whoever parked on this computation (epoch-snapshot step 4).
    //After a mid-compute drop the list is already empty — the drop took and
    //completed it, and nothing re-parks on a slot that is gone.
    flushCorrelationWaiters(store, correlation.get());
    return READY;
}

Data::CorrelationSubscribe Data::subscribeCorrelogram(const std::shared_ptr<const Data::ClusteringSnapshot>& snap,
                                                      const Pair& pair, int binSize, int timeWindow,
                                                      const std::shared_ptr<RequestTicket>& ticket){
    CorrelationCacheStore& store = *snap->correlations;
    QMutexLocker lk(&store.m);
    const auto pairIt = store.byPair.constFind(pair);
    if(pairIt == store.byPair.constEnd()) return CorrelationSubscribe::Retry;
    const std::shared_ptr<Correlation> slot = pairIt.value().value(pairKey(binSize,timeWindow));
    if(!slot) return CorrelationSubscribe::Retry;
    const Status status = slot->getStatus(binSize,timeWindow);
    if(status == READY) return CorrelationSubscribe::DoneOk;
    if(status != IN_PROCESS) return CorrelationSubscribe::Retry;   // slots are IN_PROCESS or READY; defensive
    CorrelationWaiter waiter;
    waiter.ticket = ticket;
    //The share is added under the same mutex that parks the waiter, so the
    //owner's flush can only complete it after both are in place.
    ticket->remaining.fetch_add(1, std::memory_order_acq_rel);
    store.waiters[slot.get()].append(waiter);
    return CorrelationSubscribe::Parked;
}

void Data::flushCorrelationWaiters(CorrelationCacheStore& store, Correlation* owner){
    QList<CorrelationWaiter> taken;
    {
        QMutexLocker lk(&store.m);
        taken = store.waiters.take(owner);
    }
    for(const CorrelationWaiter& w : taken) w.ticket->completeOne();
}

void Data::Correlation::calculateCorrelation(SortableTable& spikesOfCluster1,SortableTable& spikesOfCluster2,double binSizeInRU,double timeWindowInRU,int halfBins,bool autoCorrelogram){
    dataType cluster1NbSpikesPlusOne = spikesOfCluster1.nbOfColumns() + 1;
    dataType cluster2NbSpikes = spikesOfCluster2.nbOfColumns();
    dataType cluster2NbSpikesPlusOne = cluster2NbSpikes + 1;
    dataType spikeOfCluster2 = 1;
    int totalNbBins = (2 * halfBins) + 1;
    setNbBins(totalNbBins);
    //Initialize the array which will contain the correlogram data.
    values.assign(totalNbBins, 0u);
    //One additional bin is used for the upper boundary (and his content is later added to the last bin)
    std::vector<uint> tmpValues(totalNbBins + 1, 0u);

    //Cluster 1 will be the cluster of reference.
    for(dataType spikeOfCluster1 = 1; spikeOfCluster1 < cluster1NbSpikesPlusOne; ++spikeOfCluster1){

        double timeOfCluster1 = data.spikeTime(spikesOfCluster1,spikeOfCluster1);

        double lowerBound = timeOfCluster1 - timeWindowInRU/2;
        double upperBound = timeOfCluster1 + timeWindowInRU/2;

        //If the last spike of cluster2 is before the lower limit the computation is over.
        if(data.spikeTime(spikesOfCluster2,cluster2NbSpikes) < lowerBound) break;

        //Move along cluster2's spikes while the time of the spike is lower than lowerBound.
        for(;spikeOfCluster2 < cluster2NbSpikesPlusOne && data.spikeTime(spikesOfCluster2,spikeOfCluster2) < lowerBound; ++spikeOfCluster2){}

        //Loop backwards along cluster2's spikes and store the bin value as long as we still in the time frame (>= lowerBound)
        if(spikeOfCluster2 > 1){
            double backwardsTime;
            for(dataType backwardsSpike = spikeOfCluster2 - 1;backwardsSpike >= 1 && (backwardsTime = data.spikeTime(spikesOfCluster2,backwardsSpike)) >= lowerBound; --backwardsSpike){

                //calculate the bin.
                int bin = halfBins + static_cast<int>(floor(0.5 + (backwardsTime - timeOfCluster1)/ static_cast<double>(binSizeInRU)));
                if ( bin < 0 ) bin = 0;
                if ( bin > totalNbBins ) bin = totalNbBins;
                tmpValues[bin]++;
            }
        }

        //Loop forwards along cluster2's spikes and store the bin value as long as we still in the time frame (<= upperBound)
        double forwardsTime;
        //All the spikes at the limit of 2 bins are included in the left one if the time is not round.
        //The same thing is done for the last bin, so a spike of cluster2 having a time difference of timeWindowInRu
        //with a spike of cluster1 will not be computed.
        for(;spikeOfCluster2 < cluster2NbSpikesPlusOne && (forwardsTime = data.spikeTime(spikesOfCluster2,spikeOfCluster2)) < upperBound; ++spikeOfCluster2){
            //calculate the bin.
            int bin = halfBins + static_cast<int>(floor(0.5 + (forwardsTime - timeOfCluster1)/ static_cast<double>(binSizeInRU)));
            if ( bin < 0 ) bin = 0;
            if ( bin > totalNbBins ) bin = totalNbBins;
            tmpValues[bin]++;
        }

    }

    //If it is an autocorrelogram, remove the center bin.
    if(autoCorrelogram) tmpValues[halfBins] = 0;

    //Update last bin (see comment above)
    tmpValues[2 * halfBins] += tmpValues[totalNbBins];
    //Store values
    memcpy(values.data(), tmpValues.data(),totalNbBins * sizeof(uint));


    //Calculate the maximum and the shoulder
    for(int i = 0; i < totalNbBins; ++i)
        if(values[i] > max) max = values[i];

    //Computation of the asymptote: N1*N2*(binSize/Time)
    //with Time, time between the first common spike and the last common spike.
    double time;
    if(autoCorrelogram){
        //Computation also of the firing rate: nbSpikes / Time converted in seconds.
        time = data.spikeTime(spikesOfCluster2,cluster2NbSpikes) - data.spikeTime(spikesOfCluster2,1);
        if(time == 0){
            asymptote = 0;
            firingRate = 0;
        }
        else{
            asymptote = static_cast<float>(
                        static_cast<double>(cluster2NbSpikes) * static_cast<double>(cluster2NbSpikes) *
                        (static_cast<double>(binSizeInRU) / static_cast<double>(time))
                        );

            double timeInS = static_cast<double>(time *data.samplingInterval) / 1000000.0;
            firingRate = static_cast<float>(
                        static_cast<double>(cluster2NbSpikes) / (static_cast<long>(timeInS) + 1 )
                        );
        }
    }
    else{
        double clu1T1 = data.spikeTime(spikesOfCluster1,1);
        double clu2T1 = data.spikeTime(spikesOfCluster2,1);
        double clu1T2 = data.spikeTime(spikesOfCluster1,cluster1NbSpikesPlusOne - 1);
        double clu2T2 = data.spikeTime(spikesOfCluster2,cluster2NbSpikes);
        double T1;
        double T2;
        dataType clu1Spk1;
        dataType clu1Spk2;
        dataType clu2Spk1;
        dataType clu2Spk2;

        if((clu1T2 < clu2T1) || (clu2T2 < clu1T1)) asymptote = 0;
        else{
            if(clu1T1 < clu2T1){
                T1 = clu2T1;
                if(clu1T2 < clu2T2){
                    T2 = clu1T2;
                    //Search the number of spikes of the 2 clusters within "time"
                    clu1Spk1 = data.findSpikePosition(T1,spikesOfCluster1);
                    clu1Spk2 = cluster1NbSpikesPlusOne - 1;
                    clu2Spk1 = 1;
                    clu2Spk2 = data.findSpikePosition(T2,spikesOfCluster2);
                }
                else{
                    T2 = clu2T2;
                    //Search the number of spikes of the 2 clusters within "time"
                    clu1Spk1 = data.findSpikePosition(T1,spikesOfCluster1);
                    clu1Spk2 = data.findSpikePosition(T2,spikesOfCluster1);
                    clu2Spk1 = 1;
                    clu2Spk2 = cluster2NbSpikes;
                }
            }
            else{
                T1 = clu1T1;
                if(clu1T2 < clu2T2){
                    T2 = clu1T2;
                    //Search the number of spikes of the 2 clusters within "time"
                    clu1Spk1 = 1;
                    clu1Spk2 = cluster1NbSpikesPlusOne - 1;
                    clu2Spk1 = data.findSpikePosition(T1,spikesOfCluster2);
                    clu2Spk2 = data.findSpikePosition(T2,spikesOfCluster2);
                }
                else{
                    T2 = clu2T2;
                    //Search the number of spikes of the 2 clusters within "time"
                    clu1Spk1 = 1;
                    clu1Spk2 = data.findSpikePosition(T2,spikesOfCluster1);
                    clu2Spk1 = data.findSpikePosition(T1,spikesOfCluster2);
                    clu2Spk2 = cluster2NbSpikes;
                }
            }
            time = T2 - T1;
            if(time == 0) asymptote = 0;
            else asymptote = static_cast<float>(
                        static_cast<double>(clu1Spk2 - clu1Spk1 + 1) * static_cast<double>(clu2Spk2 - clu2Spk1 + 1) *
                        static_cast<double>(static_cast<double>(binSizeInRU) / static_cast<double>(time))
                        );
        }
    }
}

void Data::dropCorrelationEntries(int clusterId){
    //The correlogram counterpart of dropWaveformEntry() (epoch-snapshot
    //step 4): for writers that change the spike TIMESTAMPS behind an
    //unchanged membership (the realign), which publishSnapshot's
    //carry-forward equality cannot see.  Walks the CURRENT store's own pair
    //keys, so the pre-edit cluster list the old cleanCorrelation needed —
    //and the stale-pair class it fenced — has no referent anymore.  A
    //mid-compute owner keeps its object alive through its shared_ptr; its
    //identity-guarded terminal discards the result.
    std::shared_ptr<const ClusteringSnapshot> snap = currentSnapshot();
    CorrelationCacheStore& store = *snap->correlations;
    QList<CorrelationWaiter> orphans;
    {
        QMutexLocker lk(&store.m);
        for(auto it = store.byPair.begin(); it != store.byPair.end();){
            if(it.key().first == clusterId || it.key().second == clusterId){
                //Complete the waiters parked on every computation this drop
                //orphans: the owner's terminal takes an empty list from now
                //on, and nothing re-parks on a slot that is gone.
                for(auto slotIt = it.value().constBegin(); slotIt != it.value().constEnd(); ++slotIt)
                    orphans += store.waiters.take(slotIt.value().get());
                it = store.byPair.erase(it);
            }
            else
                ++it;
        }
    }
    for(const CorrelationWaiter& w : orphans) w.ticket->completeOne();
}

long Data::findSpikePosition(double time,SortableTable& spikesOfCluster){
    dataType clusterNbSpikes = spikesOfCluster.nbOfColumns();
    double currentTime = spikeTime(spikesOfCluster,clusterNbSpikes);
    if(currentTime == time) return clusterNbSpikes;


    int largeStep = 400;
    int smallStep = 20;
    int step = largeStep;
    long i = step + 1;

    for(; i <= clusterNbSpikes; i += step){
        double candidateTime = spikeTime(spikesOfCluster,i);
        if(candidateTime < time) continue;
        else{
            if(step != 1){
                i -= step;
                if(step == largeStep) step = smallStep;
                else step = 1;
            }
            else{
                return i;
            }
        }
    }

    //Process the last spikes separately
    if(step == largeStep){
        i -= step;
        step = smallStep;
        for(; i <= clusterNbSpikes; i += step){
            double candidateTime = spikeTime(spikesOfCluster,i);
            if(candidateTime < time) continue;
            else{
                if(step != 1){
                    i -= step;
                    step = 1;
                }
                else{
                    return i;
                }
            }
        }
    }
    //loop with a step of 1
    i -= step;
    for(;i <= clusterNbSpikes; ++i){
        double candidateTime = spikeTime(spikesOfCluster,i);
        if(candidateTime < time) continue;
        else{
            return i;
        }
    }

    return i;
}

void Data::duplicate(SortableTable* & spikesOfClusterTemp,ClusterInfoMap* & clusterInfoMapTemp){
    //The mutex protect spikesByCluster and clusterInfoMap so that only one thread can
    //access them at the time.
    {
        QMutexLocker lk(&mutex);
    spikesOfClusterTemp = new SortableTable(*spikesByCluster);
    clusterInfoMapTemp = new ClusterInfoMap(*clusterInfoMap);
    }
}

// ────────────────────────────────────────────────────────────────────────
// patch76 — Mean-subtracted sub-dimensional feature file for a single
// cluster.  Algorithm (works on feature columns 1..nbDimensions-1; the
// last column is the timestamp and gets passed through unchanged):
//
//   1. Pool the cluster's spike feature rows into a centered matrix R,
//      where R[i,j] = features(spikeRow_i, j) − mean[j].
//   2. Build the D×D symmetric covariance matrix C = R^T R / nSpikes.
//   3. Diagonalise C with cyclic Jacobi rotations (D small, ≤ ~50 for
//      typical electrode-group sizes; converges in 10-20 sweeps).
//   4. Sort eigenpairs by descending eigenvalue, keep top K.
//   5. Project each spike's residual onto those K eigenvectors:
//        residPCA[i, k] = sum_j R[i, j] * eigvec[j, k]
//   6. Quantise to int64 and write the .fet file with K+1 dimensions
//      (K residual-PCA dims + 1 original timestamp dim).
//
// Quantisation: feature values in the existing .fet files are int64.
// Residual-PCA outputs are doubles that can have a wide dynamic range.
// We rescale each output column independently so its range matches
// the dynamic range of the original features in that cluster (the
// 99.5 percentile spread).  This keeps the K residual columns
// numerically commensurate with each other and with the timestamp
// column, so KKExp's variance-based feature scaling treats them on
// equal footing.
//
// Cost: O(nSpikes × D²) for the covariance build, O(D³) per Jacobi
// sweep, O(nSpikes × D × K) for the projection.  For typical D ≈ 24
// and nSpikes ≈ 10000, the whole thing runs in a fraction of a
// second.  No external linear-algebra dependency required.
// ────────────────────────────────────────────────────────────────────────
int Data::createMeanSubtractedSubdimFeatureFile(int clusterId, int K,
                                                QFile& fetFile,
                                                QVector<double>* eigvalsOut)
{
    if (!clusterInfoMap || !spikesByCluster)
        return 0;
    const dataType cid = static_cast<dataType>(clusterId);
    if (!clusterInfoMap->contains(cid)) return 0;
    const ClusterInfo info = clusterInfoMap->value(cid);
    const dataType firstPos = info.firstSpikePosition();
    const dataType nSp      = info.nbSpikes();
    if (nSp < 3) return 0;        // need at least 3 spikes for a meaningful covariance
    if (nbDimensions < 2) return 0;

    // D = feature columns excluding the trailing timestamp column.
    const int D = nbDimensions - 1;
    K = std::max(1, std::min(K, D));

    // patch76-fix1 — populate reclusteringSpikesByCluster.
    //
    // integrateReclusteredClusters → loadReclusteredClusters reads
    // reclusteringSpikesByCluster.nbOfColumns() to know how many
    // spike labels to expect from the .clu file, and uses row 1 to
    // map back to global spike row indices.  Without this setup the
    // integration aborts with INCORRECT_CONTENT and the user sees
    // "The temporary file containing the new clusters contains
    // incorrect data." — the canonical createFeatureFile does this
    // setup; we missed it on the subdim path.
    //
    // Mirror the createFeatureFile setup for the single cluster:
    //   row 1 of reclusteringSpikesByCluster gets the global spike
    //                row indices into the features table
    //   row 2 is overwritten by loadReclusteredClusters with the
    //                offset-by-highestClusterId new labels
    reclusteringSpikesByCluster.setSize(nSp);
    memcpy(&(reclusteringSpikesByCluster)(1, 1),
           &(*spikesByCluster)(1, firstPos),
           nSp * sizeof(dataType));
    memcpy(&(reclusteringSpikesByCluster)(2, 1),
           &(*spikesByCluster)(2, firstPos),
           nSp * sizeof(dataType));

    // ── (1) Compute the cluster's mean over the D non-time columns. ──
    std::vector<double> mu(static_cast<size_t>(D), 0.0);
    for (dataType s = 0; s < nSp; ++s) {
        const dataType row = (*spikesByCluster)(1, firstPos + s);
        for (int j = 0; j < D; ++j) {
            // features is 1-indexed in both row and column.
            mu[static_cast<size_t>(j)] +=
                static_cast<double>(features(row, j + 1));
        }
    }
    const double invN = 1.0 / static_cast<double>(nSp);
    for (int j = 0; j < D; ++j) mu[static_cast<size_t>(j)] *= invN;

    // ── (2) Build symmetric covariance C = R^T R / nSp. ──
    std::vector<double> C(static_cast<size_t>(D) * D, 0.0);
    std::vector<double> resid(static_cast<size_t>(D));
    for (dataType s = 0; s < nSp; ++s) {
        const dataType row = (*spikesByCluster)(1, firstPos + s);
        for (int j = 0; j < D; ++j)
            resid[static_cast<size_t>(j)] =
                static_cast<double>(features(row, j + 1))
              - mu[static_cast<size_t>(j)];
        for (int j = 0; j < D; ++j) {
            const double rj = resid[static_cast<size_t>(j)];
            for (int k = j; k < D; ++k)
                C[static_cast<size_t>(j) * D + k] +=
                    rj * resid[static_cast<size_t>(k)];
        }
    }
    for (int j = 0; j < D; ++j) {
        for (int k = j; k < D; ++k) {
            C[static_cast<size_t>(j) * D + k] *= invN;
            C[static_cast<size_t>(k) * D + j] =
                C[static_cast<size_t>(j) * D + k];
        }
    }

    // ── (3) Cyclic Jacobi eigendecomposition. ──
    //   Maintains an eigenvector matrix V (initially identity).
    //   Each sweep zeroes the largest off-diagonal then rotates rows
    //   and columns of both C and V by the corresponding 2×2 Givens.
    std::vector<double> V(static_cast<size_t>(D) * D, 0.0);
    for (int j = 0; j < D; ++j) V[static_cast<size_t>(j) * D + j] = 1.0;
    const int    maxSweeps = 100;
    const double tol       = 1e-12;
    for (int sweep = 0; sweep < maxSweeps; ++sweep) {
        double offSum = 0.0;
        for (int p = 0; p < D - 1; ++p)
            for (int q = p + 1; q < D; ++q) {
                const double cpq = C[static_cast<size_t>(p) * D + q];
                offSum += cpq * cpq;
            }
        if (offSum < tol) break;
        for (int p = 0; p < D - 1; ++p) {
            for (int q = p + 1; q < D; ++q) {
                const double apq = C[static_cast<size_t>(p) * D + q];
                if (std::abs(apq) < 1e-18) continue;
                const double app = C[static_cast<size_t>(p) * D + p];
                const double aqq = C[static_cast<size_t>(q) * D + q];
                const double theta = (aqq - app) / (2.0 * apq);
                const double t = (theta >= 0.0)
                    ?  1.0 / (theta + std::sqrt(1.0 + theta * theta))
                    :  1.0 / (theta - std::sqrt(1.0 + theta * theta));
                const double c = 1.0 / std::sqrt(1.0 + t * t);
                const double s = t * c;
                C[static_cast<size_t>(p) * D + p] = app - t * apq;
                C[static_cast<size_t>(q) * D + q] = aqq + t * apq;
                C[static_cast<size_t>(p) * D + q] = 0.0;
                C[static_cast<size_t>(q) * D + p] = 0.0;
                for (int r = 0; r < D; ++r) {
                    if (r != p && r != q) {
                        const double arp = C[static_cast<size_t>(r) * D + p];
                        const double arq = C[static_cast<size_t>(r) * D + q];
                        C[static_cast<size_t>(r) * D + p] = c * arp - s * arq;
                        C[static_cast<size_t>(p) * D + r] =
                            C[static_cast<size_t>(r) * D + p];
                        C[static_cast<size_t>(r) * D + q] = s * arp + c * arq;
                        C[static_cast<size_t>(q) * D + r] =
                            C[static_cast<size_t>(r) * D + q];
                    }
                    const double vrp = V[static_cast<size_t>(r) * D + p];
                    const double vrq = V[static_cast<size_t>(r) * D + q];
                    V[static_cast<size_t>(r) * D + p] = c * vrp - s * vrq;
                    V[static_cast<size_t>(r) * D + q] = s * vrp + c * vrq;
                }
            }
        }
    }

    // ── (4) Sort eigenpairs by descending eigenvalue, take top K. ──
    std::vector<std::pair<double, int>> sortedEv(D);
    for (int j = 0; j < D; ++j)
        sortedEv[static_cast<size_t>(j)] =
            std::make_pair(C[static_cast<size_t>(j) * D + j], j);
    std::sort(sortedEv.begin(), sortedEv.end(),
        [](const std::pair<double,int>& a, const std::pair<double,int>& b) {
            return a.first > b.first;
        });
    if (eigvalsOut) {
        eigvalsOut->clear();
        eigvalsOut->reserve(K);
        for (int k = 0; k < K; ++k)
            eigvalsOut->append(sortedEv[static_cast<size_t>(k)].first);
    }

    // Pack top-K eigenvectors into evK[D × K] (column-major: evK[j*K+k]).
    std::vector<double> evK(static_cast<size_t>(D) * K, 0.0);
    for (int k = 0; k < K; ++k) {
        const int origCol = sortedEv[static_cast<size_t>(k)].second;
        for (int r = 0; r < D; ++r)
            evK[static_cast<size_t>(r) * K + k] =
                V[static_cast<size_t>(r) * D + origCol];
    }

    // ── (5) Project residuals onto top-K eigenvectors.  Also tally
    //       per-column min/max so we can rescale to a sensible int64
    //       quantisation range. ──
    std::vector<double> proj(static_cast<size_t>(nSp) * K, 0.0);
    std::vector<double> minVal(static_cast<size_t>(K),
                               std::numeric_limits<double>::infinity());
    std::vector<double> maxVal(static_cast<size_t>(K),
                               -std::numeric_limits<double>::infinity());
    for (dataType s = 0; s < nSp; ++s) {
        const dataType row = (*spikesByCluster)(1, firstPos + s);
        for (int j = 0; j < D; ++j)
            resid[static_cast<size_t>(j)] =
                static_cast<double>(features(row, j + 1))
              - mu[static_cast<size_t>(j)];
        for (int k = 0; k < K; ++k) {
            double val = 0.0;
            for (int j = 0; j < D; ++j)
                val += resid[static_cast<size_t>(j)]
                     * evK[static_cast<size_t>(j) * K + k];
            proj[static_cast<size_t>(s) * K + k] = val;
            if (val < minVal[static_cast<size_t>(k)])
                minVal[static_cast<size_t>(k)] = val;
            if (val > maxVal[static_cast<size_t>(k)])
                maxVal[static_cast<size_t>(k)] = val;
        }
    }

    // Rescale each projected column to ±2^28 range (well clear of
    // int64 overflow, comparable to the dynamic range of normalised
    // features in the original .fet).
    const double targetMax = static_cast<double>(1 << 28);
    std::vector<double> scale(static_cast<size_t>(K), 1.0);
    for (int k = 0; k < K; ++k) {
        const double span = std::max(std::abs(minVal[static_cast<size_t>(k)]),
                                     std::abs(maxVal[static_cast<size_t>(k)]));
        scale[static_cast<size_t>(k)] = (span > 1e-12)
            ? targetMax / span
            : 1.0;
    }

    // ── (6) Write .fet: int32 nDim header, then per-spike int64 rows
    //       of (K residual-PCA + 1 timestamp).  Match the existing
    //       binary format used by createFeatureFile above. ──
    fetFile.close();
    FILE* ff = fopen(fetFile.fileName().toLocal8Bit().constData(), "wb");
    if (!ff) return 0;
    const int32_t nDim32 = static_cast<int32_t>(K + 1);
    fwrite(&nDim32, sizeof(int32_t), 1, ff);
    for (dataType s = 0; s < nSp; ++s) {
        const dataType row = (*spikesByCluster)(1, firstPos + s);
        for (int k = 0; k < K; ++k) {
            const double v = proj[static_cast<size_t>(s) * K + k]
                           * scale[static_cast<size_t>(k)];
            const int64_t iv = static_cast<int64_t>(v);
            fwrite(&iv, sizeof(int64_t), 1, ff);
        }
        // Pass timestamp through unchanged so KKExp's chunk-by-time
        // machinery still works.
        const int64_t ts = static_cast<int64_t>(features(row, nbDimensions));
        fwrite(&ts, sizeof(int64_t), 1, ff);
    }
    fclose(ff);
    return K + 1;
}

// Raw-waveform median-residual variant of the sub-dimensional path.
// Centres each spike on the cluster's per-(channel,sample) MEDIAN waveform
// (robust to drift and outliers), then PCA-projects the residual waveforms and
// writes the top-K components as the recluster .fet.  Mirrors the .fet format
// and reclusteringSpikesByCluster setup of createMeanSubtractedSubdimFeatureFile,
// but D' = nbPtsBySpike (raw waveform points) and the samples come from .spk.
//
// Memory: an exact per-point median needs one in-memory copy of the cluster's
// spikes; that copy is held in the native acquisition width (T = int16 for
// two-byte recordings, int32 otherwise) rather than as double, roughly halving
// the footprint of the earlier float store.  The residual covariance is then
// accumulated in a single streaming pass over that store (only a Dp-length
// residual scratch is allocated; no nSp x Dp residual matrix), and the
// projection streams the same way.
template <class T>
int Data::medianWaveformResidualImpl(const QList<int>& clusterIds, int K,
                                     QFile& fetFile, QVector<double>* eigvalsOut)
{
    if (!clusterInfoMap || !spikesByCluster) return 0;
    if (clusterIds.isEmpty()) return 0;

    // Total spike count across the pooled clusters; validate each exists.
    dataType nSp = 0;
    for (int c : clusterIds) {
        const dataType cc = static_cast<dataType>(c);
        if (!clusterInfoMap->contains(cc)) return 0;
        nSp += clusterInfoMap->value(cc).nbSpikes();
    }
    if (nSp < 3) return 0;
    if (nbDimensions < 2) return 0;

    const int Dp = nbChannels * nbSamplesInWaveform;   // raw waveform points
    if (Dp < 2) return 0;
    K = std::max(1, std::min(K, Dp));

    // Pool the clusters into reclusteringSpikesByCluster, mirroring
    // createFeatureFile: row 1 = global spike indices into the feature table,
    // row 2 = the (later overwritten) labels.  Required or integration aborts.
    reclusteringSpikesByCluster.setSize(nSp);
    {
        dataType ins = 1;
        for (int c : clusterIds) {
            const ClusterInfo info = clusterInfoMap->value(static_cast<dataType>(c));
            const dataType fp = info.firstSpikePosition();
            const dataType n  = info.nbSpikes();
            memcpy(&(reclusteringSpikesByCluster)(1, ins),
                   &(*spikesByCluster)(1, fp), n * sizeof(dataType));
            memcpy(&(reclusteringSpikesByCluster)(2, ins),
                   &(*spikesByCluster)(2, fp), n * sizeof(dataType));
            ins += n;
        }
    }

    // ---- (1) Read the pooled raw waveforms into a native-width store. ----
    // .spk is sample-major; each spike is Dp samples at offset
    // (globalIdx-1)*Dp.  T matches the acquisition width (sizeof(T)==sampleSize).
    // Global spike indices come from the pooled reclusteringSpikesByCluster.
    FILE* spk = fopen(qPrintable(spkFileName), "rb");
    if (!spk) {
        qCritical() << "createMedianWaveformResidualFeatureFile: cannot open"
                    << spkFileName;
        return 0;
    }
    std::vector<T> W;
    try {
        W.resize(static_cast<size_t>(nSp) * Dp);
    } catch (const std::bad_alloc&) {
        qCritical() << "createMedianWaveformResidualFeatureFile: out of memory for"
                    << static_cast<long long>(nSp) << "spikes x" << Dp << "points";
        fclose(spk);
        return 0;
    }
    for (dataType s = 0; s < nSp; ++s) {
        const dataType gid = reclusteringSpikesByCluster(1, s + 1);   // 1-based
        const long long off = static_cast<long long>(gid - 1) * Dp
                            * static_cast<long long>(sizeof(T));
        T* wrow = &W[static_cast<size_t>(s) * Dp];
        if (neurosuite::core::fseek64(spk, off, SEEK_SET) != 0 ||
            fread(wrow, sizeof(T), Dp, spk) != static_cast<size_t>(Dp)) {
            qCritical() << "createMedianWaveformResidualFeatureFile: short read"
                           " at spike" << static_cast<long long>(gid);
            fclose(spk);
            return 0;
        }
    }
    fclose(spk);

    // ---- (2) Per-point median template. ----
    std::vector<double> med(static_cast<size_t>(Dp), 0.0);
    {
        std::vector<T> col(static_cast<size_t>(nSp));
        const size_t half = static_cast<size_t>(nSp) / 2;
        for (int j = 0; j < Dp; ++j) {
            for (dataType s = 0; s < nSp; ++s)
                col[static_cast<size_t>(s)] = W[static_cast<size_t>(s) * Dp + j];
            std::nth_element(col.begin(), col.begin() + half, col.end());
            double m = static_cast<double>(col[half]);
            if ((nSp & 1) == 0) {    // even: average the two central order stats
                T lo = std::numeric_limits<T>::min();
                for (size_t i = 0; i < half; ++i) if (col[i] > lo) lo = col[i];
                m = 0.5 * (static_cast<double>(lo) + static_cast<double>(col[half]));
            }
            med[static_cast<size_t>(j)] = m;
        }
    }

    // ---- (3) Streaming residual covariance C = R^T R / nSp. ----
    const double invN = 1.0 / static_cast<double>(nSp);
    std::vector<double> C(static_cast<size_t>(Dp) * Dp, 0.0);
    std::vector<double> resid(static_cast<size_t>(Dp));
    for (dataType s = 0; s < nSp; ++s) {
        const T* wrow = &W[static_cast<size_t>(s) * Dp];
        for (int j = 0; j < Dp; ++j)
            resid[static_cast<size_t>(j)] =
                static_cast<double>(wrow[j]) - med[static_cast<size_t>(j)];
        for (int j = 0; j < Dp; ++j) {
            const double rj = resid[static_cast<size_t>(j)];
            if (rj == 0.0) continue;
            double* Crow = &C[static_cast<size_t>(j) * Dp];
            for (int k = j; k < Dp; ++k)
                Crow[k] += rj * resid[static_cast<size_t>(k)];
        }
    }
    for (int j = 0; j < Dp; ++j)
        for (int k = j; k < Dp; ++k) {
            C[static_cast<size_t>(j) * Dp + k] *= invN;
            C[static_cast<size_t>(k) * Dp + j] = C[static_cast<size_t>(j) * Dp + k];
        }

    // ---- (4) Cyclic Jacobi eigendecomposition. ----
    std::vector<double> V(static_cast<size_t>(Dp) * Dp, 0.0);
    for (int j = 0; j < Dp; ++j) V[static_cast<size_t>(j) * Dp + j] = 1.0;
    const int    maxSweeps = 100;
    const double tol       = 1e-12;
    for (int sweep = 0; sweep < maxSweeps; ++sweep) {
        double offSum = 0.0;
        for (int p = 0; p < Dp - 1; ++p)
            for (int q = p + 1; q < Dp; ++q) {
                const double cpq = C[static_cast<size_t>(p) * Dp + q];
                offSum += cpq * cpq;
            }
        if (offSum < tol) break;
        for (int p = 0; p < Dp - 1; ++p)
            for (int q = p + 1; q < Dp; ++q) {
                const double apq = C[static_cast<size_t>(p) * Dp + q];
                if (std::abs(apq) < 1e-18) continue;
                const double app = C[static_cast<size_t>(p) * Dp + p];
                const double aqq = C[static_cast<size_t>(q) * Dp + q];
                const double theta = (aqq - app) / (2.0 * apq);
                const double t = (theta >= 0.0)
                    ?  1.0 / (theta + std::sqrt(1.0 + theta * theta))
                    :  1.0 / (theta - std::sqrt(1.0 + theta * theta));
                const double c = 1.0 / std::sqrt(1.0 + t * t);
                const double sn = t * c;
                C[static_cast<size_t>(p) * Dp + p] = app - t * apq;
                C[static_cast<size_t>(q) * Dp + q] = aqq + t * apq;
                C[static_cast<size_t>(p) * Dp + q] = 0.0;
                C[static_cast<size_t>(q) * Dp + p] = 0.0;
                for (int r = 0; r < Dp; ++r) {
                    if (r != p && r != q) {
                        const double arp = C[static_cast<size_t>(r) * Dp + p];
                        const double arq = C[static_cast<size_t>(r) * Dp + q];
                        C[static_cast<size_t>(r) * Dp + p] = c * arp - sn * arq;
                        C[static_cast<size_t>(p) * Dp + r] =
                            C[static_cast<size_t>(r) * Dp + p];
                        C[static_cast<size_t>(r) * Dp + q] = sn * arp + c * arq;
                        C[static_cast<size_t>(q) * Dp + r] =
                            C[static_cast<size_t>(r) * Dp + q];
                    }
                    const double vrp = V[static_cast<size_t>(r) * Dp + p];
                    const double vrq = V[static_cast<size_t>(r) * Dp + q];
                    V[static_cast<size_t>(r) * Dp + p] = c * vrp - sn * vrq;
                    V[static_cast<size_t>(r) * Dp + q] = sn * vrp + c * vrq;
                }
            }
    }

    // ---- (5) Top-K eigenpairs by descending eigenvalue. ----
    std::vector<std::pair<double, int>> sortedEv(Dp);
    for (int j = 0; j < Dp; ++j)
        sortedEv[static_cast<size_t>(j)] =
            std::make_pair(C[static_cast<size_t>(j) * Dp + j], j);
    std::sort(sortedEv.begin(), sortedEv.end(),
        [](const std::pair<double,int>& a, const std::pair<double,int>& b) {
            return a.first > b.first;
        });
    if (eigvalsOut) {
        eigvalsOut->clear();
        eigvalsOut->reserve(K);
        for (int k = 0; k < K; ++k)
            eigvalsOut->append(sortedEv[static_cast<size_t>(k)].first);
    }
    std::vector<double> evK(static_cast<size_t>(Dp) * K, 0.0);
    for (int k = 0; k < K; ++k) {
        const int origCol = sortedEv[static_cast<size_t>(k)].second;
        for (int r = 0; r < Dp; ++r)
            evK[static_cast<size_t>(r) * K + k] =
                V[static_cast<size_t>(r) * Dp + origCol];
    }

    // ---- (6) Streaming projection onto the top-K eigenvectors; tally range. ----
    std::vector<double> proj(static_cast<size_t>(nSp) * K, 0.0);
    std::vector<double> minVal(static_cast<size_t>(K),
                               std::numeric_limits<double>::infinity());
    std::vector<double> maxVal(static_cast<size_t>(K),
                               -std::numeric_limits<double>::infinity());
    for (dataType s = 0; s < nSp; ++s) {
        const T* wrow = &W[static_cast<size_t>(s) * Dp];
        for (int j = 0; j < Dp; ++j)
            resid[static_cast<size_t>(j)] =
                static_cast<double>(wrow[j]) - med[static_cast<size_t>(j)];
        for (int k = 0; k < K; ++k) {
            double val = 0.0;
            for (int j = 0; j < Dp; ++j)
                val += resid[static_cast<size_t>(j)]
                     * evK[static_cast<size_t>(j) * K + k];
            proj[static_cast<size_t>(s) * K + k] = val;
            if (val < minVal[static_cast<size_t>(k)]) minVal[static_cast<size_t>(k)] = val;
            if (val > maxVal[static_cast<size_t>(k)]) maxVal[static_cast<size_t>(k)] = val;
        }
    }
    const double targetMax = static_cast<double>(1 << 28);
    std::vector<double> scale(static_cast<size_t>(K), 1.0);
    for (int k = 0; k < K; ++k) {
        const double span = std::max(std::abs(minVal[static_cast<size_t>(k)]),
                                     std::abs(maxVal[static_cast<size_t>(k)]));
        scale[static_cast<size_t>(k)] = (span > 1e-12) ? targetMax / span : 1.0;
    }

    // ---- (7) Write .fet: int32 nDim header, per-spike int64 (K + timestamp). ----
    fetFile.close();
    FILE* ff = fopen(fetFile.fileName().toLocal8Bit().constData(), "wb");
    if (!ff) return 0;
    const int32_t nDim32 = static_cast<int32_t>(K + 1);
    fwrite(&nDim32, sizeof(int32_t), 1, ff);
    for (dataType s = 0; s < nSp; ++s) {
        const dataType row = reclusteringSpikesByCluster(1, s + 1);
        for (int k = 0; k < K; ++k) {
            const int64_t iv = static_cast<int64_t>(
                proj[static_cast<size_t>(s) * K + k] * scale[static_cast<size_t>(k)]);
            fwrite(&iv, sizeof(int64_t), 1, ff);
        }
        const int64_t ts = static_cast<int64_t>(features(row, nbDimensions));
        fwrite(&ts, sizeof(int64_t), 1, ff);
    }
    fclose(ff);
    return K + 1;
}

int Data::createMedianWaveformResidualFeatureFile(const QList<int>& clusterIds,
                                                  int K, QFile& fetFile,
                                                  QVector<double>* eigvalsOut)
{
    // Dispatch on acquisition width so the in-memory waveform store uses the
    // native sample type (int16 for two-byte recordings, int32 otherwise).
    if (isTwoBytesRecording)
        return medianWaveformResidualImpl<int16_t>(clusterIds, K, fetFile, eigvalsOut);
    return medianWaveformResidualImpl<int32_t>(clusterIds, K, fetFile, eigvalsOut);
}

void Data::createFeatureFile(QList<int>& clustersToRecluster,QFile& fetFile){
    // Desync guard: KlustersApp::slotRecluster also pre-validates this
    // via Data::clusterHasMembers before reaching us, so a desync
    // shouldn't make it this far.  Repeat the check here for
    // defence-in-depth — if a future code path calls createFeatureFile
    // outside slotRecluster, the same silent-empty-.fet bug must not
    // resurface.  Same handling as integrateBasinLabeling: abort early
    // (the temp file is left as-is; the QFile destructor closes it; the
    // caller checks the file exists / has the expected size).
    for (int cid : clustersToRecluster) {
        if (!clusterInfoMap->contains(static_cast<dataType>(cid))) {
            qWarning("createFeatureFile: cluster %d is in the recluster "
                     "list but absent from clusterInfoMap "
                     "(spikesByCluster ↔ clusterInfoMap desync) — "
                     "aborting before writing the temp .fet.  "
                     "KlustaKwik would otherwise see an empty .fet and "
                     "abort with the cryptic 'Array::SetSize: n < 1' "
                     "exception.", cid);
            return;
        }
    }
    dataType reclusteringNbSpikes = 0;
    //Loop on the selected clusters to calculate the total number of spikes
    QList<int>::iterator iterator;
    for(iterator = clustersToRecluster.begin(); iterator != clustersToRecluster.end(); ++iterator ){
        ClusterInfo clusterInfo = clusterInfoMap->value(static_cast<dataType>(*iterator));
        reclusteringNbSpikes += clusterInfo.nbSpikes();
    }
    reclusteringSpikesByCluster.setSize(reclusteringNbSpikes);//erase any previous data.

    //Loop on the selected clusters
    dataType upperInsertionIndex = 1;
    for(iterator = clustersToRecluster.begin(); iterator != clustersToRecluster.end(); ++iterator ){
        ClusterInfo clusterInfo = clusterInfoMap->value(static_cast<dataType>(*iterator));
        dataType firstSpikePosition = clusterInfo.firstSpikePosition();
        dataType nbSpikesOfCluster = clusterInfo.nbSpikes();
        //copy the 2 rows of spikesByCluster for the given cluster
        memcpy(&(reclusteringSpikesByCluster)(1,upperInsertionIndex),
               &(*spikesByCluster)(1,firstSpikePosition),
               nbSpikesOfCluster * sizeof(dataType));
        memcpy(&(reclusteringSpikesByCluster)(2,upperInsertionIndex),
               &(*spikesByCluster)(2,firstSpikePosition),
               nbSpikesOfCluster * sizeof(dataType));
        upperInsertionIndex += nbSpikesOfCluster;
    }

    // Write all features to file in binary .fet format:
    //   int32_t nDimensions; then nSpikes x nDimensions x int64_t row-major
    fetFile.close();
    FILE* ff = fopen(fetFile.fileName().toLocal8Bit().constData(), "wb");
    if (ff) {
        int32_t nDim32 = static_cast<int32_t>(nbDimensions);
        fwrite(&nDim32, sizeof(int32_t), 1, ff);
        for (dataType i = 1; i <= reclusteringNbSpikes; ++i) {
            dataType featuresRowIndex = reclusteringSpikesByCluster(1, i);
            for (int j = 1; j <= nbDimensions; ++j) {
                int64_t v = static_cast<int64_t>(features(featuresRowIndex, j));
                fwrite(&v, sizeof(int64_t), 1, ff);
            }
        }
        fclose(ff);
    }
}

void Data::createFeatureFileAgainst(int mixed, const QList<int>& references, dataType referenceCap, QFile& fetFile){
    reclusteringOrigin.clear();
    againstReport = ReclusterAgainstReport();
    againstReport.mixed = mixed;
    if (!clusterInfoMap->contains(static_cast<dataType>(mixed))) {
        qWarning("createFeatureFileAgainst: cluster %d is absent from clusterInfoMap -- aborting", mixed);
        return;
    }
    for (const int r : references)
        if (r == mixed || !clusterInfoMap->contains(static_cast<dataType>(r))) {
            qWarning("createFeatureFileAgainst: reference %d is the mixed cluster or absent -- aborting", r);
            return;
        }
    // A cluster's spikes lie in spikesByCluster in feature-row order, which is time order.
    const ClusterInfo mixedInfo = clusterInfoMap->value(static_cast<dataType>(mixed));
    const dataType nMixed = mixedInfo.nbSpikes();
    if (nMixed < 1) return;
    const dataType tFirst = features((*spikesByCluster)(1, mixedInfo.firstSpikePosition()), nbDimensions);
    const dataType tLast  = features((*spikesByCluster)(1, mixedInfo.firstSpikePosition() + nMixed - 1), nbDimensions);
    againstReport.mixedSpikes = static_cast<qint64>(nMixed);

    std::vector<dataType> rows, origin;                      // the pool: feature row, the cluster it is in
    for (dataType k = 0; k < nMixed; ++k) {
        rows.push_back((*spikesByCluster)(1, mixedInfo.firstSpikePosition() + k));
        origin.push_back(static_cast<dataType>(mixed));
    }
    for (const int r : references) {
        const ClusterInfo info = clusterInfoMap->value(static_cast<dataType>(r));
        const dataType first = info.firstSpikePosition(), n = info.nbSpikes();
        ReclusterAgainstReport::Reference ref;
        ref.id = r;
        ref.spikes = static_cast<qint64>(n);
        std::vector<dataType> take;                          // offsets into the cluster's run, ascending
        if (referenceCap < 1 || n <= referenceCap) {
            for (dataType k = 0; k < n; ++k) take.push_back(k);
        } else {
            // [lo, hi): the reference's spikes inside the mixed cluster's time span.
            dataType lo = 0, hi = n;
            while (lo < n && features((*spikesByCluster)(1, first + lo), nbDimensions) < tFirst) ++lo;
            while (hi > lo && features((*spikesByCluster)(1, first + hi - 1), nbDimensions) > tLast) --hi;
            const dataType inside = hi - lo;
            if (inside >= referenceCap) {
                for (dataType k = 0; k < referenceCap; ++k)  // evenly through the span
                    take.push_back(lo + (k * inside) / referenceCap);
            } else {
                dataType a = lo, b = hi;                     // widen to the nearest outside it, either side in turn
                while (b - a < referenceCap) {
                    const bool canLeft = a > 0, canRight = b < n;
                    if (!canLeft && !canRight) break;
                    if (canLeft && (!canRight || (lo - a) <= (b - hi))) --a; else ++b;
                }
                for (dataType k = a; k < b; ++k) take.push_back(k);
            }
        }
        ref.pooled = static_cast<qint64>(take.size());
        againstReport.references.append(ref);
        for (const dataType k : take) {
            rows.push_back((*spikesByCluster)(1, first + k));
            origin.push_back(static_cast<dataType>(r));
        }
    }

    const dataType nPool = static_cast<dataType>(rows.size());
    reclusteringSpikesByCluster.setSize(nPool);              // erases any previous data
    for (dataType i = 1; i <= nPool; ++i) {
        reclusteringSpikesByCluster(1, i) = rows[static_cast<size_t>(i - 1)];
        reclusteringSpikesByCluster(2, i) = origin[static_cast<size_t>(i - 1)];
    }
    reclusteringOrigin = std::move(origin);

    // The binary .fet, as createFeatureFile writes it.
    fetFile.close();
    FILE* ff = fopen(fetFile.fileName().toLocal8Bit().constData(), "wb");
    if (ff) {
        const int32_t nDim32 = static_cast<int32_t>(nbDimensions);
        fwrite(&nDim32, sizeof(int32_t), 1, ff);
        for (dataType i = 1; i <= nPool; ++i) {
            const dataType featuresRowIndex = reclusteringSpikesByCluster(1, i);
            for (int j = 1; j <= nbDimensions; ++j) {
                const int64_t v = static_cast<int64_t>(features(featuresRowIndex, j));
                fwrite(&v, sizeof(int64_t), 1, ff);
            }
        }
        fclose(ff);
    }
}

QVector<dataType> Data::createFeatureFileSorted(QList<int>& clustersToRecluster, const QString& fetPath){
    QVector<dataType> rows;
    for (int cid : clustersToRecluster)
        if (!clusterInfoMap->contains(static_cast<dataType>(cid))) {
            qWarning("createFeatureFileSorted: cluster %d absent from clusterInfoMap -- aborting", cid);
            return rows;
        }
    // (feature row, cluster id) of every spike of the selection, then time order.
    QVector<QPair<dataType, dataType>> spk;
    for (int cid : clustersToRecluster) {
        const ClusterInfo info = clusterInfoMap->value(static_cast<dataType>(cid));
        const dataType f = info.firstSpikePosition();
        for (dataType i = f; i < f + info.nbSpikes(); ++i)
            spk.append(qMakePair((*spikesByCluster)(1, i), (*spikesByCluster)(2, i)));
    }
    std::sort(spk.begin(), spk.end(),
              [](const QPair<dataType, dataType>& a, const QPair<dataType, dataType>& b){ return a.first < b.first; });
    const dataType n = static_cast<dataType>(spk.size());
    reclusteringSpikesByCluster.setSize(n);            // erases any previous data
    rows.reserve(spk.size());
    for (dataType i = 1; i <= n; ++i) {
        reclusteringSpikesByCluster(1, i) = spk[static_cast<int>(i - 1)].first;
        reclusteringSpikesByCluster(2, i) = spk[static_cast<int>(i - 1)].second;
        rows.append(spk[static_cast<int>(i - 1)].first);
    }
    // the open clustering's features, binary .fet: int32 nDimensions, then rows of int64
    FILE* ff = fopen(fetPath.toLocal8Bit().constData(), "wb");
    if (!ff) { rows.clear(); return rows; }
    const int32_t nDim32 = static_cast<int32_t>(nbDimensions);
    fwrite(&nDim32, sizeof(int32_t), 1, ff);
    for (dataType i = 1; i <= n; ++i) {
        const dataType r = reclusteringSpikesByCluster(1, i);
        for (int j = 1; j <= nbDimensions; ++j) {
            const int64_t v = static_cast<int64_t>(features(r, j));
            fwrite(&v, sizeof(int64_t), 1, ff);
        }
    }
    fclose(ff);
    return rows;
}

bool Data::integrateReclusteredClusters(QList<int>& clustersToRecluster,QList<int>& reclusteredClusterList, QFile& clusterFile,
                                        bool against){
    //Replace the cluster ids in reclusteringSpikesByCluster by the new ones.
    if(!loadReclusteredClusters(clusterFile)) return 0;

    // A recluster AGAINST REFERENCES: the sorter saw the mixed cluster pooled with its references,
    // and only the mixed cluster changes.  Note where each reference's spikes fell, then keep the
    // entries of the mixed cluster alone -- from here on this is a recluster of that one cluster,
    // and the references are among the clusters copied as they are.
    if (against) {
        const dataType nPool = reclusteringSpikesByCluster.nbOfColumns();
        const dataType mixed = static_cast<dataType>(againstReport.mixed);
        if (static_cast<dataType>(reclusteringOrigin.size()) != nPool || againstReport.mixed < 0
            || clustersToRecluster.size() != 1 || clustersToRecluster.first() != againstReport.mixed) {
            qWarning() << "Data::integrateReclusteredClusters: the recluster against references does not match"
                       << "the pool that was written -- aborting, cluster state unchanged";
            reclusteringSpikesByCluster.setSize(0, true);
            reclusteringOrigin.clear();
            return 0;
        }
        QMap<int, qint64> all;                               // sorter cluster (as a new id) -> pooled spikes
        QHash<int, QMap<int, qint64>> ofReference;           // reference -> sorter cluster -> its spikes
        std::vector<dataType> keptRow, keptLabel;
        for (dataType i = 1; i <= nPool; ++i) {
            const int label = static_cast<int>(reclusteringSpikesByCluster(2, i));
            const dataType from = reclusteringOrigin[static_cast<size_t>(i - 1)];
            ++all[label];
            if (from == mixed) {
                ++againstReport.pieces[label];
                if (!againstReport.pieceRow.contains(label))
                    againstReport.pieceRow.insert(label, reclusteringSpikesByCluster(1, i));
                keptRow.push_back(reclusteringSpikesByCluster(1, i));
                keptLabel.push_back(static_cast<dataType>(label));
            } else {
                ++ofReference[static_cast<int>(from)][label];
            }
        }
        againstReport.ignored = static_cast<int>(all.size() - againstReport.pieces.size());
        for (ReclusterAgainstReport::Reference& ref : againstReport.references) {
            const QMap<int, qint64> where = ofReference.value(ref.id);
            for (auto it = where.constBegin(); it != where.constEnd(); ++it) {
                ref.largest = std::max(ref.largest, it.value());
                if (againstReport.pieces.contains(it.key())) ref.byPiece.insert(it.key(), it.value());
                else ref.elsewhere += it.value();
            }
        }
        const dataType nKept = static_cast<dataType>(keptRow.size());
        reclusteringSpikesByCluster.setSize(nKept);
        for (dataType i = 1; i <= nKept; ++i) {
            reclusteringSpikesByCluster(1, i) = keptRow[static_cast<size_t>(i - 1)];
            reclusteringSpikesByCluster(2, i) = keptLabel[static_cast<size_t>(i - 1)];
        }
        reclusteringOrigin.clear();
    }

    //The new information about the cluster will be inserted in the table pointed by spikesByClusterTemp
    SortableTable* spikesByClusterTemp = new SortableTable();
    spikesByClusterTemp->setSize(nbSpikes);

    //Create a new map which will contain the new information about the position of the clusters
    ClusterInfoMap* clusterInfoMapTemp = new ClusterInfoMap();

    //Iteration on the clusters to copy the unchanged clusters.
    ClusterInfoMap::ConstIterator infoMapIterator;
    dataType upperInsertionIndex = 1;

    //NB: the iterator iterates on the items sorted by their key
    for(infoMapIterator = clusterInfoMap->constBegin(); infoMapIterator != clusterInfoMap->constEnd(); ++infoMapIterator){
        dataType firstSpikePosition = infoMapIterator.value().firstSpikePosition();
        dataType nbSpikesOfCluster = infoMapIterator.value().nbSpikes();
        dataType clusterId = infoMapIterator.key();

        //if clustersToRecluster does not contains the current cluster, this cluster is let unchanged
        //and its information is simply copy as is from spikesByCluster to spikesByClusterTemp
        if(!clustersToRecluster.contains(static_cast<int>(clusterId))){
            //copy the 2 rows of spikesByCluster for the given cluster
            memcpy(&(*spikesByClusterTemp)(1,upperInsertionIndex),
                   &(*spikesByCluster)(1,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            memcpy(&(*spikesByClusterTemp)(2,upperInsertionIndex),
                   &(*spikesByCluster)(2,firstSpikePosition),
                   nbSpikesOfCluster * sizeof(dataType));
            //Construct the new clusterInfoMap
            clusterInfoMapTemp->insert(clusterId,ClusterInfo(upperInsertionIndex,nbSpikesOfCluster));
            upperInsertionIndex += nbSpikesOfCluster;
        }
    }

    //Sort by time the spikes of the reclustered clusters.
    reclusteringSpikesByCluster.sort(1);

    dataType reclusteringNbSpikes = reclusteringSpikesByCluster.nbOfColumns();

    QMap<dataType,dataType> clusters;
    dataType max = reclusteringNbSpikes + 1;
    //Count the number of spikes for each cluster.
    for(dataType i = 1; i < max; ++i){
        dataType clusterId = reclusteringSpikesByCluster(2,i);
        clusters[clusterId]++;
    }

    //Initialize positions, for each clusterId the value is set to the position of the first spike.
    //The clusters will sorted by clusterId in spikesByClusterTemp. Initialize clusterInfoMapTemp.
    QMap<dataType,dataType> positions;
    QMap<dataType,dataType>::Iterator clusterIterator;
    int index = upperInsertionIndex;//The first new cluster will start after all the clusters which were not reclustered.
    for(clusterIterator = clusters.begin(); clusterIterator != clusters.end(); ++clusterIterator){
        dataType clusterId = clusterIterator.key();
        reclusteredClusterList.append(static_cast<int>(clusterId));
        positions[clusterId] =  index;
        clusterInfoMapTemp->insert(clusterId,ClusterInfo(index,clusterIterator.value()));
        index += clusterIterator.value();
    }

    // ── ROOT GUARD: the reclustered table must account for EXACTLY nbSpikes ──
    // spikesByClusterTemp was sized to nbSpikes.  The writes fill
    //   [1, upperInsertionIndex)      from the unchanged clusters, and
    //   [upperInsertionIndex, index)  from the reclustered spikes,
    // so (index - 1) is the total number of spikes this integration accounts for.
    // A correct recluster only RE-LABELS existing spikes, so this must equal
    // nbSpikes.  If the reclustering .clu came back with a different spike count
    // than the clusters sent to KlustaKwik (a short/long count from the recluster
    // pipeline — e.g. a preceding realign that dropped spikes), then:
    //   * short -> the tail [index, nbSpikes] is never written and stays
    //              zero-initialised.  Those positions read as cluster 0 (row 2==0)
    //              with feature row 0 (row 1==0): cluster 0's row-table count is
    //              inflated over its clusterInfoMap count ([clustermap-invariant]
    //              fires at the next prepareUndo) and every features(0,f) read
    //              runs off the front of the matrix — and prepareUndo commits, then
    //              a save PERSISTS, the corrupt table.
    //   * long  -> the Pass-D writes below would overrun the nbSpikes-sized buffer.
    // Refuse rather than commit corruption.  We abort BEFORE prepareUndo and before
    // the fill loop, so spikesByCluster / clusterInfoMap are untouched; the
    // KlustersDoc wrapper maps false -> INCORRECT_CONTENT and cleans up the temp
    // files, matching the existing loadReclusteredClusters-failure abort contract.
    if(static_cast<dataType>(index) - 1 != nbSpikes){
        qWarning() << "Data::integrateReclusteredClusters: spike accounting mismatch —"
                   << "unchanged" << (upperInsertionIndex - 1)
                   << "+ reclustered" << reclusteringNbSpikes
                   << "=" << (static_cast<dataType>(index) - 1)
                   << "!= nbSpikes" << nbSpikes
                   << "— aborting integration, cluster state unchanged";
        reclusteringSpikesByCluster.setSize(0,true);
        delete spikesByClusterTemp;
        delete clusterInfoMapTemp;
        return 0;
    }

    //Fill spikesByClusterTemp with the data of the reclustered clusters sorted by cluster and by time (<=> position in the fet file)
    for(dataType i = 1; i < max; ++i){
        dataType clusterId = reclusteringSpikesByCluster(2,i);
        dataType position = positions[clusterId];
        dataType positionInFet = reclusteringSpikesByCluster(1,i);
        (*spikesByClusterTemp)(1,position) = positionInFet;
        (*spikesByClusterTemp)(2,position) = clusterId;
        positions[clusterId] ++;
    }

    //clear reclusteringSpikesByCluster
    reclusteringSpikesByCluster.setSize(0,true);


    //Deal with the undo mechanism
    bool dimChanged = clustersToRecluster.contains(0);
    prepareUndo(spikesByClusterTemp,clusterInfoMapTemp,dimChanged);

    //If the cluster 0 have been recluster (very unlikely), the max and min
    // dimensions have to be recalculated. If minMaxThread is running, the call
    //will wait until it finishes before starting the thread again.
    if(dimChanged){
        restartDimensionExtrema(clustersToRecluster);
    }

    //No reclustered-cluster cache walk (epoch-snapshot step 8): the sources
    //were dissolved or mutated by the integration, so the publish in
    //prepareUndo() above already left their entries behind — the historical
    //per-cluster drop had nothing left to remove from the new stores.

    // Localisation probe: the reclustered table was just installed (prepareUndo).
    // If the recluster integration left spikesByCluster referencing a feature row
    // past the matrix, this fires HERE (naming the op) rather than later in a
    // curation-log snapshot.
    checkSpikeFeatureInvariant("integrateReclusteredClusters");

    return 1;
}


bool Data::loadReclusteredClusters(QFile &clusterFile){
    // Binary .clu format written by KlustaKwik:
    //   int32_t  nClusters  (number of distinct cluster labels)
    //   nSpikes * int32_t   cluster IDs, 1-based
    //
    // We offset each ID by highestClusterId so new clusters don't collide
    // with existing ones.

    dataType highestId = highestIdForAllocation();
    const dataType maxK = reclusteringSpikesByCluster.nbOfColumns();

    NS3_DIAG() << "loadReclusteredClusters: expecting" << maxK
             << "spike labels, highestClusterId=" << highestId;

    const QString path = clusterFile.fileName();
    clusterFile.close();

    FILE* fp = fopen(path.toLocal8Bit().constData(), "rb");
    if (!fp) {
        qWarning() << "loadReclusteredClusters: cannot open" << path;
        return 0;
    }

    // Read nClusters header
    int32_t nClusters32 = 0;
    if (fread(&nClusters32, sizeof(int32_t), 1, fp) != 1) {
        qWarning() << "loadReclusteredClusters: cannot read header";
        fclose(fp); return 0;
    }
    NS3_DIAG() << "loadReclusteredClusters: header nClusters=" << nClusters32;

    // Read spike labels
    dataType k = 1;
    int32_t id32 = 0;
    while (fread(&id32, sizeof(int32_t), 1, fp) == 1) {
        if (k > maxK) {
            qWarning() << "loadReclusteredClusters: too many labels (k="
                     << k << "> maxK=" << maxK << ") — aborting";
            fclose(fp); return 0;
        }
        reclusteringSpikesByCluster(2, k++) =
            static_cast<dataType>(id32) + highestId;
    }
    fclose(fp);

    NS3_DIAG() << "loadReclusteredClusters: read" << (k - 1)
             << "labels, expected" << maxK;

    if (k != (maxK + 1))
        return 0;
    else
        return 1;
}

void Data::getClusterUserInformation (int pGroup,QMap<int,ClusterUserInformation>& userInfoMap)const{
    // This method is called from SaveThread (off the main thread) while the main
    // thread may concurrently modify clusterInfoMap via undo/redo/clustering.
    // Take a snapshot of the map under the mutex to avoid a use-after-free.
    // Take a snapshot under the mutex; iterate after releasing it.
    ClusterInfoMap localSnapshot;
    {
        QMutexLocker lk(&mutex);
        localSnapshot = *clusterInfoMap;
    }

    //Iteration on the clusters
    ClusterInfoMap::Iterator iterator;

    //NB: the iterator iterates on the items sorted by their key
    for(iterator = localSnapshot.begin(); iterator != localSnapshot.end(); ++iterator) {
        int clusterId = static_cast<int>(iterator.key());

        if(clusterId == 0 || clusterId == 1) continue;

        ClusterUserInformation currentClusterUserInformation = ClusterUserInformation(pGroup,clusterId,iterator.value().annotation());

        userInfoMap.insert(clusterId,currentClusterUserInformation);
    }
}


// ---------------------------------------------------------------------------
// Spike re-alignment helpers
// ---------------------------------------------------------------------------

// Both write the table in place while the view jobs may be reading it: the writers supersede
// those jobs without waiting, and a job reading a row mid-update makes a result its generation
// guard discards (the contract is stated at the nudge's supersede, klustersdoc_realign.cpp).
// A ThreadSanitizer build is told so, and checks everything else.
bool Data::updateFeatureRow(dataType spikeIndex, const QList<dataType>& newValues)
{
    if (spikeIndex < 1 || spikeIndex > nbSpikes) return false;
    const threadhandoff::AcceptedTornWrites accepted;
    int nFeat = nbDimensions - 1; // exclude timestamp column
    for (qsizetype d = 0; d < static_cast<qsizetype>(nFeat) && d < newValues.size(); ++d)
        features(spikeIndex, d + 1) = newValues[d];
    return true;
}

bool Data::updateTimestamp(dataType spikeIndex, dataType newTimestamp)
{
    if (spikeIndex < 1 || spikeIndex > nbSpikes) return false;
    const threadhandoff::AcceptedTornWrites accepted;
    features(spikeIndex, nbDimensions) = newTimestamp;
    return true;
}

void Data::restartDimensionExtrema(const QList<int>& modifiedClusters)
{
    //If the minMaxThread has not finished, wait until it is done
    minMaxThread->wait();
    //Reset the flag to false so the minMaxThread can do the computation
    clusterZeroJustModified = false;
    // setModifiedClusters MUST be called before start(), so the thread sees the
    // correct cluster list from the moment it begins running rather than
    // whatever list the PREVIOUS launch left behind.
    minMaxThread->setModifiedClusters(modifiedClusters);
    minMaxThread->start();
}

void Data::invalidateWaveformCache(int clusterId)
{
    // The compact template dies with the display cache: every edit path already
    // calls this, so hanging the template off it means a template can never
    // outlive the membership it was computed from.  Unlike the display cache
    // there is no in-flight case to worry about -- the template builder does not
    // run concurrently with an edit.
    clusterTemplates.remove(clusterId);

    // Drop the entry from the current epoch's store so the next request
    // re-reads from the .spk file (epoch-snapshot step 3b).  The old
    // in-flight flagging is gone: a mid-flight owner's terminals are
    // contains-guarded, so it discards its own result and the next request
    // starts a fresh load.
    dropWaveformEntry(clusterId);
}

void Data::invalidateCorrelogramCache(int clusterId)
{
    // Remove all cached correlogram entries that involve this cluster from
    // the current epoch's store, so the next CorrelationThread recomputes
    // them from the updated in-memory timestamps (epoch-snapshot step 4).
    dropCorrelationEntries(clusterId);
}
