/***************************************************************************
 * pipelineconsole.cpp
 *
 * See pipelineconsole.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelineconsole.h"
#include "pipelinetheme.h"

#include <QDir>
#include <QFontDatabase>
#include <QLabel>
#include <QPlainTextEdit>
#include <QVBoxLayout>

using namespace pipelinetheme;

PipelineConsole::PipelineConsole(QWidget* parent) : QWidget(parent)
{
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(0);
    title = new QLabel;
    title->setObjectName(QStringLiteral("pipelineConsoleTitle"));
    setSheet(title, "background:@bar;color:@text-caption;font-size:9px;letter-spacing:1px;"
                    "padding:3px 10px;border-top:1px solid @line;");
    view = new QPlainTextEdit;
    view->setObjectName(QStringLiteral("pipelineConsole"));
    view->setReadOnly(true);
    view->setTabChangesFocus(true);
    view->setMaximumBlockCount(20000);
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setSheet(view, "QPlainTextEdit{background:#080c12;color:#9fb3cc;border:none;font-size:11px;}");
    // the progress line a step is at: one line that is replaced, not a line per 5 %
    progress = new QLabel;
    progress->setObjectName(QStringLiteral("pipelineConsoleProgress"));
    progress->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    progress->setTextFormat(Qt::PlainText);
    setSheet(progress, "background:#080c12;color:@accent-light;font-size:11px;padding:2px 4px;");
    progress->setVisible(false);
    box->addWidget(title);
    box->addWidget(view, 1);
    box->addWidget(progress);
}

void PipelineConsole::setProgress(const QString& line)
{
    if (line == progress->text() && progress->isVisible() == !line.isEmpty()) return;
    progress->setText(line);
    progress->setVisible(!line.isEmpty());
}

QString PipelineConsole::progressText() const
{
    return progress->text();
}

void PipelineConsole::append(const PipelineRun::LogChunk& chunk, const QString& logFile)
{
    if (chunk.restarted) {
        view->clear();
        title->setText(logFile.isEmpty() ? tr("CONSOLE")
                                         : tr("CONSOLE  ·  %1").arg(QDir::toNativeSeparators(logFile)));
    }
    if (chunk.skippedStart) view->appendPlainText(tr("[... the log's earlier part is in the file ...]"));
    if (chunk.hasText) view->appendPlainText(chunk.text);
}

QString PipelineConsole::text() const
{
    return view->toPlainText();
}
