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
//include files for the application
#include "spikepage.h"
#include <QTableWidget>
#include <QPushButton>
#include <QMessageBox>
#include "tags.h"

// include files for QT
#include "sdiffpatterns.h"
#include "ndmanagerutils.h"
#include <algorithm>
#include <QMenu>
#include <QMessageBox>
#include <QSet>
#include <QLabel> 


#include <QEvent>
#include <QVector>
#include <QList>
#include <QDebug>
#include <QRegularExpression>
#include <QSignalBlocker>

using namespace ndmanager;

// The channel ids listed in a group cell ("0 1 2 ").
static QList<int> channelIds(const QString& text)
{
    QList<int> ids;
    const QStringList parts = text.simplified().split(" ", Qt::SkipEmptyParts);
    for (const QString& part : parts)
        ids.append(part.toInt());
    return ids;
}

// A group cell holds only digits and whitespace, and (once the channel count
// is known) only ids of existing channels.
static bool isValidGroup(const QString& text, int nbChannels)
{
    if (text.contains(QRegularExpression("[^\\d\\s]")))
        return false;
    if (nbChannels > 0) {
        const QList<int> ids = channelIds(text);
        for (int id : ids)
            if (id >= nbChannels)
                return false;
    }
    return true;
}

// The ids of row @p row's group that also appear in another row of column 0.
static QStringList channelsInOtherRows(const QTableWidget* table, int row)
{
    QStringList shared;
    const QTableWidgetItem* cell = table->item(row, 0);
    if (!cell)
        return shared;
    const QList<int> ids = channelIds(cell->text());
    for (int r = 0; r < table->rowCount(); ++r) {
        const QTableWidgetItem* other = r == row ? nullptr : table->item(r, 0);
        if (!other)
            continue;
        const QList<int> otherIds = channelIds(other->text());
        for (int id : ids)
            if (otherIds.contains(id) && !shared.contains(QString::number(id)))
                shared << QString::number(id);
    }
    return shared;
}

SpikePage::SpikePage(QWidget* parent)
    : SpikeLayout(parent),
      guard(groupTable, [this](int, int column, const QString& text) -> QString {
          // The "Diff pairs" column holds an "a-b,c-d,..." pattern, checked by
          // process_extractspikes_stderiv when the pipeline runs.
          if (column == 4 || isValidCell(text, column)) return QString();
          return column == 0
              ? tr("Give the group's channels as ids of existing channels (0 to %1), "
                   "separated by spaces.").arg(qMax(0, nbChannels - 1))
              : tr("Only a whole number is allowed here.");
      }),
      modified(false),
      nbChannels(0)
{
    groupTable->horizontalHeader()->setSectionResizeMode( QHeaderView::ResizeToContents );
    connect(addGroupButton, &QAbstractButton::clicked, this, &SpikePage::addGroup);
    connect(removeGroupButton, &QAbstractButton::clicked, this, &SpikePage::removeGroup);
    connect(applyToAllButton, &QAbstractButton::clicked, this, &SpikePage::applyToAllGroups);

    // Difference patterns for the "Diff pairs" column, from the sites' positions.
    QMenu* patterns = new QMenu(diffPatternButton);
    patterns->setToolTipsVisible(true);
    QAction* fromProbe = patterns->addAction(tr("The probe's default"));
    fromProbe->setToolTip(tr("For each group, the pattern its probe's file asks for (Diff pattern on the "
                             "Probes page); for a probe that asks for none: %1.")
                              .arg(sdiffpattern::describe(sdiffpattern::builtinDefault())));
    connect(fromProbe, &QAction::triggered, this, [this]() { setDiffPattern(QStringLiteral("probe")); });
    patterns->addSeparator();
    for (const sdiffpattern::Preset& preset : sdiffpattern::presets()) {
        QAction* action = patterns->addAction(preset.label);
        action->setToolTip(preset.tip);
        const QString id = preset.id;
        connect(action, &QAction::triggered, this, [this, id]() { setDiffPattern(id); });
    }
    patterns->addSeparator();
    connect(patterns->addAction(tr("No pattern")), &QAction::triggered, this, [this]() { setDiffPattern(QString()); });
    diffPatternButton->setMenu(patterns);
    diffPatternButton->setToolTip(tr(
        "Fill the Diff pairs column with a pattern: one expression per channel, each site minus the "
        "mean of its reference sites.  The references are chosen by their distance from the site, "
        "from the probe's site positions, so each group gets the pattern for the sites it has.  For "
        "the selected groups, or for every group when none is selected.  The stderiv methods read "
        "the pattern."));
    // Tab: the table, then its buttons from left to right
    NdManagerUtils::tabChain(this, { groupTable, addGroupButton, removeGroupButton, applyToAllButton, diffPatternButton });
    connect(groupTable, &QTableWidget::cellChanged, this, &SpikePage::groupChanged);

}


