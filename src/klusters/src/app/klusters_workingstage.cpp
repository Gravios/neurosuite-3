/***************************************************************************
    klusters_workingstage.cpp  -  Add Residual Spikes into a working stage,
                                  made the open stage's at Save

    Adding rows changes every row-indexed file, so the rows are written as a
    stage of their own beside the open one -- the working stage, `<target>_rw`
    -- and the document reopened on it, with the displays kept.  Nothing of
    the target is touched until Save: then the working stage's files take the
    target's names (the target's row-indexed files they do not replace are set
    aside as `.stalebkp`) and the target is opened.  Closing without saving
    removes the working stage.  The target is the open stage; an untagged
    session's is `rs` (`rs2`, ... when taken).

    Copyright (C) 2026  neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/

#include "klusters.h"
#include "klustersdoc.h"
#include "savethread.h"

#include <neurosuite/core/custody.hpp>

#include "filecommit.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSet>
#include <QStatusBar>

#include <neurosuite/core/addedrows.hpp>

#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <chrono>
#include <future>
#include <QStorageInfo>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <set>
#include <system_error>

namespace {

/** The .clu's parts: its directory (with the separator), base, the rest after the type token
 *  ("<method>.<group>[.<stage>]"), group and stage. */
struct CluName {
    QString dir, base, rest, stage;
    int group = -1;
    bool ok = false;
};

CluName cluName(const QString& cluPath)
{
    CluName c;
    const QFileInfo fi(cluPath);
    const auto a = neurosuite::custody::parseAnchor(fi.fileName().toStdString());
    if (!a.ok || a.type != "clu") return c;
    c.dir = fi.absolutePath() + QDir::separator();
    c.base = QString::fromStdString(a.base);
    c.group = a.group;
    c.stage = QString::fromStdString(a.suffix);
    c.rest = fi.fileName().mid(c.base.size() + 5);              // past "<base>.clu."
    c.ok = true;
    return c;
}

/** The .clu of @p c in stage @p stage (empty: untagged). */
QString cluOfStage(const CluName& c, const QString& stage)
{
    QString rest = c.rest;
    if (!c.stage.isEmpty()) rest.chop(c.stage.size() + 1);
    return c.dir + c.base + QStringLiteral(".clu.") + rest + (stage.isEmpty() ? QString() : QLatin1Char('.') + stage);
}

/** The file of type @p type named like the .clu @p clu (".clu." swapped), as .cli, .cur, .templates are. */
QString swapType(const CluName& c, const QString& clu, const QString& type)
{
    return c.dir + c.base + QLatin1Char('.') + type + QLatin1Char('.') + QFileInfo(clu).fileName().mid(c.base.size() + 5);
}

/** Every file of stage @p stage of the group: `<base>.<type>[.<method>].<group>.<stage>`. */
QStringList filesOfStage(const CluName& c, const QString& stage)
{
    QStringList out;
    if (stage.isEmpty()) return out;
    const QString tail = QLatin1Char('.') + QString::number(c.group) + QLatin1Char('.') + stage;
    for (const QString& f : QDir(c.dir).entryList(QDir::Files))
        if (f.startsWith(c.base + QLatin1Char('.')) && f.endsWith(tail)) out << c.dir + f;
    return out;
}

/** The type token of a file of the session (after "<base>."). */
QString typeOf(const CluName& c, const QString& path)
{
    return QFileInfo(path).fileName().mid(c.base.size() + 1).section(QLatin1Char('.'), 0, 0);
}

/** Types whose rows are the spikes': a stage's file of one of these is stale beside other rows.
 *  (The added-rows index and deltas, formats/addedrows.md, describe rows too.) */
bool rowIndexed(const QString& type)
{
    static const QSet<QString> types{QStringLiteral("res"), QStringLiteral("clu"), QStringLiteral("clc"),
                                     QStringLiteral("spk"), QStringLiteral("spkx"), QStringLiteral("spkc"),
                                     QStringLiteral("spkr"), QStringLiteral("fet"), QStringLiteral("fetr"),
                                     QStringLiteral("col"), QStringLiteral("eap"),
                                     QStringLiteral("addrows"), QStringLiteral("resadd"), QStringLiteral("spkadd"),
                                     QStringLiteral("fetadd")};
    return types.contains(type);
}

/** A full copy of the group's rows (.res .spk .fet): a stage that keeps only its added rows has
 *  them in its index and deltas instead. */
bool sharedRowsType(const QString& type)
{
    return type == QLatin1String("res") || type == QLatin1String("spk") || type == QLatin1String("fet");
}

/** Replaces @p to with @p from (one rename; @p to need not exist): a stale file set aside. */
bool moveOver(const QString& from, const QString& to)
{
    std::error_code ec;
    std::filesystem::rename(QFile::encodeName(from).toStdString(), QFile::encodeName(to).toStdString(), ec);
    return !ec;
}

/** Removes stage @p stage of the group: its files, and what was made beside them (`.pending`, `.bak`, ...). */
int removeStage(const CluName& c, const QString& stage)
{
    if (stage.isEmpty()) return 0;
    const QRegularExpression re(QLatin1Char('^') + QRegularExpression::escape(c.base) + QStringLiteral("\\..*\\.")
                                + QString::number(c.group) + QStringLiteral("\\.") + QRegularExpression::escape(stage)
                                + QStringLiteral("(\\..*)?$"));
    int n = 0;
    for (const QString& f : QDir(c.dir).entryList(QDir::Files))
        if (re.match(f).hasMatch() && QFile::remove(c.dir + f)) ++n;
    return n;
}


// ── Template Pursuit's fold (WorkingStage::fold) ─────────────────────────────

/** A file of the group: `<base>.<type>[.<method>].<group>[.<stage>]` (the type need not be a
 *  custody type: the added-rows index and deltas are read too). */
struct GroupFile { QString path, name, type, method, stage; };

