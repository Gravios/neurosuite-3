/***************************************************************************
                          itemcolors.cpp  -  description
                             -------------------
    begin                : Tue Sep 16 2004
    copyright            : (C) 2003 by Lynn Hazan
    email                : lynn.hazan@myrealbox.com
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/
// application specific includes
#include "itemcolors.h"

//Added by qt3to4:
#include <QList>
#include <QDebug>
#include <algorithm>           // std::stable_sort (sortByItemId)
#include <utility>             // std::swap

ItemColors::ItemColors()
    :itemList(),
      colorChanged(false)
{
}

ItemColors::~ItemColors(){
    qDeleteAll(itemList);
    itemList.clear();
}


ItemColors::ItemColors(const ItemColors& origin):colorChanged(origin.colorChanged){
    //Insert into itemList a deep copy of all the elements of origin.itemList
    //ItemColor* itemColor;
    QList<ItemColor*> originItemList =  origin.itemList;

    for (int i = 0; i < originItemList.size(); ++i) {
        itemList.append(new ItemColor(*originItemList.at(i)));
    }
}

// Copy-and-swap: build the deep copy first, then exchange it with ours, so the
// old items are deleted by the temporary and self-assignment is harmless.  The
// implicit operator= copied the pointers and both objects then deleted them.
ItemColors& ItemColors::operator=(const ItemColors& other){
    if(this != &other){
        ItemColors copy(other);
        itemList.swap(copy.itemList);
        std::swap(colorChanged, copy.colorChanged);
    }
    return *this;
}

QColor ItemColors::color(int identifier, SelectionMode mode){
    ItemColors::ItemColor* theItemColor = find(identifier, mode);

    //In case no ItemColor have been find (should not happen), return black.
    if(theItemColor == nullptr)
      return QColor(Qt::black);
    else
      return theItemColor->color;
}

void ItemColors::setColor(int identifier, const QColor &color, SelectionMode mode){
    ItemColors::ItemColor* theItemColor = find(identifier, mode);
    if(theItemColor) theItemColor->color = color;
}

int ItemColors::itemId(int index){
    return (itemList.at(static_cast<uint>(index)))->itemId;
}

QString ItemColors::itemLabel(int index){
    return (itemList.at(static_cast<uint>(index)))->label;
}

QString ItemColors::itemLabelById(int id){
    if(itemColorIndex(id) == -1)
        return QString();
    else
        return (itemList.at(static_cast<uint>(itemColorIndex(id))))->label;
}


bool ItemColors::contains(int itemId){
    if(itemColorIndex(itemId) == -1)
        return false;
    else
        return true;
}


bool ItemColors::isColorChanged(int identifier, SelectionMode mode){
    ItemColors::ItemColor* theItemColor = find(identifier, mode);
    return theItemColor && theItemColor->isChanged;
}

void ItemColors::setColorChanged(int identifier, bool changed, SelectionMode mode){
    ItemColors::ItemColor* theItemColor = find(identifier, mode);
    if(!theItemColor) return;
    theItemColor->isChanged = changed;
    //Update colorChanged if necessary (the change status is true and colorChanged is not already true)
    if(changed && !colorChanged) colorChanged = true;
}

uint ItemColors::append(int itemId, const QColor &color){
    itemList.append(new ItemColor(itemId,color));
    return itemList.count();
}

uint ItemColors::append(int itemId,const QString& label,const QColor& color){
    itemList.append(new ItemColor(itemId,color,label));
    return itemList.count();
}


void ItemColors::insert(int itemId, const QColor& color,int index){
    itemList.insert(index, new ItemColor(itemId,color));
}

void ItemColors::insert(int itemId, const QString &label, const QColor& color, int index){
    itemList.insert(index, new ItemColor(itemId,color,label));
}

bool ItemColors::remove(int identifier, SelectionMode mode){
  if(mode == BY_INDEX) {
      if(identifier>=0 && identifier<itemList.count()) {
        delete itemList.takeAt(identifier);
        return true;
        } else {
          return false;
        }
    } else if(mode == BY_ITEM_NUMBER){
        const int index = itemColorIndex(identifier);
        if(index == -1)
          return false;
        delete itemList.takeAt(index);
        return true;
    }
    else return false;//unknow mode
}

ItemColors::ItemColor* ItemColors::find(int identifier, SelectionMode mode) const{
    // An index past the list, or an item id it does not hold, is no entry: color() answers
    // black, setColor() and setColorChanged() do nothing, isColorChanged() answers false.
    // (BY_INDEX read itemList.at() unchecked, and BY_ITEM_NUMBER dereferenced the null of a
    // missing id.)
    if(mode == BY_INDEX)
        return identifier >= 0 && identifier < itemList.size() ? itemList.at(identifier) : nullptr;
    if(mode == BY_ITEM_NUMBER)
        return itemColor(identifier);
    return nullptr;
}

ItemColors::ItemColor* ItemColors::itemColor(int itemId) const{

  for (int i = 0; i < itemList.size(); ++i) {
      if (itemList.at(i)->itemId == itemId)
        return itemList.at(i);
    }
  return 0;
}

int ItemColors::itemColorIndex(int itemId) const{
    //Iterate on the list until the item is find

  for (int i = 0; i < itemList.size(); ++i) {
      if (itemList.at(i)->itemId == itemId)
        return i;
  }
  return -1;
}

QList<int> ItemColors::colorChangedItemList(){
    QList<int> changedList;
    for (int i = 0; i < itemList.size(); ++i) {
        if (itemList.at(i)->isChanged)
          changedList << itemList.at(i)->itemId;
    }

    return changedList;
}

void ItemColors::resetAllColorStatus(){
    setColorChanged(false);

    for (int i = 0; i < itemList.size(); ++i) {
        if (itemList.at(i)->isChanged)
          itemList.at(i)->isChanged = false;
    }
}

void ItemColors::changeItemId(int index, int newItemId){
    if (index < 0 || index >= itemList.count()) {
        // Defensive: an out-of-range index must not dereference a garbage pointer.
        // The unchecked at() below previously segfaulted when a caller indexed this
        // list positionally past its end (see renumberClusters).  No mutator on a
        // colour list should crash on a bad index; warn and ignore instead.
        qWarning() << "ItemColors::changeItemId: index" << index
                   << "out of range [0," << itemList.count() << ")";
        return;
    }
    ItemColors::ItemColor* theItemColor = itemList.at(static_cast<uint>(index));

    theItemColor->itemId = newItemId;
}

void ItemColors::changeItemLabel(int index, const QString &newItemLabel){
    if (index < 0 || index >= itemList.count()) {
        qWarning() << "ItemColors::changeItemLabel: index" << index
                   << "out of range [0," << itemList.count() << ")";
        return;
    }
    ItemColors::ItemColor* theItemColor = itemList.at(static_cast<uint>(index));

    theItemColor->label = newItemLabel;
}

void ItemColors::sortByItemId(){
    // Stable sort by itemId.  We use std::stable_sort so any items that
    // happen to share the same itemId (which shouldn't normally happen
    // for cluster IDs but is defended-against here) preserve their
    // pre-sort relative order.  Operates on the QList of pointers
    // directly — no allocations, no per-element copies.
    //
    // Called by KlustersDoc::applyClusterRename after a partial
    // renumber (e.g. the T-key path).  Without this, items that have
    // their itemId mutated in place via changeItemId() stay in their
    // pre-rename storage positions, and the palette's
    // updateClusterList — which renders in storage order — shows the
    // renumbered cluster's icon at the wrong palette position.
    std::stable_sort(itemList.begin(), itemList.end(),
        [](const ItemColors::ItemColor* a, const ItemColors::ItemColor* b) {
            return a->itemId < b->itemId;
        });
}





int ItemColors::renameItems(const QMap<int,int>& oldToNew){
    // Read every moving entry first (all of its copies, should an id already be doubled), then
    // write them under their new ids: done one by one in place, a new id could land on an entry
    // not yet moved or on a stale one, and the list then held one id twice.
    QList<ItemColor*> moving;
    QList<int> newIds;
    for (auto it = oldToNew.constBegin(); it != oldToNew.constEnd(); ++it) {
        bool first = true;
        for (int i = itemList.size() - 1; i >= 0; --i) {
            if (itemList.at(i)->itemId != it.key()) continue;
            ItemColor* e = itemList.takeAt(i);
            if (first) { moving.append(e); newIds.append(it.value()); first = false; }
            else delete e;
        }
    }
    for (int k = 0; k < moving.size(); ++k) {
        const int newId = newIds.at(k);
        for (int i = itemList.size() - 1; i >= 0; --i)      // a stale holder of the new id goes
            if (itemList.at(i)->itemId == newId) delete itemList.takeAt(i);
        ItemColor* e = moving.at(k);
        if (e->label == QString::number(e->itemId)) e->label = QString::number(newId);
        e->itemId = newId;
        itemList.append(e);
    }
    sortByItemId();
    return static_cast<int>(moving.size());
}

int ItemColors::keepOnly(const QSet<int>& ids, bool keepChanged){
    QSet<int> seen;
    int dropped = 0;
    for (int i = 0; i < itemList.size(); ) {
        const int id = itemList.at(i)->itemId;
        const bool wanted = ids.contains(id) || (keepChanged && itemList.at(i)->isChanged);
        if (!wanted || seen.contains(id)) { delete itemList.takeAt(i); ++dropped; }
        else { seen.insert(id); ++i; }
    }
    return dropped;
}