SpikePage::~SpikePage(){}



void SpikePage::setGroups(const QMap<int, QList<int> >& groups,const QMap<int, QMap<QString,QString> >& information){
    // Filling the table is not an edit: no validation, no duplicate warning.
    const QSignalBlocker blocker(groupTable);
    //Clean the groupTable, just in case, before creating empty rows.
    groupTable->clearContents();
    groupTable->setRowCount(groups.count());

    // Use an explicit row counter. Group keys from the YAML reader can be
    // non-contiguous if any channelGroups entry is skipped, making key-1
    // larger than rowCount-1 and producing an out-of-bounds write.
    int row = 0;
    QMap<int,QList<int> >::const_iterator iterator;
    for(iterator = groups.begin(); iterator != groups.end(); ++iterator, ++row){
        QList<int> channelIds = iterator.value();
        QList<int>::iterator channelIterator;

        QString group;
        for(channelIterator = channelIds.begin(); channelIterator != channelIds.end(); ++channelIterator){
            group.append(QString::number(*channelIterator));
            group.append(" ");
        }

        groupTable->setItem(row, 0, new QTableWidgetItem(group));

        // Give every parameter column a cell up front so an optional field the
        // session file omits (e.g. the custom difference pattern) still has an
        // editable cell to type into -- matching addGroup(), which does the same
        // for new rows.  The loop below overwrites the columns the file provides.
        for(int col = 1; col < groupTable->columnCount(); ++col)
            groupTable->setItem(row, col, new QTableWidgetItem());

        QMap<QString,QString> groupInformation = information[iterator.key()];
        QMap<QString,QString>::Iterator iterator2;
        for(iterator2 = groupInformation.begin(); iterator2 != groupInformation.end(); ++iterator2){
            if(iterator2.key() == NB_SAMPLES)
                groupTable->setItem(row, 1, new QTableWidgetItem(iterator2.value()));
            else if(iterator2.key() == PEAK_SAMPLE_INDEX)
                groupTable->setItem(row, 2, new QTableWidgetItem(iterator2.value()));
            else if(iterator2.key() == NB_FEATURES)
                groupTable->setItem(row, 3, new QTableWidgetItem(iterator2.value()));
            else if(iterator2.key() == SDIFF_PAIRS)
                groupTable->setItem(row, 4, new QTableWidgetItem(iterator2.value()));
        }
    }//end of groups loop
    guard.remember();
}



void SpikePage::getGroups(QMap<int, QList<int> >& groups)const{
    int groupId = 1;
    for(int i =0; i<groupTable->rowCount();++i){
        QList<int> channels;
        QTableWidgetItem* it = groupTable->item(i, 0);
        if (!it) continue;  // null if row was added but never populated: a blank row
        QString channelList = it->text().simplified();
        if(channelList.isEmpty())
            continue;  // a blank row is not a group (getGroupInformation skips it too)
        QStringList channelParts = channelList.split(" ", Qt::SkipEmptyParts);
        for(uint j = 0;j < channelParts.count(); ++j)
            channels.append(channelParts[j].toInt());
        groups.insert(groupId,channels);
        groupId++;
    }
}

