/***************************************************************************
                          klustersview.cpp  -  description
                             -------------------
    begin                : Mon Sep  8 12:06:21 EDT 2003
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


#include <utility>        // std::as_const (replaces qAsConst, deprecated in Qt 6.6)
#include <QList>
#include <QPixmap>
#include <QMouseEvent>
#include <QEvent>
#include <QCloseEvent>
#include <QAction>
#include <QMainWindow>     // eventFilter: the dock container's presses go to Qt
#include <QMenu>
#include <QWidgetAction>
#include <QTimer>

// include files for Qt
#include <QPainter>
#include <QDir>
#include <QLabel>
#include <QDebug>
#include <QHBoxLayout>

// application specific includes
#include "klusters.h"
#include "klustersview.h"
#include "input/inputdispatcher.h"   // eventFilter: registry-bound right presses reach the view
#include "input/bindingregistry.h"
#include "klustersdoc.h"
#include "clusterlabel.h"
#include "clusterview.h"
#include "waveformview.h"
#include "errormatrixview.h"
#include "templatematrixview.h"
#include "templateview.h"
#include "residualmatrixview.h"
#include "driftmatrixview.h"
#include "tracewidget.h"
#include "correlationview.h"
#include "viewwidget.h"
#include "baseframe.h"

extern int nbUndo;

const QString KlustersView::DisplayTypeNames[]={QObject::tr("Cluster Display"),
                                                QObject::tr("Waveform Display"),
                                                QObject::tr("Correlation Display"),
                                                QObject::tr("Overview Display"),
                                                QObject::tr("Grouping Assistant Display"),
                                                QObject::tr("Error Matrix Display"),
                                                QObject::tr("Trace Display"),
                                                QObject::tr("Template Matrix Display"),
                                                QObject::tr("Residual Matrix Display"),
                                                QObject::tr("Drift Matrix Display"),
                                                QObject::tr("Template Library")};


KlustersView::KlustersView(KlustersApp& app,KlustersDoc& pDoc,const QColor& backgroundColor,int initialDimensionX,int initialDimensionY,
                           QList<int>* initialClusterList, DisplayType type, QWidget *parent, const char* name,QStatusBar * statusBar,int timeInterval,int maxAmplitude,
                           const QList<int>& positions,bool isTimeFrameMode,long start,long timeFrameWidth,long nbSpk,bool overLay,bool mean,
                           int bin, int correlationTimeFrame,Data::ScaleMode scale,bool shoulder,long traceStart,long traceDuration,bool showLabels,
                           QList< QList<int>* > undoList, QList< QList<int>* > redoList)
    : DockArea(parent),
      doc(pDoc),
      removedClustersUndoList(undoList),
      removedClustersRedoList(redoList),
      dimensionX(initialDimensionX),
      dimensionY(initialDimensionY),
      currentViewWidget(nullptr),
      numberUndo(undoList.count()),
      inTimeFrameMode(isTimeFrameMode),
      timeWindow(timeFrameWidth),
      startTime(start),
      nbSpkToDisplay(nbSpk),
      overLayDisplay(overLay),
      meanDisplay(mean),
      binSize(bin),
      correlogramTimeFrame(correlationTimeFrame),
      correlationScale(scale),
      shoulderLine(shoulder),
      mainWindow(app),
      traceWidget(nullptr),
      startingTime(traceStart),
      duration(traceDuration),
      labelsDisplay(showLabels)
{
    createdType = type;
    setObjectName(name);
    setAutoFillBackground(true);
    // Keep the shared app status bar for the trace spike-pick diagnostic (onTraceClusterActivated).
    appStatusBar = statusBar;
    shownClusters = initialClusterList;
    removedClusters = new QList<int>();

    setAttribute(Qt::WA_DeleteOnClose, true);
    //Create the mainDock — the descriptive window title is set inside each
    //switch case below once the widget type is known.  Leaving the title
    //empty here avoids the session-path title that used to leak when a
    //case forgot to override.
    mainDock = new QDockWidget(QString());
    mainDock->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
    mainDock->setAttribute(Qt::WA_DeleteOnClose, true);
    //If the type of view is a not base one, call the function to call the complex views.
    //If the type of view is a base on, construct the appropriate Widget and assign it as the mainDock widget
    //To add a new base type just add a new case with the appropriate widget (do not to add the include line)
    switch(type){
    case CLUSTERS:
    {
        isThereWaveformView = false;
        isThereClusterView = true;
        isThereCorrelationView = false;
        isThereErrorMatrixView = false;
        isThereTemplateMatrixView = false;
        isThereTraceView = false;
        mainDock->setWidget(new ClusterView(doc,*this,backgroundColor,timeInterval,statusBar,mainDock));
        mainDock->setWindowTitle(tr("Cluster Features"));
        currentViewWidget = dynamic_cast<ViewWidget*>(mainDock->widget());
        viewList.append(currentViewWidget);
        currentViewWidget->installEventFilter(this);//To enable right click popup menu
        mainDock->installEventFilter(this);
        viewCounter.insert("ClusterView",1);
        setConnections(CLUSTERS,currentViewWidget,mainDock);
    }
        break;
    case WAVEFORMS:
    {
        isThereWaveformView = true;
        isThereClusterView = false;
        isThereCorrelationView = false;
        isThereErrorMatrixView = false;
        isThereTemplateMatrixView = false;
        isThereTraceView = false;
        mainDock->setWidget(new WaveformView(doc,*this,backgroundColor,maxAmplitude,positions,statusBar,mainDock,
                                             inTimeFrameMode,startTime,timeWindow,nbSpk,overLayDisplay,meanDisplay));
        mainDock->setWindowTitle(tr("Waveforms"));

        currentViewWidget = dynamic_cast<ViewWidget*>(mainDock->widget());
        viewList.append(currentViewWidget);
        currentViewWidget->installEventFilter(this);//To enable right click popup menu
        mainDock->installEventFilter(this);
        viewCounter.insert("WaveformView",1);
        setConnections(WAVEFORMS,currentViewWidget,mainDock);
    }
        break;
    case CORRELATIONS:
    {
        isThereWaveformView = false;
        isThereClusterView = false;
        isThereCorrelationView = true;
        isThereErrorMatrixView = false;
        isThereTemplateMatrixView = false;
        isThereTraceView = false;
        mainDock->setWidget(new CorrelationView(doc,*this,backgroundColor,statusBar,mainDock,correlationScale,
                                                bin,correlogramTimeFrame,shoulder));
        mainDock->setWindowTitle(tr("Auto-correlogram"));

        currentViewWidget = dynamic_cast<ViewWidget*>(mainDock->widget());
        viewList.append(currentViewWidget);
        currentViewWidget->installEventFilter(this);//To enable right click popup menu
        mainDock->installEventFilter(this);
        viewCounter.insert("CorrelationView",1);
        setConnections(CORRELATIONS,currentViewWidget,mainDock);
    }
        break;
    case OVERVIEW:
        isThereWaveformView = true;
        isThereClusterView = true;
        isThereCorrelationView = true;
        isThereErrorMatrixView = false;
        isThereTemplateMatrixView = false;
        isThereTraceView = false;
        createOverview(backgroundColor,statusBar,timeInterval,maxAmplitude,positions);
        break;
    case GROUPING_ASSISTANT_VIEW:
        isThereWaveformView = true;
        isThereClusterView = true;
        isThereCorrelationView = true;
        isThereErrorMatrixView = true;
        isThereTemplateMatrixView = false;
        isThereTraceView = false;
        createGroupingAssistantView(backgroundColor,statusBar,timeInterval,maxAmplitude,positions);
        break;
    case ERROR_MATRIX:
        break;
    case TEMPLATE_MATRIX:
    case RESIDUAL_MATRIX:
    case DRIFT_MATRIX:
        // An empty display; the matrix itself is added afterwards (addView /
        // the New ... Matrix Display actions), as for the template matrix.
        isThereWaveformView = false;
        isThereClusterView = false;
        isThereCorrelationView = false;
        isThereErrorMatrixView = false;
        isThereTemplateMatrixView = false;
        isThereTraceView = false;
        break;
    case TRACES:
    {
        isThereWaveformView = false;
        isThereClusterView = false;
        isThereCorrelationView = false;
        isThereErrorMatrixView = false;
        isThereTemplateMatrixView = false;
        isThereTraceView = true;
        //Create the providers (data and cluster) if need it
        if(!doc.isTracesProvider()) doc.createProviders();
        QList<int> skippedChannels;
        //the settings are : greyScale, no vertical lines nor rasters and waveforms, no labels displayed, no channel skipped.
        mainDock->setWidget(new TraceWidget(traceStart,traceDuration,true,*doc.getTraceProvider(),false,false,false,
                                            true,showLabels,doc.getCurrentChannels(),doc.getGain(),doc.getAcquisitionGain(),doc.channelColors(),
                                            doc.getDisplayGroupsChannels(),doc.getDisplayChannelsGroups(),offsets,gains,skippedChannels,mainDock,"traces",
                                            backgroundColor,statusBar,5));
        mainDock->setWindowTitle(tr("Traces"));

        traceWidget = dynamic_cast<TraceWidget*>(mainDock->widget());
        //Set the list of the current view as the list of clusters to look up in the ClusterProvider.
        doc.getClustersProvider()->setClusterIdList(shownClusters);

        //Add the cluster provider to the TraceView
        traceWidget->addClusterProvider(doc.getClustersProvider(),doc.getClustersProvider()->getName(),&static_cast<ItemColors&>(doc.clusterColors()),                           true,*shownClusters,doc.getDisplayGroupsClusterFile(),doc.getChannelsSpikeGroups(),
                                        doc.getNbSamplesBeforePeak(),doc.getNbSamplesAfterPeak(),clustersToSkip);

        traceWidget->installEventFilter(this);//To enable right click popup menu
        mainDock->installEventFilter(this);
        viewCounter.insert("TraceView",1);
        setConnections(TRACES,traceWidget,mainDock);
    }
        break;
    case TEMPLATE_LIBRARY:
    {
        isThereWaveformView = false;
        isThereClusterView = false;
        isThereCorrelationView = false;
        isThereErrorMatrixView = false;
        isThereTemplateMatrixView = false;
        isThereTraceView = false;
        // Self-contained reader view (like TemplateMatrixView it is a QWidget,
        // not a ViewWidget): it loads the open group's .wtf/.wti from disk.
        mainDock->setWidget(new TemplateView(doc,*this,backgroundColor,statusBar,mainDock));
        mainDock->setWindowTitle(tr("Template Library"));
        mainDock->installEventFilter(this);
        viewCounter.insert("TemplateView",1);
        // setConnections' common updateContents->update() is enough; the view has
        // no spike-selection plumbing to wire.
        setConnections(TEMPLATE_LIBRARY,mainDock->widget(),mainDock);
    }
        break;
    }
    addDockWidget(Qt::TopDockWidgetArea,mainDock);

    // Apply the canonical layout for composite views.  For plain OVERVIEW
    // this stacks Cluster Features / Waveforms / Auto-correlogram
    // vertically; for GROUPING_ASSISTANT_VIEW it additionally tabifies the
    // Error Matrix and Template Matrix on the right.
    if (type == OVERVIEW || type == GROUPING_ASSISTANT_VIEW) {
        applyOverviewLayout();
    }

}


KlustersView::~KlustersView()
{
    NS3_DIAG() << "in ~KlustersView(): ";

    // Disconnect all connections on this object before any teardown,
    // including doc → child-ViewWidget connections that were set up
    // in setConnections().  If doc was already deleted, those senders
    // are gone but the ViewWidget receivers still hold dangling entries.
    // disconnect() removes ALL connections to and from *this* as well as
    // from every child widget that is a QObject child of this (via the
    // child-widget disconnect in the loop below).
    disconnect();
    // Also disconnect every sub-view ViewWidget from all senders.
    for (ViewWidget* w : std::as_const(viewList))
        if (w) w->disconnect();

    // Sever the destroyed() → *DockClosed() connections on every sub-view
    // widget before we start tearing down.  Without this, Qt delivers the
    // destroyed() signal for each sub-dock as its QWidget parent chain is
    // unwound, which calls clusterDockClosed / waveformDockClosed / … and
    // those touch mainWindow — which is already mid-destruction when the
    // application exits.  The resulting use-after-free corrupts the heap and
    // produces the "corrupted double-linked list" SIGABRT.
    for (ViewWidget* w : std::as_const(viewList))
        if (w) QObject::disconnect(w, &QObject::destroyed, this, nullptr);
    if (traceWidget)
        QObject::disconnect(traceWidget, &QObject::destroyed, this, nullptr);
    // ... and on every other child: the template, residual and drift matrices are not in viewList,
    // and their destroyed() reached templateMatrixDockClosed & co. on this half-destroyed view
    // (UBSan: member access within an object that is no longer a KlustersView).
    for (QObject* child : findChildren<QObject*>())
        QObject::disconnect(child, &QObject::destroyed, this, nullptr);

    qDeleteAll(removedClustersUndoList);
    removedClustersUndoList.clear();
    qDeleteAll(removedClustersRedoList);
    removedClustersRedoList.clear();

    delete shownClusters;
    delete removedClusters;
}

void KlustersView::createOverview(const QColor& backgroundColor,QStatusBar* statusBar,int timeInterval,int maxAmplitude,const QList<int>& positions){
    /*OVERVIEW type is the combination of 3 base types:
  CLUSTERS on the left side, WAVEFORMS at the right top and CORRELATIONS in the bottom right
 */
    //The main dock will be the cluster view
    ClusterView* view = new ClusterView(doc,*this,backgroundColor,timeInterval,statusBar,mainDock);
    mainDock->setWidget(view);
    // Descriptive title — the previous doc.documentName() showed the full
    // session path on every frame, which is uninformative when the title
    // bar of the parent window already shows it.
    mainDock->setWindowTitle(tr("Cluster Features"));

    currentViewWidget = view;
    viewList.append(currentViewWidget);
    currentViewWidget->installEventFilter(this);//To enable right click popup menu
    mainDock->installEventFilter(this);
    viewCounter.insert("ClusterView",1);

    setConnections(CLUSTERS,currentViewWidget,mainDock);


    //Create and add the waveforms view
    QDockWidget* waveforms = new QDockWidget(tr("Waveforms"));
    waveforms->setAttribute(Qt::WA_DeleteOnClose, true);
    waveforms->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
    //createDockWidget( "WaveForm", QPixmap(), 0L, doc.documentName(), doc.documentName());
    waveforms->setWidget(new WaveformView(doc,*this,backgroundColor,maxAmplitude,positions,statusBar,waveforms,
                                          inTimeFrameMode,startTime,timeWindow,nbSpkToDisplay,overLayDisplay,meanDisplay));//assign the widget
    ViewWidget* waveformView = dynamic_cast<ViewWidget*>(waveforms->widget());
    viewList.append(waveformView);
    waveformView->installEventFilter(this);//To enable right click popup menu
    waveforms->installEventFilter(this);
    addDockWidget(Qt::BottomDockWidgetArea,waveforms);
    viewCounter.insert("WaveformView",1);
    overviewWaveformDock = waveforms;

    setConnections(WAVEFORMS,waveformView,waveforms);

    //Create and add the correlations view
    QDockWidget* correlations = new QDockWidget(tr("Auto-correlogram"));
    correlations->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
    correlations->setAttribute(Qt::WA_DeleteOnClose, true);
            //createDockWidget( "Correlation", QPixmap(), 0L, doc.documentName(), doc.documentName());
    correlations->setWidget(new CorrelationView(doc,*this,backgroundColor,statusBar,correlations,correlationScale,binSize,correlogramTimeFrame,shoulderLine));//assign the widget
    ViewWidget* correlationView = dynamic_cast<ViewWidget*>(correlations->widget());
    viewList.append(correlationView);
    correlationView->installEventFilter(this);//To enable right click popup menu
    correlations->installEventFilter(this);
    addDockWidget(Qt::BottomDockWidgetArea,correlations);
    viewCounter.insert("CorrelationView",1);
    overviewCorrelationDock = correlations;

    setConnections(CORRELATIONS,correlationView,correlations);
}

