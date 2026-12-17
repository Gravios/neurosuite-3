/***************************************************************************
 * pipelinerun.h
 *
 * The run of a pipeline file, as the Pipeline tab drives and follows it:
 * where it is (`ndm status --json`, asked again when the run's files
 * change), what that allows (locked while it runs, partly run after), and
 * starting and stopping `ndm_start` with its log.  No widgets: the page
 * shows what this says.
 *
 *   Idle ── start() ──> Running ──┬─> Paused   (a gate; exit 12)
 *                                 ├─> Failed
 *                                 ├─> Stopped  (stop(), or a signal)
 *                                 └─> Finished
 *
 * A run is a process of its own (it goes on when ndmanager closes), so the
 * state is read from the run's files, not kept here: a run started in a
 * terminal, or by another ndmanager, is followed and stopped the same way.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

class QProcess;
class QFileSystemWatcher;
class QTimer;

/** What `ndm status --json` said of the session, last time it was asked. */
struct PipelineRunStatus {
    bool        known = false;   ///< it answered
    QString     stage;           ///< running, paused, released, failed, stopped, "not started", finished ...
    int         done = 0;        ///< steps done
    qint64      lockPid = 0;     ///< the ndm_start holding the run lock on this machine (0: none alive here)
    QJsonObject session;         ///< the whole answer (steps, texts), for the display
};

class PipelineRun : public QObject
{
    Q_OBJECT
public:
    enum State { Idle, Running, Paused, Failed, Stopped, Finished };

    explicit PipelineRun(QObject* parent = nullptr);
    ~PipelineRun() override;

    /** The pipeline file whose run this is (<session>.ndm.<name>.pipeline). */
    void setFile(const QString& pipelineFile);
    QString file() const { return pipelineFile; }

    // ── where it is ──
    /** Ask `ndm status` (wait: until it has answered); statusChanged() follows. */
    void refresh(bool wait = false);
    const PipelineRunStatus& status() const { return current; }
    State state() const;

    // ── what that allows ──
    /** A run started by this object is still going - of whatever pipeline
     *  file it was started on (startedOn()). */
    bool mine() const;
    /** The pipeline file the run started here is of ("" when none is going). */
    QString startedOn() const { return mine() ? startedFile : QString(); }
    /** The run started here is of the session of the file now set: the
     *  session is what a run holds, whichever of its pipelines it runs. */
    bool mineHere() const;
    /** A run not started by this object is going on this machine. */
    bool other() const;
    /** A run is going (and not paused at a gate): the pipeline must not be edited. */
    bool locked() const;
    /** Steps have run and none is running. */
    bool partlyRun() const;

    // ── starting and stopping ──
    /** Where ndm_start is run from, and on what; false with the reason when the file cannot be run. */
    bool place(QString* dir, QString* stem, QString* name, QString* error) const;
    /** <session>.ndm.<name>.log beside the pipeline file ("" when the file cannot be run). */
    QString logFile() const;
    /** Start ndm_start on the session, detached, its output added to the log.
     *  @p rerunSteps (keys such as n9@r1, or node ids, comma-separated): those
     *  steps are run again although they are done (NDM_RERUN_STEPS). */
    bool start(QString* error, const QString& rerunSteps = QString());
    /** End the run: this object's, or the one that holds the lock on this machine. */
    void stop();
    /** True once after the run started here has ended; its exit status from the log (-1: not found). */
    bool takeEnded(int* exitCode);

    // ── the log ──
    struct LogChunk {
        bool    restarted = false;     ///< another log, or the log was made anew: what was shown is void
        bool    skippedStart = false;  ///< a long log: its earlier part was left out
        bool    hasText = false;
        QString text;                  ///< whole lines added since the last call
    };
    LogChunk readLog();
    /** The progress line the running step is at ("<name> [FILTER] 45%"), or
     *  "".  The log keeps only the last of each stretch of them. */
    QString progressLine() const;

signals:
    /** status() is new. */
    void statusChanged();

private:
    void take(const QByteArray& json);
    void watchFiles(const QString& directory, const QString& stem);

    QString            pipelineFile;
    PipelineRunStatus  current;
    QProcess*          statusProc = nullptr;
    QFileSystemWatcher* runWatcher = nullptr;
    QTimer*            runRefreshTimer = nullptr;
    qint64             runPid = 0;
    QString            startedFile;    ///< the pipeline file start() was called on
    bool               wasGoing = false;
    QString            shownLog;       ///< the log readLog() is in
    qint64             logOffset = 0;  ///< how much of it was read
};