QList<GroupFile> groupFiles(const CluName& c)
{
    QList<GroupFile> out;
    const QString g = QString::number(c.group);
    for (const QString& f : QDir(c.dir).entryList(QDir::Files)) {
        if (!f.startsWith(c.base + QLatin1Char('.'))) continue;
        const QStringList t = f.mid(c.base.size() + 1).split(QLatin1Char('.'));
        int gi = -1;                                            // the first all-digit token is the group
        for (int i = 1; i < t.size() && gi < 0; ++i)
            if (!t[i].isEmpty() && std::all_of(t[i].begin(), t[i].end(), [](QChar ch) { return ch.isDigit(); })) gi = i;
        if (gi < 1 || t[gi] != g) continue;
        out << GroupFile{c.dir + f, f, t[0], t.mid(1, gi - 1).join(QLatin1Char('.')), t.mid(gi + 1).join(QLatin1Char('.'))};
    }
    return out;
}

/** A name a program makes beside a file while it works on it, or sets it aside under. */
bool transientStage(const QString& stage)
{
    static const QSet<QString> tails{QStringLiteral("saving"), QStringLiteral("rollback"), QStringLiteral("pending"),
                                     QStringLiteral("merged"), QStringLiteral("stalebkp"), QStringLiteral("bak"),
                                     QStringLiteral("commit"), QStringLiteral("autosave")};
    return tails.contains(stage.section(QLatin1Char('.'), -1));
}

/** The types the backup holds: the rows' and what names the stages' clusters. */
bool backedUpType(const QString& type)
{
    return rowIndexed(type) || type == QLatin1String("clp") || type == QLatin1String("cli")
        || type == QLatin1String("cur") || type == QLatin1String("templates");
}

/** @p path, a .clu or .clc (int32 header, an int32 per row) of @p nShared rows, with @p value
 *  inserted at the rows @p positions (of the file with them), written to @p out; its header the
 *  number of distinct ids.  "" or why not. */
QString insertLabels(const QString& path, const std::vector<std::int64_t>& positions, std::int64_t nShared,
                     std::int32_t value, const std::string& out)
{
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly)) return QStringLiteral("cannot read it");
    const QByteArray bytes = in.readAll();
    if (bytes.size() != 4 + 4 * nShared)
        return QStringLiteral("it holds %1 rows, not the group's %2").arg((bytes.size() - 4) / 4).arg(nShared);
    std::vector<std::int32_t> ids(static_cast<std::size_t>(nShared));
    std::memcpy(ids.data(), bytes.constData() + 4, ids.size() * 4);
    std::vector<std::int32_t> all;
    all.reserve(ids.size() + positions.size());
    std::size_t k = 0, row = 0;
    for (std::int64_t r = 0; r < nShared + static_cast<std::int64_t>(positions.size()); ++r) {
        if (k < positions.size() && positions[k] == r) { all.push_back(value); ++k; }
        else all.push_back(ids[row++]);
    }
    const std::set<std::int32_t> distinct(all.begin(), all.end());
    const std::int32_t header = static_cast<std::int32_t>(distinct.size());
    std::FILE* f = std::fopen(out.c_str(), "wb");
    if (!f) return QStringLiteral("cannot write %1").arg(QString::fromStdString(out));
    const bool ok = std::fwrite(&header, 4, 1, f) == 1 && std::fwrite(all.data(), 4, all.size(), f) == all.size();
    std::string fe;
    if (std::fclose(f) != 0 || !ok || !filecommit::flushFile(out, &fe))
        return QStringLiteral("cannot write %1").arg(QString::fromStdString(out));
    return QString();
}

/** The same for a .eap (32-byte header, nSpikes x nClasses int8): the inserted rows name no class. */
QString insertEapRows(const QString& path, const std::vector<std::int64_t>& positions, std::int64_t nShared,
                      const std::string& out)
{
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly)) return QStringLiteral("cannot read it");
    QByteArray bytes = in.readAll();
    if (bytes.size() < 32 || !bytes.startsWith(QByteArray("EAP\x01", 4))) return QStringLiteral("it is no .eap");
    quint32 n = 0, T = 0;
    std::memcpy(&n, bytes.constData() + 4, 4);
    std::memcpy(&T, bytes.constData() + 8, 4);
    if (static_cast<std::int64_t>(n) != nShared || bytes.size() < 32 + static_cast<qint64>(n) * T)
        return QStringLiteral("it holds %1 rows, not the group's %2").arg(n).arg(nShared);
    const quint32 total = n + static_cast<quint32>(positions.size());
    QByteArray body;
    body.reserve(static_cast<qsizetype>(total) * T);
    const QByteArray none(static_cast<qsizetype>(T), static_cast<char>(-128));
    std::size_t k = 0;
    qsizetype row = 0;
    for (quint32 r = 0; r < total; ++r) {
        if (k < positions.size() && positions[k] == static_cast<std::int64_t>(r)) { body += none; ++k; }
        else body += bytes.mid(32 + row++ * static_cast<qsizetype>(T), static_cast<qsizetype>(T));
    }
    std::memcpy(bytes.data() + 4, &total, 4);
    QFile o(QString::fromStdString(out));
    if (!o.open(QIODevice::WriteOnly) || o.write(bytes.left(32)) != 32 || o.write(body) != body.size())
        return QStringLiteral("cannot write it");
    o.close();
    std::string fe;
    return filecommit::flushFile(out, &fe) ? QString() : QString::fromStdString(fe);
}

} // namespace

bool KlustersApp::refuseInWorkingStage(const QString& what)
{
    if (!doc || !doc->inWorkingStage()) return false;
    if (doc->workingStageFolds())
        QMessageBox::information(this, what,
            tr("The spikes %1 added are not saved yet.  Save puts them in the session's files (a backup of them is "
               "in %2), or close without saving to drop them.").arg(doc->workingStage().foldBy, doc->workingStage().backup));
    else
        QMessageBox::information(this, what,
            tr("The residual spikes added are not saved yet (stage \"%1\").  Save them first, or close "
               "without saving to drop them.").arg(doc->workingStage().target));
    return true;
}