void KlustersView::createGroupingAssistantView(const QColor& backgroundColor,QStatusBar* statusBar,int timeInterval,int maxAmplitude,const QList<int>& positions){
    //First create the overview
    createOverview(backgroundColor,statusBar,timeInterval,maxAmplitude,positions);

    //Create and add the errorMatrixView.  Position and tabification are
    //handled later in applyOverviewLayout(); here we just add it so the
    //QMainWindow takes ownership.
    QDockWidget* errorMatrix = new QDockWidget(tr("Error Matrix"));
    errorMatrix->setAttribute(Qt::WA_DeleteOnClose, true);
    errorMatrix->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
    //createDockWidget("ErrorMatrix", QPixmap(), 0L, doc.documentName(), doc.documentName());
    errorMatrix->setWidget(new ErrorMatrixView(doc,*this,backgroundColor,statusBar,errorMatrix));//assign the widget
    ViewWidget* errorMatrixView = dynamic_cast<ViewWidget*>(errorMatrix->widget());
    viewList.append(errorMatrixView);
    errorMatrixView->installEventFilter(this);//To enable right click popup menu
    errorMatrix->installEventFilter(this);
    addDockWidget(Qt::BottomDockWidgetArea,errorMatrix);
    overviewErrorMatrixDock = errorMatrix;
    setConnections(ERROR_MATRIX,errorMatrixView,errorMatrix);

    //Create and add the templateMatrixView
    QDockWidget* templateMatrix = new QDockWidget(tr("Template Matrix"));
    templateMatrix->setAttribute(Qt::WA_DeleteOnClose, true);
    templateMatrix->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
    templateMatrix->setWidget(new TemplateMatrixView(doc,*this,backgroundColor,statusBar,templateMatrix));
    TemplateMatrixView* tmView = qobject_cast<TemplateMatrixView*>(templateMatrix->widget());
    // Right-click popup (Sort Clusters), same as the error matrix: the menu
    // fires for any NON-dock object this filter is installed on, so the VIEW
    // widget is the one that needs it -- the dock install alone never pops it.
    tmView->installEventFilter(this);
    templateMatrix->installEventFilter(this);
    isThereTemplateMatrixView = true;
    addDockWidget(Qt::BottomDockWidgetArea,templateMatrix);
    overviewTemplateMatrixDock = templateMatrix;
    setConnections(TEMPLATE_MATRIX,tmView,templateMatrix);
    connectMatrixZoomSync();
}


void KlustersView::applyOverviewLayout(){
    // Idempotent — may be called multiple times on the same view (e.g. once
    // from the constructor before auto-show adds matrices, then a second
    // time after the matrices land).  To make repeat calls robust, the
    // routine first **resets** all tracked docks by re-adding them to a
    // single base dock area, which collapses any prior nested splits, and
    // then builds the canonical layout from scratch.
    //
    // Layout strategy:
    //   1. Reset — move every dock we know about into TopDockWidgetArea.
    //      addDockWidget on a dock already in the QMainWindow moves it,
    //      so this clears any splits left over from a previous call.
    //   2. Carve the right pane.  splitDockWidget(mainDock, rightAnchor,
    //      Horizontal) makes the right pane span the entire height —
    //      crucial that this runs BEFORE the vertical splits, because
    //      after those splits mainDock's space is only a thin top-third
    //      strip and a horizontal split would land the matrices in the
    //      top-right rather than the full right half.
    //   3. Tabify the second matrix on top of the first.
    //   4. Stack the left column vertically: Cluster Features (mainDock)
    //      top, Waveforms middle, Auto-correlogram bottom.
    //
    // Tolerates missing docks — when called from a plain OVERVIEW
    // constructor, no matrices are tracked yet so step 2/3 are skipped
    // and the result is just the vertical-stack left column.

    // Step 1 — reset.
    addDockWidget(Qt::TopDockWidgetArea, mainDock);
    if (overviewWaveformDock)
        addDockWidget(Qt::TopDockWidgetArea, overviewWaveformDock);
    if (overviewCorrelationDock)
        addDockWidget(Qt::TopDockWidgetArea, overviewCorrelationDock);
    for (QDockWidget* d : overviewTabbedDocks())
        addDockWidget(Qt::TopDockWidgetArea, d);

    // Step 2 — carve the right pane (full window height) BEFORE any
    // vertical splits.  Pick whichever tabbed dock exists as the anchor.
    const QList<QDockWidget*> tabbed = overviewTabbedDocks();
    QDockWidget* rightAnchor = tabbed.isEmpty() ? nullptr : tabbed.first();
    if (rightAnchor) {
        splitDockWidget(mainDock, rightAnchor, Qt::Horizontal);
    }

    // Step 3 — tabify the rest of the right-hand docks on top of the first so
    // they share a single frame with tabs at the bottom (matrices in canonical
    // order, then the trace tab last).
    for (int i = 1; i < tabbed.size(); ++i)
        tabifyDockWidget(tabbed.first(), tabbed.at(i));
    if (!tabbed.isEmpty()) {
        // Front-tab is the first dock in canonical order (the Error Matrix
        // when it is open) — the cluster-quality review workflow reads errors
        // first, then steps through the rest (including the trace tab) with "E".
        tabbed.first()->raise();
    }

    // Step 4 — stack the left column vertically.  Each call splits the
    // anchor dock's space, so the order builds a top-to-bottom chain:
    //   mainDock  →  waveforms below mainDock
    //   waveforms →  correlations below waveforms
    if (overviewWaveformDock) {
        splitDockWidget(mainDock, overviewWaveformDock, Qt::Vertical);
    }
    if (overviewWaveformDock && overviewCorrelationDock) {
        splitDockWidget(overviewWaveformDock,
                        overviewCorrelationDock,
                        Qt::Vertical);
    }

    // Step 5 — proportions, deferred to the next event-loop iteration
    // because resizeDocks() may not be applied correctly before the
    // QMainWindow's layout is activated (Qt docs warning), and the
    // constructor path is pre-show.  Using `this` as the singleShot
    // context object makes Qt skip the call if the view is destroyed
    // first, so no extra QPointer guard is needed.  Member QPointers are
    // re-checked inside the lambda because a dock could have been closed
    // between scheduling and firing.
    QTimer::singleShot(0, this, [this]() {
        // Horizontal 45/55 split between the left column (anchored on
        // mainDock) and the right matrix pane.  Pixel values are sized
        // close to a typical Klusters window so the relative-weight
        // fallback for the un-allocated space lands on the intended
        // ratio even when child min-sizes consume some of the budget.
        const QList<QDockWidget*> rTabbed = overviewTabbedDocks();
        QDockWidget* rDock = rTabbed.isEmpty() ? nullptr : rTabbed.first();
        if (rDock) {
            resizeDocks({mainDock, rDock}, {450, 550}, Qt::Horizontal);
        }

        // Equal vertical thirds for the left column.
        QList<QDockWidget*> column;
        column << mainDock;
        if (overviewWaveformDock)
            column << overviewWaveformDock.data();
        if (overviewCorrelationDock)
            column << overviewCorrelationDock.data();
        if (column.size() >= 2) {
            QList<int> sizes;
            for (int i = 0; i < column.size(); ++i) sizes << 300;
            resizeDocks(column, sizes, Qt::Vertical);
        }
    });
}


void KlustersView::update(KlustersView* pSender){
    if(pSender != this)
        repaint();
}

void KlustersView::forceClusterRefresh(int clusterId)
{
    // Only refresh if the cluster is actually shown in this view.
    if (!shownClusters->contains(clusterId))
        return;

    // Emitting spikesAddedToCluster forces every sub-view widget to:
    //   WaveformView:    set drawContentsMode = REDRAW, askForWaveformInformation()
    //   CorrelationView: set drawContentsMode = REDRAW, askForCorrelograms()
    //   ClusterView:     addClusterToUpdate() + redraw()
    // This is the same signal fired by grouping/deletion operations, so all
    // the normal cache-miss + thread-launch paths are exercised.
    emit spikesAddedToCluster(clusterId, true);
}

void KlustersView::shownRowsChanged()
{
    for (ViewWidget* w : getViewList())
        if (ClusterView* cv = qobject_cast<ClusterView*>(w)) cv->shownRowsChanged();
    // The trace view colours a cluster's spikes: it asks for them again.
    for (TraceWidget* t : findChildren<TraceWidget*>()) t->updateClusterData(true);
}

void KlustersView::stopAllViewThreads()
{
    // Standard ViewWidget descendants (WaveformView, etc.) — covered by
    // the ViewWidget::stopRunningThreads virtual.
    const QList<ViewWidget*>& widgets = getViewList();
    for (ViewWidget* w : widgets)
        w->stopRunningThreads();

    // TemplateMatrixView is NOT a ViewWidget — it inherits directly from
    // QWidget and lives only as a dock widget child of this KlustersView,
    // so the iteration above misses it.  Walk the QObject tree to find
    // any TemplateMatrixView instance(s) and quiesce their internal
    // threads (TemplateMatrixThread + PairXcorrThread, both of which
    // fopen/fread .spk.pending directly).  Without this, nudge /
    // realign writes to .spk.pending race with in-flight matrix-thread
    // reads — visible symptom is a subset of cluster spikes appearing
    // corrupted after a nudge.
    const QList<TemplateMatrixView*> tmvs =
        findChildren<TemplateMatrixView*>();
    for (TemplateMatrixView* tmv : tmvs)
        tmv->stopRunningThreadsSync();

    // ResidualMatrixView is likewise a plain QWidget dock child (not a
    // ViewWidget), and its ResidualMatrixThread fopen/freads .spk directly,
    // so it needs the same synchronous quiesce before .spk.pending writes.
    const QList<ResidualMatrixView*> rmvs =
        findChildren<ResidualMatrixView*>();
    for (ResidualMatrixView* rmv : rmvs)
        rmv->stopRunningThreadsSync();

    // DriftMatrixView: same story again — plain QWidget dock child whose
    // DriftMatrixThread reads .spk directly.
    const QList<DriftMatrixView*> dmvs =
        findChildren<DriftMatrixView*>();
    for (DriftMatrixView* dmv : dmvs)
        dmv->stopRunningThreadsSync();
}

void KlustersView::supersedeAllViewThreads()
{
    //Mirror of stopAllViewThreads() with the non-blocking variants — see
    //the header comment (epoch-snapshot step 6b).
    const QList<ViewWidget*>& widgets = getViewList();
    for (ViewWidget* w : widgets)
        w->supersedeRunningThreads();

    const QList<TemplateMatrixView*> tmvs = findChildren<TemplateMatrixView*>();
    for (TemplateMatrixView* tmv : tmvs)
        tmv->supersedeRunningThreads();

    const QList<ResidualMatrixView*> rmvs = findChildren<ResidualMatrixView*>();
    for (ResidualMatrixView* rmv : rmvs)
        rmv->supersedeRunningThreads();

    const QList<DriftMatrixView*> dmvs = findChildren<DriftMatrixView*>();
    for (DriftMatrixView* dmv : dmvs)
        dmv->supersedeRunningThreads();
}

bool KlustersView::errorMatrixConsolidating() const{
    const QList<ErrorMatrixView*> emvs = findChildren<ErrorMatrixView*>();
    for(ErrorMatrixView* emv : emvs)
        if(emv && emv->isComputing()) return true;
    return false;
}

BaseFrame::Mode KlustersView::currentMode() const{
    // All cluster views in a display share one mode (see the mode-inheritance in
    // the view-creation path), so the first one is representative.
    for(ViewWidget* w : viewList){
        if(ClusterView* cv = qobject_cast<ClusterView*>(w)) return cv->getMode();
    }
    return BaseFrame::NONE;
}

void KlustersView::invalidateClusterDisplay(int clusterId)
{
    if (!shownClusters->contains(clusterId))
        return;

    // Step 1: supersede any in-flight jobs before launching new ones — no
    // wait needed, they read their captured snapshots (epoch-snapshot
    // step 6b); their late events fail the generation guards.
    supersedeAllViewThreads();

    // Step 2: tell ClusterView (scatter) to do a full REDRAW so old ghost
    // points at pre-nudge feature coordinates are erased, then call update()
    // so Qt actually schedules the repaint. Without update(), ClusterView
    // sits in REDRAW mode indefinitely because redraw() never calls update().
    QList<int> tmp{clusterId};
    emit spikesRemovedFromClusters(tmp, false);

    // Force an immediate repaint on every sub-view widget that is now in
    // REDRAW mode — covers ClusterView and any others.
    const QList<ViewWidget*>& widgets = getViewList();
    for (ViewWidget* w : widgets)
        w->update();

    // Step 3: relaunch WaveformThread/CorrelogramThread against updated data.
    emit spikesAddedToCluster(clusterId, true);
}

