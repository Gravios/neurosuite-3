/***************************************************************************
                          traceview.cpp  -  description
                             -------------------
    begin                : Wed Mar 17 2004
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


//include files for the application
#include "traceview.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <klustersshared/channelcolors.h>
#include "input/bindingregistry.h"   // registerInput: the primary-press trigger (seam)
#include <QScopedValueRollback>       // re-entrancy guard for the MEASURE press (traceMeasurePress)
#include <climits>                    // INT_MIN
#include <cmath>                      // std::log / std::fabs for autoScaleAmplitude

// include files for QT
#include <QMap>
#include <QList>
#include <QPainter>
#include <QPrinter>


#include <QApplication>
#include <QMessageBox>

#include <QMouseEvent>
#include <QPolygon>
#include <QDebug>


//

//Unix include file

#include <iomanip> // Required for formated I/O.

// application specific includes
#include "clustersprovider.h"
#include "eventsprovider.h"
#include "itemcolors.h"
#include "clusterlabel.h"

const int TraceView::XMARGIN = 50;
const int TraceView::YMARGIN = 0;

TraceView::TraceView(TracesProvider& provider,bool greyScale,bool multiCol,bool vertLines,
                     bool showRaster,bool showWaveforms,bool labelsDisplay,QList<int>& channelsToDisplay,int uGain,int acqGain,long start,long frameWidth,
                     ChannelColors* colors,QMap<int, QList<int> >* grpChannels,QMap<int,int>* chGroups,
                     QList<int>& offsets,QList<int>& chGains,const QList<int>& skipped,QWidget* parent, const char* name,const QColor& backgroundColor,
                     QStatusBar* bar,
                     int minSize,int maxSize,int windowTopLeft,int windowBottomRight,int border):
    BufferedView(10,0,parent,name,backgroundColor,minSize,maxSize,windowTopLeft,windowBottomRight,border),
    greyScaleMode(greyScale),statusBar(bar),tracesProvider(provider),
    multiColumns(multiCol),verticalLines(vertLines),raster(showRaster),waveforms(showWaveforms),dataReady(false),data(),
    channelOffsets(offsets),gains(chGains),channelColors(colors),groupsChannels(grpChannels),channelsGroups(chGroups),
    acquisitionGain(acqGain),unitGain(uGain),xMargin(10),yMargin(0),columnDisplayChanged(false),resized(false),groupsChanged(false),previousDragOrdinate(0),lastClickOrdinate(0),
    nbSamplesModified(false),alreadySelected(false),isInit(true),channelforVoltageComputation(0),startingIndex(0),
    showLabels(labelsDisplay),showCalibrationScale(false),downSampling(1),zoomed(false),firstZoom(true),
    doubleClick(false),zoomFactor(0),maxZoomReached(false),zoomOut(false),printState(false),
    startTimeInRecordingUnits(0),previousStartTimeInRecordingUnits(0),spikeBrowsing(false),newEventPosition(-1),eventBeingModified(false),retrieveClusterData(false){

    QList<int>::iterator channelsToShowIterator;
    for(channelsToShowIterator = channelsToDisplay.begin(); channelsToShowIterator != channelsToDisplay.end(); ++channelsToShowIterator)
        shownChannels.append(*channelsToShowIterator);

    skipStatusChanged(skipped);

    //Determine the screen resolution in pixel by centimeters
    QPrinter printer;
    screenResolution = static_cast<int>(0.5 + printer.resolution() / 2.54);

    //Cluster related variables
    nbClusters = 0;

    //Event related variables
    selectedEvent.first.clear();
    selectedEvent.second = 0;

    //Set the default modes
    mode = NONE;

    startTime = start;
    endTime = start + frameWidth;
    this->timeFrameWidth = frameWidth;
    recordingLength = provider.recordingLength();

    //Set the drawing variables
    nbChannels = provider.getNbChannels();
    double samplingRate = provider.getSamplingRate();

    updateShownGroupsChannels(shownChannels);

    borderX = 0;
    Xstep = 1;
    timeStepUnit = timeStep = 1000/samplingRate;
    Yspace = 10;
    traceVspace = 100;
    Yshift = Yspace + traceVspace;
    borderY = Yshift / 2;
    YGroupSpace = Yshift / 2;
    YTracesRasterSeparator = Yshift / 2;
    YRasterSpace = 10;
    rasterHeight = 30;

    ordinateMax = 0;
    abscissaMin = 0;
    X0 = borderX;

    //The initial offset for each channel is set to zero.
    if(offsets.isEmpty()) {
        for(int i = 0; i < nbChannels; ++i) {
            offsets.append(0);
        }
    }

    //The initial amplitude and factor for each channel.
    if(chGains.isEmpty()) {
        setGains(uGain,acqGain);
    }else{
        //Compute alpha: (3.traceVspace) / (Utheta . acquisitionGain)
        //Utheta: amplitude maximal of theta in milivolts, 0.4 mv
        alpha =  static_cast<float>(static_cast<float>(3 * traceVspace) /
                                    static_cast<float>(0.4 *  static_cast<float>(acqGain)));
        //factor = alpha * (4/3)^gain
        for(int i = 0; i < nbChannels; ++i){
            float Yfactor = static_cast<float>(alpha * pow(0.75,chGains[i]));
            channelFactors.append(Yfactor);
        }
    }

    //Set Connection(s).
    connect(&provider, &TracesProvider::dataReady, this,
        static_cast<void(TraceView::*)(Array<dataType>&,QObject*)>(&TraceView::dataAvailable));

    //Set the display of the labels, the default is to hide them, if need it change that.
    if(showLabels){
        xMargin = XMARGIN;
        yMargin = YMARGIN;
        setBorders(xMargin,yMargin);
    }

    //compute the size of the window if the display is not on multicolumns,
    //in that case the viewport needs to be compute before.
    if(!multiCol)
        updateWindow();

    //Create the cursors

    measureCursor = QCursor(QPixmap(":/shared-cursors/measure_cursor"),0,0);
    selectEventCursor = QCursor(QPixmap(":/shared-cursors/select_event_cursor"),0,0);
    addEventCursor = QCursor(QPixmap(":/shared-cursors/add_event_cursor"),0,0);
    selectCursor = QCursor(QPixmap(":/shared-cursors/select_channels_cursor"),0,0);
    drawLineCursor = QCursor(QPixmap(":/shared-cursors/time_line_cursor"),0,0);

    //Default to the normal arrow cursor (mode = NONE); the rubber-band ZOOM tool is retired, so
    //the view must not open with the stale magnifier cursor (it used to persist until a mode was
    //toggled, since updateCursor() only ran on a mode change).
    setCursor(Qt::ArrowCursor);

    //Allowed the mouse tracking to write the time in the status bar.
    setMouseTracking(true);

    //Get the data.
    provider.requestData(startTime,endTime,this,startTimeInRecordingUnits);
}


TraceView::~TraceView()
{
    qDeleteAll(clustersData);
    clustersData.clear();
    qDeleteAll(eventsData);
    eventsData.clear();

}

void TraceView::dataAvailable(Array<dataType>& newData,QObject* initiator){
    //If another widget was the initiator of the request, ignore the data.
    if(initiator != this) return;

    if(newData.nbOfRows() == 0){
        QApplication::restoreOverrideCursor();

        QMessageBox::critical(this,QObject::tr("IO Error"), QObject::tr("An error has occured, the data file could not be opened or the file size is incorrect."));
        updateCursor();

        return;
    }

    this->data = newData;
    dataReady = true;
    refreshDetectedSpikes();

    // New data for the same layout (a page through the recording: a pan past the edge of what
    // is loaded, the scroll bar, Next Spike) keep the zoom; updateWindow() alone shows the whole.
    updateWindowKeepingZoom();

    //On the very first data arrival (initial load), fit the amplitude to the data: the historical
    //default gain is calibrated for a 0.4 mV theta LFP and leaves wide-band/spike traces clipped or
    //invisible.  One-shot (guarded by amplitudeAutoScaled_) so later paging/panning — which re-enters
    //this slot with a fresh buffer — never clobbers a gain the user has since set by hand.
    if(!amplitudeAutoScaled_){
        amplitudeAutoScaled_ = true;
        autoScaleAmplitude();
    }

    //The following code was done in case of threads, without thread the trace data arrive always last
    //No clusters or events selected
    if(clustersData.isEmpty() && eventsData.isEmpty()){
        updateCursor();
        //Everything has to be redraw
        repaint();
    }
    //Check if the cluster and event data are available
    else{
        bool ready = false;
        QHashIterator<QString, ClusterData*> iterator(clustersData);
        while (iterator.hasNext()) {
            iterator.next();
            ready = iterator.value()->status();
            if(!ready) break;
        }
        QHashIterator<QString, EventData*> iterator2(eventsData);
        while (iterator2.hasNext()) {
            iterator2.next();
            ready = iterator2.value()->status();
            if(!ready) break;
        }
        if(ready){
            updateCursor();
            //Everything has to be redraw
            repaint();
        }
    }

}

void TraceView::updateCursor()
{
    if(mode == SELECT)
        setCursor(selectCursor);
    else if(mode == NONE)
        setCursor(Qt::ArrowCursor);   // normal cursor (default); ZOOM tool retired
    else if(mode == MEASURE)
        setCursor(measureCursor);
    else if(mode == SELECT_TIME)
        setCursor(Qt::ArrowCursor);   // SELECT_TIME retired (step 6b); normal cursor
    else if(mode == SELECT_EVENT)
        setCursor(selectEventCursor);
    else if(mode == ADD_EVENT)
        setCursor(addEventCursor);
    else if(mode == DRAW_LINE)
        setCursor(drawLineCursor);

}

void TraceView::dataAvailable(Array<dataType>& newData,QObject* initiator,QString providerName){
    //If another widget was the initiator of the request, ignore the data.
    if(initiator != this) return;

    ClusterData* clusterData = clustersData[providerName];
    clusterData->setStatus(true);
    clusterData->setData(newData);
    refreshDetectedSpikes();                                   // the rows may have moved (a realign)

    //The following code was done in case of threads, without thread the trace data arrive always last
    bool ready = false;
    QHashIterator<QString, ClusterData*> iterator(clustersData);
    while (iterator.hasNext()) {
        iterator.next();
        ready = iterator.value()->status();
        if(!ready) break;
    }
    QHashIterator<QString, EventData*> iterator2(eventsData);
    while (iterator2.hasNext()) {
        iterator2.next();
        ready = iterator2.value()->status();
        if(!ready) break;
    }
    if(dataReady && ready){
        updateCursor();

        //Everything has to be redraw
        invalidate(REDRAW);
        update();
    }
}

void TraceView::dataAvailable(Array<dataType>& times,Array<int>& ids,QObject* initiator,QString providerName){

    //If another widget was the initiator of the request, ignore the data.
    if(initiator != this)
        return;

    EventData* eventData = eventsData[providerName];
    eventData->setStatus(true);
    eventData->setData(times,ids);

    //The following code was done in case of threads, without thread the trace data arrive always last
    bool ready = false;

    QHashIterator<QString, EventData*> iterator(eventsData);
    while (iterator.hasNext()) {
        iterator.next();
        ready = iterator.value()->status();
        if(!ready) break;
    }
    QHashIterator<QString, ClusterData*> iterator2(clustersData);
    while (iterator2.hasNext()) {
        iterator2.next();
        ready = iterator2.value()->status();
        if(!ready) break;
    }
    if(dataReady && ready){
        updateCursor();

        //Everything has to be redraw
        invalidate(REDRAW);
        update();
    }
}

void TraceView::updateClusterData(bool active){
    if(!active){
        retrieveClusterData = true;
        return;
    }
    else retrieveClusterData = false;

    if(clustersData.isEmpty()) return;

    //Request the data

    //Retrieve the data for the clusters, only request data from the provider for which clusters have been selected
    if(verticalLines || raster || waveforms){
        QList<int> toRemove;
        QMap<int, QList<int> >::Iterator providersIterator;
        for(providersIterator = selectedClusters.begin(); providersIterator != selectedClusters.end(); ++providersIterator){
            if(static_cast< QList<int> >(providersIterator.value()).isEmpty())
                toRemove.append(providersIterator.key());
        }

        QList<int>::iterator toRemoveIterator;
        for(toRemoveIterator = toRemove.begin(); toRemoveIterator != toRemove.end(); ++toRemoveIterator){
            selectedClusters.remove(*toRemoveIterator);
            clustersData.remove(QString::fromLatin1("%1").arg(*toRemoveIterator));
        }

        if(clustersData.count() != 0) setCursor(Qt::WaitCursor);
        QHashIterator<QString, ClusterData*> iterator(clustersData);
        while (iterator.hasNext()) {
            iterator.next();
            if(iterator.key() != clusterProviderToSkip){
                iterator.value()->setStatus(false);
                static_cast<ClustersProvider*>(clusterProviders[iterator.key()])->requestData(startTime,endTime,this,startTimeInRecordingUnits);
            }
            else clusterProviderToSkip.clear();
        }
    }

}

void TraceView::displayTimeFrame(long start,long frameWidth){

    startTime = start;
    endTime = start + frameWidth;
    if(this->timeFrameWidth != frameWidth) nbSamplesModified = true;
    this->timeFrameWidth = frameWidth;

    //Request the data
    dataReady = false;
    setCursor(Qt::WaitCursor);

    //If the update is not due to spike browsing reset startTimeInRecordingUnits
    if(!spikeBrowsing) startTimeInRecordingUnits = 0;
    else spikeBrowsing = false;

    //Retreive the data for the clusters, only request data from the provider for which clusters have been selected
    if(verticalLines || raster || waveforms){
        QList<int> toRemove;
        QMap<int, QList<int> >::Iterator providersIterator;
        for(providersIterator = selectedClusters.begin(); providersIterator != selectedClusters.end(); ++providersIterator){
            if(static_cast< QList<int> >(providersIterator.value()).isEmpty())
                toRemove.append(providersIterator.key());
        }

        QList<int>::iterator toRemoveIterator;
        for(toRemoveIterator = toRemove.begin(); toRemoveIterator != toRemove.end(); ++toRemoveIterator){
            selectedClusters.remove(*toRemoveIterator);
            clustersData.remove(QString::fromLatin1("%1").arg(*toRemoveIterator));
        }

        QHashIterator<QString, ClusterData*> iterator(clustersData);
        while (iterator.hasNext()) {
            iterator.next();

            if(iterator.key() != clusterProviderToSkip){
                iterator.value()->setStatus(false);
                static_cast<ClustersProvider*>(clusterProviders[iterator.key()])->requestData(startTime,endTime,this,startTimeInRecordingUnits);
            }
            else clusterProviderToSkip.clear();
        }
    }

    //Retreive the data for the events,only request data from the provider for which events have been selected
    if(!selectedEvents.isEmpty()){
        QStringList toRemove;
        QMap<QString, QList<int> >::Iterator providersIterator;
        for(providersIterator = selectedEvents.begin(); providersIterator != selectedEvents.end(); ++providersIterator){
            if(static_cast< QList<int> >(providersIterator.value()).isEmpty())
                toRemove.append(providersIterator.key());
        }

        QStringList::iterator toRemoveIterator;
        for(toRemoveIterator = toRemove.begin(); toRemoveIterator != toRemove.end(); ++toRemoveIterator){
            selectedEvents.remove(*toRemoveIterator);
            eventsData.remove(*toRemoveIterator);
        }


        QHashIterator<QString, EventData*> iterator(eventsData);
        while (iterator.hasNext()) {
            iterator.next();
            if(iterator.key() != eventProviderToSkip){
                iterator.value()->setStatus(false);
                static_cast<EventsProvider*>(eventProviders[iterator.key()])->requestData(startTime,endTime,this);
            }
            else eventProviderToSkip.clear();
        }
    }

    tracesProvider.requestData(startTime,endTime,this,startTimeInRecordingUnits);
}

void TraceView::showHideLabels(bool show){
    showLabels = show;

    if(show){
        xMargin = XMARGIN;
        yMargin = YMARGIN;
    }
    else{
        xMargin = 10;
        yMargin = 0;
    }

    setBorders(xMargin,yMargin);

    //Everything has to be redraw
    updateWindow();
    update();
}

// TraceView keeps its OWN paintEvent (it does not use the BufferedView template): the
// paint path has an init/resize and event-provider-fetch prelude with early returns,
// repaints only on REDRAW, and applies correctZoom() — too divergent to fold into the
// shared lifecycle.  It is still a BufferedView (invalidate() + shared buffer).  (paint-refactor-plan.md)
void TraceView::paintEvent ( QPaintEvent*){
    bool isInitAndResized = false;
    QPainter p(this);
    if(isInit){
        if(resized) isInitAndResized = true;

        if(multiColumns){
            QRect contentsRec = contentsRect();
            viewport = QRect(contentsRec.left() + xMargin,contentsRec.top(),contentsRec.width() /*- xMargin*/,contentsRec.height());
            if(viewport.width() == 0) update();
            else{
                isInit = false;
                columnDisplayChanged = true;
                updateWindow();
                update();
            }
        }
        else{
            QRect contentsRec = contentsRect();
            viewport = QRect(contentsRec.left() + xMargin,contentsRec.top(),contentsRec.width() /*- xMargin*/,contentsRec.height());
            if(viewport.width() == 0) update();
            else computeChannelDisplayGain();
        }
        isInit = false;
    }
    else if(!eventProvidersToUpdate.isEmpty()){
        QStringList::iterator providerIterator;
        EventData* eventData;
        for(providerIterator = eventProvidersToUpdate.begin(); providerIterator != eventProvidersToUpdate.end(); ++providerIterator){
            eventData = eventsData[*providerIterator];
            if(eventData == nullptr){
                eventData = new EventData();
                eventsData.insert(*providerIterator,eventData);
            }
            else eventsData[*providerIterator]->setStatus(false);
        }


        QHashIterator<QString, EventData*> iterator(eventsData);
        while (iterator.hasNext()) {
            iterator.next();
            if(eventProvidersToUpdate.contains(iterator.key())){
                static_cast<EventsProvider*>(eventProviders[iterator.key()])->requestData(startTime,endTime,this);
                eventProvidersToUpdate.removeAll(iterator.key());
            }
        }
        return;
    }

    if(drawContentsMode == REDRAW && dataReady){
        QRect contentsRec = contentsRect();
        QRect r(static_cast<QRect>(window));

        //If the left margin is not visible (the user zoomed without taking it in his selection), the viewport and the contentsRec
        //have the same size.
        if(r.left() != 0)
            viewport = QRect(contentsRec.left(),contentsRec.top(),contentsRec.width(),contentsRec.height());
        else
            viewport = QRect(contentsRec.left() + xMargin,contentsRec.top(),contentsRec.width() /*- xMargin*/,contentsRec.height());

        if(resized) updateWindow();

        if(!isInitAndResized){
            //Resize the double buffer with the width and the height of the widget(QFrame)
            if (viewport.size() != doublebuffer.size()) {
                if(!doublebuffer.isNull()) {
                    QPixmap tmp = QPixmap( viewport.width(),viewport.height() );
                    tmp.fill( Qt::white );
                    QPainter painter2( &tmp );
                    painter2.drawPixmap( 0,0, doublebuffer );
                    painter2.end();
                    doublebuffer = tmp;
                } else {
                    doublebuffer = QPixmap(viewport.width(),viewport.height());
                }
            }
            //Create a painter to paint on the double buffer
            QPainter painter;
            painter.begin(&doublebuffer);

            //Correct the window after the user zoomed if need it.
            correctZoom(r);

            //Set the window (part of the world I want to show)
            painter.setWindow(r.left(),r.top(),r.width()-1,r.height()-1);//hack because Qt QRect is used differently in this function

            //Set the viewport (part of the device I want to write on).
            //By default, the viewport is the same as the device's rectangle (contentsRec), taking a smaller
            //one will ensure that the legends (cluster ids) will not ovelap a correlogram.
            painter.setViewport(viewport);

            //Fill the double buffer with the background
            doublebuffer.fill(palette().color(backgroundRole()));

            //Paint all the traces in the shownChannels list (in the double buffer)
            drawTraces(painter);

            //reset transformation due to setWindow and setViewport
            painter.resetTransform() ;

            //Draw channel ids and amplitude on the left side.
            if(showLabels)
                drawChannelIdsAndGain(painter);

            //Draw the calibration scale
            if(showCalibrationScale)
                drawCalibrationScale(painter);

            //Closes the painter on the double buffer
            painter.end();
        }

        //Back to the default
        drawContentsMode = REFRESH;
    }
    //if drawContentsMode == REFRESH, we reuse the double buffer (pixmap)

    //Draw the double buffer (pixmap) by copying it into the widget device.
    p.drawPixmap(0, 0, doublebuffer);

    if(resized){
        resized = false;
        invalidate(REDRAW);
        update();
    }
}

void TraceView::setMultiColumns(bool multiple){
    multiColumns = multiple;

    //Everything has to be redraw
    columnDisplayChanged = true;
    updateWindow();
    update();
}

void TraceView::setClusterVerticalLines(bool lines){
    verticalLines = lines;

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}

void TraceView::setClusterRaster(bool showRaster){
    this->raster = showRaster;

    //Everything has to be redraw
    updateWindow();
    update();
}

void TraceView::setClusterWaveforms(bool showWaveforms){
    this->waveforms = showWaveforms;

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}

void TraceView::setGreyScale(bool grey){
    greyScaleMode = grey;

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}

void TraceView::resetOffsets(const QMap<int,int>& selectedChannelDefaultOffsets){
    QMap<int,int>::const_iterator iterator;
    for(iterator = selectedChannelDefaultOffsets.begin(); iterator != selectedChannelDefaultOffsets.end(); ++iterator)
        channelOffsets[iterator.key()] = iterator.value();

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}


void TraceView::resetGains(const QList<int>& channelIds){
    //factor = alpha * (4/3)^gain, gain equals 0 at the beginning

    QList<int>::const_iterator iterator;
    for(iterator = channelIds.begin(); iterator != channelIds.end(); ++iterator){
        gains[*iterator] = 0;
        channelFactors[*iterator] = alpha;
    }

    computeChannelDisplayGain();

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}

void TraceView::showChannels(const QList<int>& channelsToShow){
    shownChannels.clear();

    QList<int>::const_iterator channelsToShowIterator;
    for(channelsToShowIterator = channelsToShow.begin(); channelsToShowIterator != channelsToShow.end(); ++channelsToShowIterator){
        shownChannels.append(*channelsToShowIterator);
    }

    //remove the channels in selectedChannels which are no more shown
    QList<int>::iterator iterator;
    QList<int> toRemoved;
    for(iterator = selectedChannels.begin(); iterator != selectedChannels.end(); ++iterator)
        if(!shownChannels.contains(*iterator))toRemoved.append(*iterator);

    for(iterator = toRemoved.begin(); iterator != toRemoved.end(); ++iterator)
        selectedChannels.removeAll(*iterator);

    updateShownGroupsChannels(channelsToShow);

    //Request the data
    dataReady = false;
    tracesProvider.requestData(startTime,endTime,this,startTimeInRecordingUnits);
}

void TraceView::updateShownGroupsChannels(const QList<int>& channelsToShow){
    uint nbGpsShown = shownGroupsChannels.count();
    shownGroupsChannels.clear();

    int nbGps = groupsChannels->count();
    QMap<int, QList<int> >::Iterator iterator;
    for(iterator = groupsChannels->begin(); iterator != groupsChannels->end(); ++iterator){
        shownGroupsChannels.insert(iterator.key(),iterator.value());
    }

    for(int i = 0; i < nbChannels; ++i){
        if(!channelsToShow.contains(i)){
            int groupId = (*channelsGroups)[i];
            QList<int> channelIds = shownGroupsChannels[groupId];
            channelIds.removeAll(i);
            if(channelIds.isEmpty()) {
                shownGroupsChannels.remove(groupId);
            } else {
                shownGroupsChannels.remove(groupId);
                shownGroupsChannels.insert(groupId,channelIds);
            }
        }
    }

    //The trash group (index 0) is always at the bottom in the display, so reindex it with the highest index.
    if(shownGroupsChannels.contains(0)){
        QList<int> channelIds = shownGroupsChannels[0];
        shownGroupsChannels.remove(0);
        shownGroupsChannels.insert(nbGps,channelIds);
    }

    //If the number of shown groups has changed, update groupsChanged to correctly update the window
    if(shownGroupsChannels.count() != nbGpsShown) groupsChanged = true;
}

void TraceView::groupsModified(bool active){
    updateShownGroupsChannels(shownChannels);

    groupsChanged = true;
    updateWindow();
    if(active) update();
}

void TraceView::setGains(int gain,int acqGain){
    unitGain = gain;
    this->acquisitionGain = acqGain;

    //Compute alpha: (3.traceVspace) / (Utheta . acquisitionGain)
    //Utheta: amplitude maximal of theta in milivolts, 0.4 mv
    alpha =  static_cast<float>(static_cast<float>(3 * traceVspace) /
                                static_cast<float>(0.4 *  static_cast<float>(acqGain)));

    //factor = alpha * (4/3)^gain, gain equals 0 at the beginning
    gains.clear();
    channelFactors.clear();

    for(int i = 0; i < nbChannels; ++i){
        gains.append(0);
        channelFactors.append(alpha);
    }

    computeChannelDisplayGain();

    //Everything has to be redraw
    invalidate(REDRAW);
}


void TraceView::computeChannelDisplayGain(){
    // Those gains are computed as (unitGain.alpha / screenResolution) .(world-viewport height ratio) .channelFactor).
    QRect r(static_cast<QRect>(window));
    float heightRatio = static_cast<float>(static_cast<float>(viewport.height()) / static_cast<float>(r.height()));
    float beta = static_cast<float>((static_cast<float>(unitGain) * alpha)/ static_cast<float>(screenResolution)) * heightRatio;

    channelDisplayGains.clear();

    for(int i = 0; i < nbChannels; ++i){
        channelDisplayGains.append(beta * pow(0.75,gains[i]));
    }

}

void TraceView::computeChannelDisplayGain(const QList<int>& channelIds){
    // Those gains are computed as (unitGain.alpha / screenResolution) .(world-viewport height ratio) .0.75^gain[i]).
    QRect r(static_cast<QRect>(window));
    float heightRatio = static_cast<float>(static_cast<float>(viewport.height()) / static_cast<float>(r.height()));
    float beta = static_cast<float>((static_cast<float>(unitGain) * alpha)/ static_cast<float>(screenResolution)) * heightRatio;

    for(int i = 0; i < static_cast<int>(channelIds.size()); ++i){
        int channelId = channelIds[i];
        channelDisplayGains[channelId] = static_cast<float>(beta * pow(0.75,gains[channelId]));
    }
}

