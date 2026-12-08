/***************************************************************************
                          prefdialog.h  -  description
                             -------------------
    begin                : Thu Dec 12 2003
    copyright            : (C) 2003 by Lynn Hazan
    email                :
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef PREFDIALOG_H
#define PREFDIALOG_H

#include <QHash>
#include <QWidget>
#include <QMap>
#include <qpagedialog.h>

class PrefDisplay;
class PrefSession;
class PrefReclustering;
class PrefRealignment;
class PrefSplitting;
class PrefMerging;
class PrefClusterOrder;
class PrefMatrices;
class PrefWaveformView;
class PrefClusterView;
class PrefInput;
class PrefBinder;
class PrefRadialMenu;
class PrefPluginPage;
class PluginRegistry;
struct ActionCatalogEntry;
class QComboBox;

class PrefDialog : public QPageDialog {
    Q_OBJECT
  public:
    /** Makes @p page (one of the dialog's own pages) the page shown.  False when it is not one. */
    bool showPage(const QWidget* page);
    /** @p plugins: the installed plugin descriptors (KlustersApp's registry); one Preferences page
     *  per plugin is generated from them (Plugins group).  Null = no Plugins group. */
    explicit PrefDialog(QWidget *parent, int nbChannels = 0, const PluginRegistry* plugins = nullptr);

    void updateDialog();
    void updateConfiguration();
    /** Every page back to the defaults (what the Defaults button does once confirmed). */
    void restoreDefaults();
    /** Rows of the preference table that name a control no page has (empty when all is well). */
    QStringList unboundPreferenceRows() const;
    bool isApplyEnable() const { return applyEnable; }

    void resetChannelList(int nbChannels);

    /** The width the pages need; the dialog opens at twice that (as far as the screen allows). */
    int naturalWidth() const { return mNaturalWidth; }
    void enableChannelSettings(bool state);

    /** Syncs the N-features spinbox from the toolbar without triggering applyPreferences. */
    void syncAutoNFeatures(int n);

    /** The actions the Radial menu page can place (KlustersApp::actionCatalog());
     *  set before updateDialog(). */
    void setRadialCatalog(const QList<ActionCatalogEntry>& entries);

  public Q_SLOTS:
    void slotDefault();
    void slotApply();
    void enableApply();
    void slotHelp();

  Q_SIGNALS:
    void settingsChanged();

  private:
    int               mNaturalWidth = 0;       ///< the width the pages need (naturalWidth())
    PrefBinder*       prefBinder = nullptr;   ///< the settings bound to rows of the preference table
    // General
    PrefSession*      prefSession;
    // Views
    PrefDisplay*      prefDisplay;
    PrefMatrices*     prefMatrices;
    // Curation
    PrefRealignment*  prefRealignment;
    PrefSplitting*    prefSplitting;
    PrefMerging*      prefMerging;
    PrefClusterOrder* prefClusterOrder;
    PrefReclustering* prefReclustering;

    PrefWaveformView* prefWaveformView;
    PrefClusterView*  prefclusterView;
    PrefInput*        prefInput;        // generated input-binding page (input-remapping plan §5)
    PrefRadialMenu*   prefRadialMenu;   // the right-click wheel's layout editor
    QList<PrefPluginPage*> prefPlugins; // Plugins: one generated page per installed descriptor
    QMap<QString, QPageWidgetItem*> pluginPageItems;   // plugin name -> its page (Reclustering's "Parameters…")
    QComboBox*        themeCombo;
    bool applyEnable;
  private:
    QHash<const QWidget*, QPageWidgetItem*> itemOfPage;   ///< every sub page's item, by the page widget
};

#endif  // PREFDIALOG_H
