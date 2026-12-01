/***************************************************************************
    klustersdoc_pcatree.cpp
    -----------------------
    The tree of local PCA spaces of the curation (formats/pct.md): for every
    logged step that changes a cluster's members, the per-channel PCA fitted on
    each cluster it leaves, aligned inside the cluster, with the clusters its
    spikes came from as parents.  A cluster is known by its members
    (pcatree::membersHash), so a rename finds its node again and an undo the node
    from before.  Fitted on a thread of its own from a copy of the rows; held in
    memory and written by Save in its commit, as <base>.pct.<method>.<group>[.<stage>].

    Copyright (C) 2026  neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/

#include "klustersdoc.h"
#include "threadhandoff.h"
#include "klustersdoc_internal.h"
#include "spkmemory.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QMutexLocker>
#include <QRunnable>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <limits>

namespace pt = neurosuite::pcatree;

namespace {

/** Steps that change no cluster's members: no node.  (A rename keeps the members, so the node
 *  is found again by them.) */
bool movesMembers(CurationLogger::ActionType t)
{
    using A = CurationLogger::ActionType;
    switch (t) {
    case A::REALIGN: case A::NUDGE: case A::UNDO: case A::REDO: case A::RENUMBER_PARTIAL:
    case A::SORT_ALL: case A::GESTURE: case A::CONSIDERED:
        return false;
    default:
        return true;
    }
}

bool sharesARow(const std::vector<int64_t>& a, const std::vector<int64_t>& b)
{
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) return true;
        if (a[i] < b[j]) ++i; else ++j;
    }
    return false;
}

}  // namespace

std::vector<int64_t> KlustersDoc::pcaTreeRows(int layer, int cluster) const
{
    std::vector<int64_t> rows;
    Data* d = layer == 1 ? childData : clusteringData;
    if (!d) return rows;
    SortableTable pos;
    if (!d->spikePositions(cluster, pos)) return rows;
    const int64_t nSpikes = static_cast<int64_t>(clusteringData->totalNbOfSpikes());
    const long n = static_cast<long>(d->nbOfSpikes(static_cast<dataType>(cluster)));
    rows.reserve(static_cast<std::size_t>(n));
    for (long s = 0; s < n; ++s) {
        const int64_t row = static_cast<int64_t>(pos(1, s + 1)) - 1;
        if (row >= 0 && row < nSpikes) rows.push_back(row);
    }
    std::sort(rows.begin(), rows.end());
    return rows;
}