void TraceView::increaseAllAmplitude(){
    //Increases the ordinate scale resulting in
    //an reduction of the traces in the ordinate direction.
    //factor = traceVspace / ((4/3)^gain * unitGain)
    for(int i = 0; i < nbChannels; ++i){
        gains[i]--;
        channelFactors[i] = static_cast<float>(alpha * pow(0.75,gains[i]));
    }

    computeChannelDisplayGain();

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}


void TraceView::decreaseAllAmplitude(){
    //Decreases the ordinate scale resulting in
    //an enlargement of the traces in the ordinate direction.
    //factor = traceVspace / ((4/3)^gain * unitGain)
    for(int i = 0; i < nbChannels; ++i){
        gains[i]++;
        channelFactors[i] = static_cast<float>(alpha * pow(0.75,gains[i]));
    }

    computeChannelDisplayGain();

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}

void TraceView::autoScaleAmplitude(){
    // One-shot amplitude auto-scale, run the first time trace data arrives (see dataAvailable).
    // drawTraces anchors each channel's lane at its FIRST drawn sample and plots
    // y = baseline - (value - firstSample) * channelFactor, so the on-screen excursion of a
    // channel is |value - firstSample| * channelFactor.  Pick a single global gain so the largest
    // such excursion of any shown channel fills about half a lane (traceVspace/2): a one-sided half
    // lane can never overflow into a neighbour (lanes are traceVspace apart with a Yspace gap), and
    // the user can take it from there with Ctrl+Shift+wheel.
    if(data.nbOfRows() == 0) return;

    const int nbRows = static_cast<int>(data.nbOfRows());
    const int nbCols = static_cast<int>(data.nbOfColumns());

    double maxDev = 0.0;
    for(int ch = 0; ch < nbChannels; ++ch){
        if(!shownChannels.contains(ch)) continue;
        if(skippedChannels.contains(ch)) continue;
        const int col = ch + 1;                       // data columns are 1-based, column = channel + 1
        if(col > nbCols) continue;
        const dataType baseline = data(1, col);
        for(int row = 1; row <= nbRows; ++row){
            const double dev = std::fabs(static_cast<double>(data(row, col) - baseline));
            if(dev > maxDev) maxDev = dev;
        }
    }

    // Flat data, nothing shown, or an unset alpha: leave the historical default gain untouched.
    if(maxDev <= 0.0 || alpha <= 0.0f) return;

    // factor = alpha * 0.75^gain; solve maxDev * factor == traceVspace/2 for the nearest integer
    // gain.  0.75 is the same step the manual amplitude controls use, so the auto value lands on the
    // very ladder the user keeps scrolling along.
    const double targetFactor = (static_cast<double>(traceVspace) * 0.5) / maxDev;
    const double gainF = std::log(targetFactor / static_cast<double>(alpha)) / std::log(0.75);
    const int gain = qBound(-20, qRound(gainF), 20);

    for(int i = 0; i < nbChannels; ++i){
        gains[i] = gain;
        channelFactors[i] = static_cast<float>(alpha * pow(0.75, gains[i]));
    }

    computeChannelDisplayGain();
    // No invalidate/update here: the caller (dataAvailable) repaints right after this returns.
}

void TraceView::increaseSelectedChannelsAmplitude(const QList<int>& channelIds){
    //Increases the ordinate scale resulting in
    //an reduction of the traces in the ordinate direction.
    for(int i = 0; i < static_cast<int>(channelIds.size()); ++i){
        int channelId = channelIds[i];
        gains[channelId]--;
        channelFactors[channelId] = static_cast<float>(alpha * pow(0.75,gains[channelId]));
    }

    computeChannelDisplayGain(channelIds);

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}

void TraceView::decreaseSelectedChannelsAmplitude(const QList<int>& channelIds){
    //Decreases the ordinate scale resulting in
    //an enlargement of the traces in the ordinate direction.
    for(int i = 0; i < static_cast<int>(channelIds.size()); ++i){
        int channelId = channelIds[i];
        gains[channelId]++;
        channelFactors[channelId] = static_cast<float>(alpha * pow(0.75,gains[channelId]));
    }

    computeChannelDisplayGain(channelIds);

    //Everything has to be redraw
    invalidate(REDRAW);
    update();
}

void TraceView::updateWindow(){
    //reset the variables for the zoom state.
    firstZoom = true;
    zoomed = false;
    maxZoomReached = false;
    zoomFactor = 0;

    int nbGps = shownGroupsChannels.count();
    int nbShownchannels = shownChannels.size();
    int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);

    int oldXshift = Xshift;

    //traces presented on a single column
    if(!multiColumns){
        if(!isInit){
            if(nbSamples < viewport.width() || printState) downSampling = 1;
            else downSampling = static_cast<float>(nbSamples) / static_cast<float>(viewport.width());
        }

        int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
        timeStep = downSampling * timeStepUnit;

        abscissaMax = 2 * borderX + (nbSamplesToDraw -1) * Xstep;

        int nbYspaces = 0;
        QMap<int, QList<int> >::Iterator iterator;
        for(iterator = shownGroupsChannels.begin(); iterator != shownGroupsChannels.end(); ++iterator){
            int currentNbChannels = static_cast<QList<int> >(iterator.value()).size();
            nbYspaces += (currentNbChannels - 1);
        }

        nbClusters = 0;
        QMap<int, QList<int> >::Iterator clustersIterator;
        for(clustersIterator = selectedClusters.begin(); clustersIterator != selectedClusters.end(); ++clustersIterator){
            int currentNbClusters = static_cast<QList<int> >(clustersIterator.value()).size();
            nbClusters += currentNbClusters;
        }

        //there are cluster rasters
        if(raster && nbClusters != 0){
            int rasterTotalHeight = YTracesRasterSeparator + nbClusters * rasterHeight + (nbClusters - 1) * YRasterSpace;

            ordinateMin = -(borderY + borderY/2 + (nbGps - 1) * YGroupSpace + nbShownchannels * traceVspace + nbYspaces * Yspace
                            + rasterTotalHeight);

            Y0 = borderY/2 + (nbGps - 1) * YGroupSpace + nbShownchannels * traceVspace + nbYspaces * Yspace - (traceVspace/2)
                    + rasterTotalHeight;

            Y0Raster = borderY/2 + rasterTotalHeight - YTracesRasterSeparator;
        }
        else{
            ordinateMin = -(2 * borderY + (nbGps - 1) * YGroupSpace + nbShownchannels * traceVspace + nbYspaces * Yspace);
            Y0 = borderY + (nbGps - 1) * YGroupSpace + nbShownchannels * traceVspace + nbYspaces * Yspace - (traceVspace/2);
        }
    }
    //traces presented on multiple columns
    else{
        if(!isInit){
            if(nbSamples < viewport.width() || printState) downSampling = 1;
            else{
                int nbGroups = shownGroupsChannels.count();
                if(nbGroups == 0) {
                    traceWidth = 0;
                    downSampling = 1;
                }
                else{
                    traceWidth = (viewport.width() - (nbGroups - 1) * xMargin) / nbGroups;
                    downSampling = static_cast<float>(nbSamples) / static_cast<float>(traceWidth);
                }
            }
        }

        int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
        timeStep = downSampling * timeStepUnit;

        //Those variables depend on the number of groups,the number of channels and the size of the previous window and viewport rectangles.
        XGroupSpace = viewportToWorldWidth(xMargin);
        abscissaMax = 2 * borderX + (nbSamplesToDraw -1) * Xstep * nbGps + (nbGps - 1) * XGroupSpace;
        Xshift = (nbSamplesToDraw - 1) * Xstep + XGroupSpace;

        int maxNbChannels = 0;
        QMap<int, QList<int> >::Iterator iterator;
        for(iterator = shownGroupsChannels.begin(); iterator != shownGroupsChannels.end(); ++iterator){
            int currentNbChannels = static_cast<QList<int> >(iterator.value()).size();
            if(currentNbChannels > maxNbChannels) maxNbChannels = currentNbChannels;
        }

        nbClusters = 0;
        QMap<int, QList<int> >::Iterator clustersIterator;
        for(clustersIterator = selectedClusters.begin(); clustersIterator != selectedClusters.end(); ++clustersIterator){
            int currentNbClusters = static_cast<QList<int> >(clustersIterator.value()).size();
            nbClusters += currentNbClusters;
        }

        //there are cluster raster
        if(raster && nbClusters != 0){
            int maxNbClusters = 0;

            //Compute the maximum number of clusters which will be drawn beneath a group
            QList<int> groupIds = shownGroupsChannels.keys();
            QList<int>::iterator groupIterator;
            for(groupIterator = groupIds.begin(); groupIterator != groupIds.end(); ++groupIterator){
                int currentNbClusters = 0;
                QList<int> clusterFileList = (*groupClusterFiles)[*groupIterator];
                QList<int>::iterator spikeGroupIterator;
                for(spikeGroupIterator = clusterFileList.begin(); spikeGroupIterator != clusterFileList.end(); ++spikeGroupIterator){
                    if(selectedClusters.contains(*spikeGroupIterator)){
                        QList<int> selection = static_cast<QList<int> >(selectedClusters[*spikeGroupIterator]);
                        currentNbClusters += selection.size();
                    }
                }
                if(currentNbClusters > maxNbClusters) maxNbClusters = currentNbClusters;
            }

            int rasterTotalHeight = YTracesRasterSeparator + maxNbClusters * rasterHeight + (maxNbClusters - 1) * YRasterSpace;

            ordinateMin = -(borderY + borderY/2 + maxNbChannels * traceVspace + (maxNbChannels - 1) * Yspace
                            + rasterTotalHeight);
            Y0 = borderY/2 + maxNbChannels * traceVspace + (maxNbChannels - 1) * Yspace - (traceVspace/2)
                    + rasterTotalHeight;

            Y0Raster = borderY/2 + rasterTotalHeight - YTracesRasterSeparator;
        }
        else{
            ordinateMin = -(2 * borderY + maxNbChannels * traceVspace + (maxNbChannels - 1) * Yspace);
            Y0 = borderY + maxNbChannels * traceVspace + (maxNbChannels - 1) * Yspace - (traceVspace/2);
        }
    }

    //Set the window
    window = ZoomWindow(QRect(QPoint(abscissaMin,ordinateMin),QPoint(abscissaMax,ordinateMax)));
    wholeWindow = static_cast<QRect>(window);

    if(columnDisplayChanged || groupsChanged){
        columnDisplayChanged = false;
        groupsChanged = false;
        updateWindow();
    }

    //Certain variables used to compute the window in multicolumns mode depend on the size of the previous window and viewport rectangles.
    //To have an acurate window size, we loop until the size of the window is stabilized.
    if(multiColumns && oldXshift != Xshift) updateWindow();

    //Recompute the display gains
    computeChannelDisplayGain();

    //Everything has to be redraw
    invalidate(REDRAW);
}


void TraceView::drawTrace(QPainter& painter,int limit,int basePosition,int X,int channelId,int nbSamplesToDraw,bool mouseMoveEvent){
    const int firstX = X;
    // the detected spikes over the trace just drawn -- not over the erasing pass (the background's pen)
    auto detected = [&]() {
        if (painter.pen().color() != palette().color(backgroundRole()))
            drawDetectedColumns(painter, limit, basePosition, firstX, channelId, nbSamplesToDraw);
    };
    // the collision rows' partners, after whatever else is drawn over the trace
    const QColor traceColor = painter.pen().color();
    auto partners = [&]() {
        if (traceColor != palette().color(backgroundRole()))
            drawPartnerColumns(painter, limit, basePosition, firstX, channelId, nbSamplesToDraw, traceColor);
    };
    bool areClustersToDraw = false;
    int clusterFileId = 0;
    QString providerName;
    if(!clusterProviders.isEmpty()){
        clusterFileId = (*channelClusterFiles)[channelId];
        providerName = QString::fromLatin1("%1").arg(clusterFileId);
        if(clustersData.contains(providerName))
            areClustersToDraw = true;
    }

    if(!waveforms || (waveforms && !areClustersToDraw) || (waveforms && areClustersToDraw && mouseMoveEvent) || (waveforms && areClustersToDraw && !selectedClusters.contains(clusterFileId))){
        int start = 1;
        int stop = static_cast<int>(floor(downSampling + 0.5));//included
        long min = data(1,channelId + 1);
        long max = min;
        long value;
        int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);

        for(int k = start + 1;k<= stop;++k){
            value = data(k,channelId + 1);
            if(value < min) min = value;
            if(value > max) max = value;
        }
        int yMin = basePosition - static_cast<long>(min * channelFactors[channelId]);
        int yMax = basePosition - static_cast<long>(max * channelFactors[channelId]);
        if((yMax - yMin) <= limit) {
            painter.drawPoint(X,yMin);
        } else {
            painter.drawLine(X,yMin,X,yMax);
        }
        X += Xstep;
        long previousMin = min;
        long previousMax = max;

        for(int i = 2; i <= nbSamplesToDraw;++i){
            start = static_cast<int>(floor((i-1) * downSampling + 0.5 + 1));//the index in data starts at 1
            stop = qMin(static_cast<int>(floor(i * downSampling + 0.5)),nbSamples);

            min = data(start,channelId + 1);
            max = min;
            for(int k = start + 1;k<= stop;++k){
                value = data(k,channelId + 1);
                if(value < min) min = value;
                if(value > max) max = value;
            }
            if(min > previousMax) min = previousMax;
            if(max < previousMin) max = previousMin;
            previousMax = max;
            previousMin = min;

            yMax = basePosition - static_cast<long>(min * channelFactors[channelId]);
            yMin = basePosition - static_cast<long>(max * channelFactors[channelId]);

            if((yMax - yMin) <= limit){
                painter.drawPoint(X,yMin);
            }
            else{
                painter.drawLine(X,yMin,X,yMax);
            }
            X += Xstep;
        }
        detected();
        partners();
    }
    else{
        //Array containing 4 lines: sample starting index, abscissa, ordinate min, ordinate max
        Array<dataType> traceInfo(4,nbSamplesToDraw);

        int start = 1;
        int stop = static_cast<int>(floor(downSampling + 0.5));//included
        long min = data(1,channelId + 1);
        long max = min;
        long value;
        int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);

        for(int k = start + 1;k<= stop;++k){
            value = data(k,channelId + 1);
            if(value < min) min = value;
            if(value > max) max = value;
        }
        int yMin = basePosition - static_cast<long>(min * channelFactors[channelId]);
        int yMax = basePosition - static_cast<long>(max * channelFactors[channelId]);
        if((yMax - yMin) <= limit){
            painter.drawPoint(X,yMin);
        }
        else{
            painter.drawLine(X,yMin,X,yMax);
        }

        traceInfo(1,1) = 1;
        traceInfo(2,1) = X;
        traceInfo(3,1) = yMin;
        traceInfo(4,1) = yMax;

        X += Xstep;
        long previousMin = min;
        long previousMax = max;

        for(int i = 2; i <= nbSamplesToDraw;++i){
            start = static_cast<int>(floor((i-1) * downSampling + 0.5 + 1));//the index in data starts at 1
            stop = qMin(static_cast<int>(floor(i * downSampling + 0.5)),nbSamples);

            min = data(start,channelId + 1);
            max = min;
            for(int k = start + 1;k<= stop;++k){
                value = data(k,channelId + 1);
                if(value < min) min = value;
                if(value > max) max = value;
            }
            if(min > previousMax) min = previousMax;
            if(max < previousMin) max = previousMin;
            previousMax = max;
            previousMin = min;

            yMax = basePosition - static_cast<long>(min * channelFactors[channelId]);
            yMin = basePosition - static_cast<long>(max * channelFactors[channelId]);

            if((yMax - yMin) <= limit){
                painter.drawPoint(X,yMin);
            }
            else{
                painter.drawLine(X,yMin,X,yMax);
            }

            traceInfo(1,i) = start;
            traceInfo(2,i) = X;
            traceInfo(3,i) = yMin;
            traceInfo(4,i) = yMax;

            X += Xstep;
        }
        detected();

        //Draw the waveforms on top of the trace
        ItemColors* colors = providerItemColors[providerName];
        Array<dataType>& currentData = static_cast<ClusterData*>(clustersData[providerName])->getData();
        int nbSpikes = currentData.nbOfColumns();
        QList<int> clusterList = selectedClusters[clusterFileId];
        int currentIndex = 1;

        for(int i = 1; i < nbSpikes + 1;++i){
            dataType index = currentData(1,i);
            int firstIndex = index - nbSamplesBefore;
            int lastIndex = index + nbSamplesAfter;
            dataType clusterId = currentData(2,i);

            if(clusterList.contains(clusterId)){
                QColor color = colors->color(clusterId);
                QPen pen(color);
                pen.setCosmetic(true);
                painter.setPen(pen);

                for(int j = currentIndex; j <= nbSamplesToDraw;++j){
                    if(firstIndex > traceInfo(1,j)) continue;//case 1
                    else if(firstIndex <= traceInfo(1,j)){//case 2
                        for(int k = j;k<= nbSamplesToDraw;++k){
                            if(traceInfo(1,k) > lastIndex){
                                currentIndex = k;
                                break;
                            }
                            else if(traceInfo(1,k) <= lastIndex){
                                if(traceInfo(3,k) != traceInfo(4,k)) painter.drawLine(traceInfo(2,k),traceInfo(3,k),traceInfo(2,k),traceInfo(4,k));
                                else painter.drawPoint(traceInfo(2,k),traceInfo(3,k));
                            }
                        }
                        break;
                    }
                }//loop on samples to draw
            }
        }//loop on spikes
        partners();                                           // on top of the waveforms
    }//waveform to draw

}

void TraceView::drawTraces(const QList<int> &channels,bool highlight){
    QRect r(static_cast<QRect>(window));

    //Create a painter to paint on the double buffer
    QPainter painter;
    painter.begin(&doublebuffer);

    painter.setWindow(r.left(),r.top(),r.width()-1,r.height()-1);//hack because Qt QRect is used differently in this function

    //Set the viewport (part of the device I want to write on).
    //By default, the viewport is the same as the device's rectangle (contentsRec), taking a smaller
    //one will ensure that the legends (cluster ids) will not ovelap a correlogram.
    painter.setViewport(viewport);


    //Paint the selected channels
    int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);
    int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
    int limit = viewportToWorldHeight(1);

    QList<int>::ConstIterator iterator;
    for(iterator = channels.constBegin();iterator != channels.constEnd();++iterator){
        //if the channel is skipped, do no draw it
        if(skippedChannels.contains(*iterator)) continue;

        int basePosition = channelsStartingOrdinate[*iterator] +  static_cast<long>(data(1,*iterator + 1) * channelFactors[*iterator]);

        //The abscissa of the system coordinate center for the current channel
        int X;
        if(!multiColumns) X = X0;
        else X = channelsStartingAbscissa[*iterator];

        //Get the color associated with the channel and set the color to use to this color
        QColor color = channelColors->color(*iterator);
        if(greyScaleMode){
            int greyvalue = qGray(color.rgb());
            color.setHsv(0,0,greyvalue);
        }

        if(downSampling != 1){
            //draw the trace
            if(highlight){
                QPen pen(color,2);
                pen.setCosmetic(true);
                painter.setPen(pen);
                drawTrace(painter,limit,basePosition,X,*iterator,nbSamplesToDraw);
            }//highlight
            else{
                //erase the previous trace
                QPen pen(palette().color(backgroundRole()),2);
                pen.setCosmetic(true);
                painter.setPen(pen);
                drawTrace(painter,limit,basePosition,X,*iterator,nbSamplesToDraw);

                //redraw the trace
                pen.setColor(color);
                pen.setWidth(1);
                pen.setCosmetic(true);
                painter.setPen(pen);
                if(!multiColumns)
                    X = X0;
                else
                    X = channelsStartingAbscissa[*iterator];
                drawTrace(painter,limit,basePosition,X,*iterator,nbSamplesToDraw);
            }
        }
        else{
            bool areClustersToDraw = false;
            int clusterFileId = 0;
            QString providerName;
            if(!clusterProviders.isEmpty()){
                areClustersToDraw = true;
                clusterFileId = (*channelClusterFiles)[*iterator];
                providerName = QString::fromLatin1("%1").arg(clusterFileId);
                if(clustersData.contains(providerName)) areClustersToDraw = true;
            }

            if(!waveforms || (waveforms && !areClustersToDraw) || (waveforms && areClustersToDraw && !selectedClusters.contains(clusterFileId))){
                QPolygon trace(nbSamples);
                for(int i = 0; i < nbSamples;++i){
                    int y = basePosition - static_cast<long>(data(i + 1,*iterator + 1) * channelFactors[*iterator]);
                    trace.setPoint(i,X,y);
                    X += Xstep;
                }
                if(highlight){
                    QPen pen(color,2);
                    pen.setCosmetic(true);
                    painter.setPen(pen);
                    painter.drawPolyline(trace);
                    drawDetectedOnTrace(painter,trace,*iterator);
                    drawPartnersOnTrace(painter,trace,*iterator,color);
                }
                else{
                    QPen pen(palette().color(backgroundRole()),2);
                    pen.setCosmetic(true);
                    painter.setPen(pen);
                    painter.drawPolyline(trace);
                    pen.setColor(color);
                    pen.setWidth(1);
                    painter.setPen(pen);
                    painter.drawPolyline(trace);
                    drawDetectedOnTrace(painter,trace,*iterator);
                    drawPartnersOnTrace(painter,trace,*iterator,color);
                }
            }
            else{
                //Array containing 3 lines: sample index, abscissa and ordinate
                Array<dataType> traceInfo(3,nbSamples);
                QPolygon trace(nbSamples);
                for(int i = 1; i <= nbSamples;++i){
                    int y = basePosition - static_cast<long>(data(i,*iterator + 1) * channelFactors[*iterator]);
                    trace.setPoint(i - 1,X,y);
                    traceInfo(1,i) = i;
                    traceInfo(2,i) = X;
                    traceInfo(3,i) = y;
                    X += Xstep;
                }
                if(highlight){
                    QPen pen(color,2);
                    pen.setCosmetic(true);
                    painter.setPen(pen);
                    painter.drawPolyline(trace);
                    drawDetectedOnTrace(painter,trace,*iterator);
                }
                else{
                    QPen pen(palette().color(backgroundRole()),2);
                    pen.setCosmetic(true);
                    painter.setPen(pen);

                    painter.drawPolyline(trace);
                    pen.setColor(color);
                    pen.setWidth(1);
                    painter.setPen(pen);
                    painter.drawPolyline(trace);
                    drawDetectedOnTrace(painter,trace,*iterator);
                }

                //Draw the waveforms on top of the trace
                ItemColors* colors = providerItemColors[providerName];
                Array<dataType>& currentData = static_cast<ClusterData*>(clustersData[providerName])->getData();
                int nbSpikes = currentData.nbOfColumns();
                QList<int> clusterList = selectedClusters[clusterFileId];
                int currentIndex = 1;

                for(int i = 1; i < nbSpikes + 1;++i){
                    dataType index = currentData(1,i);
                    int firstIndex = qMax(0L,index - nbSamplesBefore);
                    int lastIndex = qMin(static_cast<long>(nbSamples),index + nbSamplesAfter);
                    int nbWaveformSamples = lastIndex - firstIndex + 1;
                    dataType clusterId = currentData(2,i);

                    if(clusterList.contains(clusterId)){
                        QColor clusterColor = colors->color(clusterId);
                        for(int j = currentIndex; j <= nbSamples;++j){
                            if(firstIndex > traceInfo(1,j)) continue;//case 1
                            else if(firstIndex == traceInfo(1,j)){//case 2
                                QPolygon waveform(nbWaveformSamples);
                                int pos = 0;
                                for(int k = firstIndex;k<= lastIndex;++k){
                                    waveform.setPoint(pos,traceInfo(2,k),traceInfo(3,k));
                                    pos++;
                                }
                                if(highlight){
                                    QPen pen(clusterColor,2);
                                    pen.setCosmetic(true);
                                    painter.setPen(pen);
                                    painter.drawPolyline(waveform);
                                }
                                else{
                                    QPen pen(palette().color(backgroundRole()),2);
                                    pen.setCosmetic(true);
                                    painter.setPen(pen);
                                    painter.drawPolyline(waveform);
                                    pen.setColor(clusterColor);
                                    pen.setWidth(1);
                                    pen.setCosmetic(true);
                                    painter.setPen(pen);
                                    painter.drawPolyline(waveform);
                                }
                                currentIndex = firstIndex;
                                break;
                            }
                        }//loop on samples to draw
                    }
                }//loop on spikes
                drawPartnersOnTrace(painter,trace,*iterator,color);   // on top of the waveforms
            }//else waveform
        }
    }

    //reset transformation due to setWindow and setViewport
    painter.resetTransform() ;

    //Draw channel ids and amplitude on the left side.
    if(showLabels){
        QFont f("Helvetica",8);
        painter.setFont(f);
        QPen pen(colorLegend);
        pen.setCosmetic(true);
        painter.setPen(pen); //set the color for the legends.
        QRect windowRectangle(static_cast<QRect>(window));
        for(iterator = channels.begin();iterator != channels.end();++iterator){
            //if the channel is skipped, do no draw it
            if(skippedChannels.contains(*iterator)) continue;

            int position = channelsStartingOrdinate[*iterator];
            int abscissa = channelsStartingAbscissa[*iterator];
            QRect labelRect;
            QRect rHighlight;
            //If the view was zoomed and the left margin (where the ids and gains of the channels of the first group are displayed) is not
            //shown (r.left() != 0), the coordinates have to be adjusted. Indeed, this margin is outside the world but in the viewport.
            if(windowRectangle.left() != 0){
                labelRect = QRect(worldToViewport(abscissa,position).x() - xMargin,worldToViewport(abscissa,position).y(),xMargin - 4,worldToViewportHeight(traceVspace + Yspace));
                rHighlight = QRect(worldToViewport(abscissa,position).x() - xMargin,worldToViewport(abscissa,position).y(),xMargin - 4,12);
            }
            else{
                labelRect = QRect(worldToViewport(abscissa,position).x() + 4,worldToViewport(abscissa,position).y(),xMargin - 4,worldToViewportHeight(traceVspace + Yspace));
                rHighlight = QRect(worldToViewport(abscissa,position).x() + 4,worldToViewport(abscissa,position).y(),xMargin - 4,12);
            }
            float gain = channelDisplayGains[*iterator];
            if(highlight)
                painter.fillRect(rHighlight,palette().highlight());
            else
                painter.fillRect(rHighlight,palette().color(backgroundRole()));
            painter.drawText(labelRect,Qt::AlignHCenter | Qt::AlignTop,QString::fromLatin1("%1 x%2").arg(*iterator).arg(gain,0,'f',2));
        }
    }

    //Closes the painter on the double buffer
    painter.end();

    //Draw the double buffer (pixmap) by copying it into the widget device.
    update();

}

