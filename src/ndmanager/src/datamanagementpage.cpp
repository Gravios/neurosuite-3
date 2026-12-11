/***************************************************************************
 *   Data management page: where the session's files are kept.             *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 ***************************************************************************/
#include "datamanagementpage.h"

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QShowEvent>
#include <QStandardPaths>
#include <QVBoxLayout>

DataManagementPage::DataManagementPage(QWidget* parent)
    : QWidget(parent)
{
    // The sections sit in a scroll area: there will be more of them.
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setFocusPolicy(Qt::NoFocus);
    auto* inner = new QWidget;
    sections = new QVBoxLayout(inner);
    sections->addStretch(1);
    scroll->setWidget(inner);
    outer->addWidget(scroll);

    // ── Directory structure ─────────────────────────────────────────────
    auto* body = new QWidget;
    auto* box = new QVBoxLayout(body);
    box->setContentsMargins(0, 0, 0, 0);

    layoutLabel = new QLabel;
    layoutLabel->setObjectName(QStringLiteral("databankLayout"));
    layoutLabel->setTextFormat(Qt::RichText);
    box->addWidget(layoutLabel);

    auto* explain = new QLabel(tr(
        "<b>flat</b>: every file in the session directory.<br/>"
        "<b>units</b>: each spike group's files in "
        "<tt>units/probe_PPPP/spk_group_GGGG/</tt> (its probe and group numbers); the recording "
        "(.dat, .fil, .lfp) and the session file stay in the session directory."));
    explain->setWordWrap(true);
    box->addWidget(explain);

    auto* row = new QHBoxLayout;
    auto* toLabel = new QLabel(tr("Move the session &to"));
    targetCombo = new QComboBox;
    targetCombo->setObjectName(QStringLiteral("databankTarget"));
    targetCombo->addItem(QStringLiteral("units"));
    targetCombo->addItem(QStringLiteral("flat"));
    toLabel->setBuddy(targetCombo);
    previewButton = new QPushButton(tr("&Preview"));
    previewButton->setObjectName(QStringLiteral("databankPreview"));
    previewButton->setToolTip(tr("List the files that would be moved.  Nothing is changed."));
    moveButton = new QPushButton(tr("&Move the files"));
    moveButton->setObjectName(QStringLiteral("databankMove"));
    moveButton->setToolTip(tr("Move every spike group's files into the directories of the layout chosen,\n"
                              "then write the layout into the session file."));
    row->addWidget(toLabel);
    row->addWidget(targetCombo);
    row->addWidget(previewButton);
    row->addWidget(moveButton);
    row->addStretch(1);
    box->addLayout(row);

    auto* row2 = new QHBoxLayout;
    syncButton = new QPushButton(tr("&Follow the probes"));
    syncButton->setObjectName(QStringLiteral("databankSync"));
    syncButton->setToolTip(tr("units layout: move each spike group's files into the probe directory the\n"
                              "session file names for it now, after a group's probe was set or changed."));
    refreshButton = new QPushButton(tr("&Refresh"));
    refreshButton->setObjectName(QStringLiteral("databankRefresh"));
    refreshButton->setToolTip(tr("Read the layout and count each spike group's files again."));
    row2->addWidget(syncButton);
    row2->addWidget(refreshButton);
    row2->addStretch(1);
    box->addLayout(row2);

    reportView = new QPlainTextEdit;
    reportView->setObjectName(QStringLiteral("databankReport"));
    reportView->setReadOnly(true);
    reportView->setTabChangesFocus(true);
    reportView->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    reportView->setMinimumHeight(220);
    box->addWidget(reportView, 1);

    addSection(tr("Directory structure"),
               tr("Where the session's files are kept (its databank layout).  Every step of the "
                  "pipeline, Klusters and NeuroScope read it from the session file."),
               body);

    connect(previewButton, &QPushButton::clicked, this, &DataManagementPage::onPreview);
    connect(moveButton,    &QPushButton::clicked, this, &DataManagementPage::onMove);
    connect(syncButton,    &QPushButton::clicked, this, &DataManagementPage::onSync);
    connect(refreshButton, &QPushButton::clicked, this, [this]() { refresh(); });
    refresh();
}

void DataManagementPage::setSession(std::function<QString()> file, std::function<bool()> unsaved)
{
    sessionFile = std::move(file);
    sessionUnsaved = std::move(unsaved);
    refresh();
}

void DataManagementPage::addSection(const QString& title, const QString& about, QWidget* body)
{
    auto* group = new QGroupBox(title);
    auto* box = new QVBoxLayout(group);
    if (!about.isEmpty()) {
        auto* label = new QLabel(about);
        label->setWordWrap(true);
        box->addWidget(label);
    }
    box->addWidget(body, 1);
    sections->insertWidget(sections->count() - 1, group);     // before the stretch
}

QString DataManagementPage::report() const
{
    return reportView->toPlainText();
}

void DataManagementPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refresh();
}

QString DataManagementPage::sessionBase() const
{
    const QString file = sessionFile ? sessionFile() : QString();
    if (file.isEmpty() || !QFileInfo::exists(file)) return QString();
    const QFileInfo fi(file);
    return fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName();
}

QString DataManagementPage::tool()
{
    // on PATH, as every other step; else beside ndmanager (an install's bin)
    QString found = QStandardPaths::findExecutable(QStringLiteral("ndm_databank"));
    if (found.isEmpty())
        found = QStandardPaths::findExecutable(QStringLiteral("ndm_databank"),
                                               { QCoreApplication::applicationDirPath() });
    return found;
}