void KlustersView::print(QPrinter *pPrinter, const QString& filePath, bool whiteBackground)
{
    QPainter printPainter;

    const int width = pPrinter->width();
    const int height = pPrinter->height();
    printPainter.begin(pPrinter);


    QRect textRec = QRect(printPainter.viewport().left() + 5 ,printPainter.viewport().height() - 20,printPainter.viewport().width() - 5,20);
    QFont f("Helvetica",8);

    const int nbViews = viewList.count();
    for(int i = 0; i< nbViews; ++i) {
        if(i > 0)
            pPrinter->newPage();
        ViewWidget* widget = viewList.at(i);
        //Modify the viewport so the view will not draw on the legend
        QRect newViewport = QRect(printPainter.viewport().left(),printPainter.viewport().top(),printPainter.viewport().width(),printPainter.viewport().height());
        newViewport.setBottom(printPainter.viewport().bottom() - 20);
        printPainter.setViewport(newViewport);
        widget->print(printPainter,width,height,whiteBackground);
        printPainter.resetTransform();

        printPainter.setFont(f);
        printPainter.setPen(Qt::black);
        if(qobject_cast<ClusterView*>(widget)){
            ClusterView* clusterView = static_cast<ClusterView*>(widget);
            printPainter.drawText(textRec,Qt::AlignLeft | Qt::AlignVCenter,tr("File: %1      Features: %2,%3").arg(filePath).arg(clusterView->getDimensionX()).arg(clusterView->getDimensionY()));
        } else if(qobject_cast<WaveformView*>(widget)) {
            if(inTimeFrameMode){
                printPainter.drawText(textRec,Qt::AlignLeft | Qt::AlignVCenter,tr("File: %1      Start Time: %2 s, Duration: %3 s").arg(filePath).arg(startTime).arg(timeWindow));
            } else {
                printPainter.drawText(textRec,Qt::AlignLeft | Qt::AlignVCenter,tr("File: %1      Number of Waveforms: %2").arg(filePath).arg(nbSpkToDisplay));
            }
        } else if(qobject_cast<CorrelationView*>(widget)) {
            QString scaleType;
            switch(correlationScale){
            case Data::RAW :
                scaleType = tr("Uniform Scale");
                break;
            case Data::MAX :
                scaleType =tr("Scale by Maximum");
                break;
            case Data::SHOULDER :
                scaleType = tr("Scale by Asymptote");
                break;
            }
            printPainter.drawText(textRec,Qt::AlignLeft | Qt::AlignVCenter,tr("File: %1      %2, Duration: %3 ms, Bin Size: %4 ms").arg(filePath).arg(scaleType).arg(correlogramTimeFrame/2).arg(binSize));
        } else if(qobject_cast<ErrorMatrixView*>(widget)){
            printPainter.drawText(textRec,Qt::AlignLeft | Qt::AlignVCenter,tr("File: %1").arg(filePath));
        }

    }

    //Print the trace view if exists
    if(isThereTraceView){
        pPrinter->newPage();
        printPainter.resetTransform();
        //Print the TraceView
        traceWidget->print(printPainter,width,height,filePath,whiteBackground);
    }

    printPainter.end();
}

void  KlustersView::clusterDockClosed(QObject *clusterView){
    viewList.removeAll(static_cast<ViewWidget*>(clusterView));
    //the clusterView to be removed is the last one
    if(viewCounter["ClusterView"] == 1){
        viewCounter.remove("ClusterView");
        mainWindow.widgetRemovedFromDisplay(CLUSTERS);
        isThereClusterView = false;
        dimensionX = 1;
        dimensionY = 2;
    }
    else viewCounter["ClusterView"]--;

    //Update the spineboxes with the dimensions of the first ClusterView found
    int nbViews = viewList.count();
    for(int i = 0; i< nbViews; i++) {
        ViewWidget* viewWidget = viewList.at(i);

        if(qobject_cast<ClusterView*>(viewWidget)){
            dimensionX = dynamic_cast<ClusterView*>(viewWidget)->getDimensionX();
            dimensionY = dynamic_cast<ClusterView*>(viewWidget)->getDimensionY();
            mainWindow.updateDimensionSpinBoxes(dimensionX,dimensionY);
            QObject::disconnect(this, &KlustersView::updatedDimensions, nullptr, nullptr);
            connect(this,&KlustersView::updatedDimensions,viewWidget, &ViewWidget::updatedDimensions);
            break;
        }
    }
}

void KlustersView::waveformDockClosed(QObject* waveformView){
    QApplication::restoreOverrideCursor();//Clear any previous overrided coming from this function.
    viewList.removeAll(static_cast<ViewWidget*>(waveformView));

    //For the time being only one WaveformView is allowed in a single View, but in the
    //future who knows ;0). This counter will make it easier to allow multiple WaveformView.
    if(viewCounter["WaveformView"] == 1){
        viewCounter.remove("WaveformView");
        mainWindow.widgetRemovedFromDisplay(WAVEFORMS);
        isThereWaveformView = false;
    }
    else
        viewCounter["WaveformView"]--;
}

void KlustersView::correlogramDockClosed(QObject* correlogramView){

    QApplication::restoreOverrideCursor();//Clear any previous overrided coming from this function.
    viewList.removeAll(static_cast<ViewWidget*>(correlogramView));

    if(viewCounter["CorrelationView"] == 1){
        viewCounter.remove("CorrelationView");
        mainWindow.widgetRemovedFromDisplay(CORRELATIONS);
        isThereCorrelationView = false;
        binSize = 1;
        correlogramTimeFrame = 61;
        correlationScale = Data::MAX;
        shoulderLine = true;
    }
    else viewCounter["CorrelationView"]--;

    //Update the correlogramView variables with the variables of the first correlogramView found
    int nbViews = viewList.count();
    for(int i = 0; i< nbViews; i++) {
        ViewWidget* viewWidget = viewList.at(i);
        if(qobject_cast<CorrelationView*>(viewWidget)){
            binSize = static_cast<CorrelationView*>(viewWidget)->getBinSize();
            correlogramTimeFrame = dynamic_cast<CorrelationView*>(viewWidget)->getTimeWindow();
            correlationScale = dynamic_cast<CorrelationView*>(viewWidget)->getScaleMode();
            shoulderLine = dynamic_cast<CorrelationView*>(viewWidget)->isShoulderLine();
            mainWindow.updateCorrelogramViewVariables(binSize,correlogramTimeFrame,shoulderLine,correlationScale);
            updateCorrelogramConnections(viewWidget);
            break;
        }
    }
}

void KlustersView::errorMatrixDockClosed(QObject* errorMatrixView){
    QApplication::restoreOverrideCursor();//Clear any previous overrided coming from this function.

    viewList.removeAll(static_cast<ViewWidget*>(errorMatrixView));
    mainWindow.widgetRemovedFromDisplay(ERROR_MATRIX);
    isThereErrorMatrixView = false;
        isThereTemplateMatrixView = false;
}

void KlustersView::templateMatrixDockClosed(QObject*){
    isThereTemplateMatrixView = false;
}

void KlustersView::residualMatrixDockClosed(QObject*){
    isThereResidualMatrixView = false;
}

void KlustersView::driftMatrixDockClosed(QObject*){
    isThereDriftMatrixView = false;
}

void KlustersView::traceDockClosed(QObject* /*traceWidget*/){
    if(viewCounter["TraceView"] == 1){
        viewCounter.remove("TraceView");
        mainWindow.widgetRemovedFromDisplay(TRACES);
        isThereTraceView = false;
    }
    else viewCounter["TraceView"]--;
}

bool KlustersView::eventFilter(QObject* object,QEvent* event){

    if((event->type() == QEvent::MouseButtonPress) && (!qobject_cast<KlustersView*>(object))){
        //Check if the user has selected a dockWidget containing a ClusterView. If so
        //update the dimension spin boxes to reflect the current ClusterView dimensions
        // and make the ClusterView the only view connected to the signal of update of the spin boxes.
        if(qobject_cast<QDockWidget*>(object)){
            QWidget* widget = dynamic_cast<QDockWidget*>(object)->widget();
            if(qobject_cast<ClusterView*>(widget)){
                int nbViews = viewList.count();
                for(int i = 0; i< nbViews; i++) {
                    ViewWidget* viewWidget = viewList.at(i);
                    if(qobject_cast<ClusterView*>(viewWidget) && (widget == viewWidget)){
                        dimensionX = dynamic_cast<ClusterView*>(viewWidget)->getDimensionX();
                        dimensionY = dynamic_cast<ClusterView*>(viewWidget)->getDimensionY();
                        mainWindow.updateDimensionSpinBoxes(dimensionX,dimensionY);
                        QObject::disconnect(this, &KlustersView::updatedDimensions, nullptr, nullptr);
                        connect(this,&KlustersView::updatedDimensions,viewWidget, &ViewWidget::updatedDimensions);
                        return DockArea::eventFilter(object,event);
                    }
                }
            }
            //Check if the user has selected a dockWidget containing a CorrelationView. If so
            //update the bin size and duration boxes to reflect the current CorrelationView values and make the CorrelationView
            // the only view connected to the signal of update of the boxes.
            if(qobject_cast<CorrelationView*>(widget)){
                int nbViews = viewList.count();
                for(int i = 0; i< nbViews; i++) {
                    ViewWidget* viewWidget = viewList.at(i);
                    if(qobject_cast<CorrelationView*>(viewWidget) && (widget == viewWidget)){
                        binSize = dynamic_cast<CorrelationView*>(viewWidget)->getBinSize();
                        correlogramTimeFrame = dynamic_cast<CorrelationView*>(viewWidget)->getTimeWindow();
                        correlationScale = dynamic_cast<CorrelationView*>(viewWidget)->getScaleMode();
                        shoulderLine = dynamic_cast<CorrelationView*>(viewWidget)->isShoulderLine();
                        mainWindow.updateCorrelogramViewVariables(binSize,correlogramTimeFrame,shoulderLine,correlationScale);
                        updateCorrelogramConnections(viewWidget);
                        return DockArea::eventFilter(object,event);
                    }
                }
            }
        }

        //If the view on which the user has clicked is a ClusterView do the following:
        // * update the dimension spin boxes to reflect the current ClusterView dimensions
        //   and make the ClusterView the only view connected to the signal of update of the spin boxes.
        // * if a polygon is been drawn do not interpret the right click as an
        //   inquiery for the add View popupmenu.
        if(qobject_cast<ClusterView*>(object)){
            int nbViews = viewList.count();
            for(int i = 0; i< nbViews; i++) {
                ViewWidget* widget = viewList.at(i);

                if(qobject_cast<ClusterView*>(widget) && (object == widget)){
                    dimensionX = dynamic_cast<ClusterView*>(widget)->getDimensionX();
                    dimensionY = dynamic_cast<ClusterView*>(widget)->getDimensionY();
                    mainWindow.updateDimensionSpinBoxes(dimensionX,dimensionY);
                    QObject::disconnect(this, &KlustersView::updatedDimensions, nullptr, nullptr);
                    connect(this,&KlustersView::updatedDimensions,widget, &ViewWidget::updatedDimensions);
                    bool inProcess = dynamic_cast<ClusterView*>(widget)->isASelectionInProcess();
                    if(inProcess) return DockArea::eventFilter(object,event);
                }
            }
        }

        //Check if the user has selected a dockWidget containing a CorrelationView. If so
        //update the bin size and duration boxes to reflect the current CorrelationView values and make the CorrelationView
        // the only view connected to the signal of update of the boxes.
        if(qobject_cast<CorrelationView*>(object)){
            int nbViews = viewList.count();
            for(int i = 0; i< nbViews; i++) {
                ViewWidget* viewWidget = viewList.at(i);
                if(qobject_cast<CorrelationView*>(viewWidget) && (object == viewWidget)){
                    binSize = dynamic_cast<CorrelationView*>(viewWidget)->getBinSize();
                    correlogramTimeFrame = dynamic_cast<CorrelationView*>(viewWidget)->getTimeWindow();
                    correlationScale = dynamic_cast<CorrelationView*>(viewWidget)->getScaleMode();
                    shoulderLine = dynamic_cast<CorrelationView*>(viewWidget)->isShoulderLine();
                    mainWindow.updateCorrelogramViewVariables(binSize,correlogramTimeFrame,shoulderLine,correlationScale);
                    updateCorrelogramConnections(viewWidget);
                }
            }
        }
        // WHO GETS THE MENU: any non-dock object this filter is installed on
        // takes the first (empty) branch and falls through to the right-click
        // popup below -- installEventFilter at the creation site is the real
        // gate, not the cast chain here.  All four curation matrices install
        // it on their VIEW widgets (the docks take the final else: no menu).
        // The else-if casts below are only reachable for docks, where they all
        // fail; they are kept as the historical roster, not as the gate.
        //QWidget* widget;
        if(!qobject_cast<QDockWidget*>(object)) {
            //widget = dynamic_cast<QDockWidget*>(object)->widget();
        } else if(qobject_cast<ClusterView*>(object) ||
                  qobject_cast<WaveformView*>(object) ||
                  qobject_cast<CorrelationView*>(object) ||
                  qobject_cast<ErrorMatrixView*>(object) ||
                  qobject_cast<TraceWidget*>(object)) {
            //widget = dynamic_cast<QWidget*>(object);
        //if the object is a TraceView take its container the TraceWidget
        } else if(qobject_cast<TraceView*>(object)) {
            //widget = traceWidget;
        } else {
            return DockArea::eventFilter(object,event);    // standard event processing
        }

        QMouseEvent* mouseEvent = dynamic_cast<QMouseEvent*>(event);
        // A press on a display's dock container (the inner QMainWindow that owns the
        // panels: their title bars and separators) is not a press on a view.  Leave a
        // right-click there to Qt, whose context menu on a title bar is the panel
        // show/hide list (how a closed panel comes back).  Handling it here opened
        // our menu as well, and then Qt's on top of it.
        if(mouseEvent->button() == Qt::RightButton && qobject_cast<QMainWindow*>(object))
            return DockArea::eventFilter(object,event);
        if(mouseEvent->button() == Qt::RightButton){
            // A right press that the input registry binds (Right -> app.radialMenu,
            // or Right -> cluster.lassoUndoVertex while a lasso is being drawn, which
            // outranks it) belongs to that command, so run it here.  Dispatching from
            // the filter rather than passing the press on means every view that carries
            // this filter gets it, including those whose mousePressEvent never consults
            // the registry (TraceWidget).  Unbound right presses keep the Sort Clusters
            // popup below (e.g. after app.radialMenu is rebound away from Right).
            if(auto* w = qobject_cast<QWidget*>(object))
                if(input::dispatch(w, event)) return true;
            // The lineage overlay (Shift+E) owns the right-click while it is engaged:
            // its own context menu adds drift/adapt/collision nodes and splits/commits
            // the region.  This filter runs BEFORE ClusterView::mousePressEvent, so
            // without this guard the Sort Clusters popup always shadows the lineage
            // menu.  Let the press through to the ClusterView's own handler instead.
            if(ClusterView* cvOverlay = qobject_cast<ClusterView*>(object);
               cvOverlay && cvOverlay->lineageOverlayActive())
                return DockArea::eventFilter(object,event);
            //Create the popmenu: the cluster-sorting options.  Reuse the main
            //window's "Sort Clusters" actions directly, so each item carries its
            //own text, enabled state, and triggered() connection -- selecting one
            //runs its slot with no extra dispatch here.  (View creation remains on
            //the Display menu.)
            QMenu menu(tr("Sort Clusters"),this);
            QWidgetAction *act = new QWidgetAction(&menu);
            QLabel *lab = new QLabel(tr("Sort Clusters"));
            lab->setAlignment(Qt::AlignCenter);
            act->setDefaultWidget(lab);
            menu.addAction(act);
            menu.addSeparator();
            const QList<QAction*> sortActions = mainWindow.clusterSortActions();
            for(QAction* sortAction : sortActions)
                menu.addAction(sortAction);

            menu.setMouseTracking(true);
            menu.exec(QCursor::pos());
            return true;
        }
        else return DockArea::eventFilter(object,event);    // standard event processing
    }
    else return DockArea::eventFilter(object,event);    // standard event processing

}