void KlustersApp::updateDocumentTitle()
{
    if (!doc || doc->url().isEmpty()) { setWindowTitle(QString()); return; }
    if (!doc->inWorkingStage()) { setWindowTitle(doc->documentName()); return; }
    const CluName c = cluName(doc->url());
    const QString target = c.ok ? QFileInfo(cluOfStage(c, doc->workingStage().target)).fileName() : doc->workingStage().target;
    if (doc->workingStageFolds())
        setWindowTitle(tr("%1 (%2 spikes added, not saved)").arg(target, doc->workingStage().foldBy));
    else
        setWindowTitle(tr("%1 (residual spikes added, not saved)").arg(target));
}

bool KlustersApp::addResidualSpikesInWorkingStage(const KlustersDoc::ResidualSpikes& found, const QString& space,
                                                  QString& summary, QMap<int, int>* newClusters,
                                                  const QString& foldBy, const QString& backup)
{
    const bool fold = !foldBy.isEmpty();
    const QString sourceClu = doc->url();
    const CluName c = cluName(sourceClu);
    if (!c.ok) { summary = tr("Add residual spikes: could not parse the session file names."); return false; }
    const bool replacing = doc->inWorkingStage();
    const KlustersDoc::WorkingStage before = doc->workingStage();
    QString target = replacing ? doc->workingStage().target : c.stage;
    if (target.isEmpty() && !fold) {                            // an untagged session: a new stage
        target = QStringLiteral("rs");
        for (int k = 2; QFileInfo::exists(cluOfStage(c, target)); ++k) target = QStringLiteral("rs%1").arg(k);
    }
    // folded (Template Pursuit): the target is the open stage itself, an untagged one included
    const QString stem = target.isEmpty() ? QStringLiteral("tp") : target;
    const QString work = stem + (replacing && c.stage == stem + QStringLiteral("_rw") ? QStringLiteral("_rw2")
                                                                                      : QStringLiteral("_rw"));
    removeStage(c, work);                                       // what a session that ended unsaved left
    QString workClu;
    if (!writeResidualStage(found, workClu, summary, newClusters, work)) { removeStage(c, work); return false; }
    // what is kept by cluster id, not by row: the stage's cluster information, curation log, template marks
    for (const QString& type : {QStringLiteral("cli"), QStringLiteral("cur"), QStringLiteral("templates")}) {
        const QString from = swapType(c, sourceClu, type), to = swapType(c, workClu, type);
        if (QFileInfo::exists(from) && !QFileInfo::exists(to)) QFile::copy(from, to);
    }
    if (replacing) doc->dropWorkingStageOnClose();              // the new working stage holds its rows too
    doc->openNextWithoutWorkingCopies();                        // its files are disposable: not copied again
    if (!reopenKeepingState(workClu, space)) {
        doc->openNextWithoutWorkingCopies(false);
        if (replacing) doc->setWorkingStage(before.workClu, before.work, before.target);   // still open, still to ask about
        removeStage(c, work);
        summary = tr("Add residual spikes: the document could not be closed; nothing was added.");
        return false;
    }
    if (!doc || doc->url() != workClu) {
        summary += tr("  The working stage \"%1\" could not be opened.").arg(work);
        return false;
    }
    doc->setWorkingStage(workClu, work, target);
    if (fold) doc->foldWorkingStageOnSave(foldBy, backup);
    updateDocumentTitle();
    if (fold) {
        summary += tr("  Save puts them in %1 and the group's .res, .spk and .fet (a backup of them is in %2); closing "
                      "without saving drops them.").arg(QFileInfo(cluOfStage(c, target)).fileName(), backup);
        return true;
    }
    summary.replace(QStringLiteral("Stage \"%1\"").arg(work), tr("Stage \"%1\" (not saved)").arg(target));
    summary += tr("  Save puts them in stage \"%1\"; closing without saving drops them.").arg(target);
    return true;
}

