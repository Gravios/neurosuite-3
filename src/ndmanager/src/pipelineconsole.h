/***************************************************************************
 * pipelineconsole.h
 *
 * The console of the Pipeline tab: what a run prints, as its log file gains
 * it (PipelineRun::readLog), under a line that names the file.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <QString>
#include <QWidget>

#include "pipelinerun.h"

class QLabel;
class QPlainTextEdit;

class PipelineConsole : public QWidget
{
    Q_OBJECT
public:
    explicit PipelineConsole(QWidget* parent = nullptr);

    /** Show what the log gained; a restarted chunk (another log, or the log
     *  made anew) clears what was shown and names @p logFile in the title. */
    void append(const PipelineRun::LogChunk& chunk, const QString& logFile);
    /** The progress line the running step is at, under the text ("" hides it). */
    void setProgress(const QString& line);
    QString progressText() const;
    /** What is shown. */
    QString text() const;

private:
    QLabel*         title = nullptr;
    QPlainTextEdit* view = nullptr;
    QLabel*         progress = nullptr;
};