// Render the current [startTime,endTime] window of traces into `painter`: lays the
// shown channels out in one column or several (multiColumns), draws each channel's
// samples decimated by `downSampling`, and records every channel's baseline ordinate
// in channelsStartingOrdinate — the cache the click hit-testing and the spike/event
// overlays read back.  The per-frame hot path; distinct from the (channels,highlight)
// overload above, which repaints selected channels onto the double buffer.
void TraceView::drawTraces(QPainter& painter){
    channelsStartingOrdinate.clear();
    int limit = viewportToWorldHeight(1);
    int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);
    int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));

    //traces presented on multiple columns
    if(multiColumns){
        //The abscissa of the system coordinate center for the current channel
        int X = X0;
        //The ordinate of the system coordinate center for the current channel
        int Y = Y0;

        //Start at the top of the view.

        //Loop on all the groups (one by column)
        clustersOrder.clear();
        rasterOrdinates.clear();
        rasterAbscisses.clear();
        QList<int> groupIds = shownGroupsChannels.keys();
        QList<int>::iterator iterator;
        for(iterator = groupIds.begin(); iterator != groupIds.end(); ++iterator){

            //Draw events
            if(!selectedEvents.isEmpty()){
                QRect windowRectangle(static_cast<QRect>(window));
                int top = windowRectangle.top();
                int bottom = windowRectangle.bottom();
                QPen pen(Qt::DotLine);

                QMap<QString, QList<int> >::Iterator eventIterator;
                for(eventIterator = selectedEvents.begin(); eventIterator != selectedEvents.end(); ++eventIterator){
                    QList<int> eventList = eventIterator.value();
                    QString providerName = eventIterator.key();
                    if(eventList.size() == 0 || eventsData[providerName] == 0) continue;
                    ItemColors* colors = providerItemColors[providerName];
                    Array<dataType>& currentData = static_cast<EventData*>(eventsData[providerName])->getTimes();
                    Array<int>& currentIds = static_cast<EventData*>(eventsData[providerName])->getIds();
                    int nbEvents = currentData.nbOfColumns();
                    for(int i = 1; i <= nbEvents;++i){
                        dataType index = currentData(1,i);
                        int eventId = currentIds(1,i);
                        if(eventList.contains(eventId)){
                            QColor color = colors->color(eventId);
                            pen.setColor(color);
                            pen.setCosmetic(true);
                            painter.setPen(pen);
                            int abscissa = X + static_cast<int>(0.5 + (static_cast<float>(index) / downSampling));
                            painter.drawLine(abscissa,top,abscissa,bottom);
                        }
                    }
                }
            }//events
            if(verticalLines && nbClusters != 0){
                QRect windowRectangle(static_cast<QRect>(window));
                int top = windowRectangle.top();
                int bottom = windowRectangle.bottom();
                QList<int> clusterFileList = (*groupClusterFiles)[*iterator];

                QMap<int,QList<int> >::Iterator selectedIterator;
                for(selectedIterator = selectedClusters.begin(); selectedIterator != selectedClusters.end(); ++selectedIterator){
                    //Only draw vertical lines for clusters contained in a cluster file containing data for channels of the current group
                    if(!clusterFileList.contains(selectedIterator.key())) continue;
                    QString providerName = QString::fromLatin1("%1").arg(selectedIterator.key());
                    if(clustersData[providerName] == 0)
                        continue;

                    ItemColors* colors = providerItemColors[providerName];
                    Array<dataType>& currentData = static_cast<ClusterData*>(clustersData[providerName])->getData();
                    int nbSpikes = currentData.nbOfColumns();
                    QList<int> clusterList = selectedIterator.value();
                    QList<int>::iterator clusterIterator;
                    for(clusterIterator = clusterList.begin(); clusterIterator != clusterList.end(); ++clusterIterator){
                        QColor color = colors->color(*clusterIterator);
                        QPen pen(color);
                        pen.setCosmetic(true);
                        painter.setPen(pen);
                        for(int i = 1; i <= nbSpikes;++i){
                            dataType index = currentData(1,i);
                            dataType clusterId = currentData(2,i);
                            if(clusterId == *clusterIterator){
                                int abscissa = X + static_cast<int>(0.5 + (static_cast<float>(index) / downSampling));
                                painter.drawLine(abscissa,top,abscissa,bottom);
                            }
                        }
                    }
                }
            }//verticalLines

            QList<int> channelIds = shownGroupsChannels[*iterator];
            int currentNbChannels = channelIds.size();

            QList<int> positions;
            int y = Y;
            for(int j = 0; j < currentNbChannels; ++j){
                int channelId = channelIds[j];
                int position = -y + channelOffsets[channelId];
                positions.append(position);
                channelsStartingOrdinate.insert(channelId,position - static_cast<long>(data(1,channelId + 1) * channelFactors[channelId]));
                channelsStartingAbscissa.insert(channelId,X);
                y -= Yshift;
            }

            for(int j = 0; j < currentNbChannels; ++j){
                int channelId = channelIds[j];
                //The abscissa of the system coordinate center for the current channel
                int x = 0;

                //if the channel is skipped, do no draw it
                if(skippedChannels.contains(channelId)) continue;

                QColor color = channelColors->color(channelId);

                if(greyScaleMode){
                    int greyvalue = qGray(color.rgb());
                    color.setHsv(0,0,greyvalue);
                }
                QPen pen(color,1);
                if(selectedChannels.contains(channelId))
                    pen.setWidth(2);
                pen.setCosmetic(true);
                painter.setPen(pen);

                if(downSampling != 1){
                    drawTrace(painter,limit,positions[j],X,channelId,nbSamplesToDraw);
                }
                else{
                    bool areClustersToDraw = false;
                    int clusterFileId = 0;
                    QString providerName;
                    if(!clusterProviders.isEmpty()){
                        areClustersToDraw = true;
                        clusterFileId = (*channelClusterFiles)[channelId];
                        providerName = QString::fromLatin1("%1").arg(clusterFileId);
                        if(clustersData.contains(providerName))
                            areClustersToDraw = true;
                    }

                    if(!waveforms || (waveforms && !areClustersToDraw) || (waveforms && areClustersToDraw && !selectedClusters.contains(clusterFileId))){
                        QPolygon trace(nbSamples);
                        for(int i = 0; i < nbSamples;++i){
                            int sampleY = positions.at(j) - static_cast<long>(data(i + 1,channelId + 1) * channelFactors[channelId]);
                            trace.setPoint(i,X + x,sampleY);
                            x += Xstep;
                        }
                        painter.drawPolyline(trace);
                        drawDetectedOnTrace(painter,trace,channelId);
                        drawPartnersOnTrace(painter,trace,channelId,color);
                    }
                    else{
                        //Array containing 3 lines: sample index, abscissa and ordinate
                        Array<dataType> traceInfo(3,nbSamples);
                        QPolygon trace(nbSamples);
                        for(int i = 1; i <= nbSamples;++i){
                            int sampleY = positions.at(j) - static_cast<long>(data(i,channelId + 1) * channelFactors[channelId]);
                            trace.setPoint(i - 1,X + x,sampleY);
                            traceInfo(1,i) = i;
                            traceInfo(2,i) = X + x;
                            traceInfo(3,i) = sampleY;
                            x += Xstep;
                        }
                        painter.drawPolyline(trace);
                        drawDetectedOnTrace(painter,trace,channelId);

                        //Draw the waveforms on top of the trace
                        ItemColors* colors = providerItemColors[providerName];
                        Array<dataType>& currentData = static_cast<ClusterData*>(clustersData[providerName])->getData();
                        int nbSpikes = currentData.nbOfColumns();
                        QList<int> clusterList = selectedClusters[clusterFileId];
                        int currentIndex = 1;

                        for(int i = 1; i < nbSpikes + 1;++i){
                            dataType index = currentData(1,i);
                            int firstIndex = qMax(1L,index - nbSamplesBefore);
                            int lastIndex = qMin(long(nbSamples),index + nbSamplesAfter);
                            int nbWaveformSamples = lastIndex - firstIndex + 1;
                            dataType clusterId = currentData(2,i);

                            if(clusterList.contains(clusterId)){
                                QColor clusterColor = colors->color(clusterId);
                                QPen clusterPen(clusterColor,1);
                                clusterPen.setCosmetic(true);
                                if(selectedChannels.contains(channelId))
                                    clusterPen.setWidth(2);
                                painter.setPen(clusterPen);

                                for(int sampleIndex = currentIndex; sampleIndex <= nbSamples;++sampleIndex){
                                    if(firstIndex > traceInfo(1,sampleIndex)) continue;//case 1
                                    else if(firstIndex == traceInfo(1,sampleIndex)){//case 2
                                        QPolygon waveform(nbWaveformSamples);
                                        int pos = 0;
                                        for(int k = firstIndex;k<= lastIndex;++k){
                                            waveform.setPoint(pos,traceInfo(2,k),traceInfo(3,k));
                                            pos++;
                                        }
                                        painter.drawPolyline(waveform);
                                        currentIndex = firstIndex;
                                        break;
                                    }
                                }//loop on samples to draw
                            }
                        }//loop on spikes
                        drawPartnersOnTrace(painter,trace,channelId,color);   // on top of the waveforms
                    }//else waveform
                }
            }

            //Loop on all the selected clusters (first on the cluster files containing selected clusters) if the raster is asked.
            if(raster && nbClusters != 0){
                int rasterY = Y0Raster;

                QList<int> clusterFileList = (*groupClusterFiles)[*iterator];

                QMap<int,QList<int> >::Iterator selectedIterator;
                for(selectedIterator = selectedClusters.begin(); selectedIterator != selectedClusters.end(); ++selectedIterator){
                    //Only draw rasters for clusters contained in a cluster file containing data for channels of the current group
                    if(!clusterFileList.contains(selectedIterator.key())) continue;
                    QList<int> clusterList = selectedIterator.value();
                    if(clusterList.isEmpty())
                        continue;
                    QString providerName = QString::fromLatin1("%1").arg(selectedIterator.key());
                    ItemColors* colors = providerItemColors[providerName];
                    Array<dataType>& currentData = static_cast<ClusterData*>(clustersData[providerName])->getData();
                    int nbSpikes = currentData.nbOfColumns();
                    QList<int>::iterator clusterIterator;
                    for(clusterIterator = clusterList.begin(); clusterIterator != clusterList.end(); ++clusterIterator){
                        QString identifier = QString("%1-%2").arg(providerName, clusterLabel(*clusterIterator));
                        clustersOrder.append(identifier);
                        rasterOrdinates.append(-rasterY);
                        rasterAbscisses.append(X);
                        QColor color = colors->color(*clusterIterator);
                        QPen pen(color);
                        pen.setCosmetic(true);
                        painter.setPen(pen);
                        int bottom = rasterY - rasterHeight;
                        for(int i = 1; i <= nbSpikes;++i){
                            dataType index = currentData(1,i);
                            dataType clusterId = currentData(2,i);
                            if(clusterId == *clusterIterator){
                                int abscissa = X + static_cast<int>(0.5 + (static_cast<float>(index) / downSampling));
                                painter.drawLine(abscissa,-rasterY,abscissa,-bottom);
                            }
                        }
                        rasterY -= (rasterHeight + YRasterSpace);
                    }
                }
            }//raster
            X += Xshift;
        }//groups (<=> columns)
    }//multicolumns
    //traces presented on a single column
    else{
        //Draw events
        if(!selectedEvents.isEmpty()){
            QRect windowRectangle(static_cast<QRect>(window));
            int top = windowRectangle.top();
            int bottom = windowRectangle.bottom();
            QPen pen(Qt::DotLine);
            QMap<QString, QList<int> >::Iterator iterator;
            for(iterator = selectedEvents.begin(); iterator != selectedEvents.end(); ++iterator){
                QList<int> eventList = iterator.value();
                QString providerName = iterator.key();

                if(eventList.isEmpty() || eventsData[providerName] == 0) continue;
                ItemColors* colors = providerItemColors[providerName];
                Array<dataType>& currentData = static_cast<EventData*>(eventsData[providerName])->getTimes();
                Array<int>& currentIds = static_cast<EventData*>(eventsData[providerName])->getIds();
                int nbEvents = currentData.nbOfColumns();
                for(int i = 1; i <= nbEvents;++i){
                    dataType index = currentData(1,i);
                    int eventId = currentIds(1,i);
                    if(eventList.contains(eventId)){
                        QColor color = colors->color(eventId);
                        pen.setColor(color);
                        pen.setCosmetic(true);
                        painter.setPen(pen);
                        int abscissa = static_cast<int>(0.5 + (static_cast<float>(index) / downSampling));
                        painter.drawLine(abscissa,top,abscissa,bottom);
                    }
                }
            }
        }//events

        //Draw clusters on vertical lines
        if(verticalLines && nbClusters != 0){
            QRect windowRectangle(static_cast<QRect>(window));
            int top = windowRectangle.top();
            int bottom = windowRectangle.bottom();
            QHashIterator<QString, ClusterData*> iterator(clustersData);
            while (iterator.hasNext()) {
                iterator.next();
                ItemColors* colors = providerItemColors[iterator.key()];
                QList<int> clusterList = selectedClusters[iterator.key().toInt()];
                Array<dataType>& currentData = iterator.value()->getData();
                int nbSpikes = currentData.nbOfColumns();

                for(int i = 1; i < nbSpikes + 1;++i){
                    dataType index = currentData(1,i);
                    dataType clusterId = currentData(2,i);

                    if(clusterList.contains(clusterId)){
                        QColor color = colors->color(clusterId);
                        QPen pen(color);
                        pen.setCosmetic(true);
                        painter.setPen(pen);
                        int abscissa = static_cast<int>(0.5 + (static_cast<float>(index) / downSampling));
                        painter.drawLine(abscissa,top,abscissa,bottom);
                    }
                }
            }
        }//verticalLines

        //The ordinate of the system coordinate center for the current channel
        int Y = Y0;
        //Start at the top of the view.

        //Loop on all the groups
        QList<int> groupIds = shownGroupsChannels.keys();
        QList<int>::iterator iterator;
        for(iterator = groupIds.begin(); iterator != groupIds.end(); ++iterator){
            QList<int> channelIds = shownGroupsChannels[*iterator];
            int currentNbChannels = channelIds.size();

            QList<int> positions;
            int y = Y;
            for(int j = 0; j < currentNbChannels; ++j){
                int channelId = channelIds[j];
                int position = -y + channelOffsets[channelId];
                positions.append(position);
                channelsStartingOrdinate.insert(channelId,position - static_cast<long>(data(1,channelId + 1) * channelFactors[channelId]));
                channelsStartingAbscissa.insert(channelId,X0);
                y -= Yshift;
            }


            for(int j = 0; j < currentNbChannels; ++j){
                int channelId = channelIds[j];

                //if the channel is skipped, do no draw it
                if(skippedChannels.contains(channelId)) continue;

                //The abscissa of the system coordinate center for the current channel
                int X = X0;

                //Get the color associated with the channel and set the color to use to this color
                QColor color = channelColors->color(channelId);
                if(greyScaleMode){
                    int greyvalue = qGray(color.rgb());
                    color.setHsv(0,0,greyvalue);
                }
                QPen pen(color,1);
                if(selectedChannels.contains(channelId)) pen.setWidth(2);
                pen.setCosmetic(true);
                painter.setPen(pen);

                if(downSampling != 1){
                    drawTrace(painter,limit,positions[j],X,channelId,nbSamplesToDraw);
                }
                else{
                    bool areClustersToDraw = false;
                    int clusterFileId = 0;
                    QString providerName;

                    if(!clusterProviders.isEmpty()){
                        areClustersToDraw = true;
                        clusterFileId = (*channelClusterFiles)[channelId];
                        providerName = QString::fromLatin1("%1").arg(clusterFileId);
                        if(clustersData.contains(providerName))
                            areClustersToDraw = true;
                    }

                    if(!waveforms || (waveforms && !areClustersToDraw) || (waveforms && areClustersToDraw && !selectedClusters.contains(clusterFileId))){
                        QPolygon trace(nbSamples);
                        for(int i = 0; i < nbSamples;++i){
                            int sampleY = positions[j] - static_cast<long>(data(i + 1,channelId + 1) * channelFactors[channelId]);
                            trace.setPoint(i,X,sampleY);
                            X += Xstep;
                        }
                        painter.drawPolyline(trace);
                        drawDetectedOnTrace(painter,trace,channelId);
                        drawPartnersOnTrace(painter,trace,channelId,color);
                    }
                    else{
                        //Array containing 3 lines: sample index, abscissa and ordinate
                        Array<dataType> traceInfo(3,nbSamples);
                        QPolygon trace(nbSamples);
                        for(int i = 1; i <= nbSamples;++i){
                            int sampleY = positions[j] - static_cast<long>(data(i,channelId + 1) * channelFactors[channelId]);
                            trace.setPoint(i - 1,X,sampleY);
                            traceInfo(1,i) = i;
                            traceInfo(2,i) = X;
                            traceInfo(3,i) = sampleY;
                            X += Xstep;
                        }
                        painter.drawPolyline(trace);
                        drawDetectedOnTrace(painter,trace,channelId);

                        //Draw the waveforms on top of the trace
                        ItemColors* colors = providerItemColors[providerName];

                        Array<dataType>& currentData = static_cast<ClusterData*>(clustersData[providerName])->getData();
                        int nbSpikes = currentData.nbOfColumns();
                        QList<int> clusterList = selectedClusters[clusterFileId];
                        int currentIndex = 1;

                        for(int i = 1; i < nbSpikes + 1;++i){
                            dataType index = currentData(1,i);
                            int firstIndex = qMax(1L,index - nbSamplesBefore);
                            int lastIndex = qMin(static_cast<long>(nbSamples),index + nbSamplesAfter);
                            int nbWaveformSamples = lastIndex - firstIndex + 1;
                            dataType clusterId = currentData(2,i);

                            if(clusterList.contains(clusterId)){
                                QColor clusterColor = colors->color(clusterId);
                                QPen clusterPen(clusterColor,1);
                                if(selectedChannels.contains(channelId)) clusterPen.setWidth(2);
                                clusterPen.setCosmetic(true);
                                painter.setPen(clusterPen);

                                for(int sampleIndex = currentIndex; sampleIndex <= nbSamples;++sampleIndex){
                                    if(firstIndex > traceInfo(1,sampleIndex)) continue;//case 1
                                    else if(firstIndex == traceInfo(1,sampleIndex)){//case 2
                                        QPolygon waveform(nbWaveformSamples);
                                        int pos = 0;
                                        for(int k = firstIndex;k<= lastIndex;++k){
                                            waveform.setPoint(pos,traceInfo(2,k),traceInfo(3,k));
                                            pos++;
                                        }
                                        painter.drawPolyline(waveform);
                                        currentIndex = firstIndex;
                                        break;
                                    }
                                }//loop on samples to draw
                            }
                        }//loop on spikes
                        drawPartnersOnTrace(painter,trace,channelId,color);   // on top of the waveforms
                    }//else waveform
                }

            }

            Y -= (currentNbChannels * traceVspace + (currentNbChannels -1) * Yspace);
            Y -= YGroupSpace;
        }//groups

        clustersOrder.clear();
        rasterOrdinates.clear();
        rasterAbscisses.clear();

        //Loop on all the selected clusters (first on the cluster files containing selected clusters) if the raster is asked.
        if(raster && nbClusters != 0){
            Y = Y0Raster;

            QMap<int,QList<int> >::Iterator clusterFileIterator;
            for(clusterFileIterator = selectedClusters.begin(); clusterFileIterator != selectedClusters.end(); ++clusterFileIterator){
                QList<int> clusterList = clusterFileIterator.value();
                if(clusterList.size() == 0) continue;
                QString providerName = QString::fromLatin1("%1").arg(clusterFileIterator.key());
                ItemColors* colors = providerItemColors[providerName];
                Array<dataType>& currentData = static_cast<ClusterData*>(clustersData[providerName])->getData();
                int nbSpikes = currentData.nbOfColumns();
                QList<int>::iterator clusterIterator;
                for(clusterIterator = clusterList.begin(); clusterIterator != clusterList.end(); ++clusterIterator){
                    QString identifier = QString("%1-%2").arg(providerName, clusterLabel(*clusterIterator));
                    clustersOrder.append(identifier);
                    rasterOrdinates.append(-Y);
                    rasterAbscisses.append(0);
                    QColor color = colors->color(*clusterIterator);
                    QPen pen(color);
                    pen.setCosmetic(true);
                    painter.setPen(pen);
                    int bottom = Y - rasterHeight;
                    for(int i = 1; i < nbSpikes + 1;++i){
                        dataType index = currentData(1,i);
                        dataType clusterId = currentData(2,i);
                        if(clusterId == *clusterIterator){
                            int abscissa = static_cast<int>(0.5 + (static_cast<float>(index) / downSampling));
                            painter.drawLine(abscissa,-Y,abscissa,-bottom);
                        }
                    }
                    Y -= (rasterHeight + YRasterSpace);
                }
            }
        }//raster
    }//single column
}

void TraceView::drawChannelIdsAndGain(QPainter& painter){
    QFont f("Helvetica",8);
    painter.setFont(f);
    QPen pen(colorLegend);
    pen.setCosmetic(true);
    painter.setPen(pen); //set the color for the legends.
    QRect windowRectangle(static_cast<QRect>(window));

    if(!multiColumns && (windowRectangle.left() >= xMargin)){
    }
    else{
        QList<int> groupIds = shownGroupsChannels.keys();
        QList<int>::iterator iterator;
        for(iterator = groupIds.begin(); iterator != groupIds.end(); ++iterator){
            QList<int> channelIds = shownGroupsChannels[*iterator];
            QList<int>::iterator channelIterator;
            for(channelIterator = channelIds.begin(); channelIterator != channelIds.end(); ++channelIterator){
                //if the channel is skipped, do no draw it
                // if(skippedChannels.contains(*channelIterator )) continue;

                int position = channelsStartingOrdinate[*channelIterator];
                int abscissa = channelsStartingAbscissa[*channelIterator];
                QRect r;
                QRect rHighlight;
                //If the view was zoomed and the left margin (where the ids and gains of the channels of the first group are displayed) is not
                //shown (r.left() != 0), the coordinates have to be adjusted. Indeed, this margin is outside the world but in the viewport.
                if(windowRectangle.left() != 0){
                    r = QRect(worldToViewport(abscissa,position).x() - xMargin,worldToViewport(abscissa,position).y(),xMargin - 4,worldToViewportHeight(traceVspace + Yspace));
                    rHighlight = QRect(worldToViewport(abscissa,position).x() - xMargin,worldToViewport(abscissa,position).y(),xMargin - 4,12);
                }
                else{
                    r = QRect(worldToViewport(abscissa,position).x() + 4,worldToViewport(abscissa,position).y(),xMargin - 4,worldToViewportHeight(traceVspace + Yspace));
                    rHighlight = QRect(worldToViewport(abscissa,position).x() + 4,worldToViewport(abscissa,position).y(),xMargin - 4,12);
                }
                float gain = channelDisplayGains[*channelIterator];
                if(selectedChannels.contains(*channelIterator))
                    painter.fillRect(rHighlight,palette().highlight());
                else
                    painter.fillRect(rHighlight,palette().color(backgroundRole()));

                painter.drawText(r,Qt::AlignHCenter | Qt::AlignTop,QString("%1 x%2").arg(*channelIterator).arg(gain,0,'f',2));
            }
        }
        if(raster){
            //Draw the cluster labels
            for(int i = 0;i < static_cast<int>(clustersOrder.size());++i){
                int position = rasterOrdinates.at(i);
                QString clusterIdentifier = clustersOrder.at(i);
                int abscissa = rasterAbscisses.at(i);
                QRect r;
                QRect rHighlight;

                if(windowRectangle.left() != 0){
                    r = QRect(worldToViewport(abscissa,position).x() - xMargin,worldToViewport(abscissa,position).y(),xMargin - 4,worldToViewportHeight(traceVspace + Yspace));
                    rHighlight = QRect(worldToViewport(abscissa,position).x() - xMargin,worldToViewport(abscissa,position).y(),xMargin - 4,12);
                }
                else{
                    r = QRect(worldToViewport(abscissa,position).x() + 4,worldToViewport(abscissa,position).y(),xMargin - 4,worldToViewportHeight(traceVspace + Yspace));
                    rHighlight = QRect(worldToViewport(abscissa,position).x() + 4,worldToViewport(abscissa,position).y(),xMargin - 4,12);
                }

                painter.fillRect(rHighlight,palette().color(backgroundRole()));
                painter.drawText(r,Qt::AlignHCenter | Qt::AlignTop,clusterIdentifier);
            }
        }
    }
}