void KlustersApp::finishWorkingStage(QString* log)
{
    if (!doc || !doc->inWorkingStage()) return;
    const KlustersDoc::WorkingStage w = doc->workingStage();
    doc->clearWorkingStage();
    const CluName c = cluName(w.workClu);
    if (!c.ok) return;
    QStringList done;
    if (!w.saved) {
        const int n = removeStage(c, w.work);
        done << tr("working stage \"%1\" dropped (%2 file(s))").arg(w.work).arg(n);
    } else if (w.fold) {
        if (!foldWorkingStage(w, done, log)) return;
    } else {
        // the working stage's files take the target's names, all of them or none: each is linked
        // (copied where the filesystem has no hard links) as the target's staged file and the set
        // is installed as one commit, with the journal a save uses -- an open of the target
        // finishes a commit a crash interrupted.  The working stage's own files are removed only
        // once its rows are in place: a commit that fails leaves both stages as they were.
        QSet<QString> replaced;
        const QString tail = QLatin1Char('.') + w.work;
        std::vector<std::string> targets;
        QString failure;
        for (const QString& f : filesOfStage(c, w.work)) {
            const QString to = f.left(f.size() - tail.size()) + QLatin1Char('.') + w.target;
            const std::string from = QFile::encodeName(f).toStdString(), dest = QFile::encodeName(to).toStdString();
            const std::string st = filecommit::staged(dest);
            std::error_code ec;
            std::filesystem::remove(st, ec);
            std::filesystem::create_hard_link(from, st, ec);
            if (ec) {
                std::error_code cc;
                std::filesystem::copy_file(from, st, std::filesystem::copy_options::overwrite_existing, cc);
                std::string fe;
                if (cc || !filecommit::flushFile(st, &fe)) {
                    failure = tr("could not stage %1: %2").arg(QFileInfo(to).fileName(),
                                                               QString::fromStdString(cc ? cc.message() : fe));
                    break;
                }
            }
            targets.push_back(dest);
            replaced.insert(to);
        }
        if (failure.isEmpty()) {
            const QFileInfo targetClu(cluOfStage(c, w.target));
            const std::string journal = QFile::encodeName(targetClu.absolutePath() + QDir::separator() + QLatin1Char('.')
                                                          + targetClu.fileName() + QStringLiteral(".commit")).toStdString();
            std::string e;
            if (!filecommit::commitStaged(targets, journal, &e)) failure = QString::fromStdString(e);
        } else {
            filecommit::discardStaged(targets);
        }
        if (!failure.isEmpty()) {
            const QString text = tr("Residual spikes: stage \"%1\" was NOT saved (%2).  It is as it was; the residual "
                                    "spikes are kept in stage \"%3\".").arg(w.target, failure, w.work);
            qWarning().noquote() << "[residual spikes]" << text;
            QMessageBox::warning(this, tr("Residual spikes not saved"), text);
            workingStageKeptAt = w.workClu;                    // a reopen after this close opens it
            if (log) *log = text;
            return;
        }
        const int moved = static_cast<int>(targets.size());
        // ... and the target's row-indexed files they did not replace no longer match its rows.
        // When the saved stage keeps only its added rows, a full copy the target had of .res,
        // .spk or .fet is removed: its rows are the shared ones and the added ones, which the
        // stage now holds (Add Residual Spikes kept only the added rows because the target's
        // other rows were the shared files' as they are).
        const bool addedOnly = QFileInfo::exists(c.dir + c.base + QStringLiteral(".addrows.") + QString::number(c.group)
                                                 + QLatin1Char('.') + w.target);
        QStringList aside, removed;
        for (const QString& f : filesOfStage(c, w.target)) {
            if (replaced.contains(f) || !rowIndexed(typeOf(c, f))) continue;
            if (addedOnly && sharedRowsType(typeOf(c, f)) && QFile::remove(f)) removed << QFileInfo(f).fileName();
            else if (moveOver(f, f + QStringLiteral(".stalebkp"))) aside << QFileInfo(f).fileName();
        }
        removeStage(c, w.work);                                 // what is left of it (.pending, .bak)
        done << tr("stage \"%1\" saved (%2 file(s))").arg(w.target).arg(moved);
        if (!aside.isEmpty()) done << tr("set aside as .stalebkp: %1").arg(aside.join(QStringLiteral(", ")));
        if (!removed.isEmpty()) done << tr("full copies the stage no longer needs, removed: %1").arg(removed.join(QStringLiteral(", ")));
    }
    const QString text = tr("%1: %2.").arg(w.fold ? w.foldBy : tr("Residual spikes"), done.join(QStringLiteral("; ")));
    qInfo().noquote() << (w.fold ? "[template pursuit]" : "[residual spikes]") << text;
    if (log) *log = text;
}

