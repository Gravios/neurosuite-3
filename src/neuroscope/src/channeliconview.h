/***************************************************************************
                          channeliconview.h  -  description
                             -------------------
    begin                : Fri Mar 5 2004
    copyright            : (C) 2004 by Lynn Hazan
    email                : lynn.hazan.myrealbox.com
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef CHANNELICONVIEW_H
#define CHANNELICONVIEW_H

//QT include files
#include <QWidget>
#include <QPainter>
#include <QListWidget>
#include <QListWidgetItem>
#include <QWidget>

#include <QMouseEvent>
#include <QList>
#include <QWheelEvent>
#include <QDropEvent>
#include <QMimeData>

/**Utilitary class used to build the channel palettes (anatomical and spike).
  *@author Lynn Hazan
  */
class ChannelIconViewItem : public QListWidgetItem {
public:
    ChannelIconViewItem( QListWidget *view_ = 0)
        : QListWidgetItem(view_)
    {
        // Drop between items, not onto items
        setFlags(flags() | (Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled));
    }

    ChannelIconViewItem(const QIcon &icon, const QString &text, QListWidget *view_ = 0)
        : QListWidgetItem(icon, text, view_)
    {
        // Drop between items, not onto items
        setFlags(flags() | (Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled));
    }

};


class ChannelIconView : public QListWidget  {
    Q_OBJECT
public:
    explicit ChannelIconView(const QColor& backgroundColor,int gridX,int gridY,bool edit,QWidget* parent = 0,const QString& name = QString());
    ~ChannelIconView();

    void setNewWidth(int width);

    QSize sizeHint() const override;

public Q_SLOTS:
    void setDragAndDrop(bool dragDrop);
    void slotRowInsered();

Q_SIGNALS:
    void mousePressMiddleButton(QListWidgetItem* item);
    void channelsMoved(const QString& targetGroup,QListWidgetItem* after );
    void channelsMoved(const QList<int>& channelIds,const QString& sourceGroup,QListWidgetItem* after);
    void dropLabel(int sourceId,int targetId,int start,int destination);

    void removeGroup(const QString &name);
    void moveListItem(const QList<int> &listId, const QString &sourceGroupName, const QString &destGroupName, int index, bool moveAll);
    void rowInsered();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void contentsWheelEvent(QWheelEvent* event){event->accept();}
    void mousePressEvent(QMouseEvent *event) override;
    void wheelEvent ( QWheelEvent * e ) override;
    QMimeData* mimeData(const QList<QListWidgetItem*> items) const;
    bool dropMimeData(int index, const QMimeData * data, Qt::DropAction action) override;
    Qt::DropActions supportedDropActions() const override
    {
        return Qt::MoveAction;
    }
    QStringList mimeTypes() const override
    {
        return QStringList() << "application/x-channeliconview";
    }
    // Skip internal dnd handling in QListWidget ---- how is one supposed to figure this out
    // without reading the QListWidget code !?
    virtual void dropEvent(QDropEvent* ev) override {
        QAbstractItemView::dropEvent(ev);
    }

};


#endif