void TraceView::drawTimeLine(int x,bool initialLine,bool eraseLine){

    QPainter painter;
    painter.begin(this);
    //set the window (part of the world I want to show)
    QRect r(static_cast<QRect>(window));

    painter.setWindow(r.left(),r.top(),r.width()-1,r.height()-1);//hack because Qt QRect is used differently in this function
    painter.setViewport(viewport);

    QPen pen(Qt::color0,1);
    pen.setCosmetic(true);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    int top = r.top();
    int bottom = r.bottom();
    int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);
    int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
    int delta = x - lastClickAbscissa;
    QList<int> currentAbscissae;

    int nbColumns;
    int groupIndex = 0;
    QList<int> max;
    QList<int> min;

    if(multiColumns){
        nbColumns = shownGroupsChannels.count();
        //Compute the current abscissae in each group
        for(int i = 0; i<nbColumns;++i){
            currentAbscissae.append(linePositions.at(i) + delta);
        }

        //left margin is visible
        if(r.left() == 0){
            if(lastClickAbscissa <= (Xshift - XGroupSpace)) groupIndex = 0;
            else groupIndex = ((lastClickAbscissa - (Xshift - XGroupSpace)) / Xshift) + 1;
        }
        //left margin is invisible
        else{
            int shift = (nbSamplesToDraw - 1) * Xstep;
            if(lastClickAbscissa < shift + XGroupSpace) groupIndex = 0;
            else groupIndex = ((lastClickAbscissa - (shift + XGroupSpace)) / Xshift) + 1;
        }
        //Compute the min and max abscissae in each group
        for(int i = 0; i<nbColumns;++i){
            min.append(X0 + i * Xshift);
            max.append(X0 + i * Xshift + nbSamplesToDraw - 1);//points draw from 0 to (nbSamplesToDraw - 1)
        }
    }
    else{
        nbColumns = 1;
        currentAbscissae.append(linePositions[0] + delta);
        max.append(nbSamplesToDraw - 1);//points draw from 0 to (nbSamplesToDraw - 1)
        min.append(borderX);
    }

    //If the user went to far on the left, draw a line at the minimum min
    if(currentAbscissae[groupIndex] < min[groupIndex]){
        if(!initialLine){
            int previousDelta = previousDragAbscissa - lastClickAbscissa;
            QList<int> previousAbscissae;
            for(int i = 0; i<nbColumns;++i) previousAbscissae.append(linePositions[i] + previousDelta);
            if(previousAbscissae[groupIndex] >= min[groupIndex]){
                for(int i = 0; i<nbColumns;++i){
                    painter.drawLine(previousAbscissae[i],top,previousAbscissae[i],bottom); //erase the previous line
                    if(!eraseLine) painter.drawLine(min[i],top,min[i],bottom);//draw a line at min
                }
                if(x > min[groupIndex]) previousDragAbscissa = x;
                else{
                    previousDragAbscissa = min[groupIndex] - linePositions[groupIndex]  + lastClickAbscissa;
                }
            }
        }
        else{
            previousDragAbscissa = x;
        }
        painter.end();
    }
    //If the user went to far on the right, draw a line at the last sample position (max)
    else if(currentAbscissae[groupIndex] > max[groupIndex]){
        if(!initialLine){
            int previousDelta = previousDragAbscissa - lastClickAbscissa;
            QList<int> previousAbscissae;
            for(int i = 0; i<nbColumns;++i) previousAbscissae.append(linePositions[i] + previousDelta);
            if(previousAbscissae[groupIndex] < max[groupIndex]){
                for(int i = 0; i<nbColumns;++i){
                    painter.drawLine(previousAbscissae[i],top,previousAbscissae[i],bottom);//erase the previous line
                    if(!eraseLine) painter.drawLine(max[i],top,max[i],bottom);//draw a line at max
                }
                //compute previousDragAbscissa in order to have the line drawn at the far rigth of the trace
                if(x <= max[groupIndex]){
                    previousDragAbscissa = x;
                    if(linePositions[groupIndex] + (previousDragAbscissa - lastClickAbscissa) > max[groupIndex]) previousDragAbscissa = max[groupIndex] - linePositions[groupIndex]  + lastClickAbscissa;
                }
                else{
                    previousDragAbscissa = max[groupIndex] - linePositions[groupIndex]  + lastClickAbscissa;
                }
            }
        }
        else{
            previousDragAbscissa = x;
        }
        painter.end();
    }
    else{
        //erase the previous line
        if(!initialLine){
            int previousDelta = previousDragAbscissa - lastClickAbscissa;
            QList<int> previousAbscissae;
            for(int i = 0; i<nbColumns;++i) previousAbscissae.append(linePositions[i] + previousDelta);
            for(int i = 0; i<nbColumns;++i){
                if(previousAbscissae[i] >= min[i])
                    painter.drawLine(previousAbscissae[i],top,previousAbscissae[i],bottom);
                if(previousAbscissae[i] < min[i])
                    painter.drawLine(min[i],top,min[i],bottom);//the line has been drawn at min
            }
        }
        else{
            previousDragAbscissa = x;
        }
        //draw the new line
        if(!eraseLine) {
            for(int i = 0; i<nbColumns;++i)  {
                painter.drawLine(currentAbscissae[i],top,currentAbscissae[i],bottom);
            }
        }
        previousDragAbscissa = x;
        painter.end();
    }
}

void TraceView::mouseDoubleClickEvent(QMouseEvent* e){
    // Double-click handling is intentionally disabled in the trace view.  It used to reset the
    // zoom to full extent (both here and in BaseFrame::mouseDoubleClickEvent), but the FIRST
    // press of a double-click now fires the normal-cursor spike pick — a cluster selection — and
    // resetting the zoom in the SAME gesture made the trace re-request its cluster/overlay data
    // against that just-changed selection, which crashed deep in the data path
    // (std::bad_array_new_length).  Consuming the event here, WITHOUT chaining to
    // BaseFrame::mouseDoubleClickEvent, suppresses both resets; a single click still picks the
    // nearest spike's cluster.  Safe because the trace overrides mouseReleaseEvent and does not
    // use the base isDoubleClick bookkeeping, and no trace command binds a double-click phase.
    e->accept();
}

void TraceView::mouseMoveEvent(QMouseEvent* event){
    // Ctrl+drag pan (trace.pan gesture): keep the world point grabbed at press under the
    // cursor by recentring the window (size unchanged — zoom(1.0, c) recentres and clamps).
    // Runs ahead of the mode logic and consumes the move while a pan is armed.
    if(ctrlPanArmed && (event->buttons() & Qt::LeftButton) && (event->modifiers() & Qt::ControlModifier)){
        const QPoint dpx = event->position().toPoint() - ctrlPanAnchorPx;
        if(!ctrlPanning && (qAbs(dpx.x()) + qAbs(dpx.y()) >= ctrlPanDragThreshold))
            ctrlPanning = true;
        if(ctrlPanning){
            const QPoint cw = navWorldAt(event->position().toPoint());
            const QRect  wr = static_cast<QRect>(window);
            const double curCx = wr.left() + wr.width()  / 2.0;
            const double curCy = wr.top()  + wr.height() / 2.0;
            const double newCx = curCx - static_cast<double>(cw.x() - ctrlPanPressWorldX);
            const double newCy = curCy - static_cast<double>(cw.y() - ctrlPanPressWorldY);
            const bool moved = window.zoom(1.0f, static_cast<float>(newCx), static_cast<float>(newCy));

            // Edge-autoscroll in time: if the recentre clamped horizontally — the viewport can't
            // follow the grab any further within the loaded [startTime,endTime] — page the time
            // window in the drag direction so the pan keeps scrolling through the recording.  The
            // reload is instantaneous (same path as a scrollbar page: emit setStartAndDuration),
            // so no pre-buffering is needed; the clamp overflow (desired centre minus the clamped
            // centre, in world X) converts to a time shift via the status read-out's own mapping
            // ms = worldX / Xstep * timeStep.  Horizontal / time only; the Y (amplitude) clamp is
            // left alone.  The grab anchor is corrected by the applied world shift so the trace
            // stays glued under the cursor across the page (the window keeps the same zoom and
            // timeFrameWidth, so its world mapping is unchanged by the reload).
            const QRect  aw        = static_cast<QRect>(window);
            const double overflowX = newCx - (aw.left() + aw.width() / 2.0);
            bool         paged     = false;
            if(qAbs(overflowX) >= 1.0 && Xstep > 0 && timeFrameWidth < recordingLength){
                const double overflowMs = overflowX / static_cast<double>(Xstep)
                                                    * static_cast<double>(timeStep);
                long newStart = startTime + static_cast<long>(overflowMs < 0 ? overflowMs - 0.5
                                                                             : overflowMs + 0.5);
                const long maxStart = static_cast<long>(recordingLength) - timeFrameWidth;
                newStart = qBound(static_cast<long>(0), newStart, maxStart);
                if(newStart != startTime){
                    const double appliedWorldX = static_cast<double>(newStart - startTime)
                                                 / static_cast<double>(timeStep)
                                                 * static_cast<double>(Xstep);
                    ctrlPanPressWorldX -= static_cast<long>(appliedWorldX < 0 ? appliedWorldX - 0.5
                                                                              : appliedWorldX + 0.5);
                    emit setStartAndDuration(newStart, timeFrameWidth);
                    paged = true;
                }
            }
            if(moved && !paged){
                invalidate(REDRAW);
                update();
            }
        }
        event->accept();
        return;
    }

    QString message;
    //Write the current coordinates in the statusbar.
    QRect r(static_cast<QRect>(window));
    QPoint current;
    //If the view was zoomed and the left margin (where the ids and gains of the channels of the first group are displayed) is not
    //shown (r.left() != 0), the coordinates have to be adjusted. Indeed, this margin is outside the world but in the viewport and included in the
    //values return par the event.
    if(r.left() != 0) current = viewportToWorld(event->position().toPoint().x(),event->position().toPoint().y());
    else current = viewportToWorld(event->position().toPoint().x() - xMargin,event->position().toPoint().y());

    int x = (current.x() - static_cast<int>(borderX));

    //Compute and write the duration and the voltage in the statusbar.
    if(mode == MEASURE && (event->buttons() == Qt::LeftButton)){
        //Compute the duration between the beginning of the drag and now
        int duration = abs(x - startingIndex);
        float time = static_cast<float>(duration) / static_cast<float>(Xstep) * timeStep;

        int nbMinutes = static_cast<int>(time / 60000.0);
        float remainingSeconds = static_cast<float>(fmod(static_cast<double>(time),60000));
        int nbSeconds = static_cast<int>(remainingSeconds / 1000);
        int nbMiliseconds = static_cast<int>(fmod(static_cast<double>(remainingSeconds),1000) + 0.5);
        if(nbMiliseconds == 1000){
            nbMiliseconds = 0;
            nbSeconds++;
        }
        message = tr("Duration: %1").arg(QString::fromLatin1("%1 min %2 s %3 ms ").arg(nbMinutes).arg(nbSeconds).arg(nbMiliseconds));


        int delta = current.y() - lastClickOrdinate;
        float voltage = (delta/channelFactors[channelforVoltageComputation])/acquisitionGain;
        message.append(tr(" Voltage: %1").arg(QString("%1 mV").arg(fabs(voltage),0,'f',2)));
    }
    else{
        //Compute the time
        if(x < 0) {
            statusBar->clearMessage();//on the left side of the display.
        } else {
            float relativeTime;
            if(multiColumns){
                //left margin is visible
                if(r.left() == 0)
                    relativeTime = static_cast<float>(fmod(x,static_cast<float>(Xshift)))
                            /  static_cast<float>(Xstep) * timeStep;
                //left margin is invisible
                else{
                    int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);
                    int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
                    int shift = (nbSamplesToDraw - 1) * Xstep;
                    if(x < shift)
                        relativeTime = static_cast<float>(x) / static_cast<float>(Xstep) * timeStep;
                    else{
                        relativeTime = static_cast<float>(fmod((x),static_cast<float>(shift + XGroupSpace)))
                                /  static_cast<float>(Xstep) * timeStep;
                    }
                }
            }
            //single column
            else relativeTime = static_cast<float>(x) / static_cast<float>(Xstep) * timeStep;

            //between columns
            if(relativeTime > timeFrameWidth){
                message.clear();
            }
            else{
                float time;
                //If the data have been browsed for spikes, startTimeInRecordingUnits is
                // non-zero and the rounding applied to startTime introduces an offset error.
                // Recompute the correct start time directly from startTimeInRecordingUnits.
                if(startTimeInRecordingUnits !=0){
                    double samplingRate = tracesProvider.getSamplingRate();
                    double computeTime = static_cast<double>(static_cast<double>(startTimeInRecordingUnits) * static_cast<double>(1000) / samplingRate);
                    time =  relativeTime + computeTime;
                }
                else time =  relativeTime + startTime;
                int nbMinutes = static_cast<int>(time / static_cast<float>(60000));
                float remainingSeconds = static_cast<float>(fmod(static_cast<double>(time),60000));
                int nbSeconds = static_cast<int>(remainingSeconds / 1000);
                int nbMiliseconds = static_cast<int>(fmod(static_cast<double>(remainingSeconds),1000) + 0.5);
                if(nbMiliseconds == 1000){
                    nbMiliseconds = 0;
                    nbSeconds++;
                }
                double totalNbSeconds = static_cast<double>(time /1000.000);
                message = "Time : "+ QString("%1 min %2 s %3 ms (%4 s)").arg(nbMinutes).arg(nbSeconds).arg(nbMiliseconds).arg(totalNbSeconds,0,'f',3);
            }
        }
    }

    statusBar->showMessage(message);

    //Paint the channels selected while dragging
    if(mode == SELECT && !selectedChannels.isEmpty() && (event->buttons() == Qt::LeftButton)){
        QPainter painter;
        painter.begin(this);
        //set the window (part of the world I want to show)
        QRect windowRect(static_cast<QRect>(window));

        painter.setWindow(windowRect.left(),windowRect.top(),windowRect.width()-1,windowRect.height()-1);//hack because Qt QRect is used differently in this function
        painter.setViewport(viewport);
        QPen pen(Qt::color0,1);
        pen.setCosmetic(true);
        painter.setPen(pen);

        painter.setBrush(Qt::NoBrush);

        int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);
        int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
        int limit = viewportToWorldHeight(1);

        QList<int>::iterator channelIterator;
        for(channelIterator = selectedChannels.begin(); channelIterator != selectedChannels.end(); ++channelIterator){
            //if the channel is skipped, do no draw it
            if(skippedChannels.contains(*channelIterator )) continue;

            int initialBasePosition = channelsStartingOrdinate[*channelIterator] +  static_cast<long>(data(1,*channelIterator + 1) * channelFactors[*channelIterator]);

            //erase the previous trace
            if(previousDragOrdinate != 0){
                int X = channelsStartingAbscissa[*channelIterator];
                int previousDelta = previousDragOrdinate - lastClickOrdinate;
                int basePosition = initialBasePosition + previousDelta;

                if(downSampling != 1){
                    drawTrace(painter,limit,basePosition,X,*channelIterator,nbSamplesToDraw,true);
                }
                else{
                    QPolygon trace(nbSamples);
                    for(int i = 0; i < nbSamples;++i){
                        int y = basePosition - static_cast<long>(data(i + 1,*channelIterator + 1) * channelFactors[*channelIterator]);
                        trace.setPoint(i,X,y);
                        X += Xstep;
                    }
                    painter.drawPolyline(trace);
                }
            }

            //draw the new trace
            int X = channelsStartingAbscissa[*channelIterator];
            int delta = current.y() - lastClickOrdinate;

            int basePosition = initialBasePosition + delta;
            if(downSampling != 1){
                drawTrace(painter,limit,basePosition,X,*channelIterator,nbSamplesToDraw,true);
            }
            else{
                QPolygon trace(nbSamples);
                for(int i = 0; i < nbSamples;++i){
                    int y = basePosition - static_cast<long>(data(i + 1,*channelIterator + 1) * channelFactors[*channelIterator]);
                    trace.setPoint(i,X,y);
                    X += Xstep;
                }
                painter.drawPolyline(trace);
            }
        }

        painter.end();
        previousDragOrdinate = current.y();
    }

    //Paint the event selected while dragging
    if((mode == SELECT_EVENT && !selectedEvent.first.isEmpty()) && (event->buttons() == Qt::LeftButton)){
        QPainter painter;
        painter.begin(this);
        //set the window (part of the world I want to show)
        QRect windowRect(static_cast<QRect>(window));

        painter.setWindow(windowRect.left(),windowRect.top(),windowRect.width()-1,windowRect.height()-1);//hack because Qt QRect is used differently in this function
        painter.setViewport(viewport);
        QPen pen(Qt::color0,1);
        pen.setCosmetic(true);
        painter.setPen(pen);

        painter.setBrush(Qt::NoBrush);
        int top = windowRect.top();
        int bottom = windowRect.bottom();
        int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);
        int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
        int delta = x - lastClickAbscissa;
        int currentAbscissa = selectedEventPosition[1] + delta;

        int groupIndex = 0;
        int max = nbSamplesToDraw - 1;//points draw from 0 to (nbSamplesToDraw - 1)
        int min = borderX;
        if(multiColumns){
            //left margin is visible
            if(windowRect.left() == 0){
                if(lastClickAbscissa <= (Xshift - XGroupSpace)) groupIndex = 0;
                else groupIndex = ((lastClickAbscissa - (Xshift - XGroupSpace)) / Xshift) + 1;
            }
            //left margin is invisible
            else{
                int shift = (nbSamplesToDraw - 1) * Xstep;
                if(lastClickAbscissa < shift + XGroupSpace) groupIndex = 0;
                else groupIndex = ((lastClickAbscissa - (shift + XGroupSpace)) / Xshift) + 1;
            }
            min = X0 + groupIndex * Xshift;
            max = X0 + groupIndex * Xshift + nbSamplesToDraw - 1;//points draw from 0 to (nbSamplesToDraw - 1)
        }

        //If the user went to far on the left, draw a line at the minimum min
        if(currentAbscissa < min){
            if(!startEventDragging){
                int previousDelta = previousDragAbscissa - lastClickAbscissa;
                int previousAbscissa = selectedEventPosition[1] + previousDelta;
                if(previousAbscissa > min){
                    painter.drawLine(previousAbscissa,top,previousAbscissa,bottom);//erase the previous line
                    painter.drawLine(min,top,min,bottom);//draw a line at min
                    if(x > min) previousDragAbscissa = x;
                    else{
                        previousDragAbscissa = min - selectedEventPosition[1] + lastClickAbscissa;
                    }
                }
            }
            else{
                startEventDragging = false;
                previousDragAbscissa = x;
            }
            painter.end();
        }
        //If the user went to far on the right, draw a line at the last sample position (max)
        else if(currentAbscissa > max){
            if(!startEventDragging){
                int previousDelta = previousDragAbscissa - lastClickAbscissa;
                int previousAbscissa = selectedEventPosition[1] + previousDelta;
                if(previousAbscissa < max){
                    painter.drawLine(previousAbscissa,top,previousAbscissa,bottom);//erase the previous line
                    painter.drawLine(max,top,max,bottom);//draw a line at max
                    //compute previousDragAbscissa in order to have the line drawn at the far rigth of the trace
                    if(x <= max){
                        previousDragAbscissa = x;
                        if(selectedEventPosition[1] + (previousDragAbscissa - lastClickAbscissa) > max) previousDragAbscissa = max - selectedEventPosition[1] + lastClickAbscissa;
                    }
                    else{
                        previousDragAbscissa = max - selectedEventPosition[1] + lastClickAbscissa;
                    }
                }
            }
            else{
                startEventDragging = false;
                previousDragAbscissa = x;
            }
            painter.end();
        }
        else{
            //erase the previous line
            if(!startEventDragging){
                int previousDelta = previousDragAbscissa - lastClickAbscissa;
                int previousAbscissa = selectedEventPosition[1] + previousDelta;
                if(previousAbscissa >= min) painter.drawLine(previousAbscissa,top,previousAbscissa,bottom);
                if(previousAbscissa < min) painter.drawLine(min,top,min,bottom);//the line has been drawn at min
            }
            else{
                previousDragAbscissa = x;
                startEventDragging = false;
            }
            //draw the new line
            painter.drawLine(currentAbscissa,top,currentAbscissa,bottom);
            previousDragAbscissa = x;
            painter.end();
        }
    }

    //Paint the line while dragging
    if(mode == DRAW_LINE && (event->buttons() == Qt::LeftButton)){
        if(!linePositions.isEmpty())
            drawTimeLine(x,false);
    }

    //The parent implementation takes care of the rubber band
    BaseFrame::mouseMoveEvent(event);
}

void TraceView::registerInput(input::BindingRegistry& reg)
{
    // A scope live for any press on a TraceView.  Co-located here, registered once from
    // KlustersApp::registerInputBindings.
    reg.addScope({ QStringLiteral("view.trace"), input::Layer::ViewType,
        [](const input::Ctx& c){ return qobject_cast<TraceView*>(c.view) != nullptr; } });

    // Ctrl-drag pan: Ctrl+Left (AtLeast+Ctrl, so extra modifiers are tolerated) begins it,
    // in every mode EXCEPT channel SELECT — there Ctrl+Left toggles a channel in/out of the
    // selection, and ctrlPanArmable() excludes it so the press falls through to trace.channelSelect.
    // Registered BEFORE the per-mode press commands so that a Ctrl+Left resolves to pan first (the
    // resolver returns the first matching, enabled command in a scope); a plain / Shift Left never
    // matches (Ctrl is required) and still reaches the per-mode press command.  Gesture kind:
    // invoke() only BEGINS it; the drag body is in mouseMoveEvent and the disarm in mouseReleaseEvent.
    input::Command pan;
    pan.id       = QStringLiteral("trace.pan");
    pan.scopeId  = QStringLiteral("view.trace");
    pan.label    = tr("Pan the view");
    pan.category = tr("Navigation");
    pan.kind     = input::Kind::Gesture;
    pan.defaultChord = input::Chord::button(Qt::LeftButton, Qt::ControlModifier,
                                            input::Phase::Press, input::ModMatch::AtLeast);
    pan.enabled  = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        return tv && tv->ctrlPanArmable();
    };
    pan.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event)
            tv->beginCtrlPan(static_cast<QMouseEvent*>(c.event)->position().toPoint());
    };
    reg.addCommand(pan);

    // Ctrl+Shift+wheel amplitude scale (trace.amplitudeUp / ...Down): wheel up grows the traces,
    // wheel down shrinks them — the global amplitude controls, one notch per step.  Registered
    // BEFORE the Ctrl+wheel zoom commands below because both are AtLeast matches and Ctrl+Shift+wheel
    // also satisfies the zoom chord (Ctrl present, Shift tolerated); resolve() returns the first
    // matching command in registration order, so the more specific Ctrl+Shift must come first.  A
    // plain Ctrl+wheel (no Shift) fails this chord's at-least-{Ctrl,Shift} test and falls through to
    // zoom exactly as before.
    input::Command ampUp;
    ampUp.id       = QStringLiteral("trace.amplitudeUp");
    ampUp.scopeId  = QStringLiteral("view.trace");
    ampUp.label    = tr("Increase trace amplitude");
    ampUp.category = tr("Amplitude");
    ampUp.kind     = input::Kind::Action;
    ampUp.defaultChord = input::Chord::wheel(+1, Qt::ControlModifier | Qt::ShiftModifier,
                                            input::ModMatch::AtLeast);
    ampUp.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv) tv->increaseAllAmplitude();
    };
    reg.addCommand(ampUp);

    input::Command ampDown;
    ampDown.id       = QStringLiteral("trace.amplitudeDown");
    ampDown.scopeId  = QStringLiteral("view.trace");
    ampDown.label    = tr("Decrease trace amplitude");
    ampDown.category = tr("Amplitude");
    ampDown.kind     = input::Kind::Action;
    ampDown.defaultChord = input::Chord::wheel(-1, Qt::ControlModifier | Qt::ShiftModifier,
                                              input::ModMatch::AtLeast);
    ampDown.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv) tv->decreaseAllAmplitude();
    };
    reg.addCommand(ampDown);

    // Ctrl+wheel zoom-to-cursor (trace.wheelZoomIn / ...Out): one notch is one discrete zoom
    // step, Action kind, no drag body.  AtLeast+Ctrl matches Ctrl held with extras tolerated.
    // A wheel chord never collides with the button gestures (different device).  The trace had
    // no wheel handler before, so these are purely additive.
    input::Command zin;
    zin.id       = QStringLiteral("trace.wheelZoomIn");
    zin.scopeId  = QStringLiteral("view.trace");
    zin.label    = tr("Zoom in toward cursor");
    zin.category = tr("Zoom");
    zin.kind     = input::Kind::Action;
    zin.defaultChord = input::Chord::wheel(+1, Qt::ControlModifier, input::ModMatch::AtLeast);
    zin.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event)
            tv->wheelZoomAtCursor(true, static_cast<QWheelEvent*>(c.event)->position().toPoint());
    };
    reg.addCommand(zin);

    input::Command zout;
    zout.id       = QStringLiteral("trace.wheelZoomOut");
    zout.scopeId  = QStringLiteral("view.trace");
    zout.label    = tr("Zoom out from cursor");
    zout.category = tr("Zoom");
    zout.kind     = input::Kind::Action;
    zout.defaultChord = input::Chord::wheel(-1, Qt::ControlModifier, input::ModMatch::AtLeast);
    zout.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event)
            tv->wheelZoomAtCursor(false, static_cast<QWheelEvent*>(c.event)->position().toPoint());
    };
    reg.addCommand(zout);

    // The normal-cursor spike pick (mode == NONE): a plain Left selects the nearest spike's
    // cluster, Shift+Left marks/extends.  Its own Action command, split out of trace.press.
    // Registered BEFORE trace.press so it wins the Left press when enabled, but AFTER trace.pan
    // so a Ctrl+Left in NONE still pans (pan's AtLeast+Ctrl chord claims it first; this
    // any-modifier Left never sees a Ctrl+Left).  enabled only in NONE, so every other mode
    // falls through to trace.press.
    input::Command pick;
    pick.id       = QStringLiteral("trace.pickSpike");
    pick.scopeId  = QStringLiteral("view.trace");
    pick.label    = tr("Pick spike under cursor");
    pick.category = tr("Traces");
    pick.kind     = input::Kind::Action;
    pick.defaultChord = input::Chord::button(Qt::LeftButton, Qt::NoModifier,
                                            input::Phase::Press, input::ModMatch::AtLeast);
    pick.enabled  = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        return tv && tv->mode == NONE;
    };
    pick.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event) tv->tracePickSpike(static_cast<QMouseEvent*>(c.event));
    };
    reg.addCommand(pick);

    // Template Pursuit: Shift+right-click on a spike the detector missed makes it the template
    // of a search for more like it (KlustersApp::templatePursuitAt).  Exact Shift, so a plain
    // right-click keeps the radial menu; a right press reaches the registry through
    // KlustersView's event filter.  Enabled in NONE only, as the spike pick.
    input::Command pursue;
    pursue.id       = QStringLiteral("trace.templatePursuit");
    pursue.scopeId  = QStringLiteral("view.trace");
    pursue.label    = tr("Template pursuit from the spike under the cursor");
    pursue.category = tr("Traces");
    pursue.kind     = input::Kind::Action;
    pursue.defaultChord = input::Chord::button(Qt::RightButton, Qt::ShiftModifier,
                                               input::Phase::Press, input::ModMatch::Exact);
    pursue.enabled  = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        return tv && tv->mode == NONE;
    };
    pursue.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event) tv->traceTemplatePursuit(static_cast<QMouseEvent*>(c.event));
    };
    reg.addCommand(pursue);

    // The ADD_EVENT press: in add-event mode a Left click records a new event at the clicked
    // sample.  Split out of trace.press; any-modifier Left, enabled only in ADD_EVENT, before
    // trace.press (and after trace.pan, so a Ctrl+Left still pans).
    input::Command addev;
    addev.id       = QStringLiteral("trace.addEvent");
    addev.scopeId  = QStringLiteral("view.trace");
    addev.label    = tr("Add event at cursor");
    addev.category = tr("Traces");
    addev.kind     = input::Kind::Action;
    addev.defaultChord = input::Chord::button(Qt::LeftButton, Qt::NoModifier,
                                            input::Phase::Press, input::ModMatch::AtLeast);
    addev.enabled  = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        return tv && tv->mode == ADD_EVENT;
    };
    addev.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event) tv->traceAddEventPress(static_cast<QMouseEvent*>(c.event));
    };
    reg.addCommand(addev);

    // The DRAW_LINE press: in draw-line mode a Left click places the measurement line at the
    // clicked sample.  Split out of trace.press; any-modifier Left, enabled only in DRAW_LINE,
    // before trace.press (after trace.pan).
    input::Command drawln;
    drawln.id       = QStringLiteral("trace.drawLine");
    drawln.scopeId  = QStringLiteral("view.trace");
    drawln.label    = tr("Place measurement line");
    drawln.category = tr("Traces");
    drawln.kind     = input::Kind::Action;
    drawln.defaultChord = input::Chord::button(Qt::LeftButton, Qt::NoModifier,
                                            input::Phase::Press, input::ModMatch::AtLeast);
    drawln.enabled  = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        return tv && tv->mode == DRAW_LINE;
    };
    drawln.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event) tv->traceDrawLinePress(static_cast<QMouseEvent*>(c.event));
    };
    reg.addCommand(drawln);

    // The SELECT_EVENT press: in event-select mode a Left click selects the nearest shown event
    // and arms its drag.  Split out of trace.press; any-modifier Left, enabled only in
    // SELECT_EVENT, before trace.press (after trace.pan).
    input::Command selev;
    selev.id       = QStringLiteral("trace.selectEvent");
    selev.scopeId  = QStringLiteral("view.trace");
    selev.label    = tr("Select event under cursor");
    selev.category = tr("Traces");
    selev.kind     = input::Kind::Action;
    selev.defaultChord = input::Chord::button(Qt::LeftButton, Qt::NoModifier,
                                            input::Phase::Press, input::ModMatch::AtLeast);
    selev.enabled  = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        return tv && tv->mode == SELECT_EVENT;
    };
    selev.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event) tv->traceSelectEventPress(static_cast<QMouseEvent*>(c.event));
    };
    reg.addCommand(selev);

    // The MEASURE press: in measure mode a Left click arms the measure rubber band (via the base
    // press) and records the measured channel + start abscissa.  Split out of the old trace.press;
    // any-modifier Left, enabled only in MEASURE and !inTracePress_ (so the base press's
    // re-dispatch does not re-resolve it).  A Ctrl+Left in MEASURE still pans — trace.pan is
    // registered earlier and ctrlPanArmable() allows it outside SELECT.
    input::Command meas;
    meas.id       = QStringLiteral("trace.measure");
    meas.scopeId  = QStringLiteral("view.trace");
    meas.label    = tr("Measure from cursor");
    meas.category = tr("Traces");
    meas.kind     = input::Kind::Gesture;
    meas.defaultChord = input::Chord::button(Qt::LeftButton, Qt::NoModifier,
                                            input::Phase::Press, input::ModMatch::AtLeast);
    meas.enabled  = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        return tv && tv->mode == MEASURE && !tv->inTracePress_;
    };
    meas.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event) tv->traceMeasurePress(static_cast<QMouseEvent*>(c.event));
    };
    reg.addCommand(meas);

    // The SELECT (channel-select) press: in channel-select mode a Left click picks the nearest
    // channel — plain = replace the selection, Ctrl = toggle, Shift = range.  The last mode split
    // out of trace.press, which is now retired (every trace press mode is its own command).
    // any-modifier Left, enabled only in SELECT with channels shown (the old gate's `mode==SELECT
    // && shownChannels.size() != 0`).  In SELECT, ctrlPanArmable() is false, so a Ctrl+Left
    // resolves here (toggle) rather than panning.
    input::Command chsel;
    chsel.id       = QStringLiteral("trace.channelSelect");
    chsel.scopeId  = QStringLiteral("view.trace");
    chsel.label    = tr("Select channel under cursor");
    chsel.category = tr("Traces");
    chsel.kind     = input::Kind::Action;
    chsel.defaultChord = input::Chord::button(Qt::LeftButton, Qt::NoModifier,
                                            input::Phase::Press, input::ModMatch::AtLeast);
    chsel.enabled  = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        return tv && tv->mode == SELECT && !tv->shownChannels.isEmpty();
    };
    chsel.invoke   = [](const input::Ctx& c){
        auto* tv = qobject_cast<TraceView*>(c.view);
        if (tv && c.event) tv->traceChannelSelectPress(static_cast<QMouseEvent*>(c.event));
    };
    reg.addCommand(chsel);
}