bool KlustersApp::foldWorkingStage(const KlustersDoc::WorkingStage& w, QStringList& done, QString* log)
{
    // Template Pursuit's Save: the working stage's rows go into the session's own files, all of
    // them in one commit (the journal a save uses).  Where the working stage keeps only its added
    // rows (its index and deltas), every delta is merged into the group's file it adds to -- the
    // group's .res, .spk and .fet get the rows -- and every other stage that reads the group's rows
    // gets them too: in its .clu and .clc as 1 (unsorted), in its .eap as no class.  Its other
    // row-indexed files, and the group's that got no rows (a space not cut: a super-sampled one),
    // no longer match and are set aside as .stalebkp.  The working stage's other files (its .clu,
    // .clc, .clp, .eap, .cli, .cur, template marks) take the target's names: an untagged target is
    // the session's own.  A stage with its own .res (a full copy) is left alone; one with an
    // added-rows index of its own no longer opens, and is named.  The files were copied before
    // the first row was added (backupGroupFiles).
    const CluName c = cluName(w.workClu);
    const QString g = QString::number(c.group);
    const QList<GroupFile> all = groupFiles(c);
    const QString indexFile = c.dir + c.base + QStringLiteral(".addrows.") + g + QLatin1Char('.') + w.work;
    const bool deltas = QFileInfo::exists(indexFile);
    neurosuite::addedrows::Index idx;
    QString failure;
    if (deltas) {
        idx = neurosuite::addedrows::readIndex(QFile::encodeName(indexFile).toStdString());
        if (!idx.ok) failure = tr("its added-rows index cannot be read");
    }
    std::vector<std::string> targets;
    QSet<QString> written;
    QStringList merged, inserted, aside, removed, notOpening, ownRows;
    auto stageCopy = [&](const QString& from, const QString& to) {
        const std::string src = QFile::encodeName(from).toStdString(), dest = QFile::encodeName(to).toStdString();
        const std::string st = filecommit::staged(dest);
        std::error_code ec;
        std::filesystem::remove(st, ec);
        std::filesystem::create_hard_link(src, st, ec);
        if (ec) {
            std::error_code cc;
            std::filesystem::copy_file(src, st, std::filesystem::copy_options::overwrite_existing, cc);
            std::string fe;
            if (cc || !filecommit::flushFile(st, &fe)) {
                failure = tr("could not stage %1: %2").arg(QFileInfo(to).fileName(), QString::fromStdString(cc ? cc.message() : fe));
                return;
            }
        }
        targets.push_back(dest);
        written.insert(to);
    };
    auto staged = [&](const QString& to) {
        targets.push_back(QFile::encodeName(to).toStdString());
        written.insert(to);
        return filecommit::staged(targets.back());
    };
    // 1. the working stage's files
    for (const GroupFile& f : all) {
        if (!failure.isEmpty()) break;
        if (f.stage != w.work) continue;
        if (f.type == QLatin1String("addrows")) continue;
        if (f.type.endsWith(QLatin1String("add")) && neurosuite::addedrows::overlayType(f.type.chopped(3).toStdString())) {
            const QString type = f.type.chopped(3);
            const QString shared = c.dir + c.base + QLatin1Char('.') + type + (f.method.isEmpty() ? QString() : QLatin1Char('.') + f.method)
                                 + QLatin1Char('.') + g;
            std::string e;
            if (!idx.ok) { failure = tr("%1 has no index to merge it by").arg(f.name); break; }
            const std::string st = staged(shared);
            if (!neurosuite::addedrows::merge(QFile::encodeName(shared).toStdString(), QFile::encodeName(f.path).toStdString(),
                                              neurosuite::addedrows::headerBytes(type.toStdString()), idx, st, &e)
                || !filecommit::flushFile(st, &e)) {
                failure = tr("could not add the rows to %1: %2").arg(QFileInfo(shared).fileName(), QString::fromStdString(e));
                break;
            }
            merged << QFileInfo(shared).fileName();
            continue;
        }
        const QString to = c.dir + f.name.left(f.name.size() - w.work.size() - 1) + (w.target.isEmpty() ? QString() : QLatin1Char('.') + w.target);
        stageCopy(f.path, to);
    }
    // 2. the stages that read the group's rows, and 3. what no longer matches the rows
    if (deltas && failure.isEmpty()) {
        QSet<QString> stages;
        for (const GroupFile& f : all)
            if (f.stage != w.work && f.stage != w.target && !transientStage(f.stage)) stages.insert(f.stage);
        for (const QString& st : stages) {
            bool own = false, index = false;
            for (const GroupFile& f : all)
                if (f.stage == st) { own = own || (!st.isEmpty() && f.type == QLatin1String("res")); index = index || f.type == QLatin1String("addrows"); }
            if (own) { ownRows << st; continue; }
            if (index) { notOpening << st; continue; }
            for (const GroupFile& f : all) {
                if (f.stage != st || !failure.isEmpty()) continue;
                QString why;
                if (f.type == QLatin1String("clu") || f.type == QLatin1String("clc"))
                    why = insertLabels(f.path, idx.positions, idx.nShared, 1, staged(f.path));
                else if (f.type == QLatin1String("eap"))
                    why = insertEapRows(f.path, idx.positions, idx.nShared, staged(f.path));
                else if (rowIndexed(f.type) && !(st.isEmpty() && sharedRowsType(f.type))) { aside << f.path; continue; }
                else continue;
                if (!why.isEmpty()) {
                    // a file that already did not match the group's rows: set aside rather than refuse the save
                    filecommit::discardStaged({targets.back()});
                    targets.pop_back();
                    written.remove(f.path);
                    aside << f.path;
                    qInfo().noquote() << "[template pursuit]" << f.name << "set aside:" << why;
                    continue;
                }
                inserted << f.name;
            }
        }
        for (const GroupFile& f : all)                          // the group's .res .spk .fet that got no rows
            if (f.stage.isEmpty() && sharedRowsType(f.type) && !written.contains(f.path)) aside << f.path;
    }
    // the target's own row-indexed files the working stage did not replace
    for (const GroupFile& f : all) {
        if (f.stage != w.target || written.contains(f.path) || aside.contains(f.path)) continue;
        if (w.target.isEmpty() && (!deltas || sharedRowsType(f.type))) continue;   // the group's: above
        if (deltas && (f.type == QLatin1String("addrows") || f.type.endsWith(QLatin1String("add")))) removed << f.path;
        else if (rowIndexed(f.type)) aside << f.path;
    }
    if (failure.isEmpty()) {
        const QFileInfo targetClu(cluOfStage(c, w.target));
        const std::string journal = QFile::encodeName(targetClu.absolutePath() + QDir::separator() + QLatin1Char('.')
                                                      + targetClu.fileName() + QStringLiteral(".commit")).toStdString();
        std::string e;
        if (!filecommit::commitStaged(targets, journal, &e)) failure = QString::fromStdString(e);
    } else {
        filecommit::discardStaged(targets);
    }
    if (!failure.isEmpty()) {
        const QString text = tr("%1: the spikes were NOT saved (%2).  The session's files are as they were; the spikes are "
                                "kept in stage \"%3\".").arg(w.foldBy, failure, w.work);
        qWarning().noquote() << "[template pursuit]" << text;
        QMessageBox::warning(this, tr("Spikes not saved"), text);
        workingStageKeptAt = w.workClu;                        // a reopen after this close opens it
        if (log) *log = text;
        return false;
    }
    QStringList setAside;
    for (const QString& f : aside) if (moveOver(f, f + QStringLiteral(".stalebkp"))) setAside << QFileInfo(f).fileName();
    QStringList gone;
    for (const QString& f : removed) if (QFile::remove(f)) gone << QFileInfo(f).fileName();
    removeStage(c, w.work);
    done << tr("saved in %1 (%2 file(s))").arg(QFileInfo(cluOfStage(c, w.target)).fileName()).arg(targets.size());
    if (!merged.isEmpty()) done << tr("the rows added to %1").arg(merged.join(QStringLiteral(", ")));
    if (!inserted.isEmpty()) done << tr("given the rows as unsorted (1): %1").arg(inserted.join(QStringLiteral(", ")));
    if (!setAside.isEmpty()) done << tr("set aside as .stalebkp: %1").arg(setAside.join(QStringLiteral(", ")));
    if (!gone.isEmpty()) done << tr("the target's added rows, now in the group's files, removed: %1").arg(gone.join(QStringLiteral(", ")));
    if (!ownRows.isEmpty()) done << tr("left as they are, with rows of their own: stage(s) %1").arg(ownRows.join(QStringLiteral(", ")));
    if (!notOpening.isEmpty()) done << tr("NO LONGER OPEN (their added-rows index counts the old rows): stage(s) %1").arg(notOpening.join(QStringLiteral(", ")));
    done << tr("backup: %1").arg(w.backup);
    return true;
}

