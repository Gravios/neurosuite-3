/***************************************************************************
 * pipelinerun.cpp - see pipelinerun.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelinerun.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

#ifdef Q_OS_UNIX
#include <signal.h>
#endif

namespace {
QString findPipelineTool()
{
    // run with python3, so the file need not be executable (as ndm_start finds it)
    QString tool = QStandardPaths::findExecutable(QStringLiteral("ndm_pipeline.py"));
    for (const QString& dir : qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        if (!tool.isEmpty()) break;
        const QFileInfo fi(QDir(dir).filePath(QStringLiteral("ndm_pipeline.py")));
        if (fi.isFile()) tool = fi.absoluteFilePath();
    }
    return tool;
}
}  // namespace


PipelineRun::PipelineRun(QObject* parent) : QObject(parent) {}

PipelineRun::~PipelineRun()
{
    // A status question still running: its process is a child of this object,
    // and a child is destroyed after this destructor has run.  Killed there it
    // reports "finished" to the handlers below, which would then work on an
    // object that is gone (a crash on closing a session, or on quitting, while
    // `ndm status` runs).  So it is told to stop reporting, and stopped, here.
    if (statusProc) {
        statusProc->disconnect(this);
        statusProc->kill();
        statusProc->waitForFinished(1000);
        statusProc = nullptr;
    }
}

void PipelineRun::setFile(const QString& path)
{
    pipelineFile = path;
}

// ── Where the run is: `ndm status --json` ──────────────────────────────────────

void PipelineRun::refresh(bool wait)
{
    // <session>.ndm.<name>.pipeline, beside the parameter file or in the
    // session directory: `ndm status` finds the run from either
    static const QRegularExpression nameRe(QStringLiteral("^(.+)\\.ndm\\.([^.]+)\\.pipeline$"));
    const QFileInfo fi(pipelineFile);
    const QRegularExpressionMatch m = nameRe.match(fi.fileName());
    const QString tool = pipelineFile.isEmpty() || !m.hasMatch() ? QString() : findPipelineTool();
    if (tool.isEmpty()) { take(QByteArray()); return; }     // nothing to ask about
    if (statusProc) {                      // one question at a time; the newest wins
        statusProc->disconnect(this);
        statusProc->kill();
        statusProc->waitForFinished(1000);
        statusProc->deleteLater();
        statusProc = nullptr;
    }
    auto* proc = new QProcess(this);
    // asked from where ndm_start is typed, so "Go on" reads as it is typed
    // there: beside the parameter file, also for a pipeline file kept in the
    // session directory (rat01/rat01.ndm.default.pipeline)
    QDir home = fi.absoluteDir();
    if (home.dirName() == m.captured(1)) {
        QDir up = home;
        if (up.cdUp() && (up.exists(m.captured(1) + QStringLiteral(".yaml")) || up.exists(m.captured(1) + QStringLiteral(".yml"))))
            home = up;
    }
    proc->setWorkingDirectory(home.absolutePath());
    const QStringList args{ tool, QStringLiteral("status"), QStringLiteral("--json"),
                            QStringLiteral("--pipeline"), m.captured(2), m.captured(1) };
    if (wait) {
        proc->start(QStringLiteral("python3"), args);
        const bool ok = proc->waitForFinished(15000) && proc->exitStatus() == QProcess::NormalExit && proc->exitCode() == 0;
        take(ok ? proc->readAllStandardOutput() : QByteArray());
        proc->deleteLater();
        return;
    }
    statusProc = proc;
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc](int code, QProcess::ExitStatus how) {
        if (proc != statusProc) return;
        statusProc = nullptr;
        take(how == QProcess::NormalExit && code == 0 ? proc->readAllStandardOutput() : QByteArray());
        proc->deleteLater();
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
        if (proc != statusProc) return;
        statusProc = nullptr;
        take(QByteArray());
        proc->deleteLater();
    });
    proc->start(QStringLiteral("python3"), args);
}

void PipelineRun::take(const QByteArray& json)
{
    PipelineRunStatus now;
    const QJsonArray sessions = QJsonDocument::fromJson(json).array();
    if (!sessions.isEmpty()) {
        now.known   = true;
        now.session = sessions.first().toObject();
        const QJsonObject stage = now.session.value(QStringLiteral("stage")).toObject();
        now.stage = stage.value(QStringLiteral("state")).toString();
        now.done  = stage.value(QStringLiteral("done")).toInt();
        // the ndm_start that holds the run lock here: what stop() ends, when the run is not this object's
        const QJsonObject lock = now.session.value(QStringLiteral("lock")).toObject();
        if (lock.value(QStringLiteral("state")).toString() == QLatin1String("alive"))
            now.lockPid = lock.value(QStringLiteral("pid")).toString().toLongLong();
        watchFiles(now.session.value(QStringLiteral("directory")).toString(),
                   now.session.value(QStringLiteral("session")).toString() + QStringLiteral(".ndm.")
                   + now.session.value(QStringLiteral("pipeline")).toString());
    }
    current = now;
    emit statusChanged();
}

void PipelineRun::watchFiles(const QString& directory, const QString& stem)
{
    // Ask again when the run's files change: the state (a step began or
    // ended), the gates (arrived, released), or their directory (the files
    // appear with the first run).  Changes come in bursts: wait for a pause.
    if (!runWatcher) {
        runWatcher = new QFileSystemWatcher(this);
        runRefreshTimer = new QTimer(this);
        runRefreshTimer->setSingleShot(true);
        runRefreshTimer->setInterval(400);
        connect(runRefreshTimer, &QTimer::timeout, this, [this]() { refresh(); });
        // not restarted while it runs: a step that writes files without a
        // pause must not hold the display back until it is over
        auto soon = [this]() { if (!runRefreshTimer->isActive()) runRefreshTimer->start(); };
        connect(runWatcher, &QFileSystemWatcher::fileChanged, this, soon);
        connect(runWatcher, &QFileSystemWatcher::directoryChanged, this, soon);
    }
    QStringList want{ directory };
    for (const char* ext : { ".state", ".gates" }) {
        const QString f = QDir(directory).filePath(stem + QLatin1String(ext));
        if (QFileInfo::exists(f)) want << f;
    }
    const QStringList have = runWatcher->files() + runWatcher->directories();
    for (const QString& f : have) if (!want.contains(f)) runWatcher->removePath(f);
    for (const QString& f : want) if (!have.contains(f) && QFileInfo::exists(f)) runWatcher->addPath(f);
}

// ── What the state allows ──────────────────────────────────────────────────────

bool PipelineRun::mine() const
{
#ifdef Q_OS_UNIX
    return runPid > 0 && ::kill(pid_t(runPid), 0) == 0;
#else
    return false;
#endif
}

bool PipelineRun::mineHere() const
{
    if (!mine()) return false;
    // the same session: the same directory and the same name before ".ndm."
    static const QRegularExpression nameRe(QStringLiteral("^(.+)\\.ndm\\.[^.]+\\.pipeline$"));
    const QFileInfo a(startedFile), b(pipelineFile);
    const QRegularExpressionMatch ma = nameRe.match(a.fileName()), mb = nameRe.match(b.fileName());
    return ma.hasMatch() && mb.hasMatch() && ma.captured(1) == mb.captured(1)
        && a.absolutePath() == b.absolutePath();
}

bool PipelineRun::other() const
{
#ifdef Q_OS_UNIX
    return !mineHere() && current.lockPid > 0 && ::kill(pid_t(current.lockPid), 0) == 0;
#else
    return false;
#endif
}

bool PipelineRun::locked() const
{
    // a run started here, on this session, that is still going, or one that
    // `ndm status` reports (started in a terminal).  A run paused at a gate
    // has ended: not locked.  A run started here on another session (the
    // window went on to another file) does not lock this one.
    return mineHere() || current.stage == QLatin1String("running");
}

bool PipelineRun::partlyRun() const
{
    if (locked()) return false;
    const QString& st = current.stage;
    return current.done > 0 || st == QLatin1String("paused") || st == QLatin1String("released")
        || st == QLatin1String("failed") || st == QLatin1String("stopped") || st.startsWith(QLatin1String("finished"));
}

PipelineRun::State PipelineRun::state() const
{
    const QString& st = current.stage;
    if (locked()) return Running;
    if (st == QLatin1String("paused") || st == QLatin1String("released")) return Paused;
    if (st == QLatin1String("failed"))  return Failed;
    if (st == QLatin1String("stopped")) return Stopped;
    if (st.startsWith(QLatin1String("finished"))) return Finished;
    return Idle;
}

// ── Starting and stopping ──────────────────────────────────────────────────────

bool PipelineRun::place(QString* dir, QString* stem, QString* name, QString* error) const
{
    static const QRegularExpression nameRe(QStringLiteral("^(.+)\\.ndm\\.([^.]+)\\.pipeline$"));
    const QFileInfo fi(pipelineFile);
    const QRegularExpressionMatch m = nameRe.match(fi.fileName());
    if (pipelineFile.isEmpty() || !m.hasMatch()) {
        if (error) *error = pipelineFile.isEmpty()
            ? tr("The pipeline has no file yet: save it first (the session needs a file too).")
            : tr("%1 is not named <session>.ndm.<name>.pipeline, so ndm_start would not find it: save it "
                 "with Save.").arg(fi.fileName());
        return false;
    }
    if (stem) *stem = m.captured(1);
    if (name) *name = m.captured(2);
    // where the session's parameter file is: beside the pipeline file, or --
    // a pipeline file kept in the session directory -- one level up
    QDir here = fi.absoluteDir();
    auto has = [&m](const QDir& d) {
        return d.exists(m.captured(1) + QStringLiteral(".yaml")) || d.exists(m.captured(1) + QStringLiteral(".yml"));
    };
    QDir up = here;
    if (!has(here) && up.cdUp() && has(up)) here = up;
    if (!has(here)) {
        if (error) *error = tr("No %1.yaml beside %2: the session's parameter file must be saved there.")
                                .arg(m.captured(1), fi.fileName());
        return false;
    }
    if (dir) *dir = here.absolutePath();
    return true;
}

QString PipelineRun::logFile() const
{
    QString stem, name;
    if (!place(nullptr, &stem, &name, nullptr)) return QString();
    return QFileInfo(pipelineFile).absolutePath() + QLatin1Char('/') + stem + QStringLiteral(".ndm.") + name
           + QStringLiteral(".log");
}

bool PipelineRun::start(QString* error, const QString& rerunSteps)
{
    auto fail = [error](const QString& why) { if (error) *error = why; return false; };
#ifndef Q_OS_UNIX
    return fail(tr("Running the pipeline from ndmanager needs a Unix system; type ndm_start in a terminal."));
#else
    if (mine()) return fail(tr("The run started here is still going."));
    QString dir, stem, name, why;
    if (!place(&dir, &stem, &name, &why)) return fail(why);
    const QString tool = QStandardPaths::findExecutable(QStringLiteral("ndm_start"));
    if (tool.isEmpty()) return fail(tr("ndm_start was not found on PATH (it is installed with the ndmanager plugins)."));
    const QString log = logFile();

    // The run, with a line before and after it; the colour codes ndm_start
    // prints are taken out (the filter), so the log reads in any editor.  A
    // step's progress lines ("<name> [FILTER] 45%") are many - most of a log -
    // so the log keeps the last of each stretch, and the one being counted is
    // kept, alone, in <log>.progress for the console to show.  A stop (TERM to
    // this shell) is passed on to ndm_start, which ends its step and releases
    // the run lock; the shell waits for it and for the filter, then writes the
    // last line.
    static const char script[] = R"SH(shopt -s extglob
{
  printf '==== %s  ndm_start %s  (pipeline %s) ====\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$1" "$3"
  rm -f "$2.progress"          # a run killed outright (no trap) may have left one
  tmp=$(mktemp -d) && mkfifo "$tmp/out" || exit 1
  ( trap '' TERM INT HUP
    held= ; key=
    progress='^(.*[[:space:]]\[[^][]+\])[[:space:]]+[0-9]{1,3}%$'
    while IFS= read -r line || [ -n "$line" ]; do
      line=${line//$'\e'\[*([0-9;])m/}
      if [[ $line =~ $progress ]]; then
        if [ -n "$held" ] && [ "${BASH_REMATCH[1]}" != "$key" ]; then printf '%s\n' "$held"; fi
        held=$line; key=${BASH_REMATCH[1]}
        printf '%s\n' "$line" > "$2.progress"
      else
        if [ -n "$held" ]; then printf '%s\n' "$held"; held= ; key= ; : > "$2.progress"; fi
        printf '%s\n' "$line"
      fi
    done < "$tmp/out"
    [ -n "$held" ] && printf '%s\n' "$held"
    rm -f "$2.progress" ) &
  filter=$!
  "$4" "$1" > "$tmp/out" 2>&1 </dev/null &
  run=$!
  trap 'kill -TERM "$run" 2>/dev/null' TERM INT
  rc=0
  while kill -0 "$run" 2>/dev/null; do wait "$run"; rc=$?; done
  wait "$filter"
  rm -rf "$tmp"
  case $rc in 0) how=' (done)';; 12) how=' (paused at a gate, not a failure)';; 130|143) how=' (stopped)';; *) how=' (failed)';; esac
  printf '==== %s  ended: exit %s%s ====\n\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$rc" "$how"
} >> "$2" 2>&1
)SH";
    QProcess process;
    process.setProgram(QStringLiteral("bash"));
    process.setArguments({ QStringLiteral("-c"), QString::fromLatin1(script), QStringLiteral("ndmanager-run"),
                           stem, log, name, tool });
    process.setWorkingDirectory(dir);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (name == QLatin1String("default")) env.remove(QStringLiteral("NDM_PIPELINE"));
    else env.insert(QStringLiteral("NDM_PIPELINE"), name);
    // a step run again on purpose (the node's "Run this step again"); never inherited
    if (rerunSteps.isEmpty()) env.remove(QStringLiteral("NDM_RERUN_STEPS"));
    else env.insert(QStringLiteral("NDM_RERUN_STEPS"), rerunSteps);
    env.remove(QStringLiteral("NDM_RERUN"));
    process.setProcessEnvironment(env);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    qint64 pid = 0;
    if (!process.startDetached(&pid) || pid <= 0) return fail(tr("The run could not be started (bash)."));
    runPid = pid;
    startedFile = pipelineFile;
    wasGoing = true;
    return true;
#endif
}

void PipelineRun::stop()
{
#ifdef Q_OS_UNIX
    // to the shell around ndm_start, which passes it on (startRun's script);
    // a run that is not this window's: to its ndm_start, which ends its step
    // and releases the lock the same way
    if (mineHere()) ::kill(pid_t(runPid), SIGTERM);
    else if (other()) {
        ::kill(pid_t(current.lockPid), SIGTERM);
        QTimer::singleShot(1500, this, [this]() { refresh(); });
    }
#endif
}

bool PipelineRun::takeEnded(int* exitCode)
{
    if (!wasGoing || mine()) return false;
    wasGoing = false;
    runPid = 0;
    // how it ended: the last line the wrapper wrote to the log - of the file
    // it was started on, which need not be the one set now
    int code = -1;
    const QString now = pipelineFile;
    pipelineFile = startedFile;
    const QString log = logFile();
    pipelineFile = now;
    QFile f(log);
    if (f.open(QIODevice::ReadOnly)) {
        if (f.size() > 4000) f.seek(f.size() - 4000);
        static const QRegularExpression ended(QStringLiteral("ended: exit (\\d+)[^=\\n]* ===="));
        QRegularExpressionMatch last;
        auto it = ended.globalMatch(QString::fromUtf8(f.readAll()));
        while (it.hasNext()) last = it.next();
        if (last.hasMatch()) code = last.captured(1).toInt();
    }
    if (exitCode) *exitCode = code;
    return true;
}

// ── The log ────────────────────────────────────────────────────────────────────

QString PipelineRun::progressLine() const
{
    // the progress line the step is at now: the wrapper keeps it in <log>.progress
    const QString log = logFile();
    if (log.isEmpty()) return QString();
    QFile f(log + QStringLiteral(".progress"));
    if (!f.open(QIODevice::ReadOnly)) return QString();
    return QString::fromUtf8(f.readLine()).trimmed();
}

PipelineRun::LogChunk PipelineRun::readLog()
{
    LogChunk chunk;
    const QString log = logFile();
    if (log != shownLog) {
        // another pipeline file: its log, from near its end
        shownLog = log;
        logOffset = 0;
        chunk.restarted = true;
        const qint64 size = QFileInfo(log).size();
        if (!log.isEmpty() && size > 200000) {
            QFile f(log);
            if (f.open(QIODevice::ReadOnly) && f.seek(size - 200000)) {
                f.readLine();                               // to a line's start
                logOffset = f.pos();
                chunk.skippedStart = true;
            }
        }
    }
    if (log.isEmpty()) return chunk;
    QFile f(log);
    if (!f.open(QIODevice::ReadOnly)) return chunk;
    if (f.size() < logOffset) { chunk.restarted = true; logOffset = 0; }      // made anew
    if (f.size() == logOffset || !f.seek(logOffset)) return chunk;
    QByteArray bytes = f.readAll();
    // whole lines only while the run writes (a line, or a character, may be half there)
    const int lastBreak = bytes.lastIndexOf('\n');
    if (lastBreak < 0) return chunk;
    bytes.truncate(lastBreak + 1);
    logOffset += bytes.size();
    chunk.text = QString::fromUtf8(bytes);
    chunk.text.chop(1);
    chunk.hasText = true;
    return chunk;
}
