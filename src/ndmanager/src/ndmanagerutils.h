/* code from Qt5 qstandardpaths.cpp
** GNU Lesser General Public License Usage
** This file may be used under the terms of the GNU Lesser General Public
** License version 2.1 as published by the Free Software Foundation and
** appearing in the file LICENSE.LGPL included in the packaging of this
** file. Please review the following information to ensure the GNU Lesser
** General Public License version 2.1 requirements will be met:
** http://www.gnu.org/licenses/old-licenses/lgpl-2.1.html.
**
** In addition, as a special exception, Nokia gives you certain additional
** rights. These rights are described in the Nokia Qt LGPL Exception
** version 1.1, included in the file LGPL_EXCEPTION.txt in this package.
**
** GNU General Public License Usage
** Alternatively, this file may be used under the terms of the GNU General
** Public License version 3.0 as published by the Free Software Foundation
** and appearing in the file LICENSE.GPL included in the packaging of this
** file. Please review the following information to ensure the GNU General
** Public License version 3.0 requirements will be met:
** http://www.gnu.org/copyleft/gpl.html.
*/

#ifndef NDMANAGERUTILS_H
#define NDMANAGERUTILS_H

#include <QString>
#include <QStringList>
#include <QList>
class QWidget;
namespace NdManagerUtils
{
QString findExecutable(const QString &executableName, const QStringList &paths = QStringList());

/** Makes Tab go through @p stops, children of @p page, in that order, and
 *  enter the page at the first of them.
 *
 *  A run of QWidget::setTabOrder(a, b) calls (what a .ui file's tabstops
 *  become) orders the stops among themselves but not against the page:
 *  setTabOrder(last, x) does nothing when x is the page's first child and
 *  last its last one, so the stop created first stays the one Tab enters
 *  at, wherever it is on screen.  Here every stop is moved behind the first
 *  one, with a hidden widget at the end of the page while it is done. */
void tabChain(QWidget* page, const QList<QWidget*>& stops);
}


#endif // NDMANAGERUTILS_H