void KlustersDoc::pcaTreeOpen()
{
    pcaTreeReset();
    PcaTreeState& T = pcaTree;
    if (!clusteringData || !curationLogger || !curationLogger->isOpen()) {
        T.disabledWhy = tr("the curation log is off");
        return;
    }
    T.path = QString::fromStdString(pt::pathForClu(QFile::encodeName(docUrl).toStdString()));
    if (T.path.isEmpty()) { T.disabledWhy = tr("the cluster file's name has no \".clu.\""); return; }
    // The waveforms of the .clu's own space, and their geometry.
    T.spkPath = QFileInfo::exists(pendingSpkPath) ? pendingSpkPath : origSpkPath;
    const int64_t nSpikes = static_cast<int64_t>(clusteringData->totalNbOfSpikes());
    const int nChannels = clusteringData->nbOfChannels();
    const qint64 bytes = QFileInfo(T.spkPath).size();
    if (nSpikes < 2 || nChannels < 1 || bytes % (2LL * nSpikes * nChannels) != 0) {
        T.disabledWhy = tr("%1 is not this clustering's waveforms").arg(QFileInfo(T.spkPath).fileName());
        return;
    }
    T.nSamples = static_cast<int>(bytes / (2LL * nSpikes * nChannels));
    T.nChannels = nChannels;
    // The window and the components: the .clu space's .pca when it fits the records.
    T.fit = pt::FitParams();
    T.fit.data2use = T.nSamples;
    T.fit.nComp = std::max(1, clusteringData->nbOfFeaturesByChannel());
    {
        const QString dir = QFileInfo(docUrl).absolutePath();
        const std::string stem = (dir + QDir::separator() + baseName).toStdString();
        neurosuite::core::PcaBasis pca;
        const std::string cands[2] = {
            neurosuite::custody::methodPath(stem, "pca", originMethod.toStdString(), electrodeGroupID.toInt()),
            neurosuite::custody::untaggedPath(stem, "pca", electrodeGroupID.toInt()) };
        for (const std::string& p : cands)
            if (neurosuite::core::loadPca(p, pca) && pca.valid() && pca.nCh == nChannels
                && pca.recShift >= 0 && pca.recShift + pca.data2use <= T.nSamples) {
                T.fit.recShift = pca.recShift; T.fit.data2use = pca.data2use; T.fit.nComp = pca.nComp;
                T.fit.method = pca.method; T.fit.nInputChannels = pca.nInputChannels;
                break;
            }
    }
    // The tree so far: carried on when it is of this space; never replaced by one it cannot read.
    if (QFileInfo::exists(T.path)) {
        pt::Tree t = pt::read(QFile::encodeName(T.path).toStdString());
        if (!t.ok) { T.disabledWhy = tr("%1 cannot be read (%2); it is left as it is").arg(QFileInfo(T.path).fileName(), QString::fromStdString(t.error)); return; }
        if (t.method != originMethod.toStdString() || t.nChannels != T.nChannels || t.nSamples != T.nSamples) {
            T.disabledWhy = tr("%1 is of another space (%2, %3 x %4); it is left as it is")
                                .arg(QFileInfo(T.path).fileName(), QString::fromStdString(t.method)).arg(t.nChannels).arg(t.nSamples);
            return;
        }
        T.tree = std::move(t);
    } else {
        T.tree = pt::Tree();
        T.tree.method = originMethod.toStdString();
        T.tree.group = electrodeGroupID.toInt();
        T.tree.nChannels = T.nChannels;
        T.tree.nSamples = T.nSamples;
        T.tree.ok = true;
    }
    for (const pt::Node& n : T.tree.nodes)
        if (n.cluster >= 0 && n.layer <= 1) T.byMembers[n.layer].insert(n.members, n.id);   // the newest wins
    T.nextId = T.tree.nextId();
    T.session = curationLogger->session();
    T.active = true;
}

void KlustersDoc::pcaTreeReset()
{
    // The fits under way finish first (they read the waveforms through their own copy of the
    // pointer); what they leave is of the document before and is dropped.
    if (pcaTreePool) pcaTreePool->waitForDone();
    ++pcaTreeGeneration;
    {
        QMutexLocker lock(&pcaTreeMutex);
        pcaTreeDone.clear();
    }
    pcaTree = PcaTreeState();
}

int64_t KlustersDoc::pcaTreeRoot()
{
    PcaTreeState& T = pcaTree;
    for (const pt::Node& n : T.tree.nodes)
        if (n.action == "ROOT" && n.layer == 0 && n.cluster == -1) return n.id;
    // the whole group, as stored (alignment across units means nothing)
    std::vector<int64_t> all(static_cast<std::size_t>(clusteringData->totalNbOfSpikes()));
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = static_cast<int64_t>(i);
    return pcaTreeAdd(QStringLiteral("ROOT"), -1, 0, {}, std::move(all), /*whole group*/ true);
}

