/***************************************************************************
 *  curationlogger.cpp  —  JSON-Lines curation audit log
 *
 *  See header doc-comment for the full lifecycle.  Implementation note:
 *  every disk write is deferred until either an overflowing beginAction()
 *  pushes the oldest entry out of the in-memory ring or close() is called.
 *  This is intentional — the on-disk log captures only the user's
 *  finalised curatorial decisions, not their tentative undo/redo dance.
 ***************************************************************************/

#include <QFileInfo>
#include "curationlogger.h"

#include <QDateTime>
#include <QDir>
#include <QUuid>
#include <QtMath>
#include <QStringConverter>
#include <cmath>

// ---------------------------------------------------------------------------
CurationLogger::CurationLogger()
    : out(&file)
{
}

CurationLogger::~CurationLogger()
{
    close();
}

// ---------------------------------------------------------------------------
void CurationLogger::open(const QString& logPath,
                           const QString& baseName,
                           const QString& groupId,
                           double         samplingRateHz,
                           int            nChannels,
                           int            nPcaDims,
                           const QMap<QString, QVariant>& context)
{
    close();

    sessionBaseName = baseName;
    electrodeGroup  = groupId;
    nextActionIdx       = 0;
    revokeEpochCounter  = 0;
    gestureIdx = -1; gestureStack.clear();
    pending.clear();
    trigger = QStringLiteral("manual");
    actionCounts.clear();
    openedMs = QDateTime::currentMSecsSinceEpoch();

    // Generate a short session token (first 8 hex chars of a UUID)
    sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    writtenStatus.clear();

    file.setFileName(logPath);
    if (!file.open(QIODevice::Append | QIODevice::Text)) {
        qWarning("CurationLogger: cannot open log file %s",
                 qPrintable(logPath));
        return;
    }
    out.setDevice(&file);
    out.setEncoding(QStringConverter::Utf8);

    // Write a session-open sentinel — valid JSON object, easy to filter in pandas.
    out << "{"
          << "\"event\":\"SESSION_OPEN\","
          << "\"session_id\":\"" << sessionId << "\","
          << "\"ts\":\"" << QDateTime::currentDateTime().toString(Qt::ISODateWithMs) << "\","
          << "\"file\":\"" << jsonEscape(baseName) << "\","
          << "\"group\":\"" << jsonEscape(groupId) << "\","
          << "\"sample_rate\":" << samplingRateHz << ","
          << "\"n_channels\":" << nChannels << ","
          << "\"n_pca_dims\":" << nPcaDims;
    // Which .clu this log records (stage, method), and which build wrote it:
    // without them a log cannot be tied to the pipeline output it curated.
    for (auto it = context.constBegin(); it != context.constEnd(); ++it) {
        out << ",\"" << jsonEscape(it.key()) << "\":";
        writeJsonValue(it.value());
    }
    out << "}\n";
    out.flush();
}

void CurationLogger::noteContext(const QMap<QString, QVariant>& context)
{
    if (!file.isOpen() || context.isEmpty())
        return;
    out << "{"
          << "\"event\":\"SESSION_CONTEXT\","
          << "\"session_id\":\"" << sessionId << "\","
          << "\"ts\":\"" << QDateTime::currentDateTime().toString(Qt::ISODateWithMs) << "\"";
    for (auto it = context.constBegin(); it != context.constEnd(); ++it) {
        out << ",\"" << jsonEscape(it.key()) << "\":";
        writeJsonValue(it.value());
    }
    out << "}\n";
    out.flush();
}

void CurationLogger::checkpoint()
{
    if (!file.isOpen() || pending.isEmpty())
        return;
    trimBuffer();
    for (const PendingEntry& e : pending)
        flushEntry(e, /*final=*/false);
    out << "{"
          << "\"event\":\"CHECKPOINT\","
          << "\"session_id\":\"" << sessionId << "\","
          << "\"ts\":\"" << QDateTime::currentDateTime().toString(Qt::ISODateWithMs) << "\","
          << "\"n_pending\":" << pending.size()
          << "}\n";
    out.flush();
}

