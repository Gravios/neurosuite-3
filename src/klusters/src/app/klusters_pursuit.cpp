/***************************************************************************
    klusters_pursuit.cpp
    --------------------
    KlustersApp Template Pursuit: a spike the detector missed, clicked in the
    trace view (Shift+right-click, trace.templatePursuit), is the template; the
    recording around it is searched for more of the same
    (KlustersDoc::pursueTemplate), and the matches that are no row become the
    rows of ONE new cluster.

    Adding rows changes every row-indexed file, so -- as Add Residual Spikes
    does -- they go to a working stage beside the open one, opened with the
    displays kept (addResidualSpikesInWorkingStage).  Before the first of them
    is added, the group's files are copied to a backup folder
    (backupGroupFiles).  Save puts the rows into the session's own files: the
    group's .res, .spk and .fet, and the open stage's .clu (a fold:
    KlustersApp::foldWorkingStage).  Closing without saving drops them.

    Copyright (C) 2026  neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/

#include "klusters.h"
#include "klustersdoc.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>

#include <algorithm>

namespace {

/** The search spans offered, in minutes either side of the click (0: the whole recording). */
constexpr int kSpans[] = {1, 5, 30, 0};

/** "cluster 47: 812, cluster 12: 3" -- the clusters whose rows the matches were, largest first. */
QString rowsText(const QMap<int, qint64>& byCluster, int most = 5)
{
    QList<int> ids = byCluster.keys();
    std::sort(ids.begin(), ids.end(), [&](int a, int b) { return byCluster.value(a) > byCluster.value(b); });
    QStringList out;
    for (int i = 0; i < ids.size() && i < most; ++i)
        out << QObject::tr("cluster %1: %2").arg(ids[i]).arg(byCluster.value(ids[i]));
    if (ids.size() > most) out << QObject::tr("%1 more").arg(ids.size() - most);
    return out.join(QStringLiteral(", "));
}

} // namespace