int64_t KlustersDoc::pcaTreeAdd(const QString& action, int cluster, int layer, const std::vector<int64_t>& parents,
                                std::vector<int64_t> rows, bool wholeGroup)
{
    PcaTreeState& T = pcaTree;
    pt::Node n;
    n.id = T.nextId++;
    n.parents = parents;
    n.source = "klusters";
    n.session = T.session.toStdString();
    n.action = action.toStdString();
    n.step = T.step;
    n.cluster = cluster;
    n.layer = static_cast<uint8_t>(layer);
    n.nSpikes = static_cast<int64_t>(rows.size());
    n.members = pt::membersHash(rows);
    n.nFit = 0;
    // the time span, from the time column of the features
    const int timeDim = clusteringData->nbOfDimensionsTotal();
    if (!rows.empty()) {
        n.tFirst = std::numeric_limits<int64_t>::max(); n.tLast = std::numeric_limits<int64_t>::min();
        for (const int64_t r : rows) {
            const int64_t t = static_cast<int64_t>(clusteringData->featureValue(static_cast<dataType>(r + 1), timeDim));
            n.tFirst = std::min(n.tFirst, t); n.tLast = std::max(n.tLast, t);
        }
    }
    T.tree.nodes.push_back(n);
    if (cluster >= 0) T.byMembers[layer].insert(n.members, n.id);
    T.fitting.insert(n.id);
    T.changed = true;

    // Fitted on a thread of its own, from the rows and the waveforms held in memory.
    const std::shared_ptr<const QByteArray> spk = SpkMemoryCache::instance().get(T.spkPath);
    pt::FitParams fit = T.fit;
    if (wholeGroup) { fit.maxShift = 0; fit.maxSpikes = 20000; }
    const int nSamples = T.nSamples, nChannels = T.nChannels;
    const quint64 generation = pcaTreeGeneration;
    const int64_t id = n.id;
    if (!pcaTreePool) {
        pcaTreePool = std::make_unique<QThreadPool>();
        pcaTreePool->setMaxThreadCount(1);
        // Bookkeeping, never in the way of what the curator waits for: on a machine of few cores a
        // fit at normal priority delayed the realign after a recluster (SCHED_IDLE on Linux).
        pcaTreePool->setThreadPriority(QThread::IdlePriority);
    }
    threadhandoff::publish(&pcaTreePool);   // the fit's inputs, to the pool thread (threadhandoff.h)
    pcaTreePool->start([this, spk, fit, nSamples, nChannels, generation, id, rows = std::move(rows)]() {
        threadhandoff::receive(&pcaTreePool);
        PcaTreeFitted f;
        f.generation = generation;
        f.id = id;
        if (!spk || spk->size() < static_cast<qsizetype>(rows.empty() ? 0 : (rows.back() + 1) * 2LL * nSamples * nChannels)) {
            f.error = "the waveforms are not held in memory";
        } else {
            const int16_t* base = reinterpret_cast<const int16_t*>(spk->constData());   // reinterpret_cast: the .spk's raw int16 records
            const pt::RecordFn record = [&](int64_t r) { return base + static_cast<std::size_t>(r) * nSamples * nChannels; };
            pt::Node node;
            std::string why;
            if (pt::fitNode(record, nSamples, nChannels, rows, nullptr, fit, node, &why)) {
                f.ok = true;
                f.basis = std::move(node.basis);
                f.evalAligned = std::move(node.evalAligned);
                f.evalStored = std::move(node.evalStored);
                f.nFit = node.nFit; f.maxShift = node.maxShift; f.meanAbsShift = node.meanAbsShift;
            } else {
                f.error = why;
            }
        }
        {
            QMutexLocker lock(&pcaTreeMutex);
            pcaTreeDone.push_back(std::move(f));
        }
        const threadhandoff::QueuedEmit queued;   // to the GUI thread (threadhandoff.h)
        QMetaObject::invokeMethod(this, [this]() { pcaTreeDrain(); }, Qt::QueuedConnection);
    });
    return n.id;
}

void KlustersDoc::pcaTreeDrain()
{
    PcaTreeState& T = pcaTree;
    std::vector<PcaTreeFitted> done;
    {
        QMutexLocker lock(&pcaTreeMutex);
        done.swap(pcaTreeDone);
    }
    for (PcaTreeFitted& f : done) {
        if (f.generation != pcaTreeGeneration) continue;              // of a document closed since
        T.fitting.remove(f.id);
        auto it = std::find_if(T.tree.nodes.begin(), T.tree.nodes.end(), [&](const pt::Node& n) { return n.id == f.id; });
        if (it == T.tree.nodes.end()) continue;
        if (!f.ok) {
            // No basis: the node keeps its place in the lineage and uses its first parent's.
            qWarning().noquote() << "[pca tree] node" << f.id << "of cluster" << it->cluster << "not fitted:" << QString::fromStdString(f.error);
            if (it->parents.empty()) T.tree.nodes.erase(it);
            continue;
        }
        it->basis = std::move(f.basis);
        it->evalAligned = std::move(f.evalAligned);
        it->evalStored = std::move(f.evalStored);
        it->nFit = f.nFit; it->maxShift = f.maxShift; it->meanAbsShift = f.meanAbsShift;
    }
}

