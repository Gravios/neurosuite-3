/***************************************************************************
 * pipelinepalette.h
 *
 * The palette of the Pipeline tab: the plugins that can be placed, one
 * branch per purpose.  An entry is dragged onto the canvas (its type as the
 * drag's text), or activated - a double click, or Enter - which the page
 * answers by adding a node.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <QString>
#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;

class PipelinePalette : public QWidget
{
    Q_OBJECT
public:
    explicit PipelinePalette(QWidget* parent = nullptr);

    /** The colours of the entries (category dots, text) for the theme in use. */
    void recolour();

signals:
    /** An entry was activated: the plugin type to add. */
    void activated(const QString& type);

private:
    void build();
    void activate(QTreeWidgetItem* item);

    QTreeWidget* tree = nullptr;
};