// ---------------------------------------------------------------------------
void CurationLogger::close()
{
    if (matFile.isOpen())
        matFile.close();
    if (!file.isOpen())
        return;

    // Flush every remaining pending entry with its current status (the
    // user's "save followed by quit" — we capture exactly the decisions
    // they ended the session with).
    while (!pending.isEmpty())
        flushOldest();

    out << "{"
          << "\"event\":\"SESSION_CLOSE\","
          << "\"session_id\":\"" << sessionId << "\","
          << "\"ts\":\"" << QDateTime::currentDateTime().toString(Qt::ISODateWithMs) << "\","
          << "\"n_actions\":" << nextActionIdx << ","
          << "\"duration_s\":" << (QDateTime::currentMSecsSinceEpoch() - openedMs) / 1000 << ","
          << "\"n_by_action\":{";
    // What the session consisted of, without replaying it (undone actions included).
    bool first = true;
    for (auto it = actionCounts.constBegin(); it != actionCounts.constEnd(); ++it) {
        out << (first ? "" : ",") << "\"" << jsonEscape(it.key()) << "\":" << it.value();
        first = false;
    }
    out << "}}\n";
    out.flush();
    file.close();
}

// ---------------------------------------------------------------------------
void CurationLogger::setMaxBufferEntries(int n)
{
    maxBuffer = (n < 1) ? 1 : n;
    // Shrinking: flush from the front until the undo-paired count fits.
    trimBuffer();
}

void CurationLogger::trimBuffer()
{
    // Capacity pairs 1:1 with the Data undo stack, so only UNDO-PAIRED
    // entries count against it: a not-undoable entry (nudge, rejected split)
    // must not push a still-undoable one out early and lock its status.
    auto undoPaired = [this]{
        int n = 0;
        for (const PendingEntry& e : pending)
            if (e.undoable) ++n;
        return n;
    };
    // An OPEN gesture is never flushed by either loop: its outcome is still to
    // come (endGesture), and flushing it would write a plan with no end.  Both
    // loops pop the oldest entry that is not an open gesture.
    auto isOpenGesture = [this](const PendingEntry& e) {
        return e.type == ActionType::GESTURE && gestureStack.contains(e.actionIdx);
    };
    auto flushOldestClosed = [&]() -> bool {
        for (int i = 0; i < pending.size(); ++i)
            if (!isOpenGesture(pending[i])) {
                flushEntry(pending[i]);
                pending.removeAt(i);
                return true;
            }
        return false;
    };
    while (!pending.isEmpty() && undoPaired() > maxBuffer)
        if (!flushOldestClosed()) break;
    // Completed not-undoable entries at the front are final the moment a
    // newer entry exists (their status can never flip); shed them so long
    // realign/nudge runs do not grow the ring without bound.  The newest
    // entry is never shed here -- it may still be mid begin/commit.  An open
    // gesture at the front blocks this shedding until it ends.
    while (pending.size() > 1 && !pending.first().undoable && !isOpenGesture(pending.first()))
        flushOldest();
}

// ---------------------------------------------------------------------------
int CurationLogger::beginAction(ActionType type,
                                 const QList<ClusterSnapshot>& before)
{
    if (!file.isOpen())
        return nextActionIdx;

    // Trim for what is buffered BEFORE this entry joins it, and not after: whether
    // the new entry has an undo twin is only known when it is committed (a realign,
    // a nudge, a rejected split, a CONSIDERED are begun like any other and marked
    // not-undoable afterwards).  Trimming with the new entry counted made every
    // such action evict the oldest still-undoable entry -- with the automatic
    // realign after each merge the log held one undo fewer than the data, and an
    // undone merge was written "good".  The eviction a real push causes happens at
    // the next begin, undo, redo, checkpoint or close, all of which trim first.
    trimBuffer();

    // A new undo-paired action makes Data clear its redo stack, so every
    // buffered "bad" loses its redo forever -- lock those labels now, or a
    // later Ctrl+Y (replaying a DIFFERENT action) would flip one of them.
    // Stamp the revocations with this begin's epoch: if this action turns
    // out NOT to be a real push (markCurrentActionNotUndoable), exactly
    // these revocations -- and no earlier begin's -- are restored.
    const int epoch = ++revokeEpochCounter;
    for (PendingEntry& b : pending)
        if (b.undoable && b.status == QLatin1String("bad") && b.revokedEpoch == 0)
            b.revokedEpoch = epoch;

    PendingEntry e;
    e.beginEpoch = epoch;
    e.actionIdx = nextActionIdx++;
    e.type      = type;
    e.before    = before;
    e.status    = QStringLiteral("good");
    e.tsBegin   = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    e.gestureIdx = gestureIdx;
    e.trigger   = trigger;
    actionCounts[actionName(type)]++;
    pending.append(e);

    return e.actionIdx;
}

