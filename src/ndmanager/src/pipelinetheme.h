/***************************************************************************
 * pipelinetheme.h
 *
 * The colours of the Pipeline tab.  The tab was designed dark: every colour
 * in its code is the dark one, and under the light theme each is mapped to
 * its light counterpart by one rule (the lightness mirrored, the hue kept),
 * so the two looks cannot drift apart.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <QColor>
#include <QString>
#include <QVector>

class QWidget;

namespace pipelinetheme {

/** Whether the dark theme is on (Settings > Theme). */
bool pipelineDark();
/** A colour of the dark design, as the theme in use shows it. */
QColor tc(const QColor& dark);
/** The #rrggbb colours of a style sheet (or of rich text) of the dark design, mapped likewise. */
QString themedSheet(const QString& dark);
/** The property a widget keeps its dark sheet in (setSheet), so it can be restyled when the theme changes. */
extern const char* const kDarkSheet;
/** One colour of the dark design, by what it is for. */
struct PaletteColour {
    const char* name;      ///< as a style sheet names it: "@accent"
    const char* dark;      ///< #rrggbb in the dark design
    const char* use;       ///< what it is for
};
/** The colours the tab's style sheets name.  A colour is changed here, once. */
const QVector<PaletteColour>& paletteColours();
/** A style sheet with its named colours (@accent, @line ...) written out. */
QString withColours(const QString& sheet);

/** Style a widget with a sheet of the dark design - its colours named
 *  (@accent) or written out (#4a9eff) - mapped to the theme in use. */
void setSheet(QWidget* w, const QString& dark);

}  // namespace pipelinetheme