void TraceView::mousePressEvent(QMouseEvent* event){
    // The primary press resolves through the registry to a per-mode command (trace.pickSpike /
    // addEvent / drawLine / selectEvent / measure / channelSelect — plus trace.pan for Ctrl+Left):
    // each is a Left press enabled only in its mode, so the resolver picks the one for the active
    // mode.  A non-Left press (or a Left press in a mode with nothing to do) finds no command and
    // does nothing, exactly as the old handler did (its body was entirely Left-gated).  TraceView
    // manages its own primary press, so the shared view.frame zoom scope stays out of the resolver
    // for it; the MEASURE command does the base-zoom / measure-rubber-band delegation.
    if(dispatchInput(event)) return;
}

QPoint TraceView::navWorldAt(const QPoint& viewportPos){
    // Identical to the adjustment mouseMoveEvent applies: when the
    // window left is 0 the id/gain margin (xMargin) is shown inside the viewport but outside
    // the world, so the abscissa must be shifted by it before converting to world coordinates.
    const QRect r(static_cast<QRect>(window));
    if(r.left() != 0) return viewportToWorld(viewportPos.x(), viewportPos.y());
    return viewportToWorld(viewportPos.x() - xMargin, viewportPos.y());
}

void TraceView::beginCtrlPan(const QPoint& pos){
    // Arm the pan; mouseMoveEvent crosses the drag threshold and recentres the window,
    // mouseReleaseEvent disarms.  Mirrors ClusterView::beginCtrlPan.
    ctrlPanArmed       = true;
    ctrlPanning        = false;
    ctrlPanAnchorPx    = pos;
    const QPoint w     = navWorldAt(pos);
    ctrlPanPressWorldX = w.x();
    ctrlPanPressWorldY = w.y();
    setCursor(Qt::ClosedHandCursor);
}

void TraceView::wheelZoomAtCursor(bool zoomIn, const QPoint& viewportPos){
    // One discrete zoom step that keeps the world point under the cursor at the same screen
    // fraction.  Mirrors ClusterView::wheelZoomAtCursor; navWorldAt() gives the margin-correct
    // world point so the first zoom (while the id/gain margin is shown) anchors on the cursor.
    const float  factor = zoomIn ? ctrlWheelZoomStep : (1.0f / ctrlWheelZoomStep);
    const QPoint p  = navWorldAt(viewportPos);
    const QRect  wr = static_cast<QRect>(window);
    const double W = wr.width(), H = wr.height();
    if(W > 0.0 && H > 0.0){
        // Cursor's fraction within the current window == its screen fraction.
        const double fx = (static_cast<double>(p.x()) - wr.left()) / W;
        const double fy = (static_cast<double>(p.y()) - wr.top())  / H;
        // New window size; centre that keeps the cursor point at the same fraction.
        const double Wn = W / static_cast<double>(factor);
        const double Hn = H / static_cast<double>(factor);
        const double cx = static_cast<double>(p.x()) + Wn * (0.5 - fx);
        const double cy = static_cast<double>(p.y()) + Hn * (0.5 - fy);
        if(window.zoom(factor, static_cast<float>(cx), static_cast<float>(cy))){
            invalidate(REDRAW);
            update();
        }
    }
}

void TraceView::wheelEvent(QWheelEvent* event){
    // Ctrl+wheel zoom-to-cursor and Ctrl+Shift+wheel amplitude scale are registry commands
    // (trace.wheelZoomIn/...Out, trace.amplitudeUp/...Down), resolved here; a plain wheel falls
    // through to the base (unchanged scroll / propagation); a Ctrl(+Shift)+wheel with no vertical
    // delta yields no chord (chordFromEvent) and is swallowed.
    if(dispatchInput(event)) return;
    if(!(event->modifiers() & Qt::ControlModifier)){
        BufferedView::wheelEvent(event);
        return;
    }
    event->accept();
}

void TraceView::normalCursorSpikePick(int sampleIndex, bool extend)
{
    // The trace view is decoupled from the clustering document (it is built with a
    // TracesProvider only, not the doc), so the full-spike-set search cannot run here.  All we
    // do is translate the click into an ABSOLUTE recording-unit sample and hand it up through
    // selectClusterFromTrace; KlustersView searches data()'s time dimension across ALL clusters,
    // selects the hit cluster and shows the diagnostic.
    //
    // windowStart is the window's first recording-unit sample: startTimeInRecordingUnits while
    // spike-browsing (its non-zero marker), otherwise startTime (ms) converted via the sampling
    // rate — the same two cases the status-bar time read-out uses.  sampleIndex is a
    // full-resolution offset into the window (the press handler already multiplied out
    // downSampling), so it adds directly.
    emit selectClusterFromTrace(recordingSampleOf(sampleIndex), extend);
}

long TraceView::recordingSampleOf(int sampleIndex) const
{
    const double rate = tracesProvider.getSamplingRate();
    const long windowStart = (startTimeInRecordingUnits != 0)
            ? startTimeInRecordingUnits
            : static_cast<long>(static_cast<double>(startTime) * rate / 1000.0 + 0.5);
    return windowStart + static_cast<long>(sampleIndex);
}

void TraceView::refreshDetectedSpikes()
{
    detectedSpikes.clear();
    collisionPartners.clear();
    for (auto it = clusterProviders.constBegin(); it != clusterProviders.constEnd(); ++it)
        if (auto* p = static_cast<ClustersProvider*>(it.value())) {
            std::vector<long> rows = p->allSpikeIndices(startTime, endTime, startTimeInRecordingUnits);
            // A partner that is a row of its own (another row within 2 samples of it) is drawn as one.
            std::vector<ClustersProvider::Partner> kept;
            for (ClustersProvider::Partner& q : p->collisionPartners(startTime, endTime, startTimeInRecordingUnits, showCollisionFits)) {
                bool isRow = false;
                for (auto r = std::lower_bound(rows.begin(), rows.end(), q.index - 2); r != rows.end() && *r <= q.index + 2; ++r)
                    if (*r != q.rowIndex) { isRow = true; break; }
                if (!isRow) kept.push_back(std::move(q));
            }
            detectedSpikes.insert(it.key(), std::move(rows));
            if (!kept.empty()) collisionPartners.insert(it.key(), std::move(kept));
        }
}

bool TraceView::showCollisionFits = true;      // on from the start: a fitted row shows its two spikes

void TraceView::collisionFitsChanged()
{
    refreshDetectedSpikes();
    invalidate(REDRAW);                                        // the window is as it was: the zoom stays
    update();
}

void TraceView::updateWindowKeepingZoom()
{
    const QRect before = static_cast<QRect>(window), whole = wholeWindow;
    updateWindow();
    // The same whole (the same duration and layout): what was shown of it is shown again.
    if (whole.isValid() && before != whole && static_cast<QRect>(window) == whole)
        window.setVisible(static_cast<float>(before.left()), static_cast<float>(before.top()),
                          static_cast<float>(before.right()), static_cast<float>(before.bottom()));
}

QJsonObject TraceView::zoomProbe(int zoomSteps)
{
    for (int i = 0; i < std::abs(zoomSteps); ++i) wheelZoomAtCursor(zoomSteps > 0, QPoint(width() / 2, height() / 2));
    auto arr = [](const QRect& r) { return QJsonArray{ r.left(), r.top(), r.right(), r.bottom() }; };
    QJsonObject o;
    o.insert(QStringLiteral("shown"), arr(static_cast<QRect>(window)));
    o.insert(QStringLiteral("whole"), arr(wholeWindow));
    o.insert(QStringLiteral("zoomed"), static_cast<QRect>(window) != wholeWindow);
    return o;
}

QColor TraceView::collisionFitColor() const
{
    return qGray(palette().color(backgroundRole()).rgb()) < 128 ? QColor(Qt::white) : QColor(Qt::black);
}

QColor TraceView::partnerColor(const ClustersProvider::Partner& p, int channelId, const QColor& trace) const
{
    // The partner's cluster colour whether or not that cluster is shown: the band and the bracket
    // say whose spike the second one is.  Grey when the cluster is not known.
    const int file = (*channelClusterFiles)[channelId];
    const QString name = QString::number(file);
    if (p.cluster >= 0 && providerItemColors.contains(name) && providerItemColors[name] && providerItemColors[name]->contains(p.cluster))
        return providerItemColors[name]->color(p.cluster);
    return detectedSpikeColor(trace);
}

void TraceView::drawPartnersOnTrace(QPainter& painter, const QPolygon& trace, int channelId, const QColor& traceColor)
{
    if (collisionPartners.isEmpty() || trace.isEmpty() || !channelClusterFiles || !channelClusterFiles->contains(channelId)) return;
    const QString name = QString::number((*channelClusterFiles)[channelId]);
    const auto it = collisionPartners.constFind(name);
    if (it == collisionPartners.constEnd()) return;
    const QPen was = painter.pen();
    const QBrush wasBrush = painter.brush();
    const long n = trace.size();
    int channelInRecord = -1;
    if (showCollisionFits)
        if (auto* p = static_cast<ClustersProvider*>(clusterProviders.value(name))) channelInRecord = p->recordChannels().indexOf(channelId);
    const QTransform toDevice = painter.combinedTransform();
    for (const ClustersProvider::Partner& q : *it) {
        const QColor colour = partnerColor(q, channelId, traceColor);
        // 1. With a fit: the row divided into its two spikes.  The trace is the recording; the line
        //    is the trace less what the fit takes out (the row's own spike as fitted); the band
        //    between the two, in the partner's colour, is the partner.
        if (channelInRecord >= 0 && !q.part.empty() && channelInRecord < q.nChan) {
            // Only where the fit takes something out: from the first to the last sample it moves
            // the trace by a pixel, so the trace stays as it is where the partner is not.
            auto moves = [&](int smp) {
                return static_cast<int>(std::lround(q.part[static_cast<std::size_t>(smp) * q.nChan + channelInRecord] * channelFactors[channelId]));
            };
            int s0 = 0, s1 = q.nSamp - 1;
            while (s0 < q.nSamp && moves(s0) == 0) ++s0;
            while (s1 > s0 && moves(s1) == 0) --s1;
            s0 = std::max(0, s0 - 1); s1 = std::min(q.nSamp - 1, s1 + 1);       // joined to the trace at both ends
            QPolygon rest, raw;
            for (int s = s0; s <= s1 && s0 < q.nSamp; ++s) {
                const long i = q.rowIndex - q.peak + s;                // the window's sample (1-based) of the row's sample s
                if (i < 1 || i > n) continue;
                const QPoint at = trace.at(static_cast<int>(i - 1));
                raw << at;
                rest << QPoint(at.x(), at.y() + moves(s));
            }
            if (rest.size() > 1) {
                QPolygon band = raw;
                for (int i = rest.size() - 1; i >= 0; --i) band << rest.at(i);
                QColor fill = colour;
                fill.setAlpha(partnerBandAlpha);
                painter.setPen(Qt::NoPen);
                painter.setBrush(fill);
                painter.drawPolygon(band);
                painter.setBrush(wasBrush);
                QPen pen(collisionFitColor(), 1);
                pen.setCosmetic(true);
                painter.setPen(pen);
                painter.drawPolyline(rest);
            }
        }
        // 2. Always: a bracket under the trace over the partner's own span, a tick at its peak.  It
        //    is drawn beside the trace, not on it, so the recording stays readable; a span that
        //    runs past the row's shows a partner whose peak the row's record does not hold.
        const long a = std::max(1L, q.index - nbSamplesBefore), b = std::min(n, q.index + nbSamplesAfter);
        if (b <= a) continue;
        int low = INT_MIN;                                         // the lowest pixel of the trace over the span
        for (long i = a; i <= b; ++i) low = std::max(low, toDevice.map(trace.at(static_cast<int>(i - 1))).y());
        const int xa = toDevice.map(trace.at(static_cast<int>(a - 1))).x(), xb = toDevice.map(trace.at(static_cast<int>(b - 1))).x();
        const int y = low + partnerBracketGap;
        painter.save();
        painter.setWorldMatrixEnabled(false);
        painter.setViewTransformEnabled(false);
        QPen pen(colour, 2);
        pen.setCapStyle(Qt::FlatCap);
        painter.setPen(pen);
        painter.drawLine(xa, y, xb, y);
        painter.drawLine(xa, y, xa, y - 3);
        painter.drawLine(xb, y, xb, y - 3);
        if (q.index >= a && q.index <= b) {
            const int xp = toDevice.map(trace.at(static_cast<int>(q.index - 1))).x();
            painter.drawLine(xp, y, xp, y - partnerBracketGap + 2);       // up to just under the trace
        }
        painter.restore();
    }
    painter.setPen(was);
    painter.setBrush(wasBrush);
}

QPointF TraceView::onePixelDown(const QPainter& painter)
{
    // The painter draws in the view's own coordinates: what one device pixel downwards is there.
    bool ok = false;
    const QTransform inv = painter.combinedTransform().inverted(&ok);
    if (!ok) return QPointF(0, 0);
    return inv.map(QPointF(0, 1)) - inv.map(QPointF(0, 0));
}

void TraceView::drawPartnerColumns(QPainter& painter, int limit, int basePosition, int X, int channelId, int nbSamplesToDraw, const QColor& traceColor)
{
    if (collisionPartners.isEmpty() || !channelClusterFiles || !channelClusterFiles->contains(channelId)) return;
    const auto it = collisionPartners.constFind(QString::number((*channelClusterFiles)[channelId]));
    if (it == collisionPartners.constEnd()) return;
    const QPen was = painter.pen();
    for (const ClustersProvider::Partner& q : *it) {
        QPen pen(partnerColor(q, channelId, traceColor), std::max(1, was.width()));
        pen.setCosmetic(true);
        painter.setPen(pen);
        painter.save();
        painter.translate(onePixelDown(painter));                  // as in drawPartnersOnTrace
        drawSpanColumns(painter, limit, basePosition, X, channelId, nbSamplesToDraw, q.index, 2);
        painter.restore();
    }
    painter.setPen(was);
}

QColor TraceView::detectedSpikeColor(const QColor& trace) const
{
    const QColor bg = palette().color(backgroundRole());
    const int g = qGray(qRgb((trace.red() + bg.red()) / 2, (trace.green() + bg.green()) / 2, (trace.blue() + bg.blue()) / 2));
    return QColor(g, g, g);
}

const std::vector<long>* TraceView::detectedOf(int channelId) const
{
    if (clusterProviders.isEmpty() || !channelClusterFiles || !channelClusterFiles->contains(channelId)) return nullptr;
    const auto it = detectedSpikes.constFind(QString::number((*channelClusterFiles)[channelId]));
    return it == detectedSpikes.constEnd() || it->empty() ? nullptr : &it.value();
}

void TraceView::drawDetectedOnTrace(QPainter& painter, const QPolygon& trace, int channelId)
{
    const std::vector<long>* spikes = detectedOf(channelId);
    if (!spikes || trace.isEmpty()) return;
    const QPen was = painter.pen();
    QPen pen(detectedSpikeColor(was.color()), was.width());
    pen.setCosmetic(true);
    painter.setPen(pen);
    const long n = trace.size();
    for (const long index : *spikes) {                         // the window's samples index - before .. index + after
        const long a = std::max(1L, index - nbSamplesBefore), b = std::min(n, index + nbSamplesAfter);
        if (b > a) painter.drawPolyline(trace.mid(static_cast<int>(a - 1), static_cast<int>(b - a + 1)));
    }
    painter.setPen(was);
}

void TraceView::drawDetectedColumns(QPainter& painter, int limit, int basePosition, int X, int channelId, int nbSamplesToDraw)
{
    const std::vector<long>* spikes = detectedOf(channelId);
    if (!spikes) return;
    const QPen was = painter.pen();
    QPen pen(detectedSpikeColor(was.color()), was.width());
    pen.setCosmetic(true);
    painter.setPen(pen);
    for (const long index : *spikes) drawSpanColumns(painter, limit, basePosition, X, channelId, nbSamplesToDraw, index, 1);
    painter.setPen(was);
}

void TraceView::drawSpanColumns(QPainter& painter, int limit, int basePosition, int X, int channelId, int nbSamplesToDraw, long index, int stride)
{
    const int nbSamples = tracesProvider.getNbSamples(startTime, endTime, startTimeInRecordingUnits);
    // drawTrace's columns: column i (1-based) holds the window's samples first(i) .. last(i)
    auto first = [&](int i) { return i == 1 ? 1 : static_cast<int>(floor((i - 1) * downSampling + 0.5 + 1)); };
    auto last = [&](int i) { return qMin(static_cast<int>(floor(i * downSampling + 0.5)), nbSamples); };
    auto range = [&](int i, long& mn, long& mx) {
        mn = mx = data(first(i), channelId + 1);
        for (int k = first(i) + 1; k <= last(i); ++k) { const long v = data(k, channelId + 1); mn = qMin(mn, v); mx = qMax(mx, v); }
    };
    const long a = std::max(1L, index - nbSamplesBefore), b = std::min(static_cast<long>(nbSamples), index + nbSamplesAfter);
    if (b < a) return;
    {
        int i = qMax(1, static_cast<int>(floor((a - 1) / downSampling)));
        while (i > 1 && first(i) > a) --i;
        for (; i <= nbSamplesToDraw && first(i) <= b; ++i) {
            if (last(i) < a) continue;
            if (stride > 1 && i % stride) continue;
            long mn, mx;
            range(i, mn, mx);
            if (i > 1) {                                       // joined to the column before, as drawTrace does
                long pmn, pmx;
                range(i - 1, pmn, pmx);
                if (mn > pmx) mn = pmx;
                if (mx < pmn) mx = pmn;
            }
            const int x = X + (i - 1) * Xstep;
            const int yMin = basePosition - static_cast<long>(mx * channelFactors[channelId]);
            const int yMax = basePosition - static_cast<long>(mn * channelFactors[channelId]);
            if ((yMax - yMin) <= limit) painter.drawPoint(x, yMin);
            else painter.drawLine(x, yMin, x, yMax);
        }
    }
}

QJsonObject TraceView::collisionPartnerProbe(long recordingSample, int x, int channelId)
{
    QJsonObject o;
    long n = 0, fits = 0;
    for (const auto& v : collisionPartners) { n += static_cast<long>(v.size()); for (const auto& q : v) if (!q.part.empty()) ++fits; }
    o.insert(QStringLiteral("partners"), static_cast<double>(n));
    o.insert(QStringLiteral("fits"), static_cast<double>(fits));
    o.insert(QStringLiteral("fitsShown"), showCollisionFits);
    if (!channelClusterFiles || !channelClusterFiles->contains(channelId)) return o;
    const auto it = collisionPartners.constFind(QString::number((*channelClusterFiles)[channelId]));
    if (it == collisionPartners.constEnd()) return o;
    const long index = recordingSample - recordingSampleOf(0);
    QColor trace = channelColors->color(channelId);
    if (greyScaleMode) trace.setHsv(0, 0, qGray(trace.rgb()));
    for (const ClustersProvider::Partner& q : *it) {
        if (index < q.index - nbSamplesBefore || index > q.index + nbSamplesAfter) continue;
        const QColor c = partnerColor(q, channelId, trace), fg = collisionFitColor();
        const QImage img = grab().toImage();
        int partnerPixels = 0, fgPixels = 0;
        for (int dx = -3; dx <= 3; ++dx) {
            const int xx = x + dx;
            if (xx < 0 || xx >= img.width()) continue;
            for (int y = 0; y < img.height(); ++y) {
                const QRgb p = img.pixel(xx, y);
                if (p == c.rgb()) ++partnerPixels;
                if (p == fg.rgb()) ++fgPixels;
            }
        }
        o.insert(QStringLiteral("cluster"), q.cluster);
        o.insert(QStringLiteral("rowCluster"), q.rowCluster);
        o.insert(QStringLiteral("offset"), static_cast<double>(q.index - q.rowIndex));
        o.insert(QStringLiteral("color"), c.name());
        o.insert(QStringLiteral("isGrey"), c == detectedSpikeColor(trace));
        o.insert(QStringLiteral("pixels"), partnerPixels);
        o.insert(QStringLiteral("foreground"), fgPixels);
        break;
    }
    return o;
}

QJsonObject TraceView::detectedSpikeProbe(int x, int channelId)
{
    QJsonObject o;
    QColor trace = channelColors->color(channelId);
    if (greyScaleMode) trace.setHsv(0, 0, qGray(trace.rgb()));
    const QColor grey = detectedSpikeColor(trace);
    const QImage img = grab().toImage();
    int greyPixels = 0, tracePixels = 0;
    for (int dx = -2; dx <= 2; ++dx) {
        const int xx = x + dx;
        if (xx < 0 || xx >= img.width()) continue;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb p = img.pixel(xx, y);
            if (p == grey.rgb()) ++greyPixels;
            else if (p == trace.rgb()) ++tracePixels;
        }
    }
    long n = 0;
    for (const auto& v : detectedSpikes) n += static_cast<long>(v.size());
    o.insert(QStringLiteral("grey"), greyPixels);
    o.insert(QStringLiteral("trace"), tracePixels);
    o.insert(QStringLiteral("greyColor"), grey.name());
    o.insert(QStringLiteral("traceColor"), trace.name());
    o.insert(QStringLiteral("background"), palette().color(backgroundRole()).name());
    o.insert(QStringLiteral("detected"), static_cast<double>(n));
    return o;
}

int TraceView::viewportXOfSample(long recordingSample)
{
    const int y = height() / 2;
    for (int x = 0; x < width(); ++x) {
        const TraceClickGeometry g = resolveClickGeometry(QPoint(x, y));
        const int threshold = multiColumns ? (X0 + g.groupIndex * Xshift) : 0;
        if (g.x >= threshold && recordingSampleOf(g.sampleIndex) >= recordingSample) return x;
    }
    return -1;
}