int CurationLogger::beginGesture(const QString& kind, const QMap<QString, QVariant>& plan)
{
    if (!file.isOpen())
        return -1;
    PendingEntry e;
    e.actionIdx   = nextActionIdx++;
    e.type        = ActionType::GESTURE;
    e.undoable    = false;                    // its primitives are the undo-paired entries
    e.tsBegin     = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    e.gestureIdx  = gestureIdx;               // the enclosing gesture, -1 at top level
    e.trigger     = trigger;
    actionCounts[QStringLiteral("GESTURE:") + kind]++;
    QMap<QString, QVariant> d = plan;
    d.insert(QStringLiteral("gesture"), kind);
    e.details.append(d);
    pending.append(e);
    gestureStack.append(e.actionIdx);
    gestureIdx = e.actionIdx;
    return gestureIdx;
}

void CurationLogger::endGesture(const QMap<QString, QVariant>& outcome)
{
    if (gestureIdx < 0)
        return;
    for (PendingEntry& e : pending)
        if (e.type == ActionType::GESTURE && e.actionIdx == gestureIdx) {
            QMap<QString, QVariant> d = outcome;
            d.insert(QStringLiteral("gesture_end"), true);
            e.details.append(d);
            break;
        }
    gestureStack.removeLast();
    gestureIdx = gestureStack.isEmpty() ? -1 : gestureStack.last();
    trimBuffer();
}

void CurationLogger::markCurrentActionNotUndoable()
{
    if (PendingEntry* p = currentPending()) {
        p->undoable = false;
        // beginAction revoked the buffered bads on the assumption this entry
        // was a real push; it was not, so Data's redo stack survived intact.
        // Restore exactly the revocations THIS begin made (its epoch) --
        // bads revoked by earlier, confirmed pushes stay revoked.
        for (PendingEntry& b : pending)
            if (b.undoable && b.revokedEpoch == p->beginEpoch)
                b.revokedEpoch = 0;
    }
}

void CurationLogger::markCurrentActionRevertedByIndex()
{
    if (PendingEntry* p = currentPending())
        p->byIndex = true;
}

bool CurationLogger::setUndone(int actionIdx, bool undone)
{
    if (!file.isOpen() || actionIdx < 0)
        return false;
    trimBuffer();
    for (PendingEntry& e : pending)
        if (e.actionIdx == actionIdx && e.byIndex) {
            e.status = undone ? QStringLiteral("bad") : QStringLiteral("good");
            return true;
        }
    return false;
}

void CurationLogger::notePlaceholderUndoable()
{
    if (!file.isOpen())
        return;
    const int epoch = ++revokeEpochCounter;
    for (PendingEntry& b : pending)
        if (b.undoable && b.status == QLatin1String("bad") && b.revokedEpoch == 0)
            b.revokedEpoch = epoch;

    PendingEntry e;
    e.beginEpoch  = epoch;
    e.actionIdx   = -1;                       // consumes no action index
    e.undoable    = true;
    e.placeholder = true;
    e.tsBegin     = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    pending.append(e);
    trimBuffer();
}

int CurationLogger::beginAction(ActionType type, const ClusterSnapshot& before)
{
    return beginAction(type, QList<ClusterSnapshot>{ before });
}

void CurationLogger::commitAction(const QList<ClusterSnapshot>& after)
{
    if (PendingEntry* p = currentPending())
        p->after = after;
}

void CurationLogger::commitAction(const ClusterSnapshot& after)
{
    commitAction(QList<ClusterSnapshot>{ after });
}

