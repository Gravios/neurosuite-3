/***************************************************************************
 *   Copyright (C) 2004 by Lynn Hazan                                      *
 *   lynn.hazan@myrealbox.com                                              *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/


#include "config-ndmanager.h"
// include files for QT
#include <QDir>
#include <QFileInfo>

#include <QString>

#include <QApplication>
#include <QTextStream>
#include <QLocale>
#include <QDebug>
//Application specific include files
#include "ndmanager.h"
#include "pipelinedesignerpage.h"
#include <QEventLoop>
#include <QTimer>
#include "focusaudit.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QTextEdit>
#include <QVBoxLayout>
#include "sdiffpatterns.h"
#include "probepage.h"
#include "addparameterdialog.h"
#include "parametercatalog.h"
#include "templatedialogs.h"
#include "queryinputdialog.h"
#include "queryoutputdialog.h"
#include <QImage>

#include <klustersshared/appicon.h>
#include <klustersshared/appsettings.h>
#include <klustersshared/theme.h>

QString version;

// Resolve a session directory to its parameter file.  A session directory holds
// its parameter file under the directory's own name (<dir>/<dir>.yaml), so build
// that name directly rather than globbing *.yaml: session directories routinely
// hold unrelated YAML (KlustaKwik priors, tuning files) and opening one of those
// as a parameter file fails with a parse error instead of doing nothing.
// Returns an empty string when the file is not there.
static QString sessionParameterFile(const QDir& dir)
{
    const QString stem = dir.dirName();
    const QStringList exts = { QStringLiteral(".yaml"), QStringLiteral(".yml") };
    for (const QString& ext : exts) {
        const QString candidate = dir.absoluteFilePath(stem + ext);
        if (QFileInfo::exists(candidate)) return candidate;
    }
    return QString();
}

int main(int argc, char **argv)
{
    // Settings in ~/.config/neurosuite-3/ndmanager.conf, session templates in
    // ~/.local/share/neurosuite-3/ndmanager/templates (moved from sourceforge/
    // on the first start; klustersshared/appsettings.h).
    neurosuite::initApplicationIdentity(QStringLiteral("ndmanager"));

    QApplication app(argc, argv);

    // Apply the suite-wide light/dark/system theme preference.
    neurosuite::initThemeFromSettings();

    // Window / taskbar / Dock icon, and the desktop file Wayland matches it by.
    neurosuite::installApplicationIcon(QStringLiteral("ndmanager"));

    // Pin the C locale for all numeric input and formatting.  ndmanager's
    // parameter pages (acquisition system, LFP, clusters, video, probe, ...)
    // edit sampling rates, gains, voltage ranges and offsets through
    // QIntValidator / QDoubleValidator line edits and spin boxes, which
    // otherwise inherit QLocale::system(); under a locale whose decimal
    // separator is not '.' (German uses ','), typing '.' in a double field is
    // rejected and '.' is read as a thousands separator in integer fields, so
    // the user cannot type the values the '.'-decimal, ungrouped Neurosuite
    // parameter files require.  Set after the QApplication is constructed so
    // platform locale initialisation does not overwrite it, and before any
    // page widget is created.  Mirrors the same pin in klusters and neuroscope.
    QLocale::setDefault(QLocale::c());

    QStringList args = QApplication::arguments();
    QStringList argsList;
    // --new: start with a new Untitled document (File > New in a window that
    // already holds a session starts another instance with it), instead of
    // opening <cwd>/<dir>.yaml.
    bool newDocument = false;
    bool focusAudit = false;
    bool pipelineOf = false;
    QStringList dataActions;
    bool dataManagementMode = false;
    // --model FILE: start a new document from FILE (File > Use Template); FILE
    // itself is never written.
    QString modelFile;
    for (int i = 1, n = args.size(); i < n; ++i) {
        const QString arg = args.at(i);
        if (arg == "-h" || arg == "--help" || arg == "-help") {
            qWarning() << "Usage: " << qPrintable(args.at(0))
                       << " [--new | --model file | file]"
                       << "\n\n"
                       << "Arguments:\n"
                       << "  file                    parameter file or session directory to open\n"
                       << "  --new                   start with a new, untitled parameter file\n"
                       << "  --model file            start a new parameter file from the template file\n"
                       << "  --pipeline-check in out [png]  read the pipeline file in, draw it (to png),\n"
                       << "                          write it to out\n"
                       << "                          and print each node's parameters\n"
                       << "                          (no window; the load warnings on stderr;\n"
                       << "                          exit 2 when ndm_pipeline.py check refuses out)\n"
                       << "  --pipeline-links file [edit ...]  print where each parameter that follows an\n"
                       << "                          earlier step stands (follows, differs, unclear, open),\n"
                       << "                          after the edits, made as the Pipeline tab makes them:\n"
                       << "                          set:<node>.<param>=<value>  connect:<node>><node>\n"
                       << "                          follow:<node>.<param>  save:<file>; through the\n"
                       << "                          inspector: type:<node>.<param>=<value>\n"
                       << "                          take:<node>.<param>  inspect:<node>  grab:<png>\n"
                       << "                          vertical:on|off (the Top-down switch)\n"
                       << "                          snap:on|off  move:<node>=<x>,<y> (Snap, and a drag)\n"
                       << "                          profile:<node>=<name> (the inspector's Profile)\n"
                       << "                          help:<node>.<param> (a field's hover help)\n"
                       << "                          run  run:nowait  stop  wait  console  marks (Run Pipeline)\n"
                       << "                          lock  answer:yes|no  plugin:<type>.<p>=<v>  pause:<ms>  model\n"
                       << "                          undo  redo  history  clear  add:<plugin type>\n"
                       << "                          flow:<n>.<rows|rounds|base|loop|looprounds|table>=<v>\n"
                       << "                             (editing a pipeline that runs or has run)\n"
                       << "  --data-management file [action ...]  the Data management page without a window:\n"
                       << "                          the session's directory structure, then each action\n"
                       << "                          (show, preview:<layout>, migrate:<layout>, preview-sync,\n"
                       << "                          sync) with ndm_databank's answer\n"
                       << "  --pipeline-of file      print the nodes of the graph the Pipeline tab shows for\n"
                       << "                          the session file (no window)\n"
                       << "                          (no window)\n"
                       << "  --sdiff-pattern file.probe [min max nearest]\n"
                       << "                          print each shank's difference pattern, with the probe\n"
                       << "                          file's default rule or the one given (µm; 0 = no limit);\n"
                       << "                          --sdiff-pattern list names the ready-made rules\n"
                       << "  --focus-audit [file]    print what the Tab key does on every page: the stops\n"
                       << "                          in order, and the problems found (no window; exit 2\n"
                       << "                          when there are problems)\n"
                       << "  --pipeline-status file [png]  where the run of the pipeline file is, as the\n"
                       << "                          Pipeline tab shows it: the stage line and each node's\n"
                       << "                          marks (no window; the drawing to png)\n"
                       << "  -h, --help              print this help\n";
            return 1;
        }
        if (arg == QLatin1String("--new")) {
            newDocument = true;
            continue;
        }
        if (arg == QLatin1String("--sdiff-pattern")) {
            // The difference patterns the pages make, without a window:
            //   --sdiff-pattern list                         the presets
            //   --sdiff-pattern FILE.probe [min max nearest [without]]
            // one line per shank, "<shank>\t<sites>\t<pattern or ->", with the
            // file's own rule or the one given (0 = no limit); `without` K leaves
            // out site K of every shank.  As scripts/ndm_sdiffpattern.py prints.
            QTextStream text(stdout);
            if (i + 1 >= n) {
                qWarning() << "ndmanager: --sdiff-pattern needs list or a .probe file";
                return 1;
            }
            if (args.at(i + 1) == QLatin1String("list")) {
                for (const sdiffpattern::Preset& p : sdiffpattern::presets())
                    text << p.id << "\t" << p.label << "\t" << sdiffpattern::describe(p.rule) << "\n";
                return 0;
            }
            QList<QList<QPointF>> shanks;
            sdiffpattern::Rule rule;
            QString error;
            if (!ProbePage::probeSites(args.at(i + 1), &shanks, &rule, &error)) {
                qWarning().noquote() << "ndmanager: " + args.at(i + 1) + ": " + error;
                return 1;
            }
            if (i + 4 < n) {
                rule.set = true;
                rule.minUm = qMax(0.0, args.at(i + 2).toDouble());
                rule.maxUm = qMax(0.0, args.at(i + 3).toDouble());
                rule.nearest = qMax(0, args.at(i + 4).toInt());
            }
            const int without = i + 5 < n ? args.at(i + 5).toInt() : -1;
            for (int s = 0; s < shanks.size(); ++s) {
                QList<QPointF> positions = shanks[s];
                if (without >= 0 && without < positions.size()) positions.removeAt(without);
                const QString pattern = sdiffpattern::generate(rule, positions);
                text << s << "\t" << positions.size() << "\t" << (pattern.isEmpty() ? QStringLiteral("-") : pattern) << "\n";
            }
            return 0;
        }
        if (arg == QLatin1String("--focus-audit")) {
            focusAudit = true;
            continue;
        }
        if (arg == QLatin1String("--pipeline-of")) {
            pipelineOf = true;
            continue;
        }
        if (arg == QLatin1String("--data-management")) {
            // --data-management FILE [action ...]: the Data management page's
            // actions on the session, without a window (the file is taken as
            // the session to open; the actions follow it)
            dataManagementMode = true;
            if (i + 1 >= n) {
                qWarning() << "ndmanager: --data-management needs a session file";
                return 1;
            }
            argsList.push_back(args.at(i + 1));
            for (int k = i + 2; k < n; ++k) dataActions << args.at(k);
            break;
        }
        if (arg == QLatin1String("--pipeline-status")) {
            // Headless check of the Pipeline tab's run display: load the
            // file, ask `ndm status`, print the stage line and the marks the
            // nodes get, draw them (to png).  Exit 1 when the load fails, 3
            // when no run state could be had (ndm_pipeline.py not on PATH).
            if (i + 1 >= n) {
                qWarning() << "ndmanager: --pipeline-status needs a pipeline file";
                return 1;
            }
            PipelineDesignerPage page;
            QString message;
            if (!page.loadPipelineFile(args.at(i + 1), &message)) {
                qWarning().noquote() << "ndmanager: " + message;
                return 1;
            }
            page.refreshRunStatus(true);
            if (page.runStageText().isEmpty()) return 3;
            QTextStream out(stdout);
            out << "Stage: " << page.runStageText() << "\n";
            for (const QString& mark : page.runMarks()) out << mark << "\n";
            if (i + 2 < n && args.at(i + 2).endsWith(QLatin1String(".png"), Qt::CaseInsensitive))
                page.renderCanvas(QSize(1600, 900)).save(args.at(i + 2));
            return 0;
        }
        if (arg == QLatin1String("--pipeline-links")) {
            // The parameters that follow an earlier step, without a window:
            // the file's state, after the edits given (each made as the tab
            // makes it, the nodes behind following).  "set: ..." lines name
            // what an edit set on other nodes; then one line per linked
            // parameter (PipelineDesignerPage::linkLines).
            if (i + 1 >= n) {
                qWarning() << "ndmanager: --pipeline-links needs a pipeline file";
                return 1;
            }
            PipelineDesignerPage page;
            QString message;
            if (!page.loadPipelineFile(args.at(i + 1), &message)) {
                qWarning().noquote() << "ndmanager: " + message;
                return 1;
            }
            QTextStream out(stdout);
            int asked = 0;
            // no window to ask in: the question about a pipeline that has run is
            // answered no unless answer:yes was given
            page.setEditQuestion([&asked]() { ++asked; return false; });
            page.refreshRunStatus(true);           // where the run is, before the first edit
            for (int k = i + 2; k < n; ++k) {
                const QString op = args.at(k);
                QString said;
                if (op.startsWith(QLatin1String("save:"))) {
                    if (!page.savePipelineFile(op.mid(5), &said)) {
                        if (said.contains(QLatin1String("is running"))) {   // a result, not an error of the call
                            out << "refused: save: " << said << "\n";
                            continue;
                        }
                        qWarning().noquote() << "ndmanager: " + said;
                        return 1;
                    }
                    continue;
                }
                if (op.startsWith(QLatin1String("grab:"))) {     // the tab as drawn now, as PNG
                    page.resize(1500, 900);
                    page.grab().save(op.mid(5));
                    continue;
                }
                if (op == QLatin1String("run") || op == QLatin1String("run:nowait") || op == QLatin1String("stop")
                    || op == QLatin1String("wait") || op == QLatin1String("console") || op == QLatin1String("marks")) {
                    // Run Pipeline without a window: run (start and wait for the end),
                    // run:nowait, stop, wait, console (what the console shows), marks
                    // (the nodes with a running step)
                    QEventLoop loop;
                    auto spin = [&loop](int ms) { QTimer::singleShot(ms, &loop, &QEventLoop::quit); loop.exec(); };
                    if (op.startsWith(QLatin1String("run"))) {
                        QString why;
                        if (!page.startRun(&why)) {
                            qWarning().noquote() << "ndmanager: " + why;
                            return 1;
                        }
                    }
                    if (op == QLatin1String("stop")) page.stopRun();
                    if (op == QLatin1String("run") || op == QLatin1String("wait") || op == QLatin1String("stop")) {
                        // the run of this window, or (stop) the one the lock names
                        for (int k2 = 0; k2 < 600 && (page.runGoing() || page.otherRunGoing()); ++k2) {
                            spin(200);
                            if (!page.runGoing() && k2 % 3 == 2) page.refreshRunStatus(true);
                        }
                        spin(1600);                        // the console's timer reads the last lines
                    }
                    if (op == QLatin1String("run:nowait")) spin(2500);
                    if (op == QLatin1String("console")) {
                        page.tailLog();
                        for (const QString& line : page.consoleText().split(QLatin1Char('\n')))
                            out << "console: " << line << "\n";
                    }
                    if (op == QLatin1String("marks")) {
                        page.refreshRunStatus(true);
                        out << "running: " << page.runningNodes().join(QLatin1Char(' ')) << "\n";
                    }
                    continue;
                }
                if (op == QLatin1String("undo") || op == QLatin1String("redo") || op == QLatin1String("history")) {
                    // a step of history taken back or made again (false: refused, or none left)
                    if (op != QLatin1String("history")) {
                        page.refreshRunStatus(true);
                        const bool done = op == QLatin1String("undo") ? page.undo() : page.redo();
                        out << op << ": " << (done ? "done" : "not done") << "\n";
                    }
                    out << "history: " << page.historyLine() << "\n";
                    continue;
                }
                if (op == QLatin1String("model")) {
                    // the model's record: edits of the plan and of the layout since the load,
                    // and edits of the plan that went around the guard (should be 0)
                    const PipelineGraph& g = page.model();
                    out << "model: plan=" << g.planEdits() << " layout=" << g.layoutEdits()
                        << " unannounced=" << g.unannounced()
                        << " saved=" << (!g.unsaved() ? "yes" : g.planUnsaved() ? "no" : "layout")
                        << " marks=" << page.markedNodes() << " run=" << page.runStateName() << "\n";
                    continue;
                }
                if (op.startsWith(QLatin1String("pause:"))) {     // let time pass (a run begun elsewhere)
                    QEventLoop loop;
                    QTimer::singleShot(op.mid(6).toInt(), &loop, &QEventLoop::quit);
                    loop.exec();
                    continue;
                }
                if (op.startsWith(QLatin1String("plugin:"))) {
                    // a value set on a plugin's page, carried onto the nodes of that plugin: <type>.<param>=<value>
                    const QString spec = op.mid(7);
                    const int dot = spec.indexOf(QLatin1Char('.')), eq = spec.indexOf(QLatin1Char('='));
                    page.refreshRunStatus(true);
                    const bool took = dot > 0 && eq > dot
                        && page.setProgramParameter(spec.left(dot), spec.mid(dot + 1, eq - dot - 1), spec.mid(eq + 1));
                    out << "plugin: " << (took ? "taken" : "not taken") << "\n";
                    continue;
                }
                if (op == QLatin1String("answer:yes") || op == QLatin1String("answer:no")) {
                    // the answer to "edit a pipeline that has run?", and how often it was asked
                    const bool yes = op.endsWith(QLatin1String("yes"));
                    page.setEditQuestion([yes, &asked]() { ++asked; return yes; });
                    continue;
                }
                if (op == QLatin1String("lock")) {
                    // whether the pipeline may be edited now, as the tab sees the run
                    page.refreshRunStatus(true);
                    out << "lock: " << (page.runLocked() ? "locked" : page.partlyRun() ? "asks" : "free")
                        << " asked=" << asked << "\n";
                    continue;
                }
                if (op == QLatin1String("snap:on") || op == QLatin1String("snap:off")) {
                    page.setSnapToGrid(op.endsWith(QLatin1String("on")));        // the toolbar's Snap
                    continue;
                }
                if (op.startsWith(QLatin1String("move:"))) {
                    // move:<node>=<x>,<y>: where a drag would leave the node
                    const QStringList at = op.mid(5).split(QLatin1Char('='));
                    const QStringList xy = at.value(1).split(QLatin1Char(','));
                    if (xy.size() != 2 || !page.moveNode(at.value(0), QPointF(xy[0].toDouble(), xy[1].toDouble()))) {
                        qWarning().noquote() << "ndmanager: " + op + ": move:<node>=<x>,<y>";
                        return 1;
                    }
                    continue;
                }
                if (op == QLatin1String("vertical:on") || op == QLatin1String("vertical:off")) {
                    // the toolbar's Top-down switch: the connectors, and the layout with them
                    page.setVerticalConnectors(op.endsWith(QLatin1String("on")), true);
                    continue;
                }
                if (!page.editLinked(op, &said)) {
                    // refused:<edit> goes on (an edit the run's state refuses is a result too)
                    if (said.contains(QLatin1String("cannot be edited")) || said.contains(QLatin1String("answered no"))) {
                        out << "refused: " << said << "\n";
                        continue;
                    }
                    qWarning().noquote() << "ndmanager: " + said;
                    return 1;
                }
                out << said;
            }
            for (const QString& line : page.linkLines()) out << line << "\n";
            return 0;
        }
        if (arg == QLatin1String("--pipeline-check")) {
            // Headless check of the Pipeline tab's file handling: load,
            // draw (rows, loop frames), save.  Exit 1 when the load fails.
            if (i + 2 >= n) {
                qWarning() << "ndmanager: --pipeline-check needs an input and an output file";
                return 1;
            }
            PipelineDesignerPage page;
            QString message;
            if (!page.loadPipelineFile(args.at(i + 1), &message)) {
                qWarning().noquote() << "ndmanager: " + message;
                return 1;
            }
            if (!message.isEmpty()) qWarning().noquote() << message;
            const QImage img = page.renderCanvas(QSize(1600, 900));
            if (img.isNull()) return 1;
            // the parameters each node offers, one line per node, on stdout
            {
                QTextStream params(stdout);
                for (const QString& line : page.nodeParameterLines()) params << line << "\n";
            }
            // an optional third file: the drawing, as PNG
            if (i + 3 < n && args.at(i + 3).endsWith(QLatin1String(".png"), Qt::CaseInsensitive))
                img.save(args.at(i + 3));
            if (!page.savePipelineFile(args.at(i + 2), &message)) {
                qWarning().noquote() << "ndmanager: " + message;
                return 1;
            }
            // what ndm_start would refuse in the saved file (ndm_pipeline.py check,
            // when it is on PATH), as the Pipeline tab's notice shows it on a save
            const QStringList problems = page.checkSavedFile(args.at(i + 2));
            for (const QString& p : problems)
                qWarning().noquote() << "ndmanager: ndm_start would refuse it: " + p;
            return problems.isEmpty() ? 0 : 2;
        }
        if (arg == QLatin1String("--model")) {
            if (i + 1 >= n) {
                qWarning() << "ndmanager: --model needs a file name";
                return 1;
            }
            modelFile = args.at(++i);
            continue;
        }
        argsList.push_back(arg);
    }


    ndManager* manager = new ndManager();
    manager->show();
    if (!modelFile.isEmpty()) {
        if (newDocument || !argsList.isEmpty())
            qWarning() << "ndmanager: --model given, ignoring the other arguments";
        manager->openModelFile(QFileInfo(modelFile).absoluteFilePath());
    } else if (newDocument) {
        if (!argsList.isEmpty())
            qWarning() << "ndmanager: --new given, ignoring" << argsList;
        manager->newDocumentFile();
    } else if(argsList.count()){
        QString file = argsList.at(0);
        QFileInfo fInfo(file);
        if (file.startsWith(QLatin1String("-")) ) {
            qWarning() << "it's not a filename :"<<file;
        } else {
            QString url = fInfo.isRelative()
                        ? QDir::currentPath() + QDir::separator() + file
                        : file;
            // Accept a session directory as well as a parameter file: resolve it
            // to <dir>/<dir>.yaml, the same rule used when no argument is given.
            if (QFileInfo(url).isDir()) {
                const QString resolved = sessionParameterFile(QDir(url));
                if (resolved.isEmpty()) {
                    qWarning() << "ndmanager:" << url
                               << "is a directory with no"
                               << (QDir(url).dirName() + QLatin1String(".yaml"))
                               << "- opening empty.";
                }
                url = resolved;   // empty => open empty, as with no argument
            }
            if (!url.isEmpty())
                manager->openDocumentFile(url);
        }
    } else {
        // No argument given: open the parameter file belonging to the current
        // directory, i.e. exactly <dir>/<dir>.yaml (or .yml).  Any other YAML in
        // the directory is not a parameter file and is never opened.
        const QString url = sessionParameterFile(QDir::current());
        if (!url.isEmpty()) {
            qInfo() << "ndmanager: no argument given, opening" << url;
            manager->openDocumentFile(url);
        } else {
            const QString expected = QDir::current().dirName() + QLatin1String(".yaml");
            qWarning() << "ndmanager: no argument given and no" << expected
                       << "in" << QDir::currentPath() << "- opening empty.";
            qWarning().noquote() << "  a session directory holds its parameter file as <dir>/<dir>.yaml;";
            qWarning().noquote() << "  pass a path explicitly to open anything else.";
        }
    }

    if (dataManagementMode) {
        // Headless: what the Data management page shows for the session, then
        // each action as its buttons run it (show, preview:<layout>,
        // migrate:<layout>, preview-sync, sync), with ndm_databank's answer.
        // Exits with the last action's status.
        QApplication::processEvents();
        auto* page = manager->findChild<DataManagementPage*>();
        if (!page) return 1;
        QTextStream out(stdout);
        int status = page->run(QStringLiteral("show"));
        out << "layout: " << (page->layout().isEmpty() ? QStringLiteral("?") : page->layout()) << "\n" << page->report() << "\n";
        for (const QString& action : std::as_const(dataActions)) {
            status = page->run(action);
            out << "== " << action << " (" << status << ")\n" << page->report() << "\n";
            out << "layout: " << (page->layout().isEmpty() ? QStringLiteral("?") : page->layout()) << "\n";
        }
        return status == 0 ? 0 : 2;
    }
    if (pipelineOf) {
        // Headless: the graph the Pipeline tab shows for the session file
        // opened (its default pipeline file, or what it starts with), one
        // line per node with its parameters.
        QApplication::processEvents();
        auto* designer = manager->findChild<PipelineDesignerPage*>();
        if (!designer) return 1;
        QTextStream out(stdout);
        for (const QString& line : designer->nodeParameterLines()) out << line << "\n";
        return 0;
    }
    if (focusAudit) {
        // Headless: the window as it stands with the file open, page by page.
        manager->resize(1500, 950);
        manager->activateWindow();
        QApplication::processEvents();
        QTextStream audit(stdout);
        // a node in the inspector, so the Pipeline page is audited with its fields
        if (auto* designer = manager->findChild<PipelineDesignerPage*>())
            designer->inspectNodeAt(1);
        int problems = runFocusAudit(manager, audit);
        // the dialogs, each with something in it
        {
            AddParameterDialog d(QStringLiteral("ndm_hipass"), ParameterCatalog::forProgram(QStringLiteral("ndm_hipass")), manager);
            problems += runFocusAuditDialog(&d, QStringLiteral("dialog > Add parameter"), audit);
        }
        {
            ExportTemplateDialog d({ QStringLiteral("Acquisition System"), QStringLiteral("Spike Groups") },
                                   QStringLiteral("rat01"), manager);
            problems += runFocusAuditDialog(&d, QStringLiteral("dialog > Save as project template"), audit);
        }
        {
            ApplyTemplateDialog d(64, manager);
            problems += runFocusAuditDialog(&d, QStringLiteral("dialog > Apply project template"), audit);
        }
        {
            QueryInputDialog d(manager, QStringLiteral("Query"), QDir::tempPath());
            problems += runFocusAuditDialog(&d, QStringLiteral("dialog > Query"), audit);
        }
        {
            QueryOutputDialog d(QStringLiteral("<p>result</p>"), QStringLiteral("result"), manager);
            problems += runFocusAuditDialog(&d, QStringLiteral("dialog > Query result"), audit);
        }
        audit << "== in all: " << problems << " problem(s)\n";
        // The check of the check (NDM_FOCUS_AUDIT_SELFTEST): three dialogs made
        // wrong on purpose -- a stop above the one before it, a text box that
        // keeps Tab, a button row Tab goes round in -- must each be reported.
        if (qEnvironmentVariableIsSet("NDM_FOCUS_AUDIT_SELFTEST")) {
            int found = 0;
            {
                QDialog d(manager);
                auto* l = new QVBoxLayout(&d);
                auto* lower = new QLineEdit(&d);
                auto* upper = new QLineEdit(&d);
                l->addWidget(upper);
                l->addWidget(lower);            // created first, shown second
                lower->setFocus();
                found += runFocusAuditDialog(&d, QStringLiteral("selftest > order"), audit) > 0;
            }
            {
                QDialog d(manager);
                auto* l = new QVBoxLayout(&d);
                auto* text = new QTextEdit(&d);
                l->addWidget(text);
                l->addWidget(new QLineEdit(&d));
                text->setFocus();
                found += runFocusAuditDialog(&d, QStringLiteral("selftest > trap"), audit) > 0;
            }
            {
                QDialog d(manager);
                auto* l = new QVBoxLayout(&d);
                auto* edit = new QLineEdit(&d);
                l->addWidget(edit);
                auto* box = new QDialogButtonBox(QDialogButtonBox::Cancel, &d);
                box->addButton(QStringLiteral("Add"), QDialogButtonBox::AcceptRole);
                box->addButton(QStringLiteral("Other"), QDialogButtonBox::ActionRole);
                l->addWidget(box);
                edit->setFocus();
                // Qt 6.4 goes round Add and Other only; a Qt that does not is not a failure of the audit
                const int loops = runFocusAuditDialog(&d, QStringLiteral("selftest > button row"), audit);
                audit << "== selftest: the button row " << (loops > 0 ? "loops" : "does not loop") << " with this Qt\n";
            }
            audit << "== selftest: " << found << " of 2 planted problems found\n";
            return found == 2 ? (problems ? 2 : 0) : 3;
        }
        audit.flush();
        return problems ? 2 : 0;
    }
    const int ret = app.exec();
    delete manager;
    return ret;
}
