/***************************************************************************
 * pipelinecommands.cpp
 *
 * See pipelinecommands.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelinecommands.h"
#include "pipelinedesignerpage.h"
#include "pipelinetheme.h"

#include <QDebug>
#include <QEventLoop>
#include <QPointF>
#include <QTextStream>
#include <QTimer>

#include <functional>

namespace {

struct Context {
    PipelineDesignerPage& page;
    QTextStream&          out;
    int                   asked = 0;      ///< how often "edit a pipeline that has run?" was asked
};

const int kGoOn = -1;                     ///< a command's result: the next one (else: the exit status)

void spin(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

int fail(const QString& why)
{
    qWarning().noquote() << "ndmanager: " + why;
    return 1;
}

void waitForRun(Context& c)
{
    // the run of this page, or (after stop) the one the lock names
    for (int k = 0; k < 600 && (c.page.runGoing() || c.page.otherRunGoing()); ++k) {
        spin(200);
        if (!c.page.runGoing() && k % 3 == 2) c.page.refreshRunStatus(true);
    }
    spin(1600);                            // the console's timer reads the last lines
}

// An edit made as the tab makes it (PipelineDesignerPage::editLinked): what it
// set on other nodes, the notice it raised, the rows it shows.
int edit(Context& c, const QString& command, const QString&)
{
    QString said;
    if (!c.page.editLinked(command, &said)) {
        // an edit the run's state refuses is a result too
        if (said.contains(QLatin1String("cannot be edited")) || said.contains(QLatin1String("answered no"))) {
            c.out << "refused: " << said << "\n";
            return kGoOn;
        }
        return fail(said);
    }
    c.out << said;
    return kGoOn;
}

struct Command {
    const char* name;      ///< "run", or with an argument "save:" (the command starts with it)
    const char* form;      ///< how it is written
    const char* about;     ///< what it does
    std::function<int(Context&, const QString& command, const QString& argument)> run;
};

const QVector<Command>& commands()
{
    static const QVector<Command> table = {
        // ── edits of the plan, as the tab makes them ──
        { "set:", "set:<node>.<param>=<value>", "set a parameter; the nodes behind that followed it follow", edit },
        { "connect:", "connect:<node>><node>", "draw an edge; the node behind takes what now comes before it", edit },
        { "follow:", "follow:<node>.<param>", "take the value the step before gives", edit },
        { "type:", "type:<node>.<param>=<value>", "type a value into the inspector's field and enter it", edit },
        { "take:", "take:<node>.<param>", "click the arrow of a linked field", edit },
        { "profile:", "profile:<node>=<name>", "choose a profile in the inspector", edit },
        { "flow:", "flow:<node>.<rows|rounds|base|loop|looprounds|table>=<value>",
          "fill in a run-flow or loop field and enter it (\\n: a line break)", edit },
        { "add:", "add:<plugin type>", "activate an entry of the palette: a node is added", edit },
        { "clear", "clear", "the Clear button", edit },
        { "plugin:", "plugin:<type>.<param>=<value>", "a value set on the plugin's own page, carried onto its nodes",
          [](Context& c, const QString&, const QString& spec) {
              const int dot = spec.indexOf(QLatin1Char('.')), eq = spec.indexOf(QLatin1Char('='));
              c.page.refreshRunStatus(true);
              const bool took = dot > 0 && eq > dot
                  && c.page.setProgramParameter(spec.left(dot), spec.mid(dot + 1, eq - dot - 1), spec.mid(eq + 1));
              c.out << "plugin: " << (took ? "taken" : "not taken") << "\n";
              return kGoOn;
          } },
        { "apply", "apply", "To Plugins list: the values edited here are put onto the plugins' pages",
          [](Context& c, const QString&, const QString&) {
              QMetaObject::invokeMethod(&c.page, "onApply", Qt::DirectConnection);
              return kGoOn;
          } },
        { "pending", "pending", "print the values To Plugins list would put onto the plugins' pages",
          [](Context& c, const QString&, const QString&) {
              const PipelineParamEdits edits = c.page.editedParameterValues();
              QStringList lines;
              for (auto it = edits.begin(); it != edits.end(); ++it)
                  for (const auto& pv : it.value())
                      lines << QStringLiteral("%1.%2=%3").arg(it.key(), pv.first, pv.second);
              lines.sort();
              c.out << "pending: " << lines.join(QLatin1Char(' ')) << "\n";
              return kGoOn;
          } },
        { "unguarded:", "unguarded:<node>.<param>=<value>",
          "for the model's test: a value written without asking the guard", edit },
        // ── the layout ──
        { "move:", "move:<node>=<x>,<y>", "leave a node where a drag would",
          [](Context& c, const QString& command, const QString& spec) {
              const QStringList at = spec.split(QLatin1Char('='));
              const QStringList xy = at.value(1).split(QLatin1Char(','));
              if (xy.size() != 2 || !c.page.moveNode(at.value(0), QPointF(xy[0].toDouble(), xy[1].toDouble())))
                  return fail(command + QStringLiteral(": move:<node>=<x>,<y>"));
              return kGoOn;
          } },
        { "vertical:", "vertical:on|off", "the Top-down switch: the connectors, and the layout with them",
          [](Context& c, const QString& command, const QString& arg) {
              if (arg != QLatin1String("on") && arg != QLatin1String("off")) return fail(command + QStringLiteral(": vertical:on|off"));
              c.page.setVerticalConnectors(arg == QLatin1String("on"), true);
              return kGoOn;
          } },
        { "snap:", "snap:on|off", "the Snap switch",
          [](Context& c, const QString& command, const QString& arg) {
              if (arg != QLatin1String("on") && arg != QLatin1String("off")) return fail(command + QStringLiteral(": snap:on|off"));
              c.page.setSnapToGrid(arg == QLatin1String("on"));
              return kGoOn;
          } },
        // ── history ──
        { "undo", "undo", "take the last edit back (prints done / not done, then the history line)",
          [](Context& c, const QString&, const QString&) {
              c.page.refreshRunStatus(true);
              c.out << "undo: " << (c.page.undo() ? "done" : "not done") << "\n";
              c.out << "history: " << c.page.historyLine() << "\n";
              return kGoOn;
          } },
        { "redo", "redo", "make it again",
          [](Context& c, const QString&, const QString&) {
              c.page.refreshRunStatus(true);
              c.out << "redo: " << (c.page.redo() ? "done" : "not done") << "\n";
              c.out << "history: " << c.page.historyLine() << "\n";
              return kGoOn;
          } },
        { "history", "history", "print \"<steps taken>/<steps> undo='..' redo='..'\"",
          [](Context& c, const QString&, const QString&) {
              c.out << "history: " << c.page.historyLine() << "\n";
              return kGoOn;
          } },
        // ── the run ──
        { "run:nowait", "run:nowait", "Run Pipeline, and go on while it runs",
          [](Context& c, const QString&, const QString&) {
              QString why;
              if (!c.page.startRun(&why)) return fail(why);
              spin(2500);
              return kGoOn;
          } },
        { "run", "run", "Run Pipeline, and wait for its end",
          [](Context& c, const QString&, const QString&) {
              QString why;
              if (!c.page.startRun(&why)) return fail(why);
              waitForRun(c);
              return kGoOn;
          } },
        { "press-run:", "press-run:save|saved|cancel", "press Run Pipeline, with that answer to \"changes that are not saved\"; wait for the end",
          [](Context& c, const QString& command, const QString& arg) {
              using Answer = PipelineDesignerPage::UnsavedRun;
              if (arg != QLatin1String("save") && arg != QLatin1String("saved") && arg != QLatin1String("cancel"))
                  return fail(command + QStringLiteral(": press-run:save|saved|cancel"));
              int asked = 0;
              c.page.setUnsavedRunQuestion([&asked, &arg](bool) {
                  ++asked;
                  return arg == QLatin1String("save") ? Answer::Save : arg == QLatin1String("saved") ? Answer::SavedFile : Answer::Cancel;
              });
              // (the window's Save, which this page only asks for)
              const QMetaObject::Connection save = QObject::connect(&c.page, &PipelineDesignerPage::savePipelineRequested,
                  &c.page, [&c]() { QString said; c.page.savePipelineFile(c.page.pipelineFile(), &said); });
              QString why;
              const bool started = c.page.runPipeline(&why);
              QObject::disconnect(save);
              c.page.setUnsavedRunQuestion({});
              c.out << "press-run: " << (started ? "started" : "not started") << " asked=" << asked
                    << (why.isEmpty() ? QString() : QStringLiteral(" said=") + why) << "\n";
              if (started) waitForRun(c);
              return kGoOn;
          } },
        { "stop", "stop", "Stop the run (this page's, or the one that holds the lock here), and wait for its end",
          [](Context& c, const QString&, const QString&) {
              c.page.stopRun();
              waitForRun(c);
              return kGoOn;
          } },
        { "wait", "wait", "wait for the run to end",
          [](Context& c, const QString&, const QString&) { waitForRun(c); return kGoOn; } },
        { "pause:", "pause:<ms>", "let time pass (a run begun elsewhere)",
          [](Context&, const QString&, const QString& ms) { spin(ms.toInt()); return kGoOn; } },
        { "console", "console", "print what the console shows",
          [](Context& c, const QString&, const QString&) {
              c.page.tailLog();
              for (const QString& line : c.page.consoleText().split(QLatin1Char('\n')))
                  c.out << "console: " << line << "\n";
              return kGoOn;
          } },
        { "progress", "progress", "print the progress line under the console's text",
          [](Context& c, const QString&, const QString&) {
              c.page.tailLog();
              c.out << "progress: " << c.page.consoleProgress() << "\n";
              return kGoOn;
          } },
        { "marks", "marks", "print the nodes with a running step",
          [](Context& c, const QString&, const QString&) {
              c.page.refreshRunStatus(true);
              c.out << "running: " << c.page.runningNodes().join(QLatin1Char(' ')) << "\n";
              return kGoOn;
          } },
        // ── the edit guard ──
        { "lock", "lock", "print whether the pipeline may be edited: locked, asks, free; and how often it was asked",
          [](Context& c, const QString&, const QString&) {
              c.page.refreshRunStatus(true);
              c.out << "lock: " << (c.page.runLocked() ? "locked" : c.page.partlyRun() ? "asks" : "free")
                    << " asked=" << c.asked << "\n";
              return kGoOn;
          } },
        { "answer:", "answer:yes|no", "the answer to \"edit a pipeline that has run?\" from here on (no, to begin with)",
          [](Context& c, const QString& command, const QString& arg) {
              if (arg != QLatin1String("yes") && arg != QLatin1String("no")) return fail(command + QStringLiteral(": answer:yes|no"));
              const bool yes = arg == QLatin1String("yes");
              Context* ctx = &c;
              c.page.setEditQuestion([yes, ctx]() { ++ctx->asked; return yes; });
              return kGoOn;
          } },
        // ── what the tab shows ──
        { "inspect:", "inspect:<node>", "print the node's profile and its linked rows as the inspector shows them", edit },
        { "help:", "help:<node>.<param>", "print the hover help of a field", edit },
        { "round:", "round:<loop>=<round|all>", "click a round badge of a loop: the inspector shows (and edits) that round", edit },
        { "field:", "field:<node>.<param>", "print what a field of the inspector shows, and for which round", edit },
        { "choices:", "choices:<node>.<param>", "print what the list of a field offers (asked: from its command)", edit },
        { "pick:", "pick:<node>.<param>=<value>", "choose an entry of a field's list", edit },
        { "model", "model", "print the model's record: edits of the plan and the layout, saved or not, the run's state",
          [](Context& c, const QString&, const QString&) {
              const PipelineGraph& g = c.page.model();
              c.out << "model: plan=" << g.planEdits() << " layout=" << g.layoutEdits()
                    << " unannounced=" << g.unannounced()
                    << " saved=" << (!g.unsaved() ? "yes" : g.planUnsaved() ? "no" : "layout")
                    << " marks=" << c.page.markedNodes() << " run=" << c.page.runStateName() << "\n";
              return kGoOn;
          } },
        { "sheets", "sheets", "print every styled widget with its style sheet of the dark design",
          [](Context& c, const QString&, const QString&) {
              for (const QString& line : c.page.styleLines()) c.out << "sheet: " << line << "\n";
              return kGoOn;
          } },
        { "colours", "colours", "print the colours the style sheets name: @name, #rrggbb in the dark design, its use",
          [](Context& c, const QString&, const QString&) {
              for (const pipelinetheme::PaletteColour& colour : pipelinetheme::paletteColours())
                  c.out << "colour: @" << colour.name << " " << colour.dark << " " << colour.use << "\n";
              return kGoOn;
          } },
        { "grab:", "grab:<png>", "draw the tab as it is now",
          [](Context& c, const QString&, const QString& file) {
              c.page.resize(1500, 900);
              c.page.grab().save(file);
              return kGoOn;
          } },
        // ── the file ──
        { "load:", "load:<file>", "load another pipeline file into the tab (File > Load Pipeline)",
          [](Context& c, const QString&, const QString& file) {
              QString said;
              if (!c.page.loadPipelineFile(file, &said)) return fail(said);
              c.page.refreshRunStatus(true);
              return kGoOn;
          } },
        { "presets", "presets", "print the Preset combo's entries",
          [](Context& c, const QString&, const QString&) {
              for (const QString& name : c.page.presetNames()) c.out << "preset: " << name << "\n";
              return kGoOn;
          } },
        { "preset:", "preset:<name>", "choose a preset (a shipped pipeline also by its file's name)",
          [](Context& c, const QString&, const QString& name) {
              if (!c.page.choosePreset(name)) return fail(QStringLiteral("no preset '%1'").arg(name));
              return kGoOn;
          } },
        { "save:", "save:<file>", "write the graph to a pipeline file",
          [](Context& c, const QString&, const QString& file) {
              QString said;
              if (!c.page.savePipelineFile(file, &said)) {
                  if (said.contains(QLatin1String("is running"))) {   // a result, not an error of the call
                      c.out << "refused: save: " << said << "\n";
                      return kGoOn;
                  }
                  return fail(said);
              }
              return kGoOn;
          } },
    };
    return table;
}

const Command* commandFor(const QString& text)
{
    // a name that ends in ':' takes an argument; the others are the whole word
    for (const Command& cmd : commands()) {
        const QLatin1String name(cmd.name);
        if (name.endsWith(QLatin1Char(':')) ? text.startsWith(name) : text == name) return &cmd;
    }
    return nullptr;
}

} // namespace

int runPipelineCommands(PipelineDesignerPage& page, const QStringList& list, QTextStream& out)
{
    Context c{ page, out };
    // no window to ask in: the question about a pipeline that has run is
    // answered no unless answer:yes was given
    Context* ctx = &c;
    page.setEditQuestion([ctx]() { ++ctx->asked; return false; });
    page.refreshRunStatus(true);           // where the run is, before the first edit
    for (const QString& text : list) {
        const Command* cmd = commandFor(text);
        if (!cmd) return fail(QStringLiteral("%1: no such command (ndmanager --pipeline-commands lists them)").arg(text));
        const QLatin1String name(cmd->name);
        const int status = cmd->run(c, text, name.endsWith(QLatin1Char(':')) ? text.mid(name.size()) : QString());
        if (status != kGoOn) return status;
    }
    for (const QString& line : page.linkLines()) out << line << "\n";
    return 0;
}

QStringList pipelineCommandLines()
{
    QStringList lines;
    for (const Command& cmd : commands())
        lines << QStringLiteral("%1  %2").arg(QLatin1String(cmd.form), -34).arg(QLatin1String(cmd.about));
    return lines;
}