namespace {
// Connect every curation matrix of type T in this display to the strip-cell
// handler (idempotent via UniqueConnection, so repeated pushes never double up)
// and push the current template columns.  Factors the four identical per-view
// blocks setMatrixTemplateColumns used to repeat (§11.5, audit D5).  T is any of
// the four matrix views: each declares templateCellActivated(int,int) and
// setTemplateColumns(const std::vector<MatrixTemplateCol>&).
template <class T>
void pushTemplateColumnsTo(KlustersView* self, const std::vector<MatrixTemplateCol>& cols)
{
    const QList<T*> views = self->findChildren<T*>();
    for (T* v : views) {
        QObject::connect(v, &T::templateCellActivated,
                         self, &KlustersView::onTemplateCellActivated, Qt::UniqueConnection);
        v->setTemplateColumns(cols);
    }
}
} // namespace

void KlustersView::setMatrixTemplateColumns(const std::vector<MatrixTemplateCol>& cols)
{
    // Forward to every curation matrix in this display.  The template/residual/drift
    // matrices compute a real cluster×template value; the error matrix greys them
    // (no mean-waveform statistic).  All share the same setTemplateColumns API and
    // all emit templateCellActivated on a strip-cell click.
    pushTemplateColumnsTo<TemplateMatrixView>(this, cols);
    pushTemplateColumnsTo<ErrorMatrixView>(this, cols);
    pushTemplateColumnsTo<DriftMatrixView>(this, cols);
    pushTemplateColumnsTo<ResidualMatrixView>(this, cols);
}

void KlustersView::onTemplateCellActivated(int clusterId, int node)
{
    // A click on one of the extra marked-node template rows/columns: select the
    // cell's cluster (so its waveforms come up) and tell the ClusterView to overlay
    // ONLY that node's template.  clusterId < 0 is the template×template corner —
    // nothing to select, but still focus the node.
    if (clusterId >= 0) {
        QList<int> one;
        one << clusterId;
        doc.selectFromMatrix(one);
    }
    const QList<ClusterView*> cvs = findChildren<ClusterView*>();
    for (ClusterView* cv : cvs) cv->overlaySingleNode(node);
}

void KlustersView::onTraceClusterActivated(long recordingSample, bool extend)
{
    // A normal-cursor click in a trace view reported the absolute recording-unit sample it landed
    // on.  Search the FULL spike set — the feature table's time dimension — across ALL clusters
    // for the spike closest in time (not just the handful overlaid on the current trace window),
    // and, if it is close enough, select its cluster with the same scope-aware primitives the
    // matrix views use: selectFromMatrix REPLACES the shown selection (highlight), addFromMatrix
    // EXTENDS it (mark).
    long nearestTime = 0, delta = -1, scanned = 0;
    const int clusterId = doc.clusterOfSpikeNearestTime(recordingSample, &nearestTime, &delta, &scanned);

    // Tolerance: a spike's stored time is its waveform peak, but the user clicks anywhere on the
    // drawn waveform, so accept a hit within the full waveform footprint (samples before + after
    // the peak), with a one-sample floor.
    const long tol = qMax(1L, static_cast<long>(doc.getNbSamplesBeforePeak() + doc.getNbSamplesAfterPeak()));
    const bool hit = (clusterId >= 0 && delta >= 0 && delta <= tol);

    // Diagnostic: show the clicked sample/time and the nearest spike's sample/time so the two can
    // be compared (and whether a selection was made).
    if (appStatusBar) {
        const double rate = doc.getSamplingRate();
        const double msPerSample = (rate > 0.0) ? 1000.0 / rate : 0.0;
        QString msg;
        if (scanned == 0) {
            msg = tr("spike-pick: click smp %1 (t≈%2 ms) — the clustering has no spikes")
                      .arg(recordingSample).arg(recordingSample * msPerSample, 0, 'f', 2);
        } else {
            msg = tr("spike-pick: click smp %1 (t≈%2 ms) | %3 spk scanned | nearest clu %4 smp %5 "
                     "(t≈%6 ms) Δ=%7 smp (≈%8 ms) | tol=%9 smp%10")
                      .arg(recordingSample).arg(recordingSample * msPerSample, 0, 'f', 2)
                      .arg(scanned).arg(clusterLabel(clusterId)).arg(nearestTime)
                      .arg(nearestTime * msPerSample, 0, 'f', 2)
                      .arg(delta).arg(delta * msPerSample, 0, 'f', 2)
                      .arg(tol).arg(hit ? (extend ? tr(" → MARKED") : tr(" → SELECTED")) : QString());
        }
        appStatusBar->showMessage(msg, 8000);
    }

    if (!hit) return;
    QList<int> one;
    one << clusterId;
    if (extend) doc.addFromMatrix(one);
    else        doc.selectFromMatrix(one);
}

void KlustersView::showNextCluster(){
    // With a selection, browse the selected clusters' next spike (the provider-backed path in
    // the trace).  With NO selection, walk the global spike res instead — scroll to the next
    // spike of any cluster, with no overlay and no selection.
    if(!clusters().isEmpty()){ emit nextCluster(); return; }
    browseToAdjacentSpike(true);
}

void KlustersView::showPreviousCluster(){
    if(!clusters().isEmpty()){ emit previousCluster(); return; }
    browseToAdjacentSpike(false);
}

void KlustersView::browseToAdjacentSpike(bool forward){
    if(!traceWidget) return;                       // only meaningful with a trace view
    const double rate = doc.getSamplingRate();
    if(rate <= 0.0) return;
    // startTime is the trace window start in ms, kept live by setStartAndDuration; convert to
    // recording-unit samples to query the global res.  moveToTime positions the window start at
    // the target, so stepping strictly after / before the current start advances one spike.
    const long curSample = static_cast<long>(static_cast<double>(startTime) * rate / 1000.0 + 0.5);
    const long target = forward ? doc.nextSpikeTimeAfter(curSample)
                                : doc.previousSpikeTimeBefore(curSample);
    if(target < 0) return;                         // no spike in that direction
    const long ms = static_cast<long>(static_cast<double>(target) * 1000.0 / rate + 0.5);
    traceWidget->moveToTime(ms);
}

void KlustersView::closeEvent(QCloseEvent* /*e*/){

    // DO NOT CALL QWidget::closeEvent(e) here !!
    // This will accept the closing by QCloseEvent::accept() by default.
    // The installed eventFilter() in KlustersApp takes care for closing the widget
    // or ignoring the close event

}

bool KlustersView::addView(DisplayType displayType, const QColor &backgroundColor, QStatusBar* statusBar, int timeInterval, int maxAmplitude, const QList<int>& positions){

    //Enable docking abilities
    QDockWidget* clusters;
    QDockWidget* waveforms;
    QDockWidget* correlations;
    QDockWidget* errorMatrix;
    QDockWidget* templateMatrix;
    QDockWidget* residualMatrix;
    QDockWidget* driftMatrix;
    ViewWidget* clusterView;
    ViewWidget* waveformView;
    ViewWidget* correlationView;
    ViewWidget* errorMatrixView;
    QDockWidget* traces;
    QList<int> skippedChannels;

    bool newViewType = false;
    QString count;

    switch(displayType){
    case CLUSTERS:
    {
        if(!isThereClusterView){
            newViewType = true;
            viewCounter.insert("ClusterView",1);
        }
        else viewCounter["ClusterView"]++;

        isThereClusterView = true;
        count = QString::number(viewCounter["ClusterView"]);

        clusters = new QDockWidget(tr("Cluster Features"));
        clusters->setAttribute(Qt::WA_DeleteOnClose, true);
        clusters->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
                //createDockWidget(count.prepend("ClusterView"), QPixmap(), 0L, doc.documentName(), doc.documentName());
        clusters->setWidget(new ClusterView(doc,*this,backgroundColor,timeInterval,statusBar,clusters));
        clusterView = static_cast<ViewWidget*>(clusters->widget());
        viewList.append(clusterView);
        clusterView->installEventFilter(this);//To enable right click popup menu
        clusters->installEventFilter(this);
        addDockWidget(Qt::BottomDockWidgetArea,clusters);
        //Make the new ClusterView the only view connected to the signal of update of the spin boxes.
        //To do so disconnect all the other clusterViews connected, the actual connection for the current view is done in setConnections.
        QObject::disconnect(this, &KlustersView::updatedDimensions, nullptr, nullptr);

        setConnections(CLUSTERS,clusterView,clusters);

        //Give to the new view the same mode than the other clusterviews
        if(!newViewType){
            int nbViews = viewList.count();
            for(int i = 0; i< nbViews; i++) {
                ViewWidget* viewWidget = viewList.at(i);
                if(qobject_cast<ClusterView*>(viewWidget)){
                    clusterView->setMode(static_cast<ClusterView*>(viewWidget)->getMode());

                    break;
                }
            }
        }
    }
        break;
    case WAVEFORMS:
        if(!isThereWaveformView){
            newViewType = true;
            viewCounter.insert("WaveformView",1);
        } else {
            viewCounter["WaveformView"]++;
        }

        isThereWaveformView = true;
        count = QString::number(viewCounter["WaveformView"]);

        waveforms = new QDockWidget(tr("Waveforms"));
        waveforms->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
        waveforms->setAttribute(Qt::WA_DeleteOnClose, true);
                //createDockWidget(count.prepend("WaveformView"), QPixmap(), 0L, doc.documentName(), doc.documentName());
        waveforms->setWidget(new WaveformView(doc,*this,backgroundColor,maxAmplitude,positions,statusBar,waveforms,
                                              inTimeFrameMode,startTime,timeWindow,nbSpkToDisplay,overLayDisplay,meanDisplay));//assign the widget
        waveformView = dynamic_cast<ViewWidget*>(waveforms->widget());
        viewList.append(waveformView);
        waveformView->installEventFilter(this);//To enable right click popup menu
        waveforms->installEventFilter(this);
        addDockWidget(Qt::BottomDockWidgetArea,waveforms);
        setConnections(WAVEFORMS,waveformView,waveforms);
        break;
    case CORRELATIONS:
        if(!isThereCorrelationView){
            newViewType = true;
            viewCounter.insert("CorrelationView",1);
        }
        else  viewCounter["CorrelationView"]++;

        isThereCorrelationView = true;
        count = QString::number(viewCounter["CorrelationView"]);

        correlations = new QDockWidget(tr("Auto-correlogram"));
        correlations->setAttribute(Qt::WA_DeleteOnClose, true);
        correlations->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);

                //createDockWidget(count.prepend("CorrelationView"), QPixmap(), 0L, doc.documentName(), doc.documentName());
        correlations->setWidget(new CorrelationView(doc,*this,backgroundColor,statusBar,correlations,correlationScale,binSize,correlogramTimeFrame,shoulderLine));//assign the widget
        correlationView = dynamic_cast<ViewWidget*>(correlations->widget());
        viewList.append(correlationView);
        correlationView->installEventFilter(this);//To enable right click popup menu
        correlations->installEventFilter(this);
        addDockWidget(Qt::BottomDockWidgetArea,correlations);
        //Make the new CorrelationView the only view connected to the signals.
        //To do so disconnect all the other CorrelationView connected, the actual connection for the current view is done in setConnections.
        QObject::disconnect(this, &KlustersView::updatedBinSizeAndTimeFrame, nullptr, nullptr);
        QObject::disconnect(this, &KlustersView::noScale, nullptr, nullptr);
        QObject::disconnect(this, &KlustersView::maxScale, nullptr, nullptr);
        QObject::disconnect(this, &KlustersView::shoulderScale, nullptr, nullptr);
        QObject::disconnect(this, &KlustersView::increaseAmplitudeofCorrelograms, nullptr, nullptr);
        QObject::disconnect(this, &KlustersView::decreaseAmplitudeofCorrelograms, nullptr, nullptr);
        QObject::disconnect(this, &KlustersView::setShoulderLine, nullptr, nullptr);

        setConnections(CORRELATIONS,correlationView,correlations);
        break;
    case ERROR_MATRIX:
        newViewType = true;
        isThereErrorMatrixView = true;

        errorMatrix = new QDockWidget(tr("Error Matrix"));
        errorMatrix->setAttribute(Qt::WA_DeleteOnClose, true);
        errorMatrix->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
        //createDockWidget("ErrorMatrix", QPixmap(), 0L, doc.documentName(), doc.documentName());
        errorMatrix->setWidget(new ErrorMatrixView(doc,*this,backgroundColor,statusBar,errorMatrix));//assign the widget
        errorMatrixView = dynamic_cast<ViewWidget*>(errorMatrix->widget());
        viewList.append(errorMatrixView);
        errorMatrixView->installEventFilter(this);//To enable right click popup menu
        errorMatrix->installEventFilter(this);
        // Matrices live on the right side and are tabified when both exist.
        // If a TemplateMatrix dock is already present, tabify with it so
        // the two share one tabbed pane on the right.
        addDockWidget(Qt::RightDockWidgetArea,errorMatrix);
        overviewErrorMatrixDock = errorMatrix;
        if (overviewTemplateMatrixDock) {
            tabifyDockWidget(overviewTemplateMatrixDock, errorMatrix);
        }
        setConnections(ERROR_MATRIX,errorMatrixView,errorMatrix);
        connectMatrixZoomSync();
        break;
    case TEMPLATE_MATRIX:
        newViewType = true;
        isThereTemplateMatrixView = true;
        templateMatrix = new QDockWidget(tr("Template Matrix"));
        templateMatrix->setAttribute(Qt::WA_DeleteOnClose, true);
        templateMatrix->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
        templateMatrix->setWidget(new TemplateMatrixView(doc,*this,backgroundColor,statusBar,templateMatrix));
        // The VIEW widget carries the right-click Sort Clusters popup (the
        // menu fires for any non-dock object this filter is installed on);
        // the dock install alone never pops it.
        templateMatrix->widget()->installEventFilter(this);
        templateMatrix->installEventFilter(this);
        addDockWidget(Qt::RightDockWidgetArea,templateMatrix);
        overviewTemplateMatrixDock = templateMatrix;
        if (overviewErrorMatrixDock) {
            tabifyDockWidget(overviewErrorMatrixDock, templateMatrix);
            // Keep the Error Matrix as the front tab — it's the one most
            // workflows start from (the U-shortcut updates both, but the
            // user reads from Error first then flips to Template).
            overviewErrorMatrixDock->raise();
        }
        setConnections(TEMPLATE_MATRIX,qobject_cast<TemplateMatrixView*>(templateMatrix->widget()),templateMatrix);
        connectMatrixZoomSync();
        break;
    case RESIDUAL_MATRIX:
        newViewType = true;
        isThereResidualMatrixView = true;
        residualMatrix = new QDockWidget(tr("Residual Matrix"));
        residualMatrix->setAttribute(Qt::WA_DeleteOnClose, true);
        residualMatrix->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
        residualMatrix->setWidget(new ResidualMatrixView(doc,*this,backgroundColor,statusBar,residualMatrix));
        // The VIEW widget carries the right-click Sort Clusters popup (see the
        // template-matrix site); the dock install alone never pops it.
        residualMatrix->widget()->installEventFilter(this);
        residualMatrix->installEventFilter(this);
        addDockWidget(Qt::RightDockWidgetArea,residualMatrix);
        overviewResidualMatrixDock = residualMatrix;
        // Tabify with whichever matrix dock already exists so the three share
        // one pane on the right; keep Error (or Template) as the front tab.
        if (overviewErrorMatrixDock) {
            tabifyDockWidget(overviewErrorMatrixDock, residualMatrix);
            overviewErrorMatrixDock->raise();
        } else if (overviewTemplateMatrixDock) {
            tabifyDockWidget(overviewTemplateMatrixDock, residualMatrix);
            overviewTemplateMatrixDock->raise();
        }
        setConnections(RESIDUAL_MATRIX,qobject_cast<ResidualMatrixView*>(residualMatrix->widget()),residualMatrix);
        connectMatrixZoomSync();
        break;
    case DRIFT_MATRIX:
        newViewType = true;
        isThereDriftMatrixView = true;
        driftMatrix = new QDockWidget(tr("Drift Matrix"));
        driftMatrix->setAttribute(Qt::WA_DeleteOnClose, true);
        driftMatrix->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
        driftMatrix->setWidget(new DriftMatrixView(doc,*this,backgroundColor,statusBar,driftMatrix));
        // The VIEW widget carries the right-click Sort Clusters popup (see the
        // template-matrix site); the dock install alone never pops it.
        driftMatrix->widget()->installEventFilter(this);
        driftMatrix->installEventFilter(this);
        addDockWidget(Qt::RightDockWidgetArea,driftMatrix);
        overviewDriftMatrixDock = driftMatrix;
        // Share the right-hand pane with whichever matrix dock already exists;
        // keep the existing one as the front tab.
        if (overviewErrorMatrixDock) {
            tabifyDockWidget(overviewErrorMatrixDock, driftMatrix);
            overviewErrorMatrixDock->raise();
        } else if (overviewTemplateMatrixDock) {
            tabifyDockWidget(overviewTemplateMatrixDock, driftMatrix);
            overviewTemplateMatrixDock->raise();
        } else if (overviewResidualMatrixDock) {
            tabifyDockWidget(overviewResidualMatrixDock, driftMatrix);
            overviewResidualMatrixDock->raise();
        }
        setConnections(DRIFT_MATRIX,qobject_cast<DriftMatrixView*>(driftMatrix->widget()),driftMatrix);
        connectMatrixZoomSync();
        break;
    case TRACES:
        if(!isThereTraceView){
            newViewType = true;
            viewCounter.insert("TraceView",1);
            if(!doc.isTracesProvider()) doc.createProviders();
        }
        else viewCounter["TraceView"]++;

        isThereTraceView = true;
        count = QString::number(viewCounter["TraceView"]);

        traces = new QDockWidget(tr("Traces"));
        traces->setAttribute(Qt::WA_DeleteOnClose, true);
        traces->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable);
                //createDockWidget(count.prepend("TraceView"), QPixmap(), 0L, doc.documentName(), doc.documentName());
        //the settings are : greyScale, no vertical lines nor rasters and waveforms, no labels displayed, no channel skipped.
        traces->setWidget(new TraceWidget(startingTime,duration,true,*doc.getTraceProvider(),false,false,false,
                                          true,labelsDisplay,doc.getCurrentChannels(),doc.getGain(),doc.getAcquisitionGain(),doc.channelColors(),
                                          doc.getDisplayGroupsChannels(),doc.getDisplayChannelsGroups(),offsets,gains,skippedChannels,traces,"traces",
                                          backgroundColor,statusBar,5));//assign the widget


        traceWidget = dynamic_cast<TraceWidget*>(traces->widget());

        //Set the list of the current view as the list of clusters to look up in the ClusterProvider.
        doc.getClustersProvider()->setClusterIdList(shownClusters);

        //Add the cluster provider to the TraceView
        traceWidget->addClusterProvider(doc.getClustersProvider(),doc.getClustersProvider()->getName(),&static_cast<ItemColors&>(doc.clusterColors()),                           true,*shownClusters,doc.getDisplayGroupsClusterFile(),doc.getChannelsSpikeGroups(),
                                        doc.getNbSamplesBeforePeak(),doc.getNbSamplesAfterPeak(),clustersToSkip);

        traces->installEventFilter(this);//To enable right click popup menu
        traceWidget->installEventFilter(this);
        addDockWidget(Qt::RightDockWidgetArea,traces);
        overviewTraceDock = traces;
        // Share the right-hand tabbed frame with the matrices, dropping in as the
        // last tab (after the Drift matrix) — overviewTabbedDocks() reports it last,
        // so applyOverviewLayout() re-tabifies it there and "E" cycles to it after
        // Drift.  Tabify onto whichever matrix already exists and keep it in front;
        // with no matrix present the trace simply takes the right pane on its own.
        if (overviewErrorMatrixDock)         { tabifyDockWidget(overviewErrorMatrixDock, traces);    overviewErrorMatrixDock->raise(); }
        else if (overviewTemplateMatrixDock) { tabifyDockWidget(overviewTemplateMatrixDock, traces); overviewTemplateMatrixDock->raise(); }
        else if (overviewResidualMatrixDock) { tabifyDockWidget(overviewResidualMatrixDock, traces); overviewResidualMatrixDock->raise(); }
        else if (overviewDriftMatrixDock)    { tabifyDockWidget(overviewDriftMatrixDock, traces);    overviewDriftMatrixDock->raise(); }
        setConnections(TRACES,traceWidget,traces);
        break;
    case OVERVIEW:
        break;
    case GROUPING_ASSISTANT_VIEW:
        break;
    case TEMPLATE_LIBRARY:
        break;      // a display of its own (the constructor), never added to another
    }

    return newViewType;
}