void KlustersDoc::pcaTreeBefore(CurationLogger::ActionType action, const QList<int>& clusters, int layer)
{
    PcaTreeState& T = pcaTree;
    T.recording = false;
    T.sources.clear();
    if (!T.active || !movesMembers(action)) return;
    T.action = CurationLogger::actionName(action);
    T.step = lastLoggedActionIdx;
    T.layer = layer;
    for (const int c : clusters) {
        if (c <= 1) continue;                                     // the artifact and noise bins are not clusters
        std::vector<int64_t> rows = pcaTreeRows(layer, c);
        if (rows.size() < 2) continue;
        const uint64_t h = pt::membersHash(rows);
        int64_t node = T.byMembers[layer].value(h, -1);
        if (node < 0)                                             // a cluster no node has yet: as it is now
            node = pcaTreeAdd(QStringLiteral("OPEN"), c, layer, {pcaTreeRoot()}, rows);
        T.sources.push_back({c, node, std::move(rows)});
    }
    T.recording = true;
}

void KlustersDoc::pcaTreeAfter(const QList<int>& clusters)
{
    PcaTreeState& T = pcaTree;
    if (!T.active || !T.recording) return;
    T.recording = false;
    for (const int c : clusters) {
        if (c <= 1) continue;
        std::vector<int64_t> rows = pcaTreeRows(T.layer, c);
        if (rows.size() < 2) continue;
        if (T.byMembers[T.layer].contains(pt::membersHash(rows))) continue;   // its members are a node's already
        std::vector<int64_t> parents;
        for (const PcaTreeSource& s : T.sources)
            if (sharesARow(s.rows, rows)) parents.push_back(s.node);
        if (parents.empty())
            for (const PcaTreeSource& s : T.sources) parents.push_back(s.node);
        if (parents.empty()) parents.push_back(pcaTreeRoot());
        pcaTreeAdd(T.action, c, T.layer, parents, std::move(rows));
    }
    T.sources.clear();
}

bool KlustersDoc::pcaTreeForSave(const QString& saveUrl, neurosuite::pcatree::Tree& out, QString& path)
{
    PcaTreeState& T = pcaTree;
    if (!T.active || !T.changed) return false;
    if (pcaTreePool) pcaTreePool->waitForDone();
    pcaTreeDrain();
    // A node whose fit never came back (it failed) keeps its parent's basis.
    for (pt::Node& n : T.tree.nodes)
        if (T.fitting.contains(n.id)) n.nFit = 0;
    T.fitting.clear();
    out = T.tree;
    out.nodes.erase(std::remove_if(out.nodes.begin(), out.nodes.end(), [](const pt::Node& n) {
                        return n.alias() && n.parents.empty(); }), out.nodes.end());
    // Steps of this session: kept or undone as the curation log says now.
    for (pt::Node& n : out.nodes)
        if (n.session == T.session.toStdString() && n.action != "OPEN" && n.action != "ROOT" && curationLogger)
            n.status = curationLogger->statusOf(static_cast<int>(n.step)) == QLatin1String("bad") ? 1 : 0;
    path = QString::fromStdString(pt::pathForClu(QFile::encodeName(saveUrl).toStdString()));
    return !path.isEmpty();
}

QString KlustersDoc::pcaTreeStatus() const
{
    const PcaTreeState& T = pcaTree;
    if (!T.active) return tr("not recorded: %1").arg(T.disabledWhy.isEmpty() ? tr("no document") : T.disabledWhy);
    return tr("%n node(s)", "", static_cast<int>(T.tree.nodes.size()));
}