QString KlustersApp::backupGroupFiles(QString& error)
{
    error.clear();
    const CluName c = cluName(doc ? doc->url() : QString());
    if (!c.ok) { error = tr("could not parse the session's file names"); return QString(); }
    QList<GroupFile> files;
    qint64 bytes = 0;
    for (const GroupFile& f : groupFiles(c))
        if (backedUpType(f.type) && !transientStage(f.stage)) { files << f; bytes += QFileInfo(f.path).size(); }
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString first = c.dir + QStringLiteral("klusters-backup/") + c.base + QLatin1Char('.') + QString::number(c.group)
                        + QLatin1Char('.') + stamp;
    QString dir = first;
    for (int k = 2; QFileInfo::exists(dir); ++k) dir = first + QStringLiteral("_%1").arg(k);
    const QStorageInfo disk(c.dir);
    const qint64 room = disk.bytesAvailable();
    if (room >= 0 && room < bytes + bytes / 20 + (64LL << 20)) {
        error = tr("the backup needs %1 MB and the disk has %2 MB free").arg(bytes >> 20).arg(room >> 20);
        return QString();
    }
    if (!QDir().mkpath(dir)) { error = tr("could not make %1").arg(dir); return QString(); }
    for (const GroupFile& f : files) {
        std::error_code ec;
        std::filesystem::copy_file(QFile::encodeName(f.path).toStdString(), QFile::encodeName(dir + QLatin1Char('/') + f.name).toStdString(), ec);
        if (ec) {
            error = tr("could not copy %1: %2").arg(f.name, QString::fromStdString(ec.message()));
            QDir(dir).removeRecursively();
            return QString();
        }
    }
    qInfo().noquote() << "[template pursuit] backup of" << files.size() << "file(s)," << (bytes >> 20) << "MB, in" << dir;
    return dir;
}


// ── File > Save As Stage ─────────────────────────────────────────────────────
//
// The open stage, with the edits not yet saved, under another stage name; the open stage stays
// as it is on disk.  Done with the paths that are already proven, in this order:
//
//   1. every file of the stage (`<base>.<type>[.<method>].<group>.<stage>`: .clu .clc .clp .cli
//      .eap .spkc .spkr .fetr .spkx, a stage's own .res .spk .fet or its added-rows index and
//      deltas, ...) is copied to the new stage's name: what is on disk now;
//   2. File > Save, to the open stage (it knows where each row of a stage with rows of its own
//      is written), and the work after it (.spkc, .spkr);
//   3. the document is closed and the two sets of files exchange their stage names: the saved
//      one becomes the new stage, the copy of step 1 the old one;
//   4. the new stage is opened, with the displays as they were.
//
// A copy or a save that fails removes the copies and leaves the session as it was.  The group's
// shared .res/.spk/.fet are no stage's files: a realignment or nudge of their rows is written to
// them by the save, for every stage (saveAsStageNote says so beforehand).

namespace {

/** A name a stage may take: letters, digits, `_`, `-`, `+`; not all digits (a group's number);
 *  not one a program makes beside a file.  "" or why not. */
QString stageNameFault(const QString& stage)
{
    static const QRegularExpression ok(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_+-]*$"));
    if (stage.isEmpty()) return QObject::tr("Give the stage a name.");
    if (!ok.match(stage).hasMatch())
        return QObject::tr("A stage name holds letters, digits, _, - and + only (no dot, no space).");
    if (std::all_of(stage.begin(), stage.end(), [](QChar ch) { return ch.isDigit(); }))
        return QObject::tr("A stage name of digits only would read as a group number.");
    if (transientStage(stage)) return QObject::tr("\"%1\" is a name Klusters gives its own working files.").arg(stage);
    return QString();
}

/** Every file of stage @p from of the group, and what was made beside it (`.merged`, `.pending`, ...),
 *  renamed to stage @p to.  False, with @p failed the file, when one could not be: those renamed
 *  before it are put back. */
bool renameStage(const CluName& c, const QString& from, const QString& to, QString* failed)
{
    const QString token = QLatin1Char('.') + QString::number(c.group) + QLatin1Char('.');
    const QRegularExpression re(QLatin1Char('^') + QRegularExpression::escape(c.base) + QStringLiteral("\\..*")
                                + QRegularExpression::escape(token + from) + QStringLiteral("(\\..*)?$"));
    QList<QPair<QString, QString>> done;
    for (const QString& f : QDir(c.dir).entryList(QDir::Files)) {
        if (!re.match(f).hasMatch()) continue;
        const qsizetype at = f.lastIndexOf(token + from);
        const QString dest = f.left(at) + token + to + f.mid(at + token.size() + from.size());
        if (QFileInfo::exists(c.dir + dest) || !moveOver(c.dir + f, c.dir + dest)) {
            if (failed) *failed = f;
            for (const auto& pr : done) moveOver(pr.second, pr.first);
            return false;
        }
        done.append({c.dir + f, c.dir + dest});
    }
    return true;
}

} // namespace

QStringList KlustersApp::saveAsStageFiles(const QString& stage) const
{
    QStringList out;
    const CluName c = cluName(doc ? doc->url() : QString());
    if (!c.ok || c.stage.isEmpty()) return out;
    const QString tail = QLatin1Char('.') + c.stage;
    for (const QString& f : filesOfStage(c, c.stage))
        out << f.left(f.size() - tail.size()) + QLatin1Char('.') + stage;
    return out;
}

QString KlustersApp::saveAsStageNote() const
{
    if (!doc || !doc->rowsMovedSinceSave()) return QString();
    const CluName c = cluName(doc->url());
    if (!c.ok || c.stage.isEmpty()) return QString();
    // A stage with full copies of its own .res/.spk/.fet shares no row with the group's files.
    if (doc->stageHasOwnRows() && !doc->keepsAddedRowsOnly()) return QString();
    return tr("A realignment or nudge not yet saved moves rows of the group's own .res, .spk and .fet.  "
              "Those files belong to no stage: the save writes them, and stage \"%1\" reads them too.").arg(c.stage);
}