void KlustersView::updateDimensions(int dimX,int dimY){
    this->dimensionX = dimX;
    this->dimensionY = dimY;
    //Signal a change to the Widgets
    emit updatedDimensions(dimX,dimY);
}

void KlustersView::syncToolbarDimensions(){
    // Mirror the focus-sync path in eventFilter(): the toolbar reflects whichever
    // ClusterView is active, and the app's setter guards against feedback (isInit),
    // so a direct call cannot re-enter the view.  Used after a programmatic
    // dimension change that does not come from a user focus event.
    mainWindow.updateDimensionSpinBoxes(dimensionX,dimensionY);
}

void KlustersView::requestPinObliqueBasis(const QList<int>& ids){
    // The template library view asks to pin its selected units as the oblique
    // basis; the application resolves the active cluster view and validates.
    mainWindow.pinObliqueBasisFromTemplates(ids);
}

void KlustersView::requestTemplateRegen(){
    // The template library view asks to refresh the template waveform series
    // after a class-membership edit; the application reruns parent-template for
    // the marked units (all available spk variants).
    mainWindow.runTemplateGeneration();
}

void KlustersView::requestHighlightClassMembers(int col){
    // The template library view asks to highlight a template class's .eap members
    // in the active feature view; the application resolves the active cluster view.
    mainWindow.highlightTemplateClassMembers(col);
}


void KlustersView::shownClustersUpdate(const QList<int>& clustersToShow){
    //Try to minimize the number of clusters to draw
    QVector<int> clustersToRemove;
    
    //If a cluster already shown is not requested, remove it from the view
    QList<int>::iterator shownClustersIterator;
    for(shownClustersIterator = shownClusters->begin(); shownClustersIterator != shownClusters->end(); ++shownClustersIterator ){
        if(clustersToShow.contains(*shownClustersIterator) == 0){
            clustersToRemove.push_back(*shownClustersIterator);
        }
    }

    //Remove the clusters found previously from shownClusters
    removeClustersFromView(clustersToRemove,true);

    //If there is a cluster in clustersToShow which is not in shownClusters, add it to the view
    QList<int>::const_iterator clustersToShowIterator;
    for(clustersToShowIterator = clustersToShow.begin(); clustersToShowIterator != clustersToShow.end(); ++clustersToShowIterator ){
        if(shownClusters->contains(*clustersToShowIterator) == 0)
            addClusterToView(*clustersToShowIterator,true);
    }

    //Show all the enclosed widgets of the dockWindows.
    showAllWidgets();
}

void KlustersView::updateColors(bool active){
    ItemColors& clusterColors = doc.clusterColors();
    if(clusterColors.isColorChanged()){
        QList<int> colorChangedClusterList = clusterColors.colorChangedItemList();
        QList<int>::iterator iterator;
        for(iterator = colorChangedClusterList.begin(); iterator != colorChangedClusterList.end(); ++iterator ){
            if(shownClusters->contains(*iterator) != 0)
                singleColorUpdate(*iterator,active);
        }
    }
}

void KlustersView::groupedClustersUpdate(QList<int>& groupedClusters, int newClusterId,bool active){  
    bool isGroupedClustersInShownList = false;

    //If a cluster of the groupedClusters is in shownClusters list, remove it
    isGroupedClustersInShownList = clustersDeletionUpdate(groupedClusters,active);
    
    //If at least on cluster of the groupedClusters was in shownClusters list, add the new cluster to the list.
    if(isGroupedClustersInShownList){
        addClusterToView(newClusterId,active);
    }

    //Check if some clusters have had their color changed.
    // If so, update clusterUpdateList if needed
    updateColors(active);
}


bool KlustersView::clustersDeletionUpdate(QList<int>& deletedClusters,int destinationCluster,bool active){
    bool isAClusterRemoved = clustersDeletionUpdate(deletedClusters,active);

    //If the view contains the destinationCluster emit a notice of modification
    if(shownClusters->contains(destinationCluster) != 0){
        QList<int> modifiedcluster;
        modifiedcluster.append(destinationCluster);
        emit modifiedClusters(modifiedcluster,active,true);
    }

    return isAClusterRemoved;
}

bool KlustersView::clustersDeletionUpdate(QList<int>& deletedClusters,bool active){  
    QList<int> inView = clustersInView(deletedClusters);
    bool isAClusterRemoved = false;

    //the removedClustersUndoList have to be updated
    prepareUndo(inView);

    //If deletedClusters in not empty, this view is concerned by the modification
    if(!inView.isEmpty()){
        isAClusterRemoved = true;

        //If one of the clusters in deletedClusters is present in clustersShown list, remove it
        // and call removeClusterFromView on all the widgets
        QList<int>::iterator clustersToRemoveIterator;
        for(clustersToRemoveIterator = inView.begin(); clustersToRemoveIterator != inView.end(); ++clustersToRemoveIterator){
            removeClusterFromView(*clustersToRemoveIterator,active);
        }
    }

    //Check if some clusters have had their color changed.
    // If so, update clusterUpdateList if needed
    updateColors(active);

    return isAClusterRemoved;
}

void KlustersView::removeClusterFromView(int clusterId,bool active){
    shownClusters->removeAll(clusterId);
    emit clusterRemovedFromView(clusterId,active);
}

void KlustersView::removeClustersFromView(const QVector<int>& clusterIds, bool active){
    int size = clusterIds.size();
    for(int i = 0; i<size; ++i){
        shownClusters->removeAll(clusterIds[i]);
        emit clusterRemovedFromView(clusterIds[i],active);
    }
}

void KlustersView::addClusterToView(int clusterId,bool active){
    //Add the clusterId to the list of clusters shown and call addClusterToView on all the widgets
    shownClusters->append(clusterId);
    emit clusterAddedToView(clusterId,active);
}

void KlustersView::addNewClusterToView(QList<int>& fromClusters,int clusterId,QList<int>& emptiedClusters,bool active){  
    //List containing the clusters of this view which contained spikes of the newly created cluster
    QList<int> fromClustersInView = clustersInView(fromClusters);

    //the removedClustersUndoList have to be updated
    QList<int> emptiedClustersInView = clustersInView(emptiedClusters);
    prepareUndo(emptiedClustersInView);


    //If fromClustersInView in not empty, this view is concerned by the modification
    if(!fromClustersInView.isEmpty()){
        if(!emptiedClusters.isEmpty()){
            QList<int>::iterator clustersToRemoveIterator;
            for(clustersToRemoveIterator = emptiedClusters.begin(); clustersToRemoveIterator != emptiedClusters.end(); ++clustersToRemoveIterator ){
                removeClusterFromView(*clustersToRemoveIterator,active);
            }
        }

        shownClusters->append(clusterId);
        emit newClusterAddedToView(fromClustersInView,clusterId,active);
    }

    //Check if some clusters have had their color changed.
    // If so, update clusterUpdateList if needed
    updateColors(active);
}

void KlustersView::addNewClustersToView(QMap<int,int>& fromToNewClusterIds,QList<int>& emptiedClusters,bool active){
    //List containing the clusters of this view which contained spikes of the newly created cluster
    QList<int> fromClusters = fromToNewClusterIds.keys();
    QList<int> fromClustersInView = clustersInView(fromClusters);

    //the removedClustersUndoList have to be updated
    QList<int> emptiedClustersInView = clustersInView(emptiedClusters);
    prepareUndo(emptiedClustersInView);


    //If fromClustersInView in not empty, this view is concerned by the modification
    if(!fromClustersInView.isEmpty()){

        if(!emptiedClusters.isEmpty()){
            QList<int>::iterator clustersToRemoveIterator;
            for(clustersToRemoveIterator = emptiedClusters.begin(); clustersToRemoveIterator != emptiedClusters.end(); ++clustersToRemoveIterator ){
                removeClusterFromView(*clustersToRemoveIterator,active);
            }
        }

        emit modifiedClusters(fromClustersInView,active);

        QList<int>::iterator fromClusterIterator;
        for (fromClusterIterator = fromClustersInView.begin(); fromClusterIterator != fromClustersInView.end(); ++fromClusterIterator){
            int newClusterId = fromToNewClusterIds[*fromClusterIterator];
            shownClusters->append(newClusterId);
            emit newClusterAddedToView(newClusterId,active);
        }

    }

    //Check if some clusters have had their color changed.
    // If so, update clusterUpdateList if needed
    updateColors(active);
}


void KlustersView::addNewClustersToView(QList<int>& clustersToRecluster,QList<int>& reclusteredClusterList,bool active){

    //List containing the clusters of this view which contained recluster clusters
    QList<int> inView = clustersInView(clustersToRecluster);

    //the removedClustersUndoList have to be updated
    prepareUndo(inView);

    //If inView in not empty, this view is concerned by the modification
    if(!inView.isEmpty()){
        //prepareUndo(clustersToRecluster);

        QList<int>::iterator clustersToRemoveIterator;
        for(clustersToRemoveIterator = clustersToRecluster.begin(); clustersToRemoveIterator != clustersToRecluster.end(); ++clustersToRemoveIterator ){
            removeClusterFromView(*clustersToRemoveIterator,active);
        }

        QList<int>::iterator iterator;
        for (iterator = reclusteredClusterList.begin(); iterator != reclusteredClusterList.end(); ++iterator){
            shownClusters->append(*iterator);
            emit newClusterAddedToView(*iterator,active);
        }
    }
}


