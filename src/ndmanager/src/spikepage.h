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
#ifndef SPIKEPAGE_H
#define SPIKEPAGE_H

//include files for the application
#include <spikelayout.h>
#include "cellguard.h"
#include "sdiffpatterns.h"
#include <functional>
#include <QPointF>

// include files for QT
#include <QWidget>

#include <QPushButton>

#include <QRegularExpression>
#include <QLineEdit>


#include <QEvent>
#include <QList>


/**
* Class used to represent the information linked to the spike groups.
*@author Lynn Hazan
*/
class SpikePage : public SpikeLayout
{
    Q_OBJECT
public:
    /**Constructor.*/
    explicit SpikePage(QWidget*parent = 0);
    /**Destructor.*/
    ~SpikePage();

    /** Initializes the group table.
 * @param groups map containing the list of channels for each sipke group except the trash and undefined groups.
 * @param information map containing the additional information for each spike group except the trash and undefined groups.
 */
    void setGroups(const QMap<int, QList<int> >& groups,const QMap<int,  QMap<QString,QString> >& information);

    /**Returns the composition of the spike groups.
 * @param groups map containing the list of channels for each group except trash and undefined groups.
 */
    void getGroups(QMap<int, QList<int> >& groups)const;

    /**Returns the additional information for each spike groups.
 * @param groupInformation map containing the additional information for each group except the trash and undefined groups.
 */
    void getGroupInformation(QMap<int,  QMap<QString,QString> >& groupInformation)const;

    /**True if at least one property has been modified, false otherwise.*/
    bool isModified() const {return modified;}
    void setModified(bool b) { modified = b;}

    /**Returns the current number of group of spikes.
*/
    inline int getNbGroups() const {return groupTable->rowCount();}

    /**Sets the number of channels, used to reject channel ids that do not exist.*/
    void setNbChannels(int nb){nbChannels = nb;}

    /**Where a group's sites are: called with the group's channels, fills their
       positions (µm, in the channels' order) and the default rule of the
       probe they are on; false when they are not all on one probe with known
       site positions.  Set by the parameter view; the Diff pattern button
       works on distances between sites.*/
    typedef std::function<bool(const QList<int>&, QList<QPointF>*, sdiffpattern::Rule*)> GeometryProvider;
    void setGeometryProvider(GeometryProvider provider){ geometry = std::move(provider); }

signals:
    void nbGroupsModified(int nbGroups);

public slots:
    /**Adds a new line to the group table.*/
    void addGroup();

    /**Removes the selected lines from the group table.*/
    void removeGroup();

    /**Copies the selected group's parameter columns (samples, peak, features and
       difference pattern) to every other group, leaving each group's channels.*/
    void applyToAllGroups();

    /**Writes a difference pattern into the "Diff pairs" cell of the selected
       groups, or of every group when none is selected: each group's probe's
       default (@p id "probe"), a preset (sdiffpatterns.h), or none (empty
       @p id).  The pattern is worked out from the positions of the group's
       own sites.*/
    void setDiffPattern(const QString& id);

    /**Validates the current entry in the group table.*/
    void groupChanged(int row,int column);
    /** Will be called when any properties is modified.*/
    void propertyModified(){modified = true;}

    /**Resets the internal modification status to false.*/
    void resetModificationStatus(){modified = false;}

private:
    /**True if @p text is a valid entry for @p column (the channel list or a number).*/
    bool isValidCell(const QString& text, int column) const;

    /**Puts an invalid entry back to its last good value (no focus trap).*/
    CellGuard guard;
    bool modified;
    /**Number of channels, for validating channel lists (0 = unknown).*/
    int nbChannels;
    GeometryProvider geometry;
};

#endif