void KlustersApp::templatePursuitAt(long recordingSample)
{
    const QString title = tr("Template Pursuit");
    if (!doc || doc->url().isEmpty()) return;
    if ((featureSpaceCombo && !featureSpaceCombo->isEnabled()) || fileJobRunning()) {
        statusBar()->showMessage(tr("Wait for the running job to finish first."), 5000);
        return;
    }
    if (doc->inWorkingStage() && !doc->workingStageFolds()) {
        QMessageBox::information(this, title, tr("The residual spikes added are not saved yet (stage \"%1\").  Save them "
                                                 "first, or close without saving to drop them.").arg(doc->workingStage().target));
        return;
    }
    if (doc->isModified()) {
        QMessageBox::information(this, title,
            tr("The session has changes that are not saved.  The new rows are written from the files on disk: save first."));
        return;
    }

    // ── the options, as last time ──
    QSettings settings;
    settings.beginGroup(QStringLiteral("templatePursuit"));
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto* form = new QFormLayout(&dialog);
    const double rate = doc->getSamplingRate() > 0 ? doc->getSamplingRate() : 1.0;
    form->addRow(new QLabel(tr("The spike at %1 s is the template.  The recording is searched for more like it; "
                               "those that are no row become one new cluster.").arg(recordingSample / rate, 0, 'f', 4)));
    if (!doc->workingStageFolds())
        form->addRow(new QLabel(tr("Before they are added, the group's files are copied to a backup folder; Save then "
                                   "writes the new rows into the session's own .res, .spk, .fet and .clu.")));
    auto* span = new QComboBox;
    for (const int m : kSpans) span->addItem(m > 0 ? tr("± %1 min around the click").arg(m) : tr("The whole recording"), m);
    span->setCurrentIndex(std::clamp(settings.value(QStringLiteral("span"), 1).toInt(), 0, span->count() - 1));
    form->addRow(tr("Search"), span);
    auto* corr = new QDoubleSpinBox;
    corr->setRange(0.5, 0.99); corr->setSingleStep(0.01); corr->setDecimals(2);
    corr->setValue(settings.value(QStringLiteral("minCorrelation"), 0.9).toDouble());
    corr->setToolTip(tr("A match: its window's correlation with the template on all the group's channels."));
    form->addRow(tr("Correlation at least"), corr);
    auto* first = new QDoubleSpinBox;
    first->setRange(0.3, 0.99); first->setSingleStep(0.01); first->setDecimals(2);
    first->setValue(settings.value(QStringLiteral("seedCorrelation"), 0.75).toDouble());
    first->setToolTip(tr("The first round's: its template is the one spike clicked, noisier than the median of the matches "
                         "that the next rounds compare with (and the matches kept need the correlation above)."));
    form->addRow(tr("First round, at least"), first);
    auto* chans = new QDoubleSpinBox;
    chans->setRange(0.0, 1.0); chans->setSingleStep(0.05); chans->setDecimals(2);
    chans->setValue(settings.value(QStringLiteral("channelFraction"), 0.3).toDouble());
    chans->setToolTip(tr("The channels compared: those where the template's peak-to-peak is at least this part of its "
                         "largest (0: all the group's channels)."));
    form->addRow(tr("Channels from"), chans);
    auto* lo = new QDoubleSpinBox;
    lo->setRange(0.1, 1.0); lo->setSingleStep(0.05); lo->setDecimals(2);
    lo->setValue(settings.value(QStringLiteral("minScale"), 0.6).toDouble());
    auto* hi = new QDoubleSpinBox;
    hi->setRange(1.0, 5.0); hi->setSingleStep(0.05); hi->setDecimals(2);
    hi->setValue(settings.value(QStringLiteral("maxScale"), 1.6).toDouble());
    lo->setToolTip(tr("A match's size against the template's (its projection on the template)."));
    hi->setToolTip(lo->toolTip());
    form->addRow(tr("Size, from"), lo);
    form->addRow(tr("Size, to"), hi);
    auto* depth = new QDoubleSpinBox;
    depth->setRange(0.2, 1.0); depth->setSingleStep(0.05); depth->setDecimals(2);
    depth->setValue(settings.value(QStringLiteral("detect"), 0.5).toDouble());
    depth->setToolTip(tr("A candidate: a peak of the template's sign on its peak channel at least this part of the template's."));
    form->addRow(tr("Candidate depth"), depth);
    auto* apart = new QDoubleSpinBox;
    const double reachMs = 1000.0 * doc->pursuitCollisionReach() / rate;
    apart->setRange(0.0, 10.0); apart->setSingleStep(0.1); apart->setDecimals(2); apart->setSuffix(tr(" ms"));
    apart->setSpecialValueText(tr("off (collisions added too)"));
    apart->setValue(settings.value(QStringLiteral("collisionMs"), reachMs).toDouble());
    apart->setToolTip(tr("A match with another spike this near -- a row of any cluster, or another match -- is a collision and "
                         "is left out.  The window reaches %1 ms from the peak.  0: they are added too.").arg(reachMs, 0, 'f', 2));
    form->addRow(tr("No other spike within"), apart);
    auto* rounds = new QSpinBox;
    rounds->setRange(1, 10);
    rounds->setValue(settings.value(QStringLiteral("rounds"), 3).toInt());
    rounds->setToolTip(tr("After each round the template is the median of the matches, and the search is run again."));
    form->addRow(tr("Rounds"), rounds);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    settings.setValue(QStringLiteral("span"), span->currentIndex());
    settings.setValue(QStringLiteral("minCorrelation"), corr->value());
    settings.setValue(QStringLiteral("seedCorrelation"), first->value());
    settings.setValue(QStringLiteral("channelFraction"), chans->value());
    settings.setValue(QStringLiteral("minScale"), lo->value());
    settings.setValue(QStringLiteral("maxScale"), hi->value());
    settings.setValue(QStringLiteral("detect"), depth->value());
    settings.setValue(QStringLiteral("rounds"), rounds->value());
    settings.setValue(QStringLiteral("collisionMs"), apart->value());

    KlustersDoc::PursuitOptions o;
    o.seed = recordingSample;
    const int minutes = span->currentData().toInt();
    if (minutes > 0) {
        const qint64 half = static_cast<qint64>(minutes * 60.0 * rate);
        o.from = std::max<qint64>(0, recordingSample - half);
        o.to = recordingSample + half;
    }
    o.minCorrelation = corr->value();
    o.seedCorrelation = first->value();
    o.channelFraction = chans->value();
    o.minScale = lo->value();
    o.maxScale = std::max(hi->value(), lo->value());
    o.detect = depth->value();
    o.rounds = rounds->value();
    o.collision = qRound64(apart->value() * rate / 1000.0);
    QProgressDialog progress(tr("Looking for spikes like the one clicked…"), tr("Cancel"), 0, 1000, this);
    progress.setWindowTitle(title);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    o.progress = [&progress](qint64 done, qint64 total) {
        progress.setValue(static_cast<int>(1000.0 * static_cast<double>(done) / static_cast<double>(std::max<qint64>(1, total))));
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        return !progress.wasCanceled();
    };
    QString summary;
    const bool added = runTemplatePursuit(o, /*ask*/ true, summary);
    progress.reset();
    if (!added && !summary.isEmpty() && summary.contains(tr("No spike under the click")))
        QMessageBox::information(this, title, summary);
    statusBar()->showMessage(summary, 15000);
}