void KlustersView::removeSpikesFromClustersInView(QList<int>& fromClusters, int destinationClusterId,QList<int>& emptiedClusters,bool active){    
    //List containing the clusters of this view which contained spikes which were removed
    QList<int> fromClustersInView = clustersInView(fromClusters);

    //the removedClustersUndoList have to be updated
    QList<int> emptiedClustersInView = clustersInView(emptiedClusters);
    prepareUndo(emptiedClustersInView);

    //If fromClustersInView in not empty, this view is concerned by the modification
    if(!fromClustersInView.isEmpty()){

        if(!emptiedClusters.isEmpty()){
            QList<int>::iterator clustersToRemoveIterator;
            for(clustersToRemoveIterator = emptiedClusters.begin(); clustersToRemoveIterator != emptiedClusters.end(); ++clustersToRemoveIterator ){
                removeClusterFromView(*clustersToRemoveIterator,active);
            }
        }

        emit spikesRemovedFromClusters(fromClustersInView,active);
        if(shownClusters->contains(destinationClusterId) != 0)
            emit spikesAddedToCluster(destinationClusterId,active);
    }

    //If the view contains the destinationCluster emit a notice of modification
    else if(shownClusters->contains(destinationClusterId) != 0){
        emit spikesAddedToCluster(destinationClusterId,active);
    }

    //Check if some clusters have had their color changed.
    // If so, update clusterUpdateList if needed
    updateColors(active);
}

QList<int> KlustersView::clustersInView(QList<int>& clusterlist){
    //subset of clusterlist with the clusters of this view
    QList<int> clustersInViewList;

    QList<int>::iterator iterator;
    for (iterator = clusterlist.begin(); iterator != clusterlist.end(); ++iterator){
        if(shownClusters->contains(*iterator) != 0) 
            clustersInViewList.append(*iterator);
    }
    return clustersInViewList;
}

void KlustersView::prepareUndo(QList<int>* removedClustersTemp){
    //Store the current removedClusters in the undo list and make the temporary become the current one.
    removedClustersUndoList.prepend(removedClusters);
    removedClusters = removedClustersTemp;

    ++numberUndo;

    //if the number of undo has been reach remove the last elements in the undo list (first ones inserted)
    while(numberUndo > Data::undoLevelCap()){       // levels, not steps (Data::undoLevelCap)
        delete removedClustersUndoList.takeAt(numberUndo - 1);
        --numberUndo;
    }

    //Clear the redoList
    qDeleteAll(removedClustersRedoList);
    removedClustersRedoList.clear();
}

void KlustersView::prepareUndo(QList<int>& newlyRemovedClusters){   
    //Create a new shownClusters which will hold the new configuration
    QList<int>* removedClustersTemp = new QList<int>();
    QList<int>::iterator iterator;
    for (iterator = newlyRemovedClusters.begin(); iterator != newlyRemovedClusters.end(); ++iterator)
        removedClustersTemp->append(*iterator);

    prepareUndo(removedClustersTemp);
}

void KlustersView::nbUndoChangedCleaning(int newNbUndo){
    //if the new number of possible undo is smaller than the current one,
    // clean the undo/redo related variables.
    if(newNbUndo < nbUndo){
        //if the current number of undo is bigger than the new number of undo,
        // remove the last elements in the undo lists (first ones inserted).
        if(numberUndo > newNbUndo){
            while(numberUndo > newNbUndo){
                delete removedClustersUndoList.takeAt(numberUndo - 1);
                --numberUndo;
            }
            //Clear the redoList (was incorrectly clearing undoList -- copy-paste bug)
            qDeleteAll(removedClustersRedoList);
            removedClustersRedoList.clear();
        }
        //currentNbUndo < newNbUndo, check the redo list.
        else{
            //number of undo and redo must be <= new number of undo. Remove redo elements if need it.
            int currentNbRedo = removedClustersRedoList.count();
            if((currentNbRedo + numberUndo) > newNbUndo){
                while((currentNbRedo + numberUndo) > newNbUndo){
                    delete removedClustersRedoList.takeAt(currentNbRedo - 1);
                    currentNbRedo = removedClustersRedoList.count();
                }
            }
        }
    }
}

void KlustersView::addRemovedClusters(bool active){
    //If removedClustersUndoList is not empty, make the current removedClusters become the first element
    //of the removedClustersRedoList and the first element of the removedClustersUndoList become the current removedClusters.
    if(!removedClustersUndoList.isEmpty()){
        if(!removedClusters->isEmpty()){
            QList<int>::iterator newClusterIterator;
            for(newClusterIterator = removedClusters->begin(); newClusterIterator != removedClusters->end(); ++newClusterIterator){
                shownClusters->append(*newClusterIterator);
                emit newClusterAddedToView(*newClusterIterator,active);
            }
        }
        removedClustersRedoList.prepend(removedClusters);
        QList<int>* removedClustersTemp = removedClustersUndoList.takeAt(0);
        removedClusters =  removedClustersTemp;
    }
}

void KlustersView::undo(bool active){
    //add back the removed clusters
    addRemovedClusters(active);
    --numberUndo;
}

void KlustersView::undoAddedClusters(QList<int>& addedClusters,bool active){
    //If any of the clusters in addedClusters are present, remove them
    //add back the removed clusters
    addRemovedClusters(active);

    //List containing the clusters of this view which have to be removed
    QList<int> inView = clustersInView(addedClusters);

    if(!inView.isEmpty()){
        QList<int>::iterator clustersToRemoveIterator;
        for(clustersToRemoveIterator = inView.begin(); clustersToRemoveIterator != inView.end(); ++clustersToRemoveIterator){
            removeClusterFromView(*clustersToRemoveIterator,active);
        }
    }
    --numberUndo;
}

void KlustersView::undoModifiedClusters(QList<int>& updatedClusters,bool active){
    //add back the removed clusters
    addRemovedClusters(active);

    //If any of the clusters in modifiedClusters are present, update them

    //List containing the clusters of this view which have to be updated
    QList<int> inView = clustersInView(updatedClusters);
    if(!inView.isEmpty()){
        emit modifiedClustersUndo(inView,active);
    }
    --numberUndo;
}

void KlustersView::undo(QList<int>& addedClusters,QList<int>& updatedClusters,bool active){  
    //If any of the clusters in addedClusters are present, remove them.

    //List containing the clusters of this view which have to be removed
    QList<int> inView = clustersInView(addedClusters);
    if(!inView.isEmpty()){
        QList<int>::iterator clustersToRemoveIterator;
        for(clustersToRemoveIterator = inView.begin(); clustersToRemoveIterator != inView.end(); ++clustersToRemoveIterator){
            removeClusterFromView(*clustersToRemoveIterator,active);
        }
    }

    //add back the removed clusters
    addRemovedClusters(active);

    //If any of the clusters in modifiedClusters are present, update them
    //List containing the clusters of this view which have to be updated
    inView = clustersInView(updatedClusters);
    if(!inView.isEmpty()) emit modifiedClustersUndo(inView,active);

    --numberUndo;
}


bool KlustersView::removeUndoAddedClusters(bool active){
    bool isClustersRemoved = false;

    //If removedClustersRedoList is not empty, make the current removedClusters become the first element
    //of the removedClustersUndoList and the first element of the removedClustersRedoList become the current removedClusters.
    if(!removedClustersRedoList.isEmpty()){
        removedClustersUndoList.prepend(removedClusters);
        QList<int>* removedClustersTemp = removedClustersRedoList.takeAt(0);
        removedClusters =  removedClustersTemp;

        //List containing the clusters of this view which have to be removed
        QList<int> clustersToRemoveInView = clustersInView(*removedClusters);

        if(!clustersToRemoveInView.isEmpty()){
            isClustersRemoved = true;
            QList<int>::iterator deleteClusterIterator;
            for(deleteClusterIterator = clustersToRemoveInView.begin(); deleteClusterIterator != clustersToRemoveInView.end(); ++deleteClusterIterator){
                removeClusterFromView(*deleteClusterIterator,active);
            }
        }
    }
    return isClustersRemoved;
}


void KlustersView::removeDeletedClusters(bool active,QList<int>& clustersToDelete){
    //List containing the clusters of this view which have to be removed
    QList<int> clustersToRemoveInView = clustersInView(clustersToDelete);

    if(!clustersToRemoveInView.isEmpty()){
        QList<int>::iterator deleteClusterIterator;
        for(deleteClusterIterator = clustersToRemoveInView.begin(); deleteClusterIterator != clustersToRemoveInView.end(); ++deleteClusterIterator){
            removeClusterFromView(*deleteClusterIterator,active);
        }
    }
}

void KlustersView::redo(bool active,QList<int>& deletedClusters){
    removeDeletedClusters(active,deletedClusters);
    removeUndoAddedClusters(active);

    numberUndo++;
}

void KlustersView::redoAddedClusters(QList<int>& addedClusters,bool active,QList<int>& deletedClusters){     
    bool isClustersRemoved = removeUndoAddedClusters(active);
    removeDeletedClusters(active,deletedClusters);

    //Add back all the clusters contained in addedClusters if the view have had initially
    //clusters removed to enable the addition of clusters.
    if(isClustersRemoved){
        QList<int>::iterator newClusterIterator;
        for(newClusterIterator = addedClusters.begin(); newClusterIterator != addedClusters.end(); ++newClusterIterator){
            shownClusters->append(*newClusterIterator);

            emit newClusterAddedToView(*newClusterIterator,active);
        }
    }
    numberUndo++;
}

void KlustersView::redoModifiedClusters(QList<int>& updatedClusters,bool isModifiedByDeletion,bool active,QList<int>& deletedClusters){
    removeDeletedClusters(active,deletedClusters);
    removeUndoAddedClusters(active);

    //If any of the clusters in modifiedClusters are present, update them

    //List containing the clusters of this view which have to be updated
    QList<int> inView = clustersInView(updatedClusters);
    if(!inView.isEmpty())
        emit modifiedClusters(inView,active,isModifiedByDeletion);

    numberUndo++;
}

void KlustersView::redo(QList<int>& addedClusters,QList<int>& updatedClusters,bool isModifiedByDeletion,bool active,QList<int>& deletedClusters){
    removeDeletedClusters(active,deletedClusters);
    removeUndoAddedClusters(active);

    //if there are as many clusters added than updated,
    //the action was the creation of several clusters. In that case add back ony the clusters
    //corresponding to the clusters updated existing in the view.
    //The 2 lists are the keys and values of a previous map fromClusterId-new clusterId,
    //so they are order in correspondance.
    if(addedClusters.size() == updatedClusters.size()){
        QList<int> inView;
        QList<int>::iterator iterator;
        int index = 0;
        for (iterator = updatedClusters.begin(); iterator != updatedClusters.end(); ++iterator){
            if(shownClusters->contains(*iterator) != 0){
                inView.append(*iterator);
                shownClusters->append(addedClusters[index]);
                emit newClusterAddedToView(addedClusters[index],active);
            }
            ++index;
        }
        //If any of the clusters in modifiedClusters are present, update them
        if(!inView.isEmpty())
            emit modifiedClusters(inView,active,isModifiedByDeletion);
    }
    else{
        //If any of the clusters in modifiedClusters are present, update them
        //List containing the clusters of this view which have to be updated
        QList<int> inView = clustersInView(updatedClusters);
        if(!inView.isEmpty()) {
            //Add back all the clusters contained in addedClusters
            QList<int>::iterator newClusterIterator;
            for(newClusterIterator = addedClusters.begin(); newClusterIterator != addedClusters.end(); ++newClusterIterator){
                //If the clusters have been modified by deletion, that means that the clusters to add
                //can only be cluster 0 or cluster 1 which were added because they did not exit already.
                //In that case we do not want to add them back to the view.
                if(isModifiedByDeletion) 
                   continue;
                shownClusters->append(*newClusterIterator);
                emit newClusterAddedToView(*newClusterIterator,active);
            }
            emit modifiedClusters(inView,active,isModifiedByDeletion);
        }
    }
    numberUndo++;
}

void KlustersView::changeClusterIds(QMap<int,int>& clusterIds){
    QList<int>* shownClustersTemp = new QList<int>();

    // Update the clusterIds.  Use value(key, key) so a cluster id not
    // present in the map maps to itself (identity).  The previous
    // operator[] form returned 0 for missing keys AND mutated the
    // caller's map by inserting the missing key with a default value
    // — both of which were silent bugs for partial-rename callers
    // (any cluster not in the map would become cluster 0 = artifact).
    // Existing full-map callers (renumber / undoRenumbering build a
    // covering map) are unaffected by this change.
    for (int cid : *shownClusters)
        shownClustersTemp->append(clusterIds.value(cid, cid));

    delete shownClusters;
    shownClusters = shownClustersTemp;
}

void KlustersView::renumberClusters(QMap<int,int>& clusterIdsOldNew,bool active){
    //renumber the clusters
    changeClusterIds(clusterIdsOldNew);

    QList<int>* removedClustersTemp = new QList<int>();
    prepareUndo(removedClustersTemp);

    emit clustersRenumbered(active);
}



void KlustersView::undoRenumbering(QMap<int,int>& clusterIdsNewOld,bool active){
    //renumber the clusters
    changeClusterIds(clusterIdsNewOld);

    //add back the removed clusters
    addRemovedClusters(active);


    numberUndo--;

    emit clustersRenumbered(active);
}

void KlustersView::redoRenumbering(QMap<int,int>& clusterIdsOldNew,bool active){
    //renumber the clusters
    changeClusterIds(clusterIdsOldNew);

    removeUndoAddedClusters(active);

    ++numberUndo;

    emit clustersRenumbered(active);
}

bool KlustersView::isThreadsRunning() const{
    bool threadsRunning = false;
    int nbViews = viewList.count();
    for(int i = 0; i< nbViews; i++) {
        ViewWidget* widget = viewList.at(i);
        if(widget->isThreadsRunning()){
            threadsRunning = true;
            widget->willBeKilled();
        }
    }

    if(threadsRunning) return true;
    else return false;
}

QList< QList<int>* > KlustersView::getUndoList(){
    QList< QList<int>* > undoList;
    for(qsizetype i = 0; i<removedClustersUndoList.count();++i) {
        QList<int>* undoCopy = new QList<int>();
        const QList<int>* lst = removedClustersUndoList.at(i);
        for(int j= 0; j<lst->count();++j) {
            undoCopy->append(lst->at(j));
        }
        undoList.append(undoCopy);
    }

    return  undoList;
}

QList< QList<int>* >  KlustersView::getRedoList(){
    QList< QList<int>* > redoList;
    for(qsizetype i = 0; i<removedClustersRedoList.count();++i) {
        QList<int>* redoCopy = new QList<int>();
        const QList<int>* lst = removedClustersRedoList.at(i);
        for(int j= 0; j<lst->count();++j) {
            redoCopy->append(lst->at(j));
        }
        redoList.append(redoCopy);
    }

    return  redoList;
}