void TraceView::traceTemplatePursuit(QMouseEvent* event)
{
    // As the spike pick: the click's sample, only in the trace area (not the id/gain legend).
    const TraceClickGeometry g = resolveClickGeometry(event->position().toPoint());
    const int threshold = multiColumns ? (X0 + g.groupIndex * Xshift) : 0;
    if(g.x >= threshold)
        emit templatePursuitAt(recordingSampleOf(g.sampleIndex));
}

TraceView::TraceClickGeometry TraceView::resolveClickGeometry(const QPoint& viewportPos){
    TraceClickGeometry g;
    QRect r(static_cast<QRect>(window));
    QPoint current;
    //If the view was zoomed and the left margin (where the ids and gains of the channels of the first group are displayed) is not
    //shown (r.left() != 0), the coordinates have to be adjusted. Indeed, this margin is outside the world but in the viewport and included in the
    //values return par the event.
    if(r.left() != 0) current = viewportToWorld(viewportPos.x(),viewportPos.y());
    else current = viewportToWorld(viewportPos.x() - xMargin,viewportPos.y());
    g.current = current;
    int x = (current.x() - static_cast<int>(borderX));
    g.x = x;

    if(multiColumns){
        //determine the group
        int groupIndex;
        int sampleIndex;
        bool labelSelected = false;
        //on the left side of the display.
        if(x <= 0){
            sampleIndex = 1;
            groupIndex = 0;
            labelSelected = true;
        }
        //left margin is visible
        else if(r.left() == 0){
            if(x <= (Xshift - XGroupSpace)){
                groupIndex = 0;
                sampleIndex = static_cast<int>(floor(0.5 +static_cast<float>(x) / static_cast<float>(Xstep)) * downSampling);
            } else {
                groupIndex = ((x - (Xshift - XGroupSpace)) / Xshift) + 1;
                int samplePart = x - (groupIndex * Xshift);
                if(samplePart <= 0){
                    sampleIndex = 1;
                    labelSelected = true;
                }
                else sampleIndex = static_cast<int>(floor(0.5 +static_cast<float>(samplePart) / static_cast<float>(Xstep)) * downSampling);
            }
        }
        //left margin is invisible
        else{
            int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);
            int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
            int shift = (nbSamplesToDraw - 1) * Xstep;
            //Click on the first column

            //The limit between 2 traces is half the distance between them except when the legend (text containing the id and the gain)
            // is larger. In that case an adjustment is computed to give the ability to the user to click on the legend to select the trace.
            int overlap = viewportToWorldWidth(xMargin) - (XGroupSpace / 2);

            if(overlap < 0) overlap = 0;
            if(x <= (shift + (XGroupSpace / 2) - overlap)){
                groupIndex = 0;
                if(x >= shift) sampleIndex = nbSamples;
                else sampleIndex = static_cast<int>(floor(0.5 +static_cast<float>(x) / static_cast<float>(Xstep)) * downSampling);
            }
            else{
                groupIndex = ((x - (shift + (XGroupSpace / 2) - overlap)) / Xshift) + 1;
                int samplePart = x - (groupIndex * Xshift);
                if(samplePart <= 0){
                    sampleIndex = 1;
                    labelSelected = true;
                }
                else sampleIndex = static_cast<int>(floor(0.5 +static_cast<float>(samplePart) / static_cast<float>(Xstep)) * downSampling);
                if(sampleIndex > nbSamples) sampleIndex = nbSamplesToDraw;
            }
        }
        g.groupIndex = groupIndex;
        g.sampleIndex = sampleIndex;
        g.labelSelected = labelSelected;
    }
    else{//single column
        int sampleIndex;
        //on the left side of the display.
        if(x <= 0) sampleIndex = 1;
        //take the last sample of the downSampling one at the same abscissa
        else sampleIndex = static_cast<int>(floor(0.5 +static_cast<float>(x) / static_cast<float>(Xstep)) * downSampling);
        g.sampleIndex = sampleIndex;
    }
    return g;
}

void TraceView::tracePickSpike(QMouseEvent* event){
    // mode == NONE spike pick, split out of beginTracePress (trace.pickSpike command).  Resolve
    // the click geometry, then — only when the click is in the trace area, not the id/gain
    // legend margin — select the nearest spike's cluster (Shift marks/extends).  The two shared
    // side effects the old inline branch inherited from the press preamble/postamble
    // (lastClickOrdinate, the previousDragOrdinate reset) are preserved.
    const TraceClickGeometry g = resolveClickGeometry(event->position().toPoint());
    lastClickOrdinate = g.current.y();
    const int threshold = multiColumns ? (X0 + g.groupIndex * Xshift) : 0;
    if(g.x >= threshold)
        normalCursorSpikePick(g.sampleIndex, (event->modifiers() & Qt::ShiftModifier) != 0);
    previousDragOrdinate = 0;
}

void TraceView::traceAddEventPress(QMouseEvent* event){
    // mode == ADD_EVENT, split from beginTracePress (trace.addEvent command).  Record the
    // sample at the click as the new event position (added on release).  An out-of-trace-area
    // click (x below the trace-area threshold) instead sets startingIndex, reproducing the old
    // channel-else fallthrough (`else startingIndex = x`) that a below-threshold click of a
    // non-channel mode landed on.  Shared pre/postamble side effects preserved.
    const TraceClickGeometry g = resolveClickGeometry(event->position().toPoint());
    lastClickOrdinate = g.current.y();
    const int threshold = multiColumns ? (X0 + g.groupIndex * Xshift) : 0;
    if(g.x >= threshold)
        newEventPosition = g.sampleIndex;
    else
        startingIndex = g.x;
    previousDragOrdinate = 0;
}

void TraceView::traceDrawLinePress(QMouseEvent* event){
    // mode == DRAW_LINE, split from beginTracePress (trace.drawLine command).  A Left click sets
    // the measurement line at the clicked sample — one position per shown column in multi-column
    // layout, a single position otherwise — cleared and repopulated each press; the drag
    // continuation stays in mouseMoveEvent.  An out-of-trace-area click sets startingIndex, as
    // the old channel-else fallthrough did.  The time-line redraw ran for any x in the old
    // postamble (so a margin click redraws the existing line), as does it here.  Shared
    // pre/postamble side effects preserved.
    const TraceClickGeometry g = resolveClickGeometry(event->position().toPoint());
    lastClickOrdinate = g.current.y();
    const int threshold = multiColumns ? (X0 + g.groupIndex * Xshift) : 0;
    if(g.x >= threshold){
        linePositions.clear();
        previousDragAbscissa = 0;
        lastClickAbscissa = g.x;
        if(multiColumns){
            int nbGroups = shownGroupsChannels.count();
            for(int i = 0; i<nbGroups;++i)
                linePositions.append(X0 + i * Xshift + static_cast<int>(0.5 + (static_cast<float>(g.sampleIndex) / downSampling)));
        }
        else
            linePositions.append(static_cast<int>(0.5 + (static_cast<float>(g.sampleIndex) / downSampling)));
    }
    else
        startingIndex = g.x;
    if(!linePositions.isEmpty())
        drawTimeLine(lastClickAbscissa,true);
    previousDragOrdinate = 0;
}

void TraceView::traceSelectEventPress(QMouseEvent* event){
    // mode == SELECT_EVENT, split from beginTracePress (trace.selectEvent command).  Capture the
    // currently selected event first (so it can be redrawn deselected), then select the shown
    // event nearest the clicked sample across all event providers and arm its drag.  An
    // out-of-trace-area click sets startingIndex, as the old channel-else fallthrough did.  The
    // deselected/selected redraw ran for any x in the old postamble, as it does here.  Shared
    // pre/postamble side effects preserved.
    const QPair<QString,int> deselectedEvent(selectedEvent.first,selectedEvent.second);
    int deselectedEventIndex = 0;
    if(!selectedEventPosition.isEmpty()) deselectedEventIndex = selectedEventPosition[0];

    const TraceClickGeometry g = resolveClickGeometry(event->position().toPoint());
    lastClickOrdinate = g.current.y();
    const int threshold = multiColumns ? (X0 + g.groupIndex * Xshift) : 0;
    if(g.x >= threshold){
        lastClickAbscissa = g.x;
        int difference = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits); //nbSamples as a starting point
        QMap<QString, QList<int> >::Iterator iterator;
        for(iterator = selectedEvents.begin(); iterator != selectedEvents.end(); ++iterator){
            QList<int> eventList = iterator.value();
            QString providerName = iterator.key();

            if(eventList.size() == 0 || eventsData[providerName] == 0) continue;
            Array<dataType>& currentData = static_cast<EventData*>(eventsData[providerName])->getTimes();
            Array<int>& currentIds = static_cast<EventData*>(eventsData[providerName])->getIds();
            int nbEvents = currentData.nbOfColumns();
            for(int i = 1; i <= nbEvents;++i){
                dataType index = currentData(1,i);
                int eventId = currentIds(1,i);
                if(eventList.contains(eventId) && abs(index - g.sampleIndex) <= difference){
                    difference = abs(index - g.sampleIndex);
                    selectedEvent.first = providerName;
                    selectedEvent.second = eventId;
                    selectedEventPosition.clear();
                    selectedEventPosition.append(index);
                    //The abscissa takes into account the abscissa of the current group
                    if(multiColumns)
                        selectedEventPosition.append(X0 + g.groupIndex * Xshift + static_cast<int>(0.5 + (static_cast<float>(index) / downSampling)));
                    else
                        selectedEventPosition.append(static_cast<int>(0.5 + (static_cast<float>(index) / downSampling)));
                }
            }
        }
        previousDragAbscissa = 0;
        startEventDragging = true;
    }
    else
        startingIndex = g.x;
    if(!deselectedEvent.first.isEmpty())
        drawEvent(deselectedEvent.first,deselectedEvent.second,deselectedEventIndex,false);
    if(!selectedEvent.first.isEmpty())
        drawEvent(selectedEvent.first,selectedEvent.second,selectedEventPosition[0],true);
    previousDragOrdinate = 0;
}

int TraceView::nearestChannelAt(const TraceClickGeometry& g){
    // The nearest-drawn-channel hit-test shared by the SELECT and MEASURE presses — the id of the
    // non-skipped channel whose trace at g.sampleIndex is closest to the click ordinate.  Lifted
    // verbatim from the old channel-else body (multi- and single-column variants).
    if(multiColumns){
        QList<int> groupIds = shownGroupsChannels.keys();
        int groupId = groupIds[static_cast<int>(g.groupIndex)];
        QList<int> channelIds = shownGroupsChannels[groupId];
        int currentNbChannels = channelIds.size();
        int y = Y0;
        int channelId = channelIds[0];
        int channelIndex = 1;
        //look up for the first channel which is not skipped
        if(skippedChannels.contains(channelId)){
            for(int i = 1; i < currentNbChannels; ++i){
                if(!skippedChannels.contains(i)){
                    channelId = channelIds.at(i);
                    channelIndex = i + 1;
                    break;
                }
                y -= Yshift;
            }
        }

        int position = -y + channelOffsets[channelId] - static_cast<long>(data(g.sampleIndex,channelId + 1) * channelFactors[channelId]);
        int difference = abs(g.current.y() - position);
        int selectedChannel = channelId;
        y -= Yshift;

        for(int i = channelIndex; i < currentNbChannels; ++i){
            channelId = channelIds[i];
            position = -y + channelOffsets[channelId] - static_cast<long>(data(g.sampleIndex,channelId + 1) * channelFactors[channelId]);

            if(abs(g.current.y() - position) < difference && !skippedChannels.contains(channelId)){
                difference = abs(g.current.y() - position);
                selectedChannel = channelId;
            }
            y -= Yshift;
        }
        return selectedChannel;
    }
    else{
        QList<int> groupIds = shownGroupsChannels.keys();

        QList<int> firstGroup = shownGroupsChannels[groupIds[0]];
        int y = Y0;
        int channelId = firstGroup[0];
        int channelIndex = 1;
        int startingGroupIndex = 0;
        //look up for the first channel which is not skipped.
        if(skippedChannels.contains(channelId)){
            for(uint j = 0; j<groupIds.size();++j){
                QList<int> channelIds = shownGroupsChannels[groupIds[j]];
                int currentNbChannels = channelIds.size();
                for(int i = 0; i < currentNbChannels; ++i){
                    if(!skippedChannels.contains(channelIds[i])){
                        channelId = channelIds[i];
                        channelIndex = i + 1;
                        startingGroupIndex = j;
                        break;
                    }
                    y -= Yshift;
                }
                if(!skippedChannels.contains(channelId))  break;
            }
        }

        int position = -y + channelOffsets[channelId] - static_cast<long>(data(g.sampleIndex,channelId + 1) * channelFactors[channelId]);
        int difference = abs(g.current.y() - position);
        int selectedChannel = channelId;
        y -= Yshift;

        for(int j = startingGroupIndex; j<groupIds.size();++j){
            QList<int> channelIds = shownGroupsChannels[groupIds[j]];
            int currentNbChannels = channelIds.size();
            int i = 0;
            if(j == startingGroupIndex) i = channelIndex;
            for(; i < currentNbChannels; ++i){
                channelId = channelIds[i];
                position = -y + channelOffsets[channelId] - static_cast<long>(data(g.sampleIndex,channelId + 1) * channelFactors[channelId]);

                if(abs(g.current.y() - position) < difference && !skippedChannels.contains(channelId)){
                    difference = abs(g.current.y() - position);
                    selectedChannel = channelId;
                }
                y -= Yshift;
            }
            y -= YGroupSpace;
        }
        return selectedChannel;
    }
}

void TraceView::traceMeasurePress(QMouseEvent* event){
    // mode == MEASURE, split from beginTracePress (trace.measure command).  MEASURE first delegates
    // to the base press to arm the measure rubber band — the old `if(mode==ZOOM||MEASURE)
    // BaseFrame::mousePressEvent` at the top of the press body, which re-dispatches; the
    // re-entrancy guard + enabled=!inTracePress_ keep that inner dispatch from re-resolving this
    // command.  Then pick the nearest channel and record the measure start.  Shared pre/postamble
    // side effects preserved.
    QScopedValueRollback<bool> pressGuard(inTracePress_, true);
    BaseFrame::mousePressEvent(event);
    const TraceClickGeometry g = resolveClickGeometry(event->position().toPoint());
    lastClickOrdinate = g.current.y();
    channelforVoltageComputation = nearestChannelAt(g);
    startingIndex = g.x;
    previousDragOrdinate = 0;
}

void TraceView::traceChannelSelectPress(QMouseEvent* event){
    // mode == SELECT, split from beginTracePress (trace.channelSelect command).  Pick the nearest
    // channel, then apply the selection logic (plain = replace, Ctrl = toggle, Shift = range in
    // the clicked group / across shown channels) and redraw the changed traces.  No base
    // delegation (SELECT never armed the rubber band).  Enabled only with channels shown (the old
    // gate's `mode==SELECT && shownChannels.size() != 0`).  Selection logic lifted verbatim.
    QList<int> currentlySelectedChannels;
    QList<int> deselectedChannels;
    const TraceClickGeometry g = resolveClickGeometry(event->position().toPoint());
    lastClickOrdinate = g.current.y();
    const int selectedChannel = nearestChannelAt(g);

    if(multiColumns){
        QList<int> groupIds = shownGroupsChannels.keys();
        int groupId = groupIds[static_cast<int>(g.groupIndex)];
        QList<int> channelIds = shownGroupsChannels[groupId];
        int currentNbChannels = channelIds.size();
        const bool labelSelected = g.labelSelected;

        //If there is not modificator key and selectedChannels does not already contain the selectedChannel
        //deselect all the channels (clear selectedChannels) otherwise remove selectedChannel from the list.
        //if the channel is skipped,there is a special treatment: deselect all the channels (clear selectedChannels)
        if(!(event->modifiers() & Qt::ShiftModifier) && !(event->modifiers() & Qt::ControlModifier)){
            //if the channel is skipped, deselect all the channels (clear selectedChannels)
            if(!selectedChannels.contains(selectedChannel) || skippedChannels.contains(selectedChannel)){
                alreadySelected = false;
                QList<int>::iterator it;
                for(it = selectedChannels.begin();it != selectedChannels.end();++it) deselectedChannels.append(*it);
                selectedChannels.clear();
            }
            else{
                selectedChannels.removeAll(selectedChannel);
                if(!selectedChannels.isEmpty()) alreadySelected = true;
            }
        }

        //Check the modificator keys
        if(event->modifiers() & Qt::ControlModifier){
            //if the channel is skipped, do not do anything
            if(!skippedChannels.contains(selectedChannel)){
                if(selectedChannels.contains(selectedChannel)){
                    selectedChannels.removeAll(selectedChannel);
                    deselectedChannels.append(selectedChannel);
                }
                else{
                    selectedChannels.append(selectedChannel);
                    currentlySelectedChannels.append(selectedChannel);
                }
            }
        }
        else if((event->modifiers() & Qt::ShiftModifier) && selectedChannels.size() != 0){
            //take all the channels, not skipped of groupId with a label ordinate in the range defined by the label ordinate of the last
            //selected channel and the one of the currently selected channel.
            if(labelSelected){
                int previousChannelId = selectedChannels[selectedChannels.size() - 1];
                //If the prevously selected channel is not in the same group, only select the currently selected.
                //No cross group selection is done.
                if(!channelIds.contains(previousChannelId)){
                    if(!skippedChannels.contains(selectedChannel)){
                        selectedChannels.append(selectedChannel);
                        currentlySelectedChannels.append(selectedChannel);
                    }
                }
                else{
                    int previousOrdinate = channelsStartingOrdinate[previousChannelId];
                    int currentOrdinate = channelsStartingOrdinate[selectedChannel];
                    int min = previousOrdinate;
                    int max = currentOrdinate;
                    if(currentOrdinate < previousOrdinate){
                        min = currentOrdinate;
                        max = previousOrdinate;
                    }

                    for(int i = 0; i < currentNbChannels; ++i){
                        int channelId = channelIds[i];
                        int ordinate = channelsStartingOrdinate[channelId];
                        if(ordinate>= min && ordinate <= max && !selectedChannels.contains(channelId)){
                            if(!skippedChannels.contains(selectedChannel)){
                                selectedChannels.append(channelId);
                                currentlySelectedChannels.append(channelId);
                            }
                        }
                    }
                }
            }
            else{
                //TO DO
            }
        }
        else{
            if(!skippedChannels.contains(selectedChannel)){
                selectedChannels.append(selectedChannel);
                currentlySelectedChannels.append(selectedChannel);
            }
        }
        emit channelsSelected(selectedChannels);
    }
    else{
        const int x = g.x;

        //If there is not modificator key and selectedChannels does not already contain the selectedChannel
        //deselect all the channels (clear selectedChannels) otherwise remove selectedChannel from the list.
        //if the channel is skipped,there is a special treatment: deselect all the channels (clear selectedChannels)
        if(!(event->modifiers() & Qt::ShiftModifier) && !(event->modifiers() & Qt::ControlModifier)){
            //if the channel is skipped, deselect all the channels (clear selectedChannels)
            if(!selectedChannels.contains(selectedChannel) || skippedChannels.contains(selectedChannel)){
                alreadySelected = false;
                QList<int>::iterator it;
                QList<int>::iterator end(selectedChannels.end());
                for(it = selectedChannels.begin();it != end;++it)
                    deselectedChannels.append(*it);
                selectedChannels.clear();
            }
            else{
                selectedChannels.removeAll(selectedChannel);
                if(!selectedChannels.isEmpty())
                    alreadySelected = true;
            }
        }

        if(event->modifiers() & Qt::ControlModifier){
            //if the channel is skipped, do not do anything
            if(!skippedChannels.contains(selectedChannel)){
                if(selectedChannels.contains(selectedChannel)){
                    selectedChannels.removeAll(selectedChannel);
                    deselectedChannels.append(selectedChannel);
                } else {
                    selectedChannels.append(selectedChannel);
                    currentlySelectedChannels.append(selectedChannel);
                }
            }
        }
        else if((event->modifiers() & Qt::ShiftModifier) && !selectedChannels.isEmpty()){
            //take all the channels of groupId with a label ordinate in the range defined by the label ordinate of the last
            //selected channel and the one of the currently selected channel.
            if(x < 0){
                int previousChannelId = selectedChannels[selectedChannels.size() - 1];
                int previousOrdinate = channelsStartingOrdinate[previousChannelId];
                int currentOrdinate = channelsStartingOrdinate[selectedChannel];
                int min = previousOrdinate;
                int max = currentOrdinate;
                if(currentOrdinate < previousOrdinate){
                    min = currentOrdinate;
                    max = previousOrdinate;
                }
                int currentNbChannels = shownChannels.size();
                for(int i = 0; i < currentNbChannels; ++i){
                    int channelId = shownChannels[i];
                    int ordinate = channelsStartingOrdinate[channelId];
                    if(ordinate>= min && ordinate <= max && !selectedChannels.contains(channelId)){
                        if(!skippedChannels.contains(selectedChannel)){
                            selectedChannels.append(channelId);
                            currentlySelectedChannels.append(channelId);
                        }
                    }
                }
            }
            else{
                //TO DO
            }
        }
        else{
            if(!skippedChannels.contains(selectedChannel)){
                selectedChannels.append(selectedChannel);
                currentlySelectedChannels.append(selectedChannel);
            }
        }
        emit channelsSelected(selectedChannels);
    }
    drawTraces(currentlySelectedChannels,true);
    drawTraces(deselectedChannels,false);
    previousDragOrdinate = 0;
}


void TraceView::mouseReleaseEvent(QMouseEvent* event){
    // End a Ctrl+drag pan (trace.pan gesture).  Ctrl+Left is owned by the pan gesture (its
    // press was intercepted ahead of trace.press, so no mode body ran) — consume the release
    // whether or not the drag crossed the threshold, and restore the current tool cursor.
    if(ctrlPanArmed){
        ctrlPanArmed = false;
        ctrlPanning  = false;
        updateCursor();
        event->accept();
        return;
    }
    if(mode == SELECT){
        if(event->button() & Qt::LeftButton && !(event->modifiers() & Qt::ShiftModifier) && !(event->modifiers() & Qt::ControlModifier)){
            //There was a drag of channels
            if(previousDragOrdinate != 0){
                int delta = previousDragOrdinate - lastClickOrdinate;
                QList<int>::iterator channelIterator;
                for(channelIterator = selectedChannels.begin(); channelIterator != selectedChannels.end(); ++channelIterator)
                    channelOffsets[*channelIterator] += delta;

                previousDragOrdinate = 0;
                invalidate(REDRAW);
                //Redraw
                update();
            }
            else{
                //deselect all the channels except the last one.
                if(alreadySelected){
                    int channelId = selectedChannels[selectedChannels.size() - 1];
                    selectedChannels.removeAll(channelId);

                    QList<int> deselectedChannels;
                    QList<int>::iterator it;
                    for(it = selectedChannels.begin();it != selectedChannels.end();++it) deselectedChannels.append(*it);

                    selectedChannels.clear();
                    drawTraces(deselectedChannels,false);
                    selectedChannels.append(channelId);
                    emit channelsSelected(selectedChannels);
                }
            }
        }
    }

    if(mode == SELECT_EVENT && (event->button() & Qt::LeftButton)){
        //There was a drag of an event
        if(!startEventDragging){
            int delta = previousDragAbscissa - lastClickAbscissa;

            Array<dataType>& currentData = static_cast<EventData*>(eventsData[selectedEvent.first])->getTimes();
            Array<int>& currentIds = static_cast<EventData*>(eventsData[selectedEvent.first])->getIds();
            int nbEvents = currentData.nbOfColumns();
            for(int i = 1; i <= nbEvents;++i){
                dataType index = currentData(1,i);
                int eventId = currentIds(1,i);
                if(eventId == selectedEvent.second && index == selectedEventPosition[0]){
                    currentData(1,i) += static_cast<dataType>(delta * downSampling);
                    if(currentData(1,i) < 0)
                        currentData(1,i) = 0;
                    double samplingRate = tracesProvider.getSamplingRate() / 1000.0;//in eventProvider the time is in milliseconds
                    double previousTime = (static_cast<double>(index) / samplingRate) + static_cast<double>(startTime);
                    double newTime = (static_cast<double>(currentData(1,i)) / samplingRate) + static_cast<double>(startTime);

                    //Notify the provider of the modification
                    static_cast<EventsProvider*>(eventProviders[selectedEvent.first])->modifiedEvent(eventId,previousTime,newTime);
                    //notify everybody of the modification
                    emit eventModified(selectedEvent.first,eventId,previousTime,newTime);
                    break;
                }
            }
            previousDragAbscissa = 0;
            selectedEvent.first.clear();
            selectedEvent.second = 0;
            startEventDragging = true;
            invalidate(REDRAW);
            //Redraw
            update();
        }
    }
    if(mode == ADD_EVENT && (event->button() & Qt::LeftButton)){
        if(eventDescriptionToCreate == ""){
            QMessageBox::critical(this,QObject::tr("Unselected description type!"), QObject::tr("In order to add an event you have to choose an event description first!"));
            return;
        }

        //The location for the new event has been selected
        if(newEventPosition != -1){
            double samplingRate = tracesProvider.getSamplingRate() / 1000.0;//in eventProvider the time is in milliseconds
            double time = (static_cast<double>(newEventPosition) / samplingRate) + static_cast<double>(startTime);

            eventBeingModified = true;
            //Notify the provider of the creation
            static_cast<EventsProvider*>(eventProviders[eventProvider])->addEvent(eventDescriptionToCreate,time);

            eventBeingModified = false;
            //notify everybody of the modification
            emit eventAdded(eventProvider,eventDescriptionToCreate,time);
        }
    }

    if(mode == ZOOM && (event->button() & Qt::LeftButton)){
        //Zoom out
        if(event->modifiers() & Qt::ShiftModifier){
            previousWindow = static_cast<QRect>(window);
            zoomOut = true;
            zoomed = true;
        }
        else if(!doubleClick){
            if(!maxZoomReached) previousWindow = static_cast<QRect>(window);
            zoomed = true;
        }


        //The parent implementation takes care of the rubber band
        BaseFrame::mouseReleaseEvent(event);

        computeChannelDisplayGain();
        invalidate(REDRAW);
        update();
    }
    if(mode == MEASURE && (event->button() & Qt::LeftButton)){
        //The parent implementation takes care of the rubber band
        BaseFrame::mouseReleaseEvent(event);
    }
    // (The SELECT_TIME time-window release pick was retired in the Overview redesign
    //  (step 6b): the trace-side SELECT_TIME tool is gone — nothing deliberately enters
    //  it, and the normal-cursor click now selects a spike's cluster, not a time window.)
    if(mode == DRAW_LINE && (event->button() & Qt::LeftButton)){
        //erase the line
        if(!linePositions.isEmpty())
            drawTimeLine(0,false,true);
        linePositions.clear();
        previousDragAbscissa = 0;
    }
}