int DataManagementPage::runTool(const QStringList& arguments, QString* output)
{
    const QString program = tool();
    if (program.isEmpty()) {
        *output = tr("ndm_databank was not found on PATH (it is installed with the ndmanager plugins).");
        return -1;
    }
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    process.start(program, arguments);
    // counting and moving the files of a long session on a network disk takes a while
    const bool done = process.waitForFinished(600000);
    QApplication::restoreOverrideCursor();
    *output = QString::fromUtf8(process.readAll()).trimmed();
    if (!done) {
        process.kill();
        process.waitForFinished(2000);
        *output += (output->isEmpty() ? QString() : QStringLiteral("\n"))
                 + tr("ndm_databank did not finish in 10 minutes; it was stopped.");
        return -1;
    }
    return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
}

void DataManagementPage::refresh()
{
    if (!reportView) return;
    const QString base = sessionBase();
    const bool have = !base.isEmpty();
    for (QWidget* w : { static_cast<QWidget*>(targetCombo), static_cast<QWidget*>(previewButton),
                        static_cast<QWidget*>(moveButton), static_cast<QWidget*>(syncButton),
                        static_cast<QWidget*>(refreshButton) })
        w->setEnabled(have);
    if (!have) {
        currentLayout.clear();
        layoutLabel->setText(tr("Layout: <i>the session has no file yet; save it first.</i>"));
        reportView->clear();
        return;
    }
    QString text;
    const int status = runTool({ QStringLiteral("show"), base }, &text);
    // "<base>: databank layout <name>, version <n>..."
    static const QRegularExpression first(QStringLiteral("databank layout (\\w+), version (\\d+)"));
    const QRegularExpressionMatch m = first.match(text);
    currentLayout = status == 0 && m.hasMatch() ? m.captured(1) : QString();
    layoutLabel->setText(currentLayout.isEmpty()
        ? tr("Layout: <i>not known</i> (see below)")
        : tr("Layout: <b>%1</b>, version %2").arg(currentLayout, m.captured(2)));
    reportView->setPlainText(text);
    // the other layout is the one to move to
    if (!currentLayout.isEmpty())
        targetCombo->setCurrentIndex(targetCombo->findText(currentLayout == QLatin1String("units")
                                                           ? QStringLiteral("flat") : QStringLiteral("units")));
    syncButton->setEnabled(currentLayout == QLatin1String("units"));
}

int DataManagementPage::run(const QString& action)
{
    const QString base = sessionBase();
    if (base.isEmpty()) {
        reportView->setPlainText(tr("The session has no file yet; save it first."));
        return -1;
    }
    QStringList arguments;
    if (action == QLatin1String("show")) {
        refresh();
        return currentLayout.isEmpty() ? 1 : 0;
    } else if (action.startsWith(QLatin1String("preview:"))) {
        arguments = { QStringLiteral("migrate"), base, QStringLiteral("--to"), action.mid(8), QStringLiteral("--dry-run") };
    } else if (action.startsWith(QLatin1String("migrate:"))) {
        arguments = { QStringLiteral("migrate"), base, QStringLiteral("--to"), action.mid(8) };
    } else if (action == QLatin1String("preview-sync")) {
        arguments = { QStringLiteral("sync"), base, QStringLiteral("--dry-run") };
    } else if (action == QLatin1String("sync")) {
        arguments = { QStringLiteral("sync"), base };
    } else {
        reportView->setPlainText(tr("%1: not an action of this page").arg(action));
        return -1;
    }
    QString text;
    const int status = runTool(arguments, &text);
    const bool moved = status == 0 && !arguments.contains(QStringLiteral("--dry-run"));
    if (moved) {
        // the layout and the counts as they are now, under what was done
        const QString done = text;
        refresh();
        reportView->setPlainText(done + QStringLiteral("\n\n") + reportView->toPlainText());
    } else {
        reportView->setPlainText(text);
    }
    return status;
}

bool DataManagementPage::readyToMove(const QString& what)
{
    // ndm_databank reads the session file as saved, and writes the layout into it
    if (sessionUnsaved && sessionUnsaved()) {
        QMessageBox::information(this, tr("Data management"),
            tr("The session has changes that are not saved.\n\n%1 works on the session file as "
               "saved, and writes the layout into it: save the session first.").arg(what));
        return false;
    }
    return true;
}

void DataManagementPage::onPreview()
{
    run(QStringLiteral("preview:") + targetCombo->currentText());
}

void DataManagementPage::onMove()
{
    const QString to = targetCombo->currentText();
    if (!readyToMove(tr("Moving the files"))) return;
    // what would be moved, before asking
    if (run(QStringLiteral("preview:") + to) != 0) return;
    const QString preview = report();
    const QMessageBox::StandardButton answer = QMessageBox::question(this, tr("Move the session's files"),
        tr("Move the spike groups' files to the %1 layout?\n\n%2\n\n"
           "The files that would be moved are listed on the page.  Close the session in Klusters "
           "first; a run of the pipeline must not be going on.")
            .arg(to, preview.section(QLatin1Char('\n'), -1)),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes) return;
    run(QStringLiteral("migrate:") + to);
}

void DataManagementPage::onSync()
{
    if (!readyToMove(tr("Following the probes"))) return;
    if (run(QStringLiteral("preview-sync")) != 0) return;
    const QString preview = report();
    const QMessageBox::StandardButton answer = QMessageBox::question(this, tr("Follow the probes"),
        tr("Move each spike group's files into the probe directory the session file names for it?\n\n%1")
            .arg(preview.section(QLatin1Char('\n'), -1)),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes) return;
    run(QStringLiteral("sync"));
}