void KlustersView::setConnections(DisplayType displayType, QWidget* view,QDockWidget* /*dockWidget*/){
    //Connection(s) common to all widgets.
    connect(this, &KlustersView::updateContents, view, [view](){ view->update(); });

    //Each view type's wiring lives in its own helper below, which takes the already-cast
    //concrete receiver.  Casting once here (instead of re-casting on every connect) makes
    //every connect inside the helpers a compiler-checked pairing: a receiver of the wrong
    //type is a build error rather than a silent "connect(..., Unknown)" null-connect.
    if(displayType == CLUSTERS){
        ClusterView* clusterView = qobject_cast<ClusterView*>(view);
        connectSpikeViewCommon(clusterView);
        connectClusterView(clusterView);
    } else if(displayType == WAVEFORMS){
        WaveformView* waveformView = qobject_cast<WaveformView*>(view);
        connectSpikeViewCommon(waveformView);
        connectWaveformView(waveformView);
    } else if(displayType == CORRELATIONS){
        CorrelationView* correlationView = qobject_cast<CorrelationView*>(view);
        connectSpikeViewCommon(correlationView);
        connectCorrelationView(correlationView);
    } else if(displayType == ERROR_MATRIX){
        connectErrorMatrixView(qobject_cast<ErrorMatrixView*>(view));
    } else if(displayType == TEMPLATE_MATRIX){
        connectTemplateMatrixView(qobject_cast<TemplateMatrixView*>(view));
    } else if(displayType == RESIDUAL_MATRIX){
        connectResidualMatrixView(qobject_cast<ResidualMatrixView*>(view));
    } else if(displayType == DRIFT_MATRIX){
        connectDriftMatrixView(qobject_cast<DriftMatrixView*>(view));
    } else if(displayType == TRACES){
        connectTraceWidget(qobject_cast<TraceWidget*>(view));
    }
}

//Connections common to ClusterView, WaveformView and CorrelationView.
void KlustersView::connectSpikeViewCommon(ViewWidget* view){
    if(!view) return;
    connect(this, &KlustersView::singleColorUpdated, view, &ViewWidget::singleColorUpdate);
    connect(this, &KlustersView::clusterRemovedFromView, view, &ViewWidget::removeClusterFromView);
    connect(this, &KlustersView::clusterAddedToView, view, &ViewWidget::addClusterToView);
    connect(this, static_cast<void(KlustersView::*)(QList<int>&,int,bool)>(&KlustersView::newClusterAddedToView), view, static_cast<void(ViewWidget::*)(QList<int>&,int,bool)>(&ViewWidget::addNewClusterToView));
    connect(this, static_cast<void(KlustersView::*)(int,bool)>(&KlustersView::newClusterAddedToView), view, static_cast<void(ViewWidget::*)(int,bool)>(&ViewWidget::addNewClusterToView));
    connect(this, &KlustersView::spikesRemovedFromClusters, view, &ViewWidget::spikesRemovedFromClusters);
    connect(this, &KlustersView::modeToSet, view, &BaseFrame::setMode);
    connect(this, &KlustersView::spikesAddedToCluster, view, &ViewWidget::spikesAddedToCluster);
    connect(this, &KlustersView::modifiedClusters, view, &ViewWidget::updateClusters);
    connect(this, &KlustersView::modifiedClustersUndo, view, &ViewWidget::undoUpdateClusters);
    connect(this, &KlustersView::updateDrawing, view, &BaseFrame::updateDrawing);
    connect(this, &KlustersView::changeBackgroundColor, view, &BaseFrame::changeBackgroundColor);
}

//Connections for ClusterViews.
void KlustersView::connectClusterView(ClusterView* view){
    if(!view) return;
    connect(this, &KlustersView::changeTimeInterval, view, static_cast<void(ClusterView::*)(int,bool)>(&ClusterView::setTimeStepInSecond));
    connect(this, &KlustersView::updatedDimensions, view, &ClusterView::updatedDimensions);
    connect(this, &KlustersView::emptySelection, view, &ClusterView::emptySelection);
    // Reprojection moves every point of a cluster, so the feature view must
    // REDRAW rather than take the incremental update path its other slots use.
    // Only the error matrix was connected to this signal; the feature view kept
    // showing pre-shift positions after a nudge or realign while the data
    // underneath had already moved.
    connect(&doc, &KlustersDoc::clusterFeaturesReprojected, view, &ClusterView::clusterFeaturesReprojected);
    // Membership edits that cross cluster 0 (and undo/redo of them)
    // recompute the extrema on a worker thread; when it lands, refresh
    // the world so admitted spikes are not clipped at the stale edge and
    // reset-zoom sees the true extent.  The slot repaints only when the
    // bounds actually moved.
    connect(&doc, &KlustersDoc::dimensionExtremaChanged, view, &ClusterView::dimensionExtremaChanged);
    // Relabels invalidate the t-SNE presentation's cached cluster ids;
    // membership and feature edits are dropped inside the view's own slots.
    connect(&doc, &KlustersDoc::renumber, view, &ClusterView::tsneInvalidate);
    connect(&doc, &KlustersDoc::undoRenumbering, view, &ClusterView::tsneInvalidate);
    connect(&doc, &KlustersDoc::redoRenumbering, view, &ClusterView::tsneInvalidate);
    connect(view, &QObject::destroyed, this, &KlustersView::clusterDockClosed);

    //Connect the clusterView to a possible TraceView
    if(isThereTraceView){
        connect(view, &ClusterView::moveToTime, traceWidget, &TraceWidget::moveToTime);
    }
}

//Connections for WaveformViews.
void KlustersView::connectWaveformView(WaveformView* view){
    if(!view) return;
    connect(this, &KlustersView::updatedTimeFrame, view, &WaveformView::setTimeFrame);
    connect(this, &KlustersView::sampleMode, view, &WaveformView::setSampleMode);
    connect(this, &KlustersView::timeFrameMode, view, &WaveformView::setTimeFrameMode);
    connect(this, &KlustersView::meanPresentation, view, &WaveformView::setMeanPresentation);
    connect(this, &KlustersView::allWaveformsPresentation, view, &WaveformView::setAllWaveformsPresentation);
    connect(this, &KlustersView::overLayPresentation, view, &WaveformView::setOverLayPresentation);
    connect(this, &KlustersView::sideBySidePresentation, view, &WaveformView::setSideBySidePresentation);
    connect(this, &KlustersView::increaseAmplitude, view, &WaveformView::increaseAmplitude);
    connect(this, &KlustersView::decreaseAmplitude, view, &WaveformView::decreaseAmplitude);
    connect(this, &KlustersView::updateDisplayNbSpikes, view, &WaveformView::setDisplayNbSpikes);
    connect(this, &KlustersView::changeGain, view, &WaveformView::setGain);
    connect(this, &KlustersView::autoFitAmplitude, view, &WaveformView::autoFitAmplitude);
    connect(this, &KlustersView::changeChannelPositions, view, &WaveformView::setChannelPositions);
    connect(this, &KlustersView::clustersRenumbered, view, &WaveformView::clustersRenumbered);
    connect(view, &QObject::destroyed, this, &KlustersView::waveformDockClosed);
}

//Connections for CorrelationViews.
void KlustersView::connectCorrelationView(CorrelationView* view){
    if(!view) return;
    connect(this, &KlustersView::updatedBinSizeAndTimeFrame, view, &CorrelationView::setBinSizeAndTimeWindow);
    connect(this, &KlustersView::noScale, view, &CorrelationView::setNoScale);
    connect(this, &KlustersView::maxScale, view, &CorrelationView::setMaximumScale);
    connect(this, &KlustersView::shoulderScale, view, &CorrelationView::setShoulderScale);
    connect(this, &KlustersView::increaseAmplitudeofCorrelograms, view, &CorrelationView::increaseAmplitude);
    connect(this, &KlustersView::decreaseAmplitudeofCorrelograms, view, &CorrelationView::decreaseAmplitude);
    connect(this, &KlustersView::setShoulderLine, view, &CorrelationView::setShoulderLine);
    connect(this, &KlustersView::clustersRenumbered, view, &CorrelationView::clustersRenumbered);
    connect(view, &QObject::destroyed, this, &KlustersView::correlogramDockClosed);
}

//Connections for ErrorMatrixViews.
void KlustersView::connectErrorMatrixView(ErrorMatrixView* view){
    if(!view) return;
    connect(this, &KlustersView::computeProbabilities, view, &ErrorMatrixView::updateMatrixContents);
    connect(view, &QObject::destroyed, this, &KlustersView::errorMatrixDockClosed);
    //connection with the document
    connect(&doc, &KlustersDoc::clustersGrouped, view, &ErrorMatrixView::clustersGrouped);
    connect(&doc, &KlustersDoc::clustersDeleted, view, &ErrorMatrixView::clustersDeleted);
    connect(&doc, &KlustersDoc::removeSpikesFromClusters, view, &ErrorMatrixView::removeSpikesFromClusters);
    connect(&doc, &KlustersDoc::newClusterAdded, view, &ErrorMatrixView::newClusterAdded);
    connect(&doc, static_cast<void(KlustersDoc::*)(QMap<int,int>&,QList<int>&)>(&KlustersDoc::newClustersAdded), view, static_cast<void(ErrorMatrixView::*)(QMap<int,int>&,QList<int>&)>(&ErrorMatrixView::newClustersAdded));
    connect(&doc, &KlustersDoc::renumber, view, &ErrorMatrixView::renumber);
    connect(&doc, &KlustersDoc::selectedChannelsChanged, view, &ErrorMatrixView::selectedChannelsChanged);
    connect(&doc, &KlustersDoc::clusterFeaturesReprojected, view, &ErrorMatrixView::clusterFeaturesReprojected);
    connect(&doc, &KlustersDoc::undoRenumbering, view, &ErrorMatrixView::undoRenumbering);
    connect(&doc, &KlustersDoc::undoAdditionModification, view, &ErrorMatrixView::undoAdditionModification);
    connect(&doc, &KlustersDoc::undoAddition, view, &ErrorMatrixView::undoAddition);
    connect(&doc, &KlustersDoc::undoModification, view, &ErrorMatrixView::undoModification);
    connect(&doc, &KlustersDoc::redoRenumbering, view, &ErrorMatrixView::redoRenumbering);
    connect(&doc, &KlustersDoc::redoAdditionModification, view, &ErrorMatrixView::redoAdditionModification);
    connect(&doc, &KlustersDoc::redoAddition, view, &ErrorMatrixView::redoAddition);
    connect(&doc, &KlustersDoc::redoModification, view, &ErrorMatrixView::redoModification);
    connect(&doc, &KlustersDoc::redoDeletion, view, &ErrorMatrixView::redoDeletion);
    connect(&doc, static_cast<void(KlustersDoc::*)(QList<int>&)>(&KlustersDoc::newClustersAdded), view, static_cast<void(ErrorMatrixView::*)(QList<int>&)>(&ErrorMatrixView::newClustersAdded));
    connect(this, &KlustersView::changeBackgroundColor, view, &BaseFrame::changeBackgroundColor);
}

//Connections for TemplateMatrixViews.
void KlustersView::connectTemplateMatrixView(TemplateMatrixView* view){
    if(!view) return;
    connect(this, &KlustersView::computeTemplateMatrix, view, &TemplateMatrixView::updateMatrixContents);
    connect(view, &QObject::destroyed, this, &KlustersView::templateMatrixDockClosed);
    connect(&doc, &KlustersDoc::clustersGrouped,          view, &TemplateMatrixView::clustersGrouped);
    connect(&doc, &KlustersDoc::clustersDeleted,          view, &TemplateMatrixView::clustersDeleted);
    connect(&doc, &KlustersDoc::removeSpikesFromClusters, view, &TemplateMatrixView::removeSpikesFromClusters);
    connect(&doc, &KlustersDoc::newClusterAdded,          view, &TemplateMatrixView::newClusterAdded);
    connect(&doc, static_cast<void(KlustersDoc::*)(QMap<int,int>&,QList<int>&)>(&KlustersDoc::newClustersAdded),
            view, static_cast<void(TemplateMatrixView::*)(QMap<int,int>&,QList<int>&)>(&TemplateMatrixView::newClustersAdded));
    connect(&doc, static_cast<void(KlustersDoc::*)(QList<int>&)>(&KlustersDoc::newClustersAdded),
            view, static_cast<void(TemplateMatrixView::*)(QList<int>&)>(&TemplateMatrixView::newClustersAdded));
    connect(&doc, &KlustersDoc::renumber,                 view, &TemplateMatrixView::renumber);
    connect(&doc, &KlustersDoc::selectedChannelsChanged,  view, &TemplateMatrixView::selectedChannelsChanged);
    // Undo/redo restore memberships and a nudge/realign rewrites waveforms,
    // but neither goes through the edit signals above -- the doc raises the
    // undo*/redo* family and clusterFeaturesReprojected instead, which only
    // the ERROR matrix heard.  This view then showed pre-undo / pre-nudge
    // templates with no stale border.  Mark stale on all of them; the
    // recompute still comes from U, the next edit, or the preference-gated
    // post-op path, exactly as for the error matrix.
    connect(&doc, &KlustersDoc::clusterFeaturesReprojected, view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoRenumbering,            view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoAdditionModification,   view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoAddition,               view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoModification,           view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoRenumbering,            view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoAdditionModification,   view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoAddition,               view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoModification,           view, &TemplateMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoDeletion,               view, &TemplateMatrixView::markStale);
    connect(this, &KlustersView::changeBackgroundColor, view, [view](const QColor& c){
        QPalette pal = view->palette(); pal.setColor(QPalette::Window, c);
        view->setPalette(pal); view->update(); });
}

//Connections for ResidualMatrixViews.
void KlustersView::connectResidualMatrixView(ResidualMatrixView* view){
    if(!view) return;
    connect(this, &KlustersView::computeResidualMatrix, view, &ResidualMatrixView::updateMatrixContents);
    connect(view, &QObject::destroyed, this, &KlustersView::residualMatrixDockClosed);
    connect(&doc, &KlustersDoc::clustersGrouped,          view, &ResidualMatrixView::clustersGrouped);
    connect(&doc, &KlustersDoc::clustersDeleted,          view, &ResidualMatrixView::clustersDeleted);
    connect(&doc, &KlustersDoc::removeSpikesFromClusters, view, &ResidualMatrixView::removeSpikesFromClusters);
    connect(&doc, &KlustersDoc::newClusterAdded,          view, &ResidualMatrixView::newClusterAdded);
    connect(&doc, static_cast<void(KlustersDoc::*)(QMap<int,int>&,QList<int>&)>(&KlustersDoc::newClustersAdded),
            view, static_cast<void(ResidualMatrixView::*)(QMap<int,int>&,QList<int>&)>(&ResidualMatrixView::newClustersAdded));
    connect(&doc, static_cast<void(KlustersDoc::*)(QList<int>&)>(&KlustersDoc::newClustersAdded),
            view, static_cast<void(ResidualMatrixView::*)(QList<int>&)>(&ResidualMatrixView::newClustersAdded));
    connect(&doc, &KlustersDoc::renumber,                 view, &ResidualMatrixView::renumber);
    connect(&doc, &KlustersDoc::selectedChannelsChanged,  view, &ResidualMatrixView::selectedChannelsChanged);
    // Same gap as the template matrix: undo/redo and a nudge/realign change
    // the waveforms this matrix reads without firing the edit signals above.
    connect(&doc, &KlustersDoc::clusterFeaturesReprojected, view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoRenumbering,            view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoAdditionModification,   view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoAddition,               view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoModification,           view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoRenumbering,            view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoAdditionModification,   view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoAddition,               view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoModification,           view, &ResidualMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoDeletion,               view, &ResidualMatrixView::markStale);
    connect(this, &KlustersView::changeBackgroundColor, view, [view](const QColor& c){
        QPalette pal = view->palette(); pal.setColor(QPalette::Window, c);
        view->setPalette(pal); view->update(); });
}