void TraceView::selectChannels(const QList<int>& selectedIds){
    if((selectedChannels.isEmpty() && selectedIds.isEmpty())) return;

    //Unhighlight the currently selected traces which are not selected any more
    QList<int> deselectedChannels;
    QList<int>::iterator it;
    for(it = selectedChannels.begin();it != selectedChannels.end();++it)
        if(!selectedIds.contains(*it) && shownChannels.contains(*it))
            deselectedChannels.append(*it);

    drawTraces(deselectedChannels,false);

    //Highlight the newly selected traces
    QList<int> newlySelectedChannels;
    QList<int>::const_iterator iterator;
    for(iterator = selectedIds.begin(); iterator != selectedIds.end(); ++iterator){
        if(!selectedChannels.contains(*iterator) && shownChannels.contains(*iterator)){
            //if the channel is skipped, do no draw it
            if(!skippedChannels.contains(*iterator))
                newlySelectedChannels.append(*iterator);
        }
    }

    drawTraces(newlySelectedChannels,true);

    //Update the list of selected channels
    selectedChannels.clear();

    //the skipped channels are not selected
    for(iterator = selectedIds.begin(); iterator != selectedIds.end(); ++iterator){
        if(shownChannels.contains(*iterator) && !skippedChannels.contains(*iterator)) selectedChannels.append(*iterator);
    }

}


void TraceView::reset(){
    dataReady = false;
    if(multiColumns) columnDisplayChanged = true;
    selectedChannels.clear();

    //Retreive the new information
    nbChannels = tracesProvider.getNbChannels();
    double samplingRate = tracesProvider.getSamplingRate();
    timeStepUnit = timeStep = 1000 / samplingRate;

    //Update the groups to be shown
    shownChannels.clear();
    updateShownGroupsChannels(shownChannels);

    //Set the initial offset for each channel is set to zero.
    for(int i = 0; i < nbChannels; ++i)
        channelOffsets.append(0);

    //Set the initial amplitude and factor for each channel.
    setGains(unitGain,acquisitionGain);

    //Get the data.
    // tracesProvider.requestData(startTime,endTime,this,startTimeInRecordingUnits);
    setStartAndDuration(0,50);
}

void TraceView::drawCalibrationScale(QPainter& painter){
    QFont f("Helvetica",8);
    painter.setFont(f);
    QPen pen(colorLegend);
    pen.setCosmetic(true);
    painter.setPen(pen);


    //Calibration scale, is meaningful only if all the channels have the same amplification. Take the channel 0 as the provider
    int nbRU = static_cast<int>(unitGain * channelFactors[0]);
    float screenGain = static_cast<float>(static_cast<float>(unitGain)/static_cast<float>(acquisitionGain));
    float gain = channelDisplayGains[0];

    QFontInfo fontInfo = QFontInfo(f);
    int labelSize = fontInfo.pixelSize() * 12;

    //Draw the voltage calibration bar
    QPoint p1(viewport.right() - labelSize,viewport.bottom() - 30);
    QPoint p2(viewport.right() - labelSize,viewport.bottom() - 30 - worldToViewportHeight(nbRU));
    painter.drawLine(p1,p2);
    QPoint pTextVoltage(viewport.right() - fontInfo.pixelSize() * 11,viewport.bottom() - 30);
    painter.drawText(pTextVoltage,QString::fromLatin1("%1 mV (x%2)").arg(screenGain,0,'f',1).arg(gain,0,'f',2));

    //draw the time calibration bar (a 20iest of the timeframe)
    long frameWidth = endTime - startTime;
    long barLengthInMs = static_cast<long>(floor(0.5 + static_cast<float>(static_cast<float>(frameWidth) / static_cast<float>(20))));

    float width;
    if(!multiColumns) width = static_cast<float>(viewport.width());
    else width = static_cast<float>(worldToViewportWidth(Xshift) - worldToViewportWidth(XGroupSpace));

    long barLengthInpx = static_cast<long>(floor(0.5 + (width / static_cast<float>(frameWidth)) * static_cast<float>(barLengthInMs)));

    QPoint p3(viewport.right() - labelSize,viewport.bottom() - 30);
    QPoint p4(viewport.right() - labelSize - barLengthInpx,viewport.bottom() - 30);
    painter.drawLine(p3,p4);
    QPoint pTextTime(viewport.right() - labelSize - barLengthInpx + 8,viewport.bottom() - 15);
    painter.drawText(pTextTime,QString("%1 ms").arg(barLengthInMs));
}

void TraceView::correctZoom(QRect& r){
    if(zoomed && firstZoom && downSampling == 1){
        zoomed = false;
        firstZoom = false;
        initialWindow = previousWindow;
        initialDownSampling = downSampling;
        if(multiColumns){
            initialXshift = Xshift;
            initialXGroupSpace = XGroupSpace;
            initialTraceWidth = traceWidth;
        }
    }

    else if(zoomed && downSampling == 1 && !doubleClick){
        if(maxZoomReached){
            int newLeft = r.left();
            r = QRect(previousWindow);
            r.setLeft(newLeft);
            r.setWidth(previousWindow.width());
            //update the window
            window = ZoomWindow(r);
            previousWindow = QRect(r);
        }
        else if(zoomFactor != 0){
            int windowWidth = r.width();
            zoomFactor *= static_cast<float>(initialWindow.width())/static_cast<float>(windowWidth);

            if(zoomFactor > 22.73){
                zoomFactor /= static_cast<float>(initialWindow.width())/static_cast<float>(r.width());
                float final = 22.73 / zoomFactor;
                windowWidth = static_cast<int>(static_cast<float>(initialWindow.width())/ final);
                zoomFactor = 22.73;
                maxZoomReached = true;

                //update the window
                r.setWidth(windowWidth);
                window = ZoomWindow(r);
                previousWindow = QRect(r);
            }
        }
    }
    else if(zoomed && downSampling != 1 && !doubleClick){
        zoomed = false;
        int windowWidth = r.width();

        if(firstZoom){
            firstZoom = false;
            initialWindow = previousWindow;
            initialDownSampling = downSampling;
            zoomFactor = static_cast<float>(initialWindow.width())/static_cast<float>(windowWidth);
            if(multiColumns){
                initialXshift = Xshift;
                initialXGroupSpace = XGroupSpace;
                initialTraceWidth = traceWidth;
            }
        }
        else if(!maxZoomReached){
            zoomFactor *= static_cast<float>(initialWindow.width())/static_cast<float>(windowWidth);
        }

        if(maxZoomReached){
            int newLeft = r.left();
            r = QRect(previousWindow);
            r.setLeft(newLeft);
            r.setWidth(previousWindow.width());
            //update the window
            window = ZoomWindow(r);
            previousWindow = QRect(r);
        }
        else{
            if(zoomFactor > 22.73){
                zoomFactor /= static_cast<float>(initialWindow.width())/static_cast<float>(r.width());
                float final = 22.73 / zoomFactor;
                windowWidth = static_cast<int>(static_cast<float>(initialWindow.width())/ final);
                zoomFactor = 22.73;
                maxZoomReached = true;

                //update the window
                r.setWidth(windowWidth);
                window = ZoomWindow(r);
                previousWindow = QRect(r);
                return;

            }

            if(multiColumns){
                float factor = static_cast<float>(previousWindow.width())/static_cast<float>(windowWidth);
                float previousDownSampling = downSampling;

                downSampling = downSampling/factor;
                if(downSampling < 1) downSampling = 1;

                int newWidth;
                int nbSamples = tracesProvider.getNbSamples(startTime,endTime,startTimeInRecordingUnits);
                int previousNbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/previousDownSampling));
                int previousXGroupSpace = XGroupSpace;
                XGroupSpace = static_cast<int>(static_cast<float>(XGroupSpace) * factor);

                //int shift = traceWidth * Xstep + previousXGroupSpace;
                int newLeft;

                if(r.left() == 0){
                    newLeft = 0;
                    //Compute the width of the window
                    if(windowWidth <= traceWidth) newWidth = static_cast<int>((windowWidth) * previousDownSampling/ downSampling) * Xstep;
                    else{
                        int nbGroupParts = static_cast<int>(windowWidth / Xshift);
                        int secondPart = windowWidth - (nbGroupParts * Xshift);
                        if(secondPart <= traceWidth){
                            newWidth = static_cast<int>((windowWidth - (nbGroupParts * previousXGroupSpace)) * previousDownSampling/ downSampling) * Xstep
                                    + (nbGroupParts * XGroupSpace);
                        }
                        else{
                            int marginPart = static_cast<int>(XGroupSpace * static_cast<float>(secondPart - traceWidth) / static_cast<float>(previousXGroupSpace));
                            newWidth = static_cast<int>((windowWidth - (nbGroupParts * previousXGroupSpace) - (secondPart - traceWidth)) * previousDownSampling/ downSampling) * Xstep
                                    + (nbGroupParts * XGroupSpace) + marginPart;
                        }
                    }
                }
                else{
                    int groupIndex;
                    if(r.left() <= Xshift){
                        groupIndex = 0;
                        if(r.left() > traceWidth){
                            int marginPart =  static_cast<int>(XGroupSpace * static_cast<float>(r.left() - traceWidth) / static_cast<float>(previousXGroupSpace));
                            newLeft = static_cast<int>(static_cast<float>(previousNbSamplesToDraw) * previousDownSampling / downSampling) * Xstep + marginPart;
                            //Compute the width of the window
                            int withoutFirstMarginPart = static_cast<int>(windowWidth - (previousXGroupSpace - (r.left() - traceWidth)));
                            if(withoutFirstMarginPart <= traceWidth)
                                newWidth = static_cast<int>(static_cast<float>(withoutFirstMarginPart) * previousDownSampling/ downSampling) * Xstep
                                        + (XGroupSpace - marginPart);
                            else{
                                int nbGroupParts = static_cast<int>(withoutFirstMarginPart / Xshift);
                                int secondPart = withoutFirstMarginPart - (nbGroupParts * Xshift);
                                if(secondPart <= traceWidth){
                                    newWidth = static_cast<int>(static_cast<float>(withoutFirstMarginPart - (nbGroupParts * previousXGroupSpace)) * previousDownSampling/ downSampling) * Xstep
                                            + (nbGroupParts * XGroupSpace) + (XGroupSpace - marginPart);
                                }
                                else{
                                    int secondMarginPart = static_cast<int>(XGroupSpace * static_cast<float>(secondPart - traceWidth) / static_cast<float>(previousXGroupSpace));
                                    newWidth = static_cast<int>(static_cast<float>(withoutFirstMarginPart - (nbGroupParts * previousXGroupSpace) - (secondPart - traceWidth)) * previousDownSampling/ downSampling) * Xstep
                                            + (nbGroupParts * XGroupSpace) + (XGroupSpace - marginPart) + secondMarginPart;
                                }
                            }
                        }
                        //r.left() <= traceWidth
                        else{
                            newLeft = static_cast<int>(static_cast<float>(r.left()) * previousDownSampling / downSampling) * Xstep;
                            //Compute the width of the window
                            int firstPart = traceWidth - r.left();
                            if(windowWidth <= firstPart){
                                newWidth =  static_cast<int>((static_cast<float>(windowWidth) * previousDownSampling/ downSampling)) * Xstep;
                            }
                            else{
                                int nbGroupParts = static_cast<int>((windowWidth - firstPart) / Xshift);
                                int secondPart = windowWidth - firstPart - (nbGroupParts * Xshift);
                                if(secondPart <= previousXGroupSpace){
                                    int marginPart = static_cast<int>(XGroupSpace * static_cast<float>(secondPart) / static_cast<float>(previousXGroupSpace));
                                    newWidth =  static_cast<int>((static_cast<float>(windowWidth - (nbGroupParts * previousXGroupSpace) - secondPart) * previousDownSampling/ downSampling)) * Xstep
                                            + (nbGroupParts * XGroupSpace) + marginPart;
                                }
                                else{
                                    newWidth =  static_cast<int>((static_cast<float>(windowWidth - ((nbGroupParts + 1) * previousXGroupSpace)) * previousDownSampling/ downSampling)) * Xstep
                                            + ((nbGroupParts + 1) * XGroupSpace);
                                }
                            }
                        }
                    }//r.left() <= Xshift
                    //r.left() > Xshift
                    else{
                        groupIndex = ((r.left() - Xshift) / Xshift) + 1;
                        int samplePart = r.left() - (groupIndex * Xshift);
                        if(samplePart <= traceWidth){
                            newLeft = static_cast<int>(static_cast<float>(r.left() - (groupIndex * previousXGroupSpace)) * previousDownSampling / downSampling) * Xstep
                                    + (groupIndex * XGroupSpace);
                            //Compute the width of the window
                            if(windowWidth <= (traceWidth - samplePart)){
                                newWidth =  static_cast<int>((static_cast<float>(windowWidth) * previousDownSampling/ downSampling)) * Xstep;
                            }
                            else{
                                int nbGroupParts = static_cast<int>((windowWidth - (traceWidth - samplePart)) / Xshift);
                                int secondPart = windowWidth - (traceWidth - samplePart) - (nbGroupParts * Xshift);
                                if(secondPart <= previousXGroupSpace){
                                    int marginPart = static_cast<int>(XGroupSpace * static_cast<float>(secondPart) / static_cast<float>(previousXGroupSpace));
                                    newWidth =  static_cast<int>((static_cast<float>(windowWidth - (nbGroupParts * previousXGroupSpace) - secondPart) * previousDownSampling/ downSampling)) * Xstep
                                            + (nbGroupParts * XGroupSpace) + marginPart;
                                }
                                else{
                                    newWidth =  static_cast<int>((static_cast<float>(windowWidth - ((nbGroupParts + 1) * previousXGroupSpace)) * previousDownSampling/ downSampling)) * Xstep
                                            + ((nbGroupParts + 1) * XGroupSpace);
                                }
                            }
                        }//samplePart <= traceWidth
                        else{
                            int marginPart =  static_cast<int>(XGroupSpace * static_cast<float>(samplePart - traceWidth) / static_cast<float>(previousXGroupSpace));
                            newLeft = static_cast<int>(static_cast<float>(r.left() - (groupIndex * previousXGroupSpace) - (samplePart - traceWidth)) * previousDownSampling / downSampling) * Xstep
                                    + (groupIndex * XGroupSpace) + marginPart;
                            //Compute the width of the window
                            int firstMargin = previousXGroupSpace - (samplePart - traceWidth);
                            int firstMarginPart = static_cast<int>(XGroupSpace * static_cast<float>(firstMargin) / static_cast<float>(previousXGroupSpace));
                            int nbGroupParts = static_cast<int>((windowWidth - firstMargin) / Xshift);
                            int secondPart = windowWidth - firstMargin - (nbGroupParts * Xshift);
                            if(secondPart <= traceWidth){
                                newWidth = static_cast<int>(static_cast<float>(windowWidth - firstMargin - (nbGroupParts * previousXGroupSpace)) * previousDownSampling/ downSampling) * Xstep
                                        + (nbGroupParts * XGroupSpace) + firstMarginPart;
                            }
                            else{
                                int secondMarginPart = static_cast<int>(XGroupSpace * static_cast<float>(secondPart - traceWidth) / static_cast<float>(previousXGroupSpace));
                                newWidth = static_cast<int>(static_cast<float>(windowWidth - firstMargin - (secondPart - traceWidth) - (nbGroupParts * previousXGroupSpace)) * previousDownSampling/ downSampling) * Xstep
                                        + (nbGroupParts * XGroupSpace) + firstMarginPart + secondMarginPart;
                            }
                        }
                    }
                }

                //Update the object variables
                int nbSamplesToDraw = static_cast<int>(floor(0.5 + static_cast<float>(nbSamples)/downSampling));
                Xshift = (nbSamplesToDraw - 1) * Xstep + XGroupSpace;
                traceWidth = static_cast<int>(traceWidth * previousDownSampling/ downSampling) * Xstep;
                timeStep = timeStepUnit * downSampling;

                //update the window
                r.setLeft(newLeft);
                r.setWidth(newWidth);
                window = ZoomWindow(r);
            }
            //Single column
            else{
                float factor = static_cast<float>(previousWindow.width())/static_cast<float>(windowWidth);
                float previousDownSampling = downSampling;

                downSampling = downSampling/factor;
                if(downSampling < 1) downSampling = 1;
                int newWidth = static_cast<int>(windowWidth * previousDownSampling/ downSampling) * Xstep;
                int newLeft = static_cast<int>(static_cast<float>(r.left()) * previousDownSampling / downSampling) * Xstep;
                timeStep = timeStepUnit * downSampling;

                //update the window
                r.setLeft(newLeft);
                r.setWidth(newWidth);
                window = ZoomWindow(r);
            }
        }
    }
    else if(zoomed && doubleClick){
        setCursor(zoomCursor);
        zoomed = false;
        maxZoomReached = false;
        zoomFactor = 0;
        downSampling = initialDownSampling;
        timeStep = downSampling * timeStepUnit;
        if(multiColumns){
            Xshift = initialXshift;
            XGroupSpace = initialXGroupSpace;
            traceWidth = initialTraceWidth;
        }

        doubleClick = false;
        firstZoom = true;
    }

}

void TraceView::addClusterProvider(ClustersProvider* clustersProvider,QString name,ItemColors* clusterColors,bool active,
                                   QList<int>& clustersToShow,QMap<int, QList<int> >* displayGroupsClusterFile,QMap<int,int>* channelsSpikeGroups,
                                   int samplesBefore,int samplesAfter,const QList<int>& clustersToSkip){
    //Set Connection
    connect(clustersProvider, &ClustersProvider::dataReady, this,
        static_cast<void(TraceView::*)(Array<dataType>&,QObject*,QString)>(&TraceView::dataAvailable));
    connect(clustersProvider,&ClustersProvider::nextClusterDataReady,this,&TraceView::nextClusterDataAvailable);
    connect(clustersProvider,&ClustersProvider::previousClusterDataReady,this,&TraceView::previousClusterDataAvailable);

    updateNoneBrowsingClusterList(name,clustersToSkip);

    if(!clustersToShow.isEmpty()){
        QList<int> clusters;
        QList<int>::iterator shownClustersIterator;
        for(shownClustersIterator = clustersToShow.begin(); shownClustersIterator != clustersToShow.end(); ++shownClustersIterator){
            clusters.append(*shownClustersIterator);
        }

        selectedClusters.insert(name.toInt(),clusters);
        ClusterData* clusterData = new ClusterData();
        clustersData.insert(name,clusterData);

        //if the view is the active one, load the cluster data for the current start time and time window
        if(active){
            setCursor(Qt::WaitCursor);
            clustersProvider->requestData(startTime,endTime,this,startTimeInRecordingUnits);
        }
    }

    clusterProviders.insert(name,clustersProvider);
    providerItemColors.insert(name,clusterColors);

    groupClusterFiles = displayGroupsClusterFile;
    channelClusterFiles = channelsSpikeGroups;
    this->nbSamplesBefore = samplesBefore;
    this->nbSamplesAfter = samplesAfter;
}

void TraceView::removeClusterProvider(const QString &name, bool active){
    selectedClusters.remove(name.toInt());
    clustersNotUsedForBrowsing.remove(name);
    clusterProviders.remove(name);
    providerItemColors.remove(name);
    clustersData.remove(name);

    if(raster)
        updateWindow();
    invalidate(REDRAW);
    if(active)
        update();
}


void TraceView::showClusters(const QString &name,QList<int>& clustersToShow){
    ClusterData* clusterData;
    clusterData = clustersData[name];

    QList<int> clusters;
    if(!clustersToShow.isEmpty()){
        QList<int>::iterator shownClustersIterator;
        for(shownClustersIterator = clustersToShow.begin(); shownClustersIterator != clustersToShow.end(); ++shownClustersIterator){
            clusters.append(*shownClustersIterator);
        }
        selectedClusters.insert(name.toInt(),clusters);
        if(clusterData == nullptr){
            clusterData = new ClusterData();
            clustersData.insert(name,clusterData);
            ClustersProvider* provider = clusterProviders[name];
            setCursor(Qt::WaitCursor);
            updateWindow();
            provider->requestData(startTime,endTime,this,startTimeInRecordingUnits);
        }
        //Redraw
        else{
            updateWindow();
            update();
        }
    }
    else{
        selectedClusters.insert(name.toInt(),clusters);
        updateWindow();
        update();
    }
}

void TraceView::updateNoneBrowsingClusterList(const QString &providerName,const QList<int>& clustersToNotBrowse){
    QList<int> clusters;
    QList<int>::const_iterator iterator;
    for(iterator = clustersToNotBrowse.begin(); iterator != clustersToNotBrowse.end(); ++iterator){
        clusters.append(*iterator);
    }
    clustersNotUsedForBrowsing.insert(providerName,clusters);
}

void TraceView::skipStatusChanged(const QList<int>& skipped){
    this->skippedChannels.clear();
    QList<int>::const_iterator iterator;
    for(iterator = skipped.begin(); iterator != skipped.end(); ++iterator){
        this->skippedChannels.append(*iterator);
    }
}

void TraceView::clusterColorUpdate(const QString &/*name*/,int /*clusterId*/,bool active){
    //redraw everything
    if(active){
        invalidate(REDRAW);
        update();
    }
}

void TraceView::updateWaveformInformation(int samplesBefore, int samplesAfter,bool active){
    this->nbSamplesBefore = samplesBefore;
    this->nbSamplesAfter = samplesAfter;

    if(active){
        invalidate(REDRAW);
        update();
    }
}

void TraceView::print(QPainter& printPainter,int width,int /*height*/, bool whiteBackground){
    //Draw the double buffer (pixmap) by copying it into the printer device throught the painter.
    QRect viewportOld = QRect(viewport.left(),viewport.top(),viewport.width(),viewport.height());

    //If the left margin is not visible (the user zoomed without taking it in his selection), the viewport and the printer
    //have the same size.
    QRect r(static_cast<QRect>(window));
    if(r.left() != 0) viewport = QRect(printPainter.viewport().left(),printPainter.viewport().top(),printPainter.viewport().width(),printPainter.viewport().height());
    else viewport = QRect(printPainter.viewport().left() + xMargin,printPainter.viewport().top(),printPainter.viewport().width() - xMargin,printPainter.viewport().height());

    //Enable to draw all the points without down sampling in order to have one line per trace and not a multiple number of small vertical lines
    //This will suppress any zoom.
    printState = true;
    updateWindow();
    r = (static_cast<QRect>(window));

    //Set the window (part of the world I want to show)
    printPainter.setWindow(r.left(),r.top(),r.width()-1,r.height()-1);//hack because Qt QRect is used differently in this function

    //Set the viewport (part of the device I want to write on).
    //By default, the viewport is the same as the device's rectangle (contentsRec), taking a smaller
    //one will ensure that the legends will not ovelap the traces.
    printPainter.setViewport(viewport);

    //Fill the background with the background color and ensure we draw the same portion of the world than on the screen
    QRect back = QRect(r.left(),r.top(),r.width(),r.height());
    float widthRatio = (static_cast<float>(back.width())/static_cast<float>(width));
    if(r.left() == 0) back.setLeft(r.left() - static_cast<long>(xMargin * widthRatio));

    QColor colorLegendTmp = colorLegend;
    QColor background= palette().color(backgroundRole());
    if(whiteBackground){
        colorLegend = Qt::black;
        QPalette palette;
        palette.setColor(backgroundRole(), Qt::white);
        setPalette(palette);
    }

    printPainter.fillRect(back,palette().color(backgroundRole()));
    printPainter.setClipRect(back);

    //Paint all the traces in the shownChannels list (in the double buffer)
    drawTraces(printPainter);

    //reset transformation due to setWindow and setViewport
    printPainter.resetTransform() ;

    //Draw channel ids and amplitude on the left side.
    if(showLabels) drawChannelIdsAndGain(printPainter);

    //Draw the calibration scale
    if(showCalibrationScale) drawCalibrationScale(printPainter);

    printPainter.setClipping(false);

    //Restore the colors.
    if(whiteBackground){
        colorLegend = colorLegendTmp;
        QPalette palette;
        palette.setColor(backgroundRole(), background);
        setPalette(palette);

    }

    //Restore the previous state
    viewport = QRect(viewportOld.left(),viewportOld.top(),viewportOld.width(),viewportOld.height());
    printState = false;
    updateWindow();
}


void TraceView::addEventProvider(EventsProvider* eventsProvider,QString name,ItemColors* eventColors,
                                 bool active,QList<int>& eventsToShow,const QList<int>& eventsToSkip){

    //Set Connections
    connect(eventsProvider, &EventsProvider::dataReady, this,
        static_cast<void(TraceView::*)(Array<dataType>&,Array<int>&,QObject*,QString)>(&TraceView::dataAvailable));
    connect(eventsProvider,&EventsProvider::nextEventDataReady,this,&TraceView::nextEventDataAvailable);
    connect(eventsProvider,&EventsProvider::previousEventDataReady,this,&TraceView::previousEventDataAvailable);

    updateNoneBrowsingEventList(name,eventsToSkip);

    if(eventsToShow.size() != 0){
        QList<int> events;
        QList<int>::iterator shownEventsIterator;
        for(shownEventsIterator = eventsToShow.begin(); shownEventsIterator != eventsToShow.end(); ++shownEventsIterator){
            events.append(*shownEventsIterator);
        }

        selectedEvents.insert(name,events);
        EventData* eventData = new EventData();
        eventsData.insert(name,eventData);

        //if the view is the active one, load the event data for the current start time and time window
        if(active){
            setCursor(Qt::WaitCursor);
            eventsProvider->requestData(startTime,endTime,this);
        }
    }

    eventProviders.insert(name,eventsProvider);
    providerItemColors.insert(name,eventColors);
}

void TraceView::removeEventProvider(const QString& name,bool active){
    selectedEvents.remove(name);
    eventsNotUsedForBrowsing.remove(name);
    eventProviders.remove(name);
    providerItemColors.remove(name);
    eventsData.remove(name);

    invalidate(REDRAW);
    if(active) update();
}