void SpikePage::getGroupInformation(QMap<int,  QMap<QString,QString> >& groupInformation)const{
    int groupId = 1;
    for(int i =0; i<groupTable->rowCount();++i){
        QMap<QString,QString> information;
        QTableWidgetItem* col0 = groupTable->item(i, 0);
        if (!col0) continue;  // unpopulated row: blank, as in getGroups
        QString channelList = col0->text().simplified();
        if(channelList.isEmpty())
            continue;
        //The positions of the information in the table are hard coded
        for(int j = 1;j < groupTable->columnCount(); ++j){
            QTableWidgetItem* cell = groupTable->item(i, j);
            if (!cell) continue;  // manually added rows may have null cells
            const QString infoItem = cell->text().simplified();
            if(infoItem.isEmpty())
                continue;
            if(j == 1)
                information.insert(NB_SAMPLES,infoItem);
            else if(j == 2)
                information.insert(PEAK_SAMPLE_INDEX,infoItem);
            else if(j == 3)
                information.insert(NB_FEATURES,infoItem);
            else if(j == 4)
                information.insert(SDIFF_PAIRS,infoItem);
        }
        groupInformation.insert(groupId,information);
        groupId++;
    }
}

void SpikePage::removeGroup(){
    modified = true;
    const QList<QTableWidgetSelectionRange> range = groupTable->selectedRanges();
    if(!range.isEmpty()) {
        QList<int> lst;
        for (const QTableWidgetSelectionRange&r : range) {
            const int nbRows = r.bottomRow() - r.topRow() + 1;
            for(int i = 0; i < nbRows;++i){
                int val = (r.topRow() + i);
                if(!lst.contains(val)) {
                    lst<< val;
                }
            }
        }
        std::sort(lst.begin(), lst.end());
        for(int i = lst.count()-1; i>=0; --i) {
           groupTable->removeRow(lst.at(i));
        }
    }
    guard.remember();
    emit nbGroupsModified(groupTable->rowCount());
}

void SpikePage::applyToAllGroups(){
    const int nRows = groupTable->rowCount();
    if(nRows < 2)
        return;                       // no other group to copy to

    const int srcRow = groupTable->currentRow();
    if(srcRow < 0 || srcRow >= nRows){
        QMessageBox::information(this, tr("Apply to all groups"),
            tr("Select a group first; its number of samples, peak sample index, "
               "feature count and difference pattern are then copied to every "
               "other group."));
        return;
    }

    // Capture the selected group's parameter columns (1..last).  Column 0 is the
    // channel list, unique to each group and never copied.  The difference-pattern
    // column rides along, so identical shanks can be configured once and applied.
    // An empty source cell is skipped so it can never blank that column elsewhere.
    const int nCol = groupTable->columnCount();
    QVector<QString> src(nCol);
    bool haveValue = false;
    for(int col = 1; col < nCol; ++col){
        QTableWidgetItem* item = groupTable->item(srcRow, col);
        const QString text = item ? item->text().simplified() : QString();
        if(!text.isEmpty()){ src[col] = text; haveValue = true; }
    }
    if(!haveValue)
        return;

    // Rewrite the other rows without firing cellChanged for each cell; the values
    // come from an already-validated row, so mark the page modified once.
    const bool blocked = groupTable->blockSignals(true);
    for(int row = 0; row < nRows; ++row){
        if(row == srcRow)
            continue;
        QTableWidgetItem* col0 = groupTable->item(row, 0);
        if(!col0 || col0->text().simplified().isEmpty())
            continue;                 // skip placeholder / blank rows
        for(int col = 1; col < nCol; ++col){
            if(src[col].isEmpty())
                continue;
            QTableWidgetItem* cell = groupTable->item(row, col);
            if(cell)
                cell->setText(src[col]);
            else
                groupTable->setItem(row, col, new QTableWidgetItem(src[col]));
        }
    }
    groupTable->blockSignals(blocked);
    guard.remember();
    modified = true;
}

