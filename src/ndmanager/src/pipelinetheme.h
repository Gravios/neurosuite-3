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
/** Style a widget with a sheet of the dark design, mapped to the theme in use. */
void setSheet(QWidget* w, const QString& dark);

}  // namespace pipelinetheme