// ---------------------------------------------------------------------------
void CurationLogger::recordActionDetails(const QMap<QString, QVariant>& details)
{
    if (details.isEmpty()) return;
    PendingEntry* p = currentPending();
    if (!p) return;
    QMap<QString, QVariant> d = details;
    // Matrices (a QByteArray of float32 under "_matrices", e.g. Data::pairEvidence's merge
    // shape) go to the binary sidecar <log>.mat, appended at once: the record keeps the file
    // name and the byte offset.  An action undone later keeps its block; its status says so.
    const auto it = d.find(QStringLiteral("_matrices"));
    if (it != d.end()) {
        const QByteArray blob = it.value().toByteArray();
        d.erase(it);
        if (!blob.isEmpty()) {
            if (!matFile.isOpen()) {
                matFile.setFileName(file.fileName() + QStringLiteral(".mat"));
                if (!matFile.open(QIODevice::Append))
                    qWarning("CurationLogger: cannot open %s", qPrintable(matFile.fileName()));
            }
            if (matFile.isOpen()) {
                const qint64 off = matFile.size();
                if (matFile.write(blob) == blob.size()) {
                    matFile.flush();
                    d.insert(QStringLiteral("mat_file"), QFileInfo(matFile.fileName()).fileName());
                    d.insert(QStringLiteral("mat_offset"), off);
                    d.insert(QStringLiteral("mat_dtype"), QStringLiteral("float32"));
                }
            }
        }
    }
    p->details.append(d);
}

// ---------------------------------------------------------------------------
// Undo / redo just flip status — they don't write anything to disk.  The
// status flip travels with the entry until it eventually leaves the buffer
// (overflow or close), at which point the on-disk record locks in the
// final good/bad label.
// ---------------------------------------------------------------------------
void CurationLogger::notifyUndo()
{
    trimBuffer();          // the newest entry is settled now: evict what its push evicted
    // Walk back from the most recent UNDO-PAIRED entry; flip the first one
    // whose status is still "good".  Not-undoable entries have no twin on
    // the stack the pop came from, so they are transparent to the walk.
    for (int i = pending.size() - 1; i >= 0; --i) {
        if (!pending[i].undoable || pending[i].byIndex)
            continue;
        if (pending[i].status == QLatin1String("good")) {
            pending[i].status = QStringLiteral("bad");
            return;
        }
    }
    // All buffered entries already bad.  The data state is being reverted
    // past the buffer boundary; the corresponding records were finalised
    // and emitted to disk at overflow time, so we cannot retroactively
    // re-status them.  This is a tolerated edge case at deep undo chains.
}

