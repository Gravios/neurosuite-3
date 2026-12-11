/***************************************************************************
 * pipelinecommands.h
 *
 * The Pipeline tab without a window: `ndmanager --pipeline-links FILE
 * [command ...]` runs each command on a page that holds FILE, as the tab
 * would do it for a person, and prints what the tab would show.  The tests
 * of the tab are written in these commands.
 *
 * The commands are one table (name, how it is written, what it does, the
 * function that runs it); the usage text and `ndmanager --pipeline-commands`
 * are printed from it.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <QStringList>

class PipelineDesignerPage;
class QTextStream;

/** Run @p commands, in order, on @p page; then print where each linked
 *  parameter stands.  Returns the exit status (0, or 1 at the first command
 *  that is wrong or fails; a command the run's state refuses is printed as
 *  "refused: ..." and is not a failure). */
int runPipelineCommands(PipelineDesignerPage& page, const QStringList& commands, QTextStream& out);

/** One line per command: how it is written, then what it does. */
QStringList pipelineCommandLines();