//Connections for DriftMatrixViews.
void KlustersView::connectDriftMatrixView(DriftMatrixView* view){
    if(!view) return;
    connect(this, &KlustersView::computeDriftMatrix, view, &DriftMatrixView::updateMatrixContents);
    connect(view, &QObject::destroyed, this, &KlustersView::driftMatrixDockClosed);
    connect(&doc, &KlustersDoc::clustersGrouped,          view, &DriftMatrixView::clustersGrouped);
    connect(&doc, &KlustersDoc::clustersDeleted,          view, &DriftMatrixView::clustersDeleted);
    connect(&doc, &KlustersDoc::removeSpikesFromClusters, view, &DriftMatrixView::removeSpikesFromClusters);
    connect(&doc, &KlustersDoc::newClusterAdded,          view, &DriftMatrixView::newClusterAdded);
    connect(&doc, static_cast<void(KlustersDoc::*)(QMap<int,int>&,QList<int>&)>(&KlustersDoc::newClustersAdded),
            view, static_cast<void(DriftMatrixView::*)(QMap<int,int>&,QList<int>&)>(&DriftMatrixView::newClustersAdded));
    connect(&doc, static_cast<void(KlustersDoc::*)(QList<int>&)>(&KlustersDoc::newClustersAdded),
            view, static_cast<void(DriftMatrixView::*)(QList<int>&)>(&DriftMatrixView::newClustersAdded));
    connect(&doc, &KlustersDoc::renumber,                 view, &DriftMatrixView::renumber);
    connect(&doc, &KlustersDoc::selectedChannelsChanged,  view, &DriftMatrixView::selectedChannelsChanged);
    // Same gap as the template matrix.  Here the mark also completes the
    // visibility gate: a hidden drift matrix records the staleness and
    // showEvent() relaunches the compute when it is next revealed.
    connect(&doc, &KlustersDoc::clusterFeaturesReprojected, view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoRenumbering,            view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoAdditionModification,   view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoAddition,               view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::undoModification,           view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoRenumbering,            view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoAdditionModification,   view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoAddition,               view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoModification,           view, &DriftMatrixView::markStale);
    connect(&doc, &KlustersDoc::redoDeletion,               view, &DriftMatrixView::markStale);
    connect(this, &KlustersView::changeBackgroundColor, view, [view](const QColor& c){
        QPalette pal = view->palette(); pal.setColor(QPalette::Window, c);
        view->setPalette(pal); view->update(); });
}

//Connections for TraceWidgets (the trace view's dock wrapper).
void KlustersView::connectTraceWidget(TraceWidget* view){
    if(!view) return;
    connect(this, &KlustersView::updateContents, view, &TraceWidget::updateContents);
    connect(this, &KlustersView::singleColorUpdated, view, &TraceWidget::updateDrawing);
    connect(this, &KlustersView::updateClusters, view, &TraceWidget::updateClusters);

    // These two used to cast the TraceWidget wrapper to BaseFrame -- which it is not (it
    // wraps the inner TraceView) -- so the receiver was null: the "connect(KlustersView,
    // Unknown): invalid nullptr parameter" warnings, and the trace view never heard either
    // signal.  TraceWidget forwards both to its inner TraceView.
    connect(this, &KlustersView::updateDrawing, view, &TraceWidget::updateDrawing);
    connect(this, &KlustersView::changeBackgroundColor, view, &TraceWidget::changeBackgroundColor);
    connect(view, &QObject::destroyed, this, &KlustersView::traceDockClosed);
    connect(this, &KlustersView::increaseAllAmplitude, view, &TraceWidget::increaseAllChannelsAmplitude);
    connect(this, &KlustersView::decreaseAllAmplitude, view, &TraceWidget::decreaseAllChannelsAmplitude);
    connect(view, &TraceWidget::updateStartAndDuration, this, &KlustersView::setStartAndDuration);
    connect(view, &TraceWidget::selectClusterFromTrace, this, &KlustersView::onTraceClusterActivated);
    // Queued: Template Pursuit reopens the document when it adds spikes, which deletes this view
    // and the trace view the click came from -- run inside their mouse handler, the press would
    // return into deleted widgets (a crash in Qt's event delivery).
    connect(view, &TraceWidget::templatePursuitAt, this, [app = &mainWindow](long sample) {
        QTimer::singleShot(0, app, [app, sample]() { app->templatePursuitAt(sample); });
    });
    connect(this, &KlustersView::showLabels, view, &TraceWidget::showLabels);
    connect(this,&KlustersView::nextCluster,traceWidget,&TraceWidget::showNextCluster);
    connect(this,&KlustersView::previousCluster,traceWidget,&TraceWidget::showPreviousCluster);

    //Connect the TraceView to possible clusterViews
    if(isThereClusterView){
        int nbViews = viewList.count();
        for(int i = 0; i< nbViews; i++) {
            ViewWidget* viewWidget = viewList.at(i);
            if(qobject_cast<ClusterView*>(viewWidget)){
                connect(qobject_cast<ClusterView*>(viewWidget), &ClusterView::moveToTime, view, &TraceWidget::moveToTime);
            }
        }
    }
}

namespace {
/// One-way zoom/pan link: src's viewChanged drives dst's setViewState.  Null
/// ends are ignored, so callers need no per-dock guards.  UniqueConnection
/// makes re-running the wiring (every time a matrix dock is added) idempotent.
/// setViewState never emits viewChanged, so cross-linking cannot loop.
template <class Src, class Dst>
void linkMatrixZoom(Src* src, Dst* dst)
{
    if (!src || !dst) return;
    QObject::connect(src, &Src::viewChanged,
                     dst, &Dst::setViewState, Qt::UniqueConnection);
}
}   // namespace

void KlustersView::connectMatrixZoomSync()
{
    // Every matrix view shares an identical pixel layout at equal size, so the
    // zoom + pan state transfers verbatim between any pair: panning one matrix
    // keeps the same cluster pairs under the cursor in all of them.  Wire all
    // ordered pairs; the helper skips whichever docks are absent.
    ErrorMatrixView* emv = overviewErrorMatrixDock
        ? qobject_cast<ErrorMatrixView*>(overviewErrorMatrixDock->widget()) : nullptr;
    TemplateMatrixView* tmv = overviewTemplateMatrixDock
        ? qobject_cast<TemplateMatrixView*>(overviewTemplateMatrixDock->widget()) : nullptr;
    ResidualMatrixView* rmv = overviewResidualMatrixDock
        ? qobject_cast<ResidualMatrixView*>(overviewResidualMatrixDock->widget()) : nullptr;
    DriftMatrixView* dmv = overviewDriftMatrixDock
        ? qobject_cast<DriftMatrixView*>(overviewDriftMatrixDock->widget()) : nullptr;

    linkMatrixZoom(emv, tmv);  linkMatrixZoom(emv, rmv);  linkMatrixZoom(emv, dmv);
    linkMatrixZoom(tmv, emv);  linkMatrixZoom(tmv, rmv);  linkMatrixZoom(tmv, dmv);
    linkMatrixZoom(rmv, emv);  linkMatrixZoom(rmv, tmv);  linkMatrixZoom(rmv, dmv);
    linkMatrixZoom(dmv, emv);  linkMatrixZoom(dmv, tmv);  linkMatrixZoom(dmv, rmv);
}

void KlustersView::followMatrixSelection(int id)
{
    if (id < 0) return;
    if (overviewErrorMatrixDock)
        if (auto* v = qobject_cast<ErrorMatrixView*>(overviewErrorMatrixDock->widget())) v->followCluster(id);
    if (overviewTemplateMatrixDock)
        if (auto* v = qobject_cast<TemplateMatrixView*>(overviewTemplateMatrixDock->widget())) v->followCluster(id);
    if (overviewResidualMatrixDock)
        if (auto* v = qobject_cast<ResidualMatrixView*>(overviewResidualMatrixDock->widget())) v->followCluster(id);
    if (overviewDriftMatrixDock)
        if (auto* v = qobject_cast<DriftMatrixView*>(overviewDriftMatrixDock->widget())) v->followCluster(id);
}

QList<QDockWidget*> KlustersView::matrixDocks() const
{
    QList<QDockWidget*> docks;
    if (overviewErrorMatrixDock)    docks << overviewErrorMatrixDock.data();
    if (overviewTemplateMatrixDock) docks << overviewTemplateMatrixDock.data();
    if (overviewResidualMatrixDock) docks << overviewResidualMatrixDock.data();
    if (overviewDriftMatrixDock)    docks << overviewDriftMatrixDock.data();
    return docks;
}

QList<QDockWidget*> KlustersView::overviewTabbedDocks() const
{
    // The matrices first (canonical order), then the trace tab last so it sits
    // after the Drift matrix.  matrixDocks() stays matrix-only (connectMatrixZoomSync
    // keys off the named matrix members); this is the superset the shared right-hand
    // frame actually holds — the tabify order, the layout anchor and the "E" cycle
    // all read it, so the trace tab takes part exactly like a matrix.
    QList<QDockWidget*> docks = matrixDocks();
    if (overviewTraceDock) docks << overviewTraceDock.data();
    return docks;
}

void KlustersView::toggleMatrixTab()
{
    // The right-hand docks open tabified into a single frame (see
    // applyOverviewLayout()).  "E" steps through whichever of them are open, in
    // a fixed order: Error -> Template -> Residual -> Drift -> Traces -> Error.
    // The front tab is the one whose visibleRegion() is non-empty; occluded
    // (back) tabs have an empty one.  Closed docks are QPointer-null and simply
    // drop out of the cycle, so "E" keeps working with any subset.  No-op with
    // fewer than two docks open (raising a lone dock does nothing visible).
    QList<QDockWidget*> docks;
    for (QDockWidget* d : overviewTabbedDocks())
        if (!d->isHidden()) docks.append(d);
    if (docks.size() < 2)
        return;

    // First visible dock == the front tab of the tabified frame.  When the user
    // has torn matrices into separate areas several are visible at once; taking
    // the first still yields a sensible round-robin.
    int front = -1;
    for (int i = 0; i < docks.size(); ++i) {
        if (!docks.at(i)->visibleRegion().isEmpty()) { front = i; break; }
    }
    docks.at(front < 0 ? 0 : (front + 1) % docks.size())->raise();
}

void KlustersView::updateTraceView(const QString& name,ItemColors* clusterColors,bool active){     
    //Set the list of the current clusters as the list of clusters to look up in the ClusterProvider.
    if(doc.getClustersProvider()  )
        doc.getClustersProvider()->setClusterIdList(shownClusters);

    emit updateClusters(name,*shownClusters,clusterColors,active);
}

void KlustersView::updateClustersProvider(){     
    //Set the list of the current view as the list of clusters to look up in the ClusterProvider.
    if(doc.getClustersProvider()  )
        doc.getClustersProvider()->setClusterIdList(shownClusters);
}

void KlustersView::updateCorrelogramConnections(ViewWidget* viewWidget){     
    //First disconnect the view
    QObject::disconnect(this, &KlustersView::updatedBinSizeAndTimeFrame, nullptr, nullptr);
    QObject::disconnect(this, &KlustersView::noScale, nullptr, nullptr);
    QObject::disconnect(this, &KlustersView::maxScale, nullptr, nullptr);
    QObject::disconnect(this, &KlustersView::shoulderScale, nullptr, nullptr);
    QObject::disconnect(this, &KlustersView::increaseAmplitudeofCorrelograms, nullptr, nullptr);
    QObject::disconnect(this, &KlustersView::decreaseAmplitudeofCorrelograms, nullptr, nullptr);
    QObject::disconnect(this, &KlustersView::setShoulderLine, nullptr, nullptr);

    //Connect the viewWidget
    connect(this, &KlustersView::updatedBinSizeAndTimeFrame, qobject_cast<CorrelationView*>(viewWidget), &CorrelationView::setBinSizeAndTimeWindow);
    connect(this, &KlustersView::noScale, qobject_cast<CorrelationView*>(viewWidget), &CorrelationView::setNoScale);
    connect(this, &KlustersView::maxScale, qobject_cast<CorrelationView*>(viewWidget), &CorrelationView::setMaximumScale);
    connect(this, &KlustersView::shoulderScale, qobject_cast<CorrelationView*>(viewWidget), &CorrelationView::setShoulderScale);
    connect(this, &KlustersView::increaseAmplitudeofCorrelograms, qobject_cast<CorrelationView*>(viewWidget), &CorrelationView::increaseAmplitude);
    connect(this, &KlustersView::decreaseAmplitudeofCorrelograms, qobject_cast<CorrelationView*>(viewWidget), &CorrelationView::decreaseAmplitude);
    connect(this, &KlustersView::setShoulderLine, qobject_cast<CorrelationView*>(viewWidget), &CorrelationView::setShoulderLine);
}

void KlustersView::updateTimeFrame(long start,long timeFrameWidth)
{
    startTime = start;
    timeWindow = timeFrameWidth;
    NS3_DIAG()<<" void KlustersView::updateTimeFrame(long start,long timeFrameWidth)";
    emit updatedTimeFrame(start,timeFrameWidth);
}

void KlustersView::focusClusterView()
{
    for (ViewWidget* w : std::as_const(viewList))
        if (qobject_cast<ClusterView*>(w)) {
            w->setFocus(Qt::OtherFocusReason);
            return;
        }
}

void KlustersView::disconnectAllChildren()
{
    for (ViewWidget* w : std::as_const(viewList))
        if (w) w->disconnect();
}

// The curation-matrix launches.  Under a matrix hold (KlustersDoc::beginMatrixHold,
// a hierarchy gesture and its deferred consolidation) nothing launches: the hold's
// release launches once, with the scope as it finally stands.
void KlustersView::updateErrorMatrix(){
    if(doc.matrixUpdatesHeld()){ doc.noteMatrixUpdateDeferred(); return; }
    emit computeProbabilities();
}
void KlustersView::updateTemplateMatrix(){
    if(doc.matrixUpdatesHeld()){ doc.noteMatrixUpdateDeferred(); return; }
    emit computeTemplateMatrix();
}
void KlustersView::updateResidualMatrix(){
    if(doc.matrixUpdatesHeld()){ doc.noteMatrixUpdateDeferred(); return; }
    emit computeResidualMatrix();
}
void KlustersView::updateDriftMatrix(){
    if(doc.matrixUpdatesHeld()){ doc.noteMatrixUpdateDeferred(); return; }
    emit computeDriftMatrix();
}