void CurationLogger::notifyRedo()
{
    // Data's redo replays the LAST-undone action first.  Undo flips the
    // ring top-down, so the last-undone is the OLDEST (lowest-index) bad
    // still eligible for redo.  The previous walk took the NEWEST bad --
    // that is the FIRST-undone, i.e. the LAST the redo chain will reach --
    // so with two or more undos buffered every redo relabelled the wrong
    // action.  Entries whose redo was revoked by a newer push, and
    // not-undoable entries, are transparent.
    trimBuffer();
    for (int i = 0; i < pending.size(); ++i) {
        if (!pending[i].undoable || pending[i].byIndex || pending[i].revokedEpoch != 0)
            continue;
        if (pending[i].status == QLatin1String("bad")) {
            pending[i].status = QStringLiteral("good");
            pending[i].revokedEpoch = 0;
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// Private helpers
// ---------------------------------------------------------------------------

CurationLogger::PendingEntry* CurationLogger::currentPending()
{
    if (pending.isEmpty() || !file.isOpen())
        return nullptr;
    return &pending.last();
}

void CurationLogger::flushOldest()
{
    if (pending.isEmpty()) return;
    flushEntry(pending.first());
    pending.removeFirst();
}

// Emit every accumulated line for one entry, all carrying the same
// status.  The order on disk is:
//   1. Before-snapshot lines (one per source cluster)
//   2. After-snapshot lines  (one per result cluster)
//   3. Detail lines          (zero or more, one per recordActionDetails call)
// Putting the "before"+"after" lines together (rather than chronological
// begin/details/commit) is fine for ML loaders that join by action_idx,
// and lets us emit everything in one tight burst per entry.
QString CurationLogger::statusOf(int actionIdx) const
{
    for (const PendingEntry& e : pending)
        if (e.actionIdx == actionIdx) return e.status;
    return writtenStatus.value(actionIdx);
}

void CurationLogger::flushEntry(const PendingEntry& e, bool final)
{
    if (!file.isOpen()) return;
    if (e.placeholder) return;   // hidden undo-stack twin: nothing to emit
    writtenStatus.insert(e.actionIdx, e.status);

    for (const ClusterSnapshot& s : e.before)
        writeLine("before", "source", s, e.actionIdx, e.type, e.status, final, e.gestureIdx, e.trigger);
    for (const ClusterSnapshot& s : e.after)
        writeLine("after",  "result", s, e.actionIdx, e.type, e.status, final, e.gestureIdx, e.trigger);

    // Detail lines: ACTION_DETAIL records keyed by the same action_idx
    // and carrying the same status field.
    const QString actionStr = actionName(e.type);
    for (const QMap<QString, QVariant>& details : e.details) {
        out << "{"
              << "\"event\":\"ACTION_DETAIL\","
              << "\"session_id\":\"" << sessionId << "\","
              << "\"ts_begin\":\"" << e.tsBegin << "\","
              << "\"action\":\"" << actionStr << "\","
              << "\"action_idx\":" << e.actionIdx << ","
              << "\"status\":\"" << e.status << "\","
              << "\"final\":" << (final ? "true" : "false") << ","
              << "\"gesture_idx\":" << e.gestureIdx << ","
              << "\"trigger\":\"" << jsonEscape(e.trigger) << "\"";

        for (auto it = details.constBegin(); it != details.constEnd(); ++it) {
            out << ",\"" << jsonEscape(it.key()) << "\":";
            writeJsonValue(it.value());
        }
        out << "}\n";
    }
    out.flush();
}

// ---------------------------------------------------------------------------
void CurationLogger::writeLine(const QString& phase,
                                const QString& role,
                                const ClusterSnapshot& s,
                                int aidx,
                                ActionType action,
                                const QString& status,
                                bool final,
                                int gestureIdx_,
                                const QString& trigger_)
{
    // JSON has no NaN/Infinity: QTextStream prints "nan"/"inf" for them,
    // which poisons the whole line for any strict parser (pandas included).
    // The ACTION_DETAIL writer already guards its doubles; the snapshot
    // lines get the same treatment -- non-finite values become null.
    const auto num = [](double d) -> QString {
        return std::isfinite(d) ? QString::number(d, 'g', 15)
                                : QStringLiteral("null");
    };

    out << "{"
          // ── context ──────────────────────────────────────────────────────
          << "\"session_id\":\"" << sessionId << "\","
          << "\"ts\":\"" << QDateTime::currentDateTime().toString(Qt::ISODateWithMs) << "\","
          << "\"file\":\"" << jsonEscape(sessionBaseName) << "\","
          << "\"group\":\"" << jsonEscape(electrodeGroup) << "\","
          // ── action ───────────────────────────────────────────────────────
          << "\"action\":\"" << actionName(action) << "\","
          << "\"action_idx\":" << aidx << ","
          << "\"status\":\"" << status << "\","
          << "\"final\":" << (final ? "true" : "false") << ","
          << "\"gesture_idx\":" << gestureIdx_ << ","
          << "\"trigger\":\"" << jsonEscape(trigger_) << "\","
          << "\"phase\":\"" << phase << "\","
          << "\"role\":\"" << role << "\","
          << "\"layer\":\"" << s.layer << "\","
          << "\"cluster\":" << s.clusterId << ","
          // ── A. count / rate ───────────────────────────────────────────────
          << "\"n_spikes\":" << s.nSpikes << ","
          << "\"firing_hz\":" << num(s.firingRateHz) << ","
          // ── B. ISI distribution ───────────────────────────────────────────
          << "\"isi_thresh_ms\":" << num(s.isiThreshMs) << ","
          << "\"isi_viol_pct\":" << num(s.isiViolPct) << ","
          << "\"isi_viol_pct_1ms\":" << num(s.isiViolPct1ms) << ","
          << "\"isi_viol_pct_2ms\":" << num(s.isiViolPct2ms) << ","
          << "\"isi_burst_pct\":" << num(s.isiBurstPct) << ","
          << "\"isi_mean_ms\":" << num(s.isiMeanMs) << ","
          << "\"isi_median_ms\":" << num(s.isiMedianMs) << ","
          << "\"isi_cv\":" << num(s.isiCv) << ","
          << "\"refrac_ratio\":" << num(s.refracRatio) << ","
          << "\"refrac_expected\":" << num(s.refracExpected) << ","
          << "\"burst_index\":" << num(s.burstIndex) << ","
          << "\"occupied_hz\":" << num(s.occupiedRateHz) << ","
          // ── C. Feature-space spread ───────────────────────────────────────
          << "\"feat_var_mean\":" << num(s.featVarMean) << ","
          << "\"feat_var_frobenius\":" << num(s.featVarFrobenius) << ","
          << "\"feat_var_top3_mean\":" << num(s.featVarTop3Mean) << ","
          << "\"drift_ratio\":" << num(s.driftRatio) << ","
          // ── D. Higher-order moments ───────────────────────────────────────
          << "\"feat_skewness_max\":" << num(s.featSkewnessMax) << ","
          << "\"feat_kurtosis_mean\":" << num(s.featKurtosisMean) << ","
          << "\"feat_kurtosis_max\":" << num(s.featKurtosisMax) << ","
          // ── E. Temporal stability ─────────────────────────────────────────
          << "\"temporal_drift_index\":" << num(s.temporalDriftIndex) << ","
          << "\"temporal_rate_cv\":" << num(s.temporalRateCv) << ","
          // ── F. Global context ─────────────────────────────────────────────
          << "\"spike_fraction\":" << num(s.spikeFraction) << ","
          << "\"n_clusters_in_group\":" << s.nClustersInGroup << ","
          // ── G. Nearest-cluster isolation ──────────────────────────────────
          << "\"nearest_cluster_id\":" << s.nearestClusterId << ","
          << "\"nearest_centroid_dist\":" << num(s.nearestCentroidDist) << ","
          << "\"nearest_centroid_dist_norm\":" << num(s.nearestCentroidDistNorm) << ","
          // ── H. Waveform morphology ────────────────────────────────────────
          << "\"waveform_available\":" << (s.waveformAvailable ? "true" : "false") << ","
          << "\"waveform_snr\":" << num(s.waveformSnr) << ","
          << "\"waveform_peak_amp\":" << num(s.waveformPeakAmp) << ","
          << "\"waveform_width_samp\":" << s.waveformWidthSamp << ","
          << "\"waveform_asymmetry\":" << num(s.waveformAsymmetry) << ","
          << "\"waveform_chan_spread\":" << s.waveformChanSpread << ","
          << "\"waveform_dom_chan\":" << s.waveformDomChan << ","
          << "\"waveform_width_ms\":" << num(s.waveformWidthMs) << ","
          << "\"waveform_chan_amp\":[";
    for (int i = 0; i < s.waveformChanAmp.size(); ++i) {
        if (i) out << ",";
        out << num(s.waveformChanAmp[i]);
    }
    out << "],"
          // ── per-dimension detail ──────────────────────────────────────────
          << "\"n_feat_dims\":" << s.featVarDims.size() << ","
          << "\"feat_var_dims\":[";
    for (int i = 0; i < s.featVarDims.size(); ++i) {
        if (i) out << ",";
        out << num(s.featVarDims[i]);
    }
    out << "],"
          // ── I. session context ────────────────────────────────────────────
          << "\"n_channels\":" << s.nChannels << ","
          << "\"n_pca_dims\":" << s.nPcaDims << ","
          << "\"sample_rate\":" << num(s.samplingRateHz) << ","
          // ── J. Isolation quality ──────────────────────────────────────────
          << "\"l_ratio\":" << num(s.lRatio) << ","
          << "\"isolation_dist\":" << num(s.isolationDist) << ","
          // ── K. Recording-relative temporal position ───────────────────────
          << "\"t_first_rel\":" << num(s.tFirstRel) << ","
          << "\"t_last_rel\":" << num(s.tLastRel) << ","
          // ── L. Session action history ─────────────────────────────────────
          << "\"action_history_depth\":" << s.actionHistoryDepth
          << "}\n";
}

void CurationLogger::writeJsonValue(const QVariant& v)
{
    switch (v.typeId()) {
        case QMetaType::UnknownType:            // an invalid QVariant: a YAML null, an absent value
        case QMetaType::Nullptr:
            out << "null";
            break;
        case QMetaType::Int:
        case QMetaType::UInt:
        case QMetaType::LongLong:
        case QMetaType::ULongLong:
            out << v.toLongLong();
            break;
        case QMetaType::Double:
        case QMetaType::Float: {
            const double d = v.toDouble();
            if (std::isfinite(d))
                out << QString::number(d, 'g', 15);
            else
                out << "null";
            break;
        }
        case QMetaType::Bool:
            out << (v.toBool() ? "true" : "false");
            break;
        case QMetaType::QVariantList: {
            // Was printed through toString(), which is empty for a list.
            const QVariantList l = v.toList();
            out << "[";
            for (int i = 0; i < l.size(); ++i) {
                if (i) out << ",";
                writeJsonValue(l.at(i));
            }
            out << "]";
            break;
        }
        case QMetaType::QVariantMap: {
            const QVariantMap m = v.toMap();
            out << "{";
            for (auto it = m.constBegin(); it != m.constEnd(); ++it) {
                if (it != m.constBegin()) out << ",";
                out << "\"" << jsonEscape(it.key()) << "\":";
                writeJsonValue(it.value());
            }
            out << "}";
            break;
        }
        default:
            out << "\"" << jsonEscape(v.toString()) << "\"";
            break;
    }
}

// ---------------------------------------------------------------------------
QString CurationLogger::jsonEscape(const QString& s) const
{
    QString escaped;
    escaped.reserve(s.size() + 4);
    for (const QChar c : s) {
        if      (c == QLatin1Char('\\')) escaped += QLatin1String("\\\\");
        else if (c == QLatin1Char('"'))  escaped += QLatin1String("\\\"");
        else if (c == QLatin1Char('\n')) escaped += QLatin1String("\\n");
        else if (c == QLatin1Char('\r')) escaped += QLatin1String("\\r");
        else if (c == QLatin1Char('\t')) escaped += QLatin1String("\\t");
        else                             escaped += c;
    }
    return escaped;
}

// ---------------------------------------------------------------------------
QString CurationLogger::actionName(ActionType t)
{
    switch (t) {
    case ActionType::GROUP:                  return QStringLiteral("GROUP");
    case ActionType::SPLIT:                  return QStringLiteral("SPLIT");
    case ActionType::SPLIT_N:                return QStringLiteral("SPLIT_N");
    case ActionType::RECLUSTER:              return QStringLiteral("RECLUSTER");
    case ActionType::REALIGN:                return QStringLiteral("REALIGN");
    case ActionType::NUDGE:                  return QStringLiteral("NUDGE");
    case ActionType::DELETE_NOISE:           return QStringLiteral("DELETE_NOISE");
    case ActionType::DELETE_ARTEFACT:        return QStringLiteral("DELETE_ARTEFACT");
    case ActionType::DELETE_REGION_NOISE:    return QStringLiteral("DELETE_REGION_NOISE");
    case ActionType::DELETE_REGION_ARTEFACT: return QStringLiteral("DELETE_REGION_ARTEFACT");
    case ActionType::MOVE_SPIKES:            return QStringLiteral("MOVE_SPIKES");
    case ActionType::UNDO:                   return QStringLiteral("UNDO");
    case ActionType::REDO:                   return QStringLiteral("REDO");
    case ActionType::RENUMBER_PARTIAL:       return QStringLiteral("RENUMBER_PARTIAL");
    case ActionType::WATERSHED:              return QStringLiteral("WATERSHED");
    case ActionType::SORT_ALL:               return QStringLiteral("SORT_ALL");
    case ActionType::GESTURE:                return QStringLiteral("GESTURE");
    case ActionType::HIERARCHY_EDIT:         return QStringLiteral("HIERARCHY_EDIT");
    case ActionType::CONSIDERED:             return QStringLiteral("CONSIDERED");
    }
    return QStringLiteral("UNKNOWN");
}