bool KlustersApp::runTemplatePursuit(const KlustersDoc::PursuitOptions& options, bool ask, QString& summary,
                                     KlustersDoc::PursuitResult* result, int* newCluster)
{
    const QString title = tr("Template Pursuit");
    if (newCluster) *newCluster = 0;
    summary.clear();
    if (!doc || doc->url().isEmpty()) { summary = tr("Template pursuit: no session is open."); return false; }
    // made in the .clu's own space, as Add Residual Spikes: the new rows' features are its
    QString shownBefore;
    if (!enterCluSpace(tr("Template pursuit"), &shownBefore, /*silent*/ !ask)) {
        summary = tr("Template pursuit: the .clu's own space could not be shown.");
        return false;
    }
    struct Back {
        KlustersApp* app; QString method;
        ~Back() { if (!method.isEmpty() && app->doc && app->doc->activeFeatureMethod() != method) app->showFeatureSpace(method, false); }
    } back{this, shownBefore};

    if (ask) QApplication::setOverrideCursor(Qt::WaitCursor);
    const KlustersDoc::PursuitResult P = doc->pursueTemplate(options, availableSpkVariants());
    if (ask) QApplication::restoreOverrideCursor();
    if (result) *result = P;
    if (!P.ok) { summary = tr("Template pursuit: %1").arg(P.reason); return false; }
    const double rate = doc->getSamplingRate() > 0 ? doc->getSamplingRate() : 1.0;
    QStringList channelNames;
    for (const int c : P.channels) channelNames << QString::number(c);
    QString found = tr("%1 round(s) over %2 s, on channel(s) %9: %3 of %4 candidate(s) match the template (median "
                             "correlation of the new ones %5; the last template against the spike clicked: %6).  Rows "
                             "already: %7%8.")
                              .arg(P.rounds).arg((P.to - P.from) / rate, 0, 'f', 1).arg(P.matches).arg(P.candidates)
                              .arg(P.medianCorrelation, 0, 'f', 3).arg(P.templateDrift, 0, 'f', 3).arg(P.rows)
                              .arg(P.rows > 0 ? tr(" (%1)").arg(rowsText(P.rowsByCluster)) : QString())
                              .arg(channelNames.join(QStringLiteral(", ")));
    if (P.collided > 0)
        found += tr("  Left out as collisions (another spike within %1 ms): %2.").arg(1000.0 * P.collision / rate, 0, 'f', 2).arg(P.collided);
    if (P.added == 0) {
        summary = tr("Template pursuit: nothing to add.  %1").arg(found);
        return false;
    }
    if (ask) {
        QMessageBox box(QMessageBox::Question, title,
            tr("%1 spike(s) like the one clicked are rows of no cluster.  Add them as one new cluster?").arg(P.added),
            QMessageBox::Yes | QMessageBox::No, this);
        box.setInformativeText(
            tr("%1%2\n\nEach is the recording's window at its peak (%3), cut in %4 and given a row in every feature "
               "space with a basis.  The session reopens with them, the displays kept.\n\nThe group's files are backed "
               "up first.  Save writes the new rows into the session's own files (.res, .spk, .fet, .clu, and every "
               "stage's .clu as unsorted); closing without saving drops them.")
                .arg(found,
                     P.dropped > 0 ? tr("  %1 more left out (only the best %2 are made).").arg(P.dropped).arg(options.maxSpikes) : QString(),
                     P.found.source, P.found.methods.join(QStringLiteral(", "))));
        box.setDefaultButton(QMessageBox::No);
        if (box.exec() != QMessageBox::Yes) { summary = tr("Template pursuit: not added.  %1").arg(found); return false; }
    }
    if (ask) QApplication::setOverrideCursor(Qt::WaitCursor);
    // the first add since the files were last saved: they are copied first
    QString backup = doc->workingStageFolds() ? doc->workingStage().backup : QString();
    if (backup.isEmpty()) {
        QString why;
        backup = backupGroupFiles(why);
        if (backup.isEmpty()) {
            if (ask) QApplication::restoreOverrideCursor();
            summary = tr("Template pursuit: nothing added, the backup failed (%1).").arg(why);
            if (ask) QMessageBox::warning(this, title, summary);
            return false;
        }
    }
    QString stage;
    QMap<int, int> made;
    const QString was = doc->url();
    const bool ok = addResidualSpikesInWorkingStage(P.found, back.method, stage, &made, tr("Template Pursuit"), backup);
    if (ask) QApplication::restoreOverrideCursor();
    if (!doc || doc->url() != was) back.method.clear();          // reopened: the reopen shows the space again
    if (!ok) {
        summary = tr("Template pursuit: %1").arg(stage);
        if (ask) QMessageBox::warning(this, title, summary);
        return false;
    }
    const int id = made.value(-1);
    if (newCluster) *newCluster = id;
    summary = tr("Template pursuit: %1 spike(s) added as cluster %2 -- not saved: Save writes them into the session's "
                 "files (backup: %3), closing drops them.  %4").arg(P.added).arg(id).arg(backup, found);
    qInfo().noquote() << "[template pursuit]" << summary;
    return true;
}