bool KlustersApp::startSaveAsStage(const QString& stage, bool replace, QString* why)
{
    auto no = [&](const QString& text) { if (why) *why = text; return false; };
    if (!doc || doc->url().isEmpty()) return no(tr("No clustering is open."));
    if (mSaveAsStage.active || saveThread->isRunning() || mSaveLocked) return no(tr("A save is already in progress."));
    if (doc->isBorrowedSpace()) return no(tr("Switch back to the clustering's own feature space first."));
    if (doc->inWorkingStage()) return no(tr("Save the spikes that were added first (File > Save)."));
    const CluName c = cluName(doc->url());
    if (!c.ok) return no(tr("The open file is not named <base>.clu.<method>.<group>[.<stage>]."));
    const QString fault = stageNameFault(stage);
    if (!fault.isEmpty()) return no(fault);
    if (stage == c.stage) return no(tr("That is the open stage: use File > Save."));
    const QString newClu = cluOfStage(c, stage);
    const bool exists = !filesOfStage(c, stage).isEmpty();
    if (exists && !replace) return no(tr("Stage \"%1\" exists already.").arg(stage));

    // An untagged clustering has no files of a stage to copy: its rows are the group's, and the
    // ids, the notes and the collision table are written under the new name by Save As.
    if (c.stage.isEmpty()) {
        if (exists) removeStage(c, stage);
        slotStatusMsg(tr("Saving as stage \"%1\"…").arg(stage));
        if (!startSave(newClu, true)) return no(doc->lastSaveError().isEmpty() ? tr("The save could not start.") : doc->lastSaveError());
        return true;
    }

    const QStringList from = filesOfStage(c, c.stage);
    qint64 bytes = 0;
    for (const QString& f : from) bytes += QFileInfo(f).size();
    const QStorageInfo disk(c.dir);
    if (disk.isValid() && disk.bytesAvailable() >= 0 && disk.bytesAvailable() < bytes + (qint64(64) << 20))
        return no(tr("Not enough room beside the session for a copy of the stage (%1 MB needed, %2 MB free).")
                      .arg(bytes >> 20).arg(disk.bytesAvailable() >> 20));
    if (exists) removeStage(c, stage);

    // 1. what is on disk, under the new name (off the GUI thread: a stage's own .spk is large)
    const QString tail = QLatin1Char('.') + c.stage;
    QStringList to;
    for (const QString& f : from) to << f.left(f.size() - tail.size()) + QLatin1Char('.') + stage;
    slotStatusMsg(tr("Copying stage \"%1\" (%2 MB)…").arg(c.stage).arg(bytes >> 20));
    QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
    auto copying = std::async(std::launch::async, [from, to]() -> QString {
        for (qsizetype i = 0; i < from.size(); ++i) {
            std::error_code ec;
            std::filesystem::copy_file(QFile::encodeName(from[i]).toStdString(), QFile::encodeName(to[i]).toStdString(),
                                       std::filesystem::copy_options::none, ec);
            std::string fe;
            if (ec || !filecommit::flushFile(QFile::encodeName(to[i]).toStdString(), &fe))
                return QObject::tr("%1: %2").arg(QFileInfo(to[i]).fileName(), QString::fromStdString(ec ? ec.message() : fe));
        }
        return QString();
    });
    {
        QProgressDialog wait(tr("Copying stage \"%1\" to \"%2\"…").arg(c.stage, stage), QString(), 0, 0, this);
        wait.setWindowTitle(tr("Save As Stage"));
        wait.setCancelButton(nullptr);
        wait.setWindowModality(Qt::ApplicationModal);
        wait.setMinimumDuration(700);
        while (copying.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready)
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    QApplication::restoreOverrideCursor();
    const QString failure = copying.get();
    if (!failure.isEmpty()) {
        for (const QString& f : to) QFile::remove(f);
        slotStatusMsg(tr("Ready."));
        return no(tr("The stage could not be copied (%1).  Nothing was changed.").arg(failure));
    }

    // 2. the save, to the open stage; customEvent goes on from there (finishSaveAsStage)
    mSaveAsStage = SaveAsStage{true, c.stage, stage, doc->url(), newClu, to};
    slotStatusMsg(tr("Saving as stage \"%1\"…").arg(stage));
    if (!startSave(doc->url(), false)) {
        for (const QString& f : to) QFile::remove(f);
        mSaveAsStage = SaveAsStage();
        return no(tr("The save could not start; nothing was changed."));
    }
    return true;
}

void KlustersApp::finishSaveAsStage(bool saved)
{
    if (!mSaveAsStage.active) return;
    // The work after the save (.spkc, .spkr, templates) writes the stage's files too: after it.
    if (saved && (mSaveLocked || saveTail > 0 || saveThread->isRunning())) {
        QTimer::singleShot(50, this, [this]() { finishSaveAsStage(true); });
        return;
    }
    if (!saved || !doc || doc->url() != mSaveAsStage.oldClu || doc->isModified()) {
        const SaveAsStage s = mSaveAsStage;
        mSaveAsStage = SaveAsStage();
        for (const QString& f : s.copies) QFile::remove(f);
        const QString text = saved
            ? tr("The clustering was edited while it was being saved, so it was saved in stage \"%1\" and not as "
                 "\"%2\".  Repeat Save As Stage.").arg(s.from, s.to)
            : tr("Not saved as stage \"%1\": the save failed.  Stage \"%2\" is as it was.").arg(s.to, s.from);
        qWarning().noquote() << "[save as stage]" << text;
        if (saved) QMessageBox::information(this, tr("Save As Stage"), text);
        else statusBar()->showMessage(text, 8000);
        return;
    }
    // 3. and 4.: close, exchange the names, open the new stage
    const GuiState state = captureGuiState();
    mSaveAsStage.swapAtClose = true;
    slotFileClose();
    if (mainDock) {
        // The close waits for a job (CloseDocumentEvent): customEvent exchanges and opens then.
        mReopenUrlAfterClose = mSaveAsStage.oldClu;
        mReopenReasonAfterClose = tr("Save As Stage");
        mReopenStateAfterClose = state;
        return;
    }
    const QString open = exchangeSaveAsStage();
    openDocumentFile(open);
    if (mainDock && doc && !doc->url().isEmpty()) restoreGuiStateLater(state);
}

QString KlustersApp::exchangeSaveAsStage()
{
    const SaveAsStage s = mSaveAsStage;
    mSaveAsStage = SaveAsStage();
    if (!s.active || !s.swapAtClose) return s.oldClu;
    const CluName c = cluName(s.oldClu);
    // a name no stage has, for the saved files while the copy takes the old name
    QString park = s.to + QStringLiteral("-saving");
    for (int i = 2; !filesOfStage(c, park).isEmpty(); ++i) park = s.to + QStringLiteral("-saving") + QString::number(i);
    QString failed;
    QString text;
    if (!renameStage(c, s.from, park, &failed)) {
        for (const QString& f : s.copies) QFile::remove(f);
        text = tr("Not saved as stage \"%1\": %2 could not be renamed.  The edits are saved in stage \"%3\".")
                   .arg(s.to, failed, s.from);
    } else if (!renameStage(c, s.to, s.from, &failed)) {
        renameStage(c, park, s.from, nullptr);
        for (const QString& f : s.copies) QFile::remove(f);
        text = tr("Not saved as stage \"%1\": %2 could not be renamed.  The edits are saved in stage \"%3\".")
                   .arg(s.to, failed, s.from);
    } else if (!renameStage(c, park, s.to, &failed)) {
        text = tr("Stage \"%1\" is as it was before the save, but the saved files could not take the name \"%2\" "
                  "(%3): they are in stage \"%4\".").arg(s.from, s.to, failed, park);
        qWarning().noquote() << "[save as stage]" << text;
        QMessageBox::warning(this, tr("Save As Stage"), text);
        return cluOfStage(c, park);
    }
    if (!text.isEmpty()) {
        qWarning().noquote() << "[save as stage]" << text;
        QMessageBox::warning(this, tr("Save As Stage"), text);
        return s.oldClu;
    }
    qInfo().noquote() << "[save as stage]" << tr("saved as stage \"%1\" (%2 file(s) of stage \"%3\" kept as they were)")
                                                   .arg(s.to).arg(s.copies.size()).arg(s.from);
    statusBar()->showMessage(tr("Saved as stage \"%1\".  Stage \"%2\" is as it was.").arg(s.to, s.from), 8000);
    return s.newClu;
}

void KlustersApp::slotFileSaveAsStage()
{
    if (!doc || doc->url().isEmpty()) return;
    if (refuseInBorrowedSpace(tr("Save As Stage"))) return;
    if (refuseInWorkingStage(tr("Save As Stage"))) return;
    const CluName c = cluName(doc->url());
    if (!c.ok) {
        QMessageBox::information(this, tr("Save As Stage"),
            tr("The open file is not named <base>.clu.<method>.<group>[.<stage>], so it has no stage to name.  "
               "Use File > Save As File."));
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Save As Stage"));
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(c.stage.isEmpty() ? tr("The open clustering has no stage name.")
                                                   : tr("Open stage: <b>%1</b>").arg(c.stage.toHtmlEscaped()), &dialog));
    layout->addWidget(new QLabel(tr("New stage name:"), &dialog));
    auto* edit = new QLineEdit(c.stage.isEmpty() ? QStringLiteral("curated") : c.stage + QStringLiteral("_cur"), &dialog);
    layout->addWidget(edit);
    auto* files = new QLabel(&dialog);
    files->setWordWrap(true);
    files->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(files);
    const QString note = saveAsStageNote();
    if (!note.isEmpty()) {
        auto* warn = new QLabel(note, &dialog);
        warn->setWordWrap(true);
        layout->addWidget(warn);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto show = [&]() {
        const QString stage = edit->text().trimmed();
        QString fault = stageNameFault(stage);
        if (fault.isEmpty() && stage == c.stage) fault = tr("That is the open stage: use File > Save.");
        buttons->button(QDialogButtonBox::Save)->setEnabled(fault.isEmpty());
        if (!fault.isEmpty()) { files->setText(fault); return; }
        QStringList names;
        qint64 bytes = 0;
        if (c.stage.isEmpty()) names << QFileInfo(cluOfStage(c, stage)).fileName() << tr("its .clc, .clp, unit notes and collision table");
        else {
            const QStringList from = filesOfStage(c, c.stage);
            for (const QString& f : from) bytes += QFileInfo(f).size();
            for (const QString& f : saveAsStageFiles(stage)) names << QFileInfo(f).fileName();
        }
        QString text = tr("Written (%1 MB copied first):<br>%2").arg(bytes >> 20).arg(names.join(QStringLiteral("<br>")).toHtmlEscaped()
                                                                                       .replace(QStringLiteral("&lt;br&gt;"), QStringLiteral("<br>")));
        if (!filesOfStage(c, stage).isEmpty())
            text += tr("<br><b>Stage \"%1\" exists already: its files would be replaced.</b>").arg(stage.toHtmlEscaped());
        files->setText(text);
    };
    connect(edit, &QLineEdit::textChanged, &dialog, show);
    show();
    edit->selectAll();
    if (dialog.exec() != QDialog::Accepted) return;
    const QString stage = edit->text().trimmed();
    bool replace = false;
    if (!filesOfStage(c, stage).isEmpty()) {
        if (QMessageBox::question(this, tr("Save As Stage"),
                tr("Stage \"%1\" exists already.  Replace its files?").arg(stage),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        replace = true;
    }
    QString why;
    if (!startSaveAsStage(stage, replace, &why) && !why.isEmpty())
        QMessageBox::warning(this, tr("Save As Stage"), why);
}