void TraceView::showEvents(QString name,QList<int>& eventsToShow){
    EventData* eventData;
    eventData = eventsData[name];

    QList<int> events;
    if(eventsToShow.size() != 0){
        QList<int>::iterator shownEventsIterator;
        for(shownEventsIterator = eventsToShow.begin(); shownEventsIterator != eventsToShow.end(); ++shownEventsIterator){
            events.append(*shownEventsIterator);
        }
        selectedEvents.insert(name,events);
        if(eventData == nullptr){
            eventData = new EventData();
            eventsData.insert(name,eventData);
            EventsProvider* provider = eventProviders[name];
            setCursor(Qt::WaitCursor);
            provider->requestData(startTime,endTime,this);
        }
        //Redraw
        else{
            invalidate(REDRAW);
            update();
        }
    }
    else{
        selectedEvents.insert(name,events);
        invalidate(REDRAW);
        update();
    }
}

void  TraceView::updateEvents(QString providerName,QList<int>& eventsToShow,bool active){
    EventData* eventData;
    eventData = eventsData[providerName];

    QList<int> events;
    QList<int>::iterator shownEventsIterator;
    for(shownEventsIterator = eventsToShow.begin(); shownEventsIterator != eventsToShow.end(); ++shownEventsIterator){
        events.append(*shownEventsIterator);
    }
    selectedEvents.insert(providerName,events);
    if(eventData == nullptr){
        eventData = new EventData();
        eventsData.insert(providerName,eventData);
    }

    if(!eventProvidersToUpdate.contains(providerName)) eventProvidersToUpdate.append(providerName);
    if(active) update();
}

void TraceView::updateNoneBrowsingEventList(QString providerName,const QList<int>& eventsToNotBrowse){
    QList<int> events;
    QList<int>::const_iterator iterator;
    for(iterator = eventsToNotBrowse.begin(); iterator != eventsToNotBrowse.end(); ++iterator){
        events.append(*iterator);
    }
    eventsNotUsedForBrowsing.insert(providerName,events);
}

void TraceView::eventColorUpdate(QString /*name*/,int /*eventId*/,bool active){
    if(active){
        invalidate(REDRAW);
        update();
    }
}

void TraceView::showNextEvent(){
    if(endTime == recordingLength) return;

    //Only request data from the provider for which events have been selected
    if(!selectedEvents.isEmpty()){

        QStringList toRemove;
        QMap<QString, QList<int> > idsToBrowse;
        QMap<QString, QList<int> >::Iterator providersIterator;
        for(providersIterator = selectedEvents.begin(); providersIterator != selectedEvents.end(); ++providersIterator){
            if(static_cast< QList<int> >(providersIterator.value()).isEmpty()) toRemove.append(providersIterator.key());
            //check if there are events to browse through taking the skip list into account
            else{
                QList<int> selectedIds = selectedEvents[providersIterator.key()];
                QList<int> idsToNotUse = eventsNotUsedForBrowsing[providersIterator.key()];
                QList<int> ids;
                QList<int>::iterator shownEventsIterator;
                for(shownEventsIterator = selectedIds.begin(); shownEventsIterator != selectedIds.end(); ++shownEventsIterator)
                    if(!idsToNotUse.contains(*shownEventsIterator)) ids.append(*shownEventsIterator);
                if(ids.size() != 0){
                    idsToBrowse.insert(providersIterator.key(),ids);
                    static_cast<EventData*>(eventsData[providersIterator.key()])->setStatus(false);
                }
            }
        }

        QStringList::iterator toRemoveIterator;
        for(toRemoveIterator = toRemove.begin(); toRemoveIterator != toRemove.end(); ++toRemoveIterator){
            selectedEvents.remove(*toRemoveIterator);
            eventsData.remove(*toRemoveIterator);
        }

        if(!selectedEvents.isEmpty() && idsToBrowse.count() != 0){
            setCursor(Qt::WaitCursor);
            long frameWidth = endTime - startTime;
            nextEventProvider.first.clear();
            nextEventProvider.second = 0;
            QHashIterator<QString, EventData*> iterator(eventsData);
            while (iterator.hasNext()) {
                iterator.next();
                QList<int> ids = idsToBrowse[iterator.key()];
                if(!static_cast<EventData*>(iterator.value())->status() && ids.size() != 0)
                    static_cast<EventsProvider*>(eventProviders[iterator.key()])->requestNextEventData(startTime,frameWidth,ids,this);
            }
        }
    }
}

void TraceView::showPreviousEvent(){
    if(startTime == 0) return;

    //Only request data from the provider for which events have been selected
    if(!selectedEvents.isEmpty()){

        QStringList toRemove;
        QMap<QString, QList<int> > idsToBrowse;
        QMap<QString, QList<int> >::Iterator providersIterator;
        for(providersIterator = selectedEvents.begin(); providersIterator != selectedEvents.end(); ++providersIterator){
            if(static_cast< QList<int> >(providersIterator.value()).isEmpty()) toRemove.append(providersIterator.key());
            //check if there are events to browse through taking the skip list into account
            else{
                QList<int> selectedIds = selectedEvents[providersIterator.key()];
                QList<int> idsToNotUse = eventsNotUsedForBrowsing[providersIterator.key()];
                QList<int> ids;
                QList<int>::iterator shownEventsIterator;
                for(shownEventsIterator = selectedIds.begin(); shownEventsIterator != selectedIds.end(); ++shownEventsIterator)
                    if(!idsToNotUse.contains(*shownEventsIterator)) ids.append(*shownEventsIterator);
                if(ids.size() != 0){
                    idsToBrowse.insert(providersIterator.key(),ids);
                    static_cast<EventData*>(eventsData[providersIterator.key()])->setStatus(false);
                }
            }
        }

        QStringList::iterator toRemoveIterator;
        for(toRemoveIterator = toRemove.begin(); toRemoveIterator != toRemove.end(); ++toRemoveIterator){
            selectedEvents.remove(*toRemoveIterator);
            eventsData.remove(*toRemoveIterator);
        }

        if(!selectedEvents.isEmpty() && idsToBrowse.count() != 0){
            setCursor(Qt::WaitCursor);
            long frameWidth = endTime - startTime;
            previousEventProvider.first.clear();
            previousEventProvider.second = 0;
            QHashIterator<QString, EventData*> iterator(eventsData);
            while (iterator.hasNext()) {
                iterator.next();
                QList<int> ids = idsToBrowse[iterator.key()];
                if(!static_cast<EventData*>(iterator.value())->status() && ids.size() != 0)
                    static_cast<EventsProvider*>(eventProviders[iterator.key()])->requestPreviousEventData(startTime,frameWidth,ids,this);
            }
        }
    }
}

void TraceView::nextEventDataAvailable(Array<dataType>& times,Array<int>& ids,QObject* initiator,QString providerName,long startingTime){
    //If another widget was the initiator of the request, ignore the data.
    if(initiator != this) return;

    //if no event has been found the return startingTime is the same as the send one (endTime).
    EventData* eventData = eventsData[providerName];
    if(startingTime != startTime && startingTime < recordingLength){
        eventData->setStatus(true);
        eventData->setData(times,ids);
    }
    else eventData->setStatus(true);

    if(nextEventProvider.first == "" || (nextEventProvider.first != "" && startingTime < nextEventProvider.second)){
        nextEventProvider.first = providerName;
        nextEventProvider.second = startingTime;
    }

    bool ready = false;
    QHashIterator<QString, EventData*> iterator(eventsData);
    while (iterator.hasNext()) {
        iterator.next();
        ready = iterator.value()->status();
        if(!ready) break;
    }

    //if the new start time is equals to the current startTime do not do anything
    if(ready && nextEventProvider.second != startTime && nextEventProvider.second < recordingLength){
        long frameWidth = endTime - startTime;
        if((nextEventProvider.second + frameWidth > recordingLength)){
            //new start time =  recordingLength - timeFrameWidth
            //update the traceWidget time widgets and retrieve the data for the new start time for all the providers.
            eventProviderToSkip.clear();
            emit setStartAndDuration(recordingLength - frameWidth,frameWidth);
        }
        else{
            eventProviderToSkip = nextEventProvider.first;
            //update the traceWidget time widgets and retreive the data for the new start time for all the providers except the one containing the data for the new start time.
            emit setStartAndDuration(nextEventProvider.second,frameWidth);
        }
    }
    else if(ready && (nextEventProvider.second == startTime || nextEventProvider.second > recordingLength)){
        updateCursor();
    }
}


void TraceView::previousEventDataAvailable(Array<dataType>& times,Array<int>& ids,QObject* initiator,QString providerName,long startingTime){
    //If another widget was the initiator of the request, ignore the data.
    if(initiator != this) return;

    //if no event has been found the return startingTime is the same as the send one (startTime).
    //If te event file is longer than the data file, the startingTime can be over the recording Length, this
    //case as to be taken into account.
    EventData* eventData = eventsData[providerName];
    if(startingTime != startTime && startingTime < recordingLength){
        eventData->setStatus(true);
        eventData->setData(times,ids);
    }
    else eventData->setStatus(true);

    if(previousEventProvider.first == "" ||
            (previousEventProvider.first != "" && startingTime > previousEventProvider.second && startingTime != startTime) ||
            (previousEventProvider.first != "" && startingTime != startTime && previousEventProvider.second == startTime) ){

        previousEventProvider.first = providerName;
        previousEventProvider.second = startingTime;
    }

    bool ready = false;
    QHashIterator<QString, EventData*> iterator(eventsData);
    while (iterator.hasNext()) {
        iterator.next();
        ready = iterator.value()->status();
        if(!ready) break;
    }

    if(ready && previousEventProvider.second != startTime && previousEventProvider.second < recordingLength){
        long frameWidth = endTime - startTime;
        if(previousEventProvider.second + frameWidth > recordingLength){
            eventProviderToSkip.clear();
            emit setStartAndDuration(recordingLength - frameWidth,frameWidth);
        }
        else{
            eventProviderToSkip = previousEventProvider.first;
            //update the traceWidget time widgets and retreive the data for the new start time for all the providers except the one containing the data for the new start time.
            emit setStartAndDuration(previousEventProvider.second,frameWidth);
        }
    }
    //if the new start time is equals to the current one or superior to the recording length do not do anything
    else if(ready && previousEventProvider.second == startTime){
        updateCursor();

    }
    else if(ready && previousEventProvider.second > recordingLength){
        long frameWidth = endTime - startTime;
        previousEventProvider.first.clear();
        previousEventProvider.second = 0;
        QHashIterator<QString, EventData*> providerIterator(eventsData);
        while (providerIterator.hasNext()) {
            providerIterator.next();
            QList<int> selectedIds = selectedEvents[providerIterator.key()];
            static_cast<EventsProvider*>(eventProviders[providerIterator.key()])->requestPreviousEventData(startTime,frameWidth,selectedIds,this);
        }
    }
}


void TraceView::drawEvent(QString providerName,int selectedEventId,dataType selectedEventIndex,bool highlight){
    QPainter painter;
    painter.begin(&doublebuffer);
    //set the window (part of the world I want to show)
    QRect r(static_cast<QRect>(window));

    painter.setWindow(r.left(),r.top(),r.width()-1,r.height()-1);//hack because Qt QRect is used differently in this function
    painter.setViewport(viewport);
    int top = r.top();
    int bottom = r.bottom();

    Array<dataType>& currentData = static_cast<EventData*>(eventsData[providerName])->getTimes();
    Array<int>& currentIds = static_cast<EventData*>(eventsData[providerName])->getIds();
    int nbEvents = currentData.nbOfColumns();
    for(int i = 1; i <= nbEvents;++i){
        dataType index = currentData(1,i);
        int eventId = currentIds(1,i);
        if(eventId == selectedEventId && index == selectedEventIndex){
            ItemColors* colors = providerItemColors[providerName];
            QColor color = colors->color(eventId);

            if(multiColumns){
                int X = X0;
                //Loop on all the groups (one by column)
                QList<int> groupIds = shownGroupsChannels.keys();
                QList<int>::iterator iterator;
                for(iterator = groupIds.begin(); iterator != groupIds.end(); ++iterator){
                    int abscissa = X + static_cast<int>(0.5 + (static_cast<float>(index) / downSampling));
                    if(highlight){
                        //erase the previous line
                        QPen pen(palette().color(backgroundRole()),1,Qt::DotLine);
                        pen.setCosmetic(true);
                        painter.setPen(pen);
                        painter.drawLine(abscissa,top,abscissa,bottom);

                        //redraw the line
                        pen.setColor(color);
                        pen.setWidth(2);
                        pen.setCosmetic(true);
                        painter.setPen(pen);
                        painter.drawLine(abscissa,top,abscissa,bottom);
                    }
                    else{
                        //erase the previous line
                        QPen pen(palette().color(backgroundRole()),2,Qt::DotLine);
                        pen.setCosmetic(true);
                        painter.setPen(pen);
                        painter.drawLine(abscissa,top,abscissa,bottom);

                        //redraw the line
                        pen.setColor(color);
                        pen.setWidth(1);
                        painter.setPen(pen);
                        painter.drawLine(abscissa,top,abscissa,bottom);
                    }
                    X += Xshift;
                }
            }//multicolumns
            else{//single column
                int abscissa = static_cast<int>(0.5 + (static_cast<float>(index) / downSampling));
                if(highlight){
                    //erase the previous line
                    QPen pen(palette().color(backgroundRole()),1,Qt::DotLine);
                    pen.setCosmetic(true);
                    painter.setPen(pen);
                    painter.drawLine(abscissa,top,abscissa,bottom);

                    //redraw the line
                    pen.setColor(color);
                    pen.setWidth(2);
                    painter.setPen(pen);
                    painter.drawLine(abscissa,top,abscissa,bottom);
                }
                else{
                    //erase the previous line
                    QPen pen(palette().color(backgroundRole()),2,Qt::DotLine);
                    pen.setCosmetic(true);
                    painter.setPen(pen);
                    painter.drawLine(abscissa,top,abscissa,bottom);

                    //redraw the line
                    pen.setColor(color);
                    pen.setWidth(1);
                    painter.setPen(pen);
                    painter.drawLine(abscissa,top,abscissa,bottom);
                }
            }

            break;
        }
    }

    //reset transformation due to setWindow and setViewport
    painter.resetTransform() ;

    //Closes the painter on the double buffer
    painter.end();

    //Draw the double buffer (pixmap) by copying it into the widget device.
    update();
}

void TraceView::channelColorUpdate(int channelId,bool active){
    //Loop on all the shown groups to find if channelId is currently displayed
    QList<int> groupIds = shownGroupsChannels.keys();
    QList<int>::iterator iterator;
    for(iterator = groupIds.begin(); iterator != groupIds.end(); ++iterator){
        QList<int> channelIds = shownGroupsChannels[*iterator];
        if(channelIds.contains(channelId)){
            if(active){
                QList<int> channels;
                channels.append(channelId);
                if(mode == SELECT) drawTraces(channels,true);
                else drawTraces(channels,false);
                break;
            }
            else{
                //Everything has to be redraw at the next show of the display
                invalidate(REDRAW);
            }
        }
    }
}

void TraceView::removeEvent(){
    if(selectedEvent.first != ""){
        Array<dataType>& currentData = static_cast<EventData*>(eventsData[selectedEvent.first])->getTimes();
        Array<int>& currentIds = static_cast<EventData*>(eventsData[selectedEvent.first])->getIds();
        int nbEvents = currentData.nbOfColumns();
        for(int i = 1; i <= nbEvents;++i){
            dataType index = currentData(1,i);
            int eventId = currentIds(1,i);
            if(eventId == selectedEvent.second && index == selectedEventPosition[0]){
                double samplingRate = tracesProvider.getSamplingRate() / 1000.0;//in eventProvider the time is in milliseconds
                double time = (static_cast<double>(index) / samplingRate) + static_cast<double>(startTime);
                eventBeingModified = true;
                //Notify the provider of the deletion
                static_cast<EventsProvider*>(eventProviders[selectedEvent.first])->removeEvent(eventId,time);
                eventBeingModified = false;

                //notify everybody of the deletion
                emit eventRemoved(selectedEvent.first,eventId,time);

                break;
            }
        }
    }

    previousDragAbscissa = 0;
    selectedEvent.first.clear();
    selectedEvent.second = 0;
    startEventDragging = true;
    invalidate(REDRAW);
    //Redraw
    update();
}


void TraceView::showNextCluster(){
    if(endTime == recordingLength) return;

    //Only request data from the provider for which clusters have been selected
    if(!selectedClusters.isEmpty()){
        QList<int> toRemove;
        QMap<int, QList<int> > idsToBrowse;
        QMap<int, QList<int> >::Iterator providersIterator;
        for(providersIterator = selectedClusters.begin(); providersIterator != selectedClusters.end(); ++providersIterator){
            if(static_cast< QList<int> >(providersIterator.value()).isEmpty()) toRemove.append(providersIterator.key());
            //check if there are clusters to browse through taking the skip list
            else{
                QList<int> selectedIds = selectedClusters[providersIterator.key()];
                QList<int> idsToNotUse = clustersNotUsedForBrowsing[QString::fromLatin1("%1").arg(providersIterator.key())];
                QList<int> ids;
                QList<int>::iterator shownClustersIterator;
                for(shownClustersIterator = selectedIds.begin(); shownClustersIterator != selectedIds.end(); ++shownClustersIterator)
                    if(!idsToNotUse.contains(*shownClustersIterator)) ids.append(*shownClustersIterator);
                if(ids.size() != 0){
                    idsToBrowse.insert(providersIterator.key(),ids);
                    static_cast<ClusterData*>(clustersData[QString::fromLatin1("%1").arg(providersIterator.key())])->setStatus(false);
                }
            }
        }

        QList<int>::iterator toRemoveIterator;
        for(toRemoveIterator = toRemove.begin(); toRemoveIterator != toRemove.end(); ++toRemoveIterator){
            selectedClusters.remove(*toRemoveIterator);
            clustersData.remove(QString::fromLatin1("%1").arg(*toRemoveIterator));
        }

        if(!selectedClusters.isEmpty() && idsToBrowse.count() != 0){
            setCursor(Qt::WaitCursor);
            long frameWidth = endTime - startTime;
            nextClusterProvider.first.clear();
            nextClusterProvider.second = 0;
            previousStartTimeInRecordingUnits = startTimeInRecordingUnits;
            QHashIterator<QString, ClusterData*> iterator(clustersData);
            while (iterator.hasNext()) {
                iterator.next();
                QList<int> ids = idsToBrowse[iterator.key().toInt()];
                if(!static_cast<ClusterData*>(iterator.value())->status() && ids.size() != 0)
                    static_cast<ClustersProvider*>(clusterProviders[iterator.key()])->requestNextClusterData(startTime,frameWidth,ids,this,startTimeInRecordingUnits);
            }
        }
    }
}

void TraceView::showPreviousCluster(){
    if(startTime == 0) return;

    //Only request data from the provider for which clusters have been selected
    if(!selectedClusters.isEmpty()){
        QList<int> toRemove;
        QMap<int, QList<int> > idsToBrowse;
        QMap<int, QList<int> >::Iterator providersIterator;
        for(providersIterator = selectedClusters.begin(); providersIterator != selectedClusters.end(); ++providersIterator){
            if(static_cast< QList<int> >(providersIterator.value()).isEmpty()) toRemove.append(providersIterator.key());
            //check if there are clusters to browse through taking the skip list
            else{
                QList<int> selectedIds = selectedClusters[providersIterator.key()];
                QList<int> idsToNotUse = clustersNotUsedForBrowsing[QString::fromLatin1("%1").arg(providersIterator.key())];
                QList<int> ids;
                QList<int>::iterator shownClustersIterator;
                for(shownClustersIterator = selectedIds.begin(); shownClustersIterator != selectedIds.end(); ++shownClustersIterator){
                    if(!idsToNotUse.contains(*shownClustersIterator)) ids.append(*shownClustersIterator);
                }
                if(ids.size() != 0){
                    idsToBrowse.insert(providersIterator.key(),ids);
                    static_cast<ClusterData*>(clustersData[QString::fromLatin1("%1").arg(providersIterator.key())])->setStatus(false);
                }
            }
        }

        QList<int>::iterator toRemoveIterator;
        for(toRemoveIterator = toRemove.begin(); toRemoveIterator != toRemove.end(); ++toRemoveIterator){
            selectedClusters.remove(*toRemoveIterator);
            clustersData.remove(QString::fromLatin1("%1").arg(*toRemoveIterator));
        }

        if(!selectedClusters.isEmpty() && idsToBrowse.count() != 0){
            setCursor(Qt::WaitCursor);
            long frameWidth = endTime - startTime;
            previousClusterProvider.first.clear();
            previousClusterProvider.second = 0;
            previousStartTimeInRecordingUnits = startTimeInRecordingUnits;
            QHashIterator<QString, ClusterData*> iterator(clustersData);
            while (iterator.hasNext()) {
                iterator.next();
                QList<int> ids = idsToBrowse[iterator.key().toInt()];
                if(!static_cast<ClusterData*>(iterator.value())->status() && ids.size() != 0)
                    static_cast<ClustersProvider*>(clusterProviders[iterator.key()])->requestPreviousClusterData(startTime,frameWidth,ids,this,startTimeInRecordingUnits);
            }
        }
    }
}

void TraceView::nextClusterDataAvailable(Array<dataType>& newData,QObject* initiator,QString providerName,long startingTime,long startingTimeInRecordingUnits){
    //If another widget was the initiator of the request, ignore the data.
    if(initiator != this) return;

    //if no cluster has been found the return startingTime is the same as the send one (endTime).
    ClusterData* clusterData = clustersData[providerName];
    if(startingTime != startTime && startingTime < recordingLength){
        clusterData->setStatus(true);
        clusterData->setData(newData);
    }
    else clusterData->setStatus(true);

    if(nextClusterProvider.first == "" || (nextClusterProvider.first != "" && startingTimeInRecordingUnits < startTimeInRecordingUnits)){
        nextClusterProvider.first = providerName;
        nextClusterProvider.second = startingTime;
        startTimeInRecordingUnits = startingTimeInRecordingUnits;
        spikeBrowsing = true;
    }

    bool ready = false;
    QHashIterator<QString, ClusterData*> iterator(clustersData);
    while (iterator.hasNext()) {
        iterator.next();
        ready = iterator.value()->status();
        if(!ready) break;
    }

    //if the new start time is equals to the current startTime (in recording unit) do not do anything
    if(ready && startTimeInRecordingUnits != previousStartTimeInRecordingUnits && nextClusterProvider.second < recordingLength){
        long frameWidth = endTime - startTime;
        if(nextClusterProvider.second + frameWidth > recordingLength){
            //new start time =  recordingLength - timeFrameWidth
            //update the traceWidget time widgets and retrieve the data for the new start time for all the providers.
            clusterProviderToSkip.clear();
            emit setStartAndDuration(recordingLength - frameWidth,frameWidth);
        }
        else{
            clusterProviderToSkip = nextClusterProvider.first;
            //update the traceWidget time widgets and retrieve the data for the new start time for all the providers except the one containing the data for the new start time.
            emit setStartAndDuration(nextClusterProvider.second,frameWidth);
        }
    }
    else if(ready && (startTimeInRecordingUnits == previousStartTimeInRecordingUnits || nextClusterProvider.second > recordingLength)){
        startTimeInRecordingUnits = 0;
        updateCursor();
    }
}

void TraceView::previousClusterDataAvailable(Array<dataType>& newData,QObject* initiator,QString providerName,long startingTime,long startingTimeInRecordingUnits){
    //If another widget was the initiator of the request, ignore the data.
    if(initiator != this) return;

    //if no cluster has been found the return startingTime is the same as the send one (startTime).
    //If the cluster file is longer than the data file, the startingTime can be over the recording Length, this
    //case has to be taken into account.
    ClusterData* clusterData = clustersData[providerName];
    if(startingTime != startTime && startingTime < recordingLength){
        clusterData->setStatus(true);
        clusterData->setData(newData);
    }
    else clusterData->setStatus(true);

    if(previousClusterProvider.first == "" ||
            (previousClusterProvider.first != "" && startingTimeInRecordingUnits > startTimeInRecordingUnits && startingTimeInRecordingUnits != previousStartTimeInRecordingUnits) ||
            (previousClusterProvider.first != "" && startingTimeInRecordingUnits != previousStartTimeInRecordingUnits && startTimeInRecordingUnits == previousStartTimeInRecordingUnits)){

        previousClusterProvider.first = providerName;
        previousClusterProvider.second = startingTime;
        startTimeInRecordingUnits = startingTimeInRecordingUnits;
        spikeBrowsing = true;
    }

    bool ready = false;
    QHashIterator<QString, ClusterData*> iterator(clustersData);
    while (iterator.hasNext()) {
        iterator.next();
        ready = iterator.value()->status();
        if(!ready) break;
    }

    if(ready && startTimeInRecordingUnits != previousStartTimeInRecordingUnits && previousClusterProvider.second < recordingLength){
        long frameWidth = endTime - startTime;
        if(previousClusterProvider.second + frameWidth > recordingLength){
            clusterProviderToSkip.clear();

            emit setStartAndDuration(recordingLength - frameWidth,frameWidth);
        }
        else{
            clusterProviderToSkip = previousClusterProvider.first;
            //update the traceWidget time widgets and retrieve the data for the new start time for all the providers except the one containing the data for the new start time.
            emit setStartAndDuration(previousClusterProvider.second,frameWidth);
        }
    }
    //if the new start time (in recording unit) is equals to the current one do not do anything
    else if(ready && startTimeInRecordingUnits == previousStartTimeInRecordingUnits){
        updateCursor();
    }
    //if the new start time is superior to the recording length, look up in all the files at the last timeFrameWidth of the data file
    else if(ready && previousClusterProvider.second > recordingLength){
        clusterProviderToSkip.clear();
        long frameWidth = endTime - startTime;
        previousClusterProvider.first.clear();
        previousClusterProvider.second = 0;
        QHashIterator<QString, ClusterData*> providerIterator(clustersData);
        while (providerIterator.hasNext()) {
            providerIterator.next();
            QList<int> selectedIds = selectedClusters[providerIterator.key().toInt()];
            static_cast<ClustersProvider*>(clusterProviders[providerIterator.key()])->requestPreviousClusterData(startTime,frameWidth,selectedIds,this,previousStartTimeInRecordingUnits);
        }
    }
}

void TraceView::updateClusters(const QString &name, QList<int>& clustersToShow, ItemColors* clusterColors, bool active){
    providerItemColors.remove(name);
    providerItemColors.insert(name,clusterColors);
    showClusters(name,clustersToShow);
    updateClusterData(active);
}