void SpikePage::setDiffPattern(const QString& id){
    const int column = 4;                       // "Diff pairs"
    // The groups: the rows with a selected cell, else all of them.
    QList<int> rows;
    for (const QTableWidgetSelectionRange& r : groupTable->selectedRanges())
        for (int row = r.topRow(); row <= r.bottomRow(); ++row)
            if (!rows.contains(row)) rows << row;
    const bool all = rows.isEmpty();
    if (all) for (int row = 0; row < groupTable->rowCount(); ++row) rows << row;
    std::sort(rows.begin(), rows.end());

    // What each group would get.  A group whose sites have no known positions,
    // or in which a site would have no reference, is left as it is.
    sdiffpattern::Rule preset;
    for (const sdiffpattern::Preset& p : sdiffpattern::presets())
        if (p.id == id) preset = p.rule;
    QList<QPair<int, QString>> changes;
    QStringList noPositions, noReference;
    int replaced = 0;
    for (int row : rows) {
        const QTableWidgetItem* channelCell = groupTable->item(row, 0);
        const QList<int> channels = channelCell ? channelIds(channelCell->text()) : QList<int>();
        if (channels.isEmpty()) continue;       // a blank row is not a group
        QString pattern;
        if (!id.isEmpty()) {
            QList<QPointF> positions;
            sdiffpattern::Rule probeDefault;
            const bool placed = geometry && geometry(channels, &positions, &probeDefault);
            sdiffpattern::Rule rule = preset;
            if (id == QLatin1String("probe"))
                rule = (placed && probeDefault.set) ? probeDefault : sdiffpattern::builtinDefault();
            if (!rule.needsGeometry()) pattern = sdiffpattern::generateWithoutGeometry(rule, channels.size());
            else if (!placed) { noPositions << QString::number(row + 1); continue; }
            else pattern = sdiffpattern::generate(rule, positions);
            if (pattern.isEmpty()) { noReference << QString::number(row + 1); continue; }
        }
        const QTableWidgetItem* cell = groupTable->item(row, column);
        const QString now = cell ? cell->text().simplified() : QString();
        if (now == pattern) continue;
        if (!now.isEmpty()) ++replaced;
        changes.append({ row, pattern });
    }
    // Patterns typed by hand are not replaced for every group without asking.
    if (all && replaced > 0
        && QMessageBox::question(this, tr("Diff pattern"),
               tr("No group is selected, so the pattern goes to every group.  %1  Go on?")
                   .arg(replaced == 1 ? tr("1 group has a pattern now, which is replaced.")
                                      : tr("%1 groups have a pattern now; they are replaced.").arg(replaced)))
           != QMessageBox::Yes)
        return;
    if (!changes.isEmpty()) {
        const bool blocked = groupTable->blockSignals(true);
        for (const auto& change : changes) {
            if (QTableWidgetItem* cell = groupTable->item(change.first, column)) cell->setText(change.second);
            else groupTable->setItem(change.first, column, new QTableWidgetItem(change.second));
        }
        groupTable->blockSignals(blocked);
        guard.remember();
        modified = true;
    }
    QStringList notes;
    if (!noPositions.isEmpty())
        notes << tr("Group(s) %1: the channels are not all on one probe with site positions (Probes page), "
                    "so there are no distances to go by.  \"All other sites\" needs none.")
                     .arg(noPositions.join(QStringLiteral(", ")));
    if (!noReference.isEmpty())
        notes << tr("Group(s) %1: a site has no reference under this rule (too few sites in range).")
                     .arg(noReference.join(QStringLiteral(", ")));
    if (!notes.isEmpty())
        QMessageBox::information(this, tr("Diff pattern"),
                                 tr("Left as they are:\n\n%1").arg(notes.join(QStringLiteral("\n\n"))));
}

void SpikePage::groupChanged(int row,int column){
    // An invalid entry is put back to its last good value with the reason
    // shown at the cell; nothing holds the focus (CellGuard).
    if(!guard.accept(row, column))
        return;
    modified = true;
    if(column == 0){
        const QStringList shared = channelsInOtherRows(groupTable, row);
        if(!shared.isEmpty())
            QMessageBox::warning(this, tr("Channel in several groups"),
                                 tr("Channel(s) %1 also belong to another spike group.").arg(shared.join(", ")));
    }
}

bool SpikePage::isValidCell(const QString& text, int column) const{
    if(column == 0)
        return isValidGroup(text, nbChannels);
    return !text.contains(QRegularExpression("[^\\d\\s]"));
}


void SpikePage::addGroup(){
    modified = true;
    groupTable->insertRow(groupTable->rowCount());
    for(int i = 0;i<groupTable->columnCount();++i){
        groupTable->setItem(groupTable->rowCount()-1,i,new QTableWidgetItem());
        groupTable->update();
    }
    guard.remember();
    emit nbGroupsModified(groupTable->rowCount());
}


