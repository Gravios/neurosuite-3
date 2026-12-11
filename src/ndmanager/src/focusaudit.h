/*
 * focusaudit.h — ndmanager --focus-audit: what the Tab key does on every page
 *
 * copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
 */
#ifndef FOCUSAUDIT_H
#define FOCUSAUDIT_H

class QWidget;
class QTextStream;
class QString;

/** Walks every page of the main window @p top (stacked pages, and the tabs
 *  inside them), prints the Tab order of each -- one line per stop -- and
 *  the problems found, each on a line starting with "!":
 *
 *    ORDER    a stop above, or left in the same row of, the stop before it
 *    TRAP     Tab does not leave the widget (a text box that takes Tab as a
 *             character, a table that moves from cell to cell)
 *    NOFOCUS  a button or an input the keyboard cannot reach
 *    BACK     Shift+Tab does not go back through the same stops
 *    SKIPPED  a stop in the focus chain that Tab never reaches
 *    MNEMONIC an Alt+letter shortcut used twice on a page, or on a label
 *             with no field to send the focus to
 *
 *  Returns the number of problems. */
int runFocusAudit(QWidget* top, QTextStream& out);

/** The same for a dialog: shown, walked from the widget that has the focus
 *  when it opens (a problem when none has), and the button Enter presses. */
int runFocusAuditDialog(QWidget* dialog, const QString& title, QTextStream& out);

#endif
