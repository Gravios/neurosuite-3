/***************************************************************************
                          traceview.h  -  description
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

#ifndef TRACEVIEW_H
#define TRACEVIEW_H

// include files for QT
#include <QWidget>
#include <QPixmap>
#include <QHash>
#include <QPair>

#include <QList>
#include <QResizeEvent>
#include <QMouseEvent>
#include <QWheelEvent>

//include files for the application
#include "bufferedview.h"
#include "tracesprovider.h"

//Inclused files for KDE
#include <QStatusBar>

//include files for c/c++ libraries
#include <math.h>
#include <vector>
#include <QHash>
#include <QJsonObject>

// forward declaration of the Neuroscope classes
class ChannelColors;
class ItemColors;
#include "clustersprovider.h"
class EventsProvider;
namespace input { class BindingRegistry; }   // registerInput (input-remapping plan)

/**
  *Class which draws the traces, cluster and event representations.
  *@author Lynn Hazan
  */

class TraceView : public BufferedView  {
    Q_OBJECT
public:
    /**Constructor.
  * @param tracesProvider a reference on the provider of the channels data.
  * @param greyScale true if all the channels are display either in a gradation of grey false if they are display in color.
  * @param multiColumns true if the traces are displayed on multiple columns, false otherwise.
  * @param verticalLines true if vertical lines are displayed to show the clusters, false otherwise.
  * @param raster true if a raster is drawn to show the clusters, false otherwise
  * @param waveforms true if waveforms are drawn on top of the traces, false otherwise.
  * @param labelsDisplay true if labels are drawn next to the traces, false otherwise.
  * @param channelsToDisplay a reference on the list of channel to be shown at the opening of the view.
  * @param unitGain initial gain use to draw the traces.
  * @param acquisitionGain acquisition gain.
  * @param start starting time in milliseconds.
  * @param timeFrameWidth time window in milliseconds.
  * @param channelColors a pointer on the list of colors for the channels.
  * @param groupsChannels a pointer on the map given the list of channels for each group.
  * @param channelsGroups a pointer on the map given to which group each channel belongs.
  * @param channelOffsets a reference on the list containing the offset for each channel.
  * @param gains a reference on the list of the exponents used to compute the drawing gain for each channel.
  * @param skippedChannels list of skipped channels.
  * @param parent the parent QWidget.
  * @param name name of the widget (can be used for introspection).
  * @param backgroundColor color used as background.
  * @param statusBar a reference to the application status bar.
  * @param minSize minumum size of the view.
  * @param maxSize maximum size of the view.
  * @param windowTopLeft the top-left corner of the window (QRect corresponding
  * to the part of the drawing which will actually be drawn onto the widget).
  * @param windowBottomRight bottom-right corner of the window (QRect corresponding
  * to the part of the drawing which will actually be drawn onto the widget).
  * @param border size of the border between the frame and the contents.
  */
    TraceView(TracesProvider& tracesProvider, bool greyScale, bool multiColumns, bool verticalLines,
              bool raster, bool waveforms, bool labelsDisplay, QList<int>& channelsToDisplay, int unitGain, int acquisitionGain, long start, long timeFrameWidth,
              ChannelColors* channelColors, QMap<int, QList<int> >* groupsChannels, QMap<int,int>* channelsGroups,
              QList<int>& channelOffsets, QList<int>& gains, const QList<int>& skippedChannels, QWidget* parent=nullptr, const char* name=nullptr, const QColor &backgroundColor = Qt::black, QStatusBar* statusBar = nullptr,
              int minSize = 500, int maxSize = 4000, int windowTopLeft = -500, int windowBottomRight = 1001, int border = 0);



    ~TraceView();

    /**Enum to be use as a Mode.
  * <ul>
  * <li>SELECT Enumeration indicating that the user is in a mode enabling him to select traces.</li>
  * </ul>
  * SELECT_TIME is retired (Overview redesign step 6b) — nothing selects it as a tool and it
  * has no behaviour left; the value is kept so this enum stays aligned with the ViewWidget
  * tool-mode values (the app broadcasts one Mode int to both the cluster and trace frames).
  */
    enum {SELECT = ZOOM+1,MEASURE = ZOOM+2,SELECT_TIME = ZOOM+3,SELECT_EVENT = ZOOM+4,ADD_EVENT = ZOOM+5,DRAW_LINE = ZOOM+6};


    /**
  * Sets the mode of presentation to single or multiple columns.
  * @param multiple true if the traces are presented on multiple columns, false if they are presented on a single column.
  */
    void setMultiColumns(bool multiple);

    /**Displays or hides vertical lines to show the clusters.
  * @param lines true if the vertical lines are drawn for each cluster, false otherwise.
  */
    void setClusterVerticalLines(bool lines);

    /**Displays or hides a raster to show the clusters.
  * @param raster true if a raster is drawn, false otherwise.
  */
    void setClusterRaster(bool raster);

    /**Displays or hides the cluster waveforms on top of the traces.
  * @param waveforms true if the waveforms are drawn, false otherwise.
  */
    void setClusterWaveforms(bool waveforms);


    /**All the channels of the display are now display either in a gradation of grey or in color.
   * @param grey true if the channels have to be displayed in grey false otherwise.
   */
    void setGreyScale(bool grey);

    /**Updates the traces to show between @p start and @p start + @p timeFrameWidth.
   * @param start starting time in milliseconds.
   * @param timeFrameWidth time window in milliseconds.
   */
    void displayTimeFrame(long start,long timeFrameWidth);

    /** The viewport x (at half the height) whose click names the recording-unit sample
     *  @p recordingSample, or -1 when the window does not show it (the self-test's real clicks). */
    int viewportXOfSample(long recordingSample);

    /** The self-test's look at a drawn spike: at viewport column @p x, how many pixels have the
     *  detected spikes' grey for channel @p channelId's trace colour, how many the trace's own colour
     *  (as drawn, grey-scaled), and the detected spikes in the window. */
    QJsonObject detectedSpikeProbe(int x, int channelId);
    /** View > Traces > Show Collision Fits: one setting for every trace view; a view shows it at
     *  its next collisionFitsChanged() or redraw of a new window. */
    static void setShowCollisionFits(bool show) { showCollisionFits = show; }
    static bool collisionFitsShown() { return showCollisionFits; }
    /** Takes the partners (and their fits) anew and draws again: after the setting changed, or
     *  the collision rows were fitted again. */
    void collisionFitsChanged();
    /** Self-test probe: after @p zoomSteps wheel-zoom steps at the view's centre (in for a
     *  positive count, out for a negative one), the part of the world shown and the whole
     *  ("shown", "whole": left, top, right, bottom) and whether they differ ("zoomed"). */
    QJsonObject zoomProbe(int zoomSteps = 0);
    /** For the self-test: how many spikes of the shown clusters the view holds for its window
     *  (the ones it draws in a cluster's colour). */
    long clusterSpikesHeld() const {
        long n = 0;
        for (auto it = clustersData.constBegin(); it != clustersData.constEnd(); ++it)
            if (it.value() && it.value()->status()) n += static_cast<long>(it.value()->getData().nbOfColumns());
        return n;
    }
    /** Self-test probe: the partners in the window ("partners", "fits" of them with a fit to
     *  draw), and for the partner whose span holds @p recordingSample on @p channelId: its
     *  cluster, its offset from its row, the colour it is drawn in, the pixels of that colour and
     *  of the fit's colour ("foreground") within 3 columns of @p x. */
    QJsonObject collisionPartnerProbe(long recordingSample, int x, int channelId);

    /**
  * Updates the list of channels shown with @p channelsToShow.
  * @param channelsToShow new list of channels to be shown.
  */
    void showChannels(const QList<int>& channelsToShow);

    /**Increases of the amplitude of all the channels.
  */
    void increaseAllAmplitude();

    /**Decreases of the amplitude of all the channels.
  */
    void decreaseAllAmplitude();

    /**Fits the amplitude of all channels to the loaded data (one-shot, run on the first data
  * arrival).  Picks a single global gain so the largest excursion of any shown channel fills
  * about half its lane; see the .cpp for the rationale.
  */
    void autoScaleAmplitude();

    /**Increases of the amplitude of the selected channels.
  * @param channelIds ids of the channels for which the amplitude has to be increased.
  */
    void increaseSelectedChannelsAmplitude(const QList<int>& channelIds);

    /**Decreases of the amplitude of the selected channels.
  * @param channelIds ids of the channels for which the amplitude has to be decreased.
  */
    void decreaseSelectedChannelsAmplitude(const QList<int>& channelIds);

    /**Sets the unit gain and the acquisition system gain.
  * @param gain initial gain use to draw the traces in the TraceView.
  * @param acquisitionGain acquisition gain.
  */
    void setGains(int gain,int acquisitionGain);

    /**Changes the color of a channel.
  * @param channelId id of the channel to redraw.
  * @param active true if the view is the active one, false otherwise.
  */
    void channelColorUpdate(int channelId,bool active);

    /**Changes the color of a group of channels.
  * @param groupId id of the group for which the color have been changed.
  * @param active true if the view is the active one, false otherwise.
  */
    void groupColorUpdate(int /*groupId*/,bool active){
        //Everything has to be redraw
        drawContentsMode = REDRAW ;
        if(active) update();
    }

    /**Update the information presented in the view.*/
    void updateDrawing() override {
        if(retrieveClusterData)  {
            updateClusterData(true);
        } else{
            //Everything has to be redraw
            drawContentsMode = REDRAW ;
            update();
        }
    }

    /**Updates of the display due to a change in the display groups if @p active is true,
  * otherwise simply updates the internal variables.
  * @param active true if the view is the active one, false otherwise.
  */
    void groupsModified(bool active);

    /**Change the current mode, call by a selection of a tool.
  * @param selectedMode new mode of drawing.
  * @param active true if the view is the active one, false otherwise.
  */
    void setMode(BaseFrame::Mode selectedMode,bool active){
        Mode previousMode = mode;
        mode = selectedMode;
        if(selectedMode == SELECT){
            setCursor(selectCursor);
            drawRubberBand(false);
        }
        else if(selectedMode == SELECT_EVENT){
            setCursor(selectEventCursor);
            drawRubberBand(false);
        }
        else if(selectedMode == ADD_EVENT){
            setCursor(addEventCursor);
            drawRubberBand(false);
        }
        else if(selectedMode == NONE){
            setCursor(Qt::ArrowCursor);
            drawRubberBand(false);
        }
        else if(selectedMode == MEASURE){
            drawRubberBand(true);
            setCursor(measureCursor);
        }
        else if(selectedMode == SELECT_TIME){
            // SELECT_TIME retired (step 6b): no rubber band, normal cursor.  The value is
            // kept only so the trace mode enum stays aligned with the ViewWidget tool values.
            drawRubberBand(false);
            setCursor(Qt::ArrowCursor);
        }
        else if(selectedMode == DRAW_LINE){
            setCursor(drawLineCursor);
            drawRubberBand(false);
        }
        else if(previousMode == SELECT){
            selectedChannels.clear();
            drawContentsMode = REDRAW;
            if(active)
                update();
        }
        else if(previousMode == SELECT_EVENT){
            selectedEvent.first.clear();
            selectedEvent.second = 0;
            drawContentsMode = REDRAW;
            if(active)
                update();
        }
        if(previousMode == ADD_EVENT){
            newEventPosition = -1;
        }
        if(previousMode == DRAW_LINE){
            linePositions.clear();
        }
    }

    /**Selects the channels .
  *@param selectedIds ids of the selected channels.
  */
    void selectChannels(const QList<int>& selectedIds);

    /**Resets the offset of the selected channels to the default values.
  * @param selectedChannelDefaultOffsets map given the default offsets for the selected channels.
  */
    void resetOffsets(const QMap<int,int>& selectedChannelDefaultOffsets);

    /**Resets the gain of the selected channels.
  *@param selectedChannels ids of the selected channels.
  */
    void resetGains(const QList<int>& selectedChannels);

    /**Resets the state of the view.*/
    void reset();

    /**Shows or hide the labels next to the channels displaying the channel id and the gain.
  * @param show true if the labels have to be shown, false otherwise.
  */
    void showHideLabels(bool show);

    /**Shows or hide the calibration scale.
  * @param show true if the scale has to be shown, false otherwise.
  * @param active true if the view is the active one, false otherwise.
  */
    void showCalibration(bool show,bool active){
        drawContentsMode = REDRAW;
        showCalibrationScale = show;
        if(active) update();
    }

    /**Adds a new provider of cluster data.
  * @param clustersProvider provider of cluster data.
  * @param name name use to identified the cluster provider.
  * @param clusterColors list of colors for the clusters.
  * @param active true if the view is the active one, false otherwise.
  * @param clustersToShow list of clusters to be shown.
  * @param displayGroupsClusterFile map between the anatomatical groups and the cluster files.
  * @param channelsSpikeGroups map between the channel ids and the spike group ids.
  * @param nbSamplesBefore number of samples contained in the waveform of a spike before the sample of the peak.
  * @param nbSamplesAfter number of samples contained in the waveform of a spike after the sample of the peak.
  * @param clustersToSkip list of clusters to not use while browsing.
  */
    void addClusterProvider(ClustersProvider* clustersProvider,QString name,ItemColors* clusterColors,
                            bool active,QList<int>& clustersToShow,QMap<int, QList<int> >* displayGroupsClusterFile,
                            QMap<int,int>* channelsSpikeGroups,int nbSamplesBefore,int nbSamplesAfter,const QList<int>& clustersToSkip);

    /**Removes a provider of cluster data.
  * @param name name use to identified the cluster provider.
  * @param active true if the view is the active one, false otherwise.
  */
    void removeClusterProvider(const QString& name,bool active);

    /**
  * Updates the list of clusters shown with @p clustersToShow for the cluster provider identified
  * by @p name.
  * @param name name use to identified the cluster provider containing the clusters to show.
  * @param clustersToShow new list of clusters to be shown.
  */
    void showClusters(const QString &name, QList<int>& clustersToShow);

    /**Changes the color of a cluster.
  * @param name name use to identified the cluster provider containing the updated cluster.
  * @param clusterId id of the cluster to redraw.
  * @param active true if the view is the active one, false otherwise.
  */
    void clusterColorUpdate(const QString &name, int clusterId, bool active);


    /**Adds a new provider of event data.
  * @param eventsProvider provider of event data.
  * @param name name use to identified the event provider.
  * @param eventColors list of colors for the events.
  * @param active true if the view is the active one, false otherwise.
  * @param eventsToShow list of events to be shown.
  * @param eventsToSkip list of events to not use while browsing.
  */
    void addEventProvider(EventsProvider* eventsProvider,QString name,ItemColors* eventColors,
                          bool active,QList<int>& eventsToShow,const QList<int>& eventsToSkip);

    /**Removes a provider of event data.
  * @param name name use to identified the event provider.
  * @param active true if the view is the active one, false otherwise.
  */
    void removeEventProvider(const QString &name, bool active);

    /**
  * Updates the list of events shown with @p eventsToShow for the event provider identified
  * by @p name.
  * @param name name use to identified the event provider containing the events to show.
  * @param eventsToShow new list of events to be shown.
  */
    void showEvents(QString name,QList<int>& eventsToShow);

    /**Changes the color of a event.
  * @param name name use to identified the event provider containing the updated event.
  * @param eventId id of the event to redraw.
  * @param active true if the view is the active one, false otherwise.
  */
    void eventColorUpdate(QString name,int eventId,bool active);

    /**Prints the currently display information on a printer via the painter @p printPainter.
  * Does not print zoomed display.
  * @param printPainter painter on a printer.
  * @param metrics object providing informatin about the printer.
  * @param whiteBackground true if the printed background has to be white, false otherwise.
  */
    void print(QPainter& printPainter,int width,int height, bool whiteBackground);

    /**Retrieves the next event.*/
    void showNextEvent();

    /**Retrieves the previous event.*/
    void showPreviousEvent();

    /**Updates the event data provided by @p providerName due to a modification of an event.
  * @param providerName name use to identified the event provider containing the modified event.
  * @param active true if the view is the active one, false otherwise.
  */
    void updateEvents(const QString& providerName,bool active){
        if(!eventProvidersToUpdate.contains(providerName)) eventProvidersToUpdate.append(providerName);
        if(active) update();
    }

    /**Updates the event data provided by @p providerName due to the addition of an event.
  * @param providerName name use to identified the event provider containing the modified event.
  * @param eventsToShow new list of events to be shown.
  * @param active true if the view is the active one, false otherwise.
  */
    void updateEvents(QString providerName,QList<int>& eventsToShow,bool active);

    /**Deletes the selected event.
  */
    void removeEvent();

    /**Retrieves the next cluster.*/
    void showNextCluster();

    /**Retrieves the previous cluster.*/
    void showPreviousCluster();

    /**Updates the list of events to not use while browsing.
  * @param providerName name use to identified the event provider containing the modified event.
  * @param eventsToNotBrowse new list of events to not use while browsing.
  */
    void updateNoneBrowsingEventList(QString providerName,const QList<int>& eventsToNotBrowse);

    /**Updates the list of clusters to not use while browsing.
  * @param providerName name use to identified the event provider containing the modified event.
  * @param clustersToNotBrowse new list of clusters to not use while browsing.
  */
    void updateNoneBrowsingClusterList(const QString &providerName, const QList<int>& clustersToNotBrowse);

    /** Updates the description of a spike waveform.
  * @param nbSamplesBefore number of samples contained in the waveform of a spike before the sample of the peak.
  * @param nbSamplesAfter number of samples contained in the waveform of a spike after the sample of the peak.
  * @param active true if the view is the active one, false otherwise.
  */
    void updateWaveformInformation(int nbSamplesBefore,int nbSamplesAfter,bool active);

    /**
  * Updates the length of the document due to a modification of the sampling rate.
  * @param length the newly computed length of the document.
  */
    void samplingRateModified(long long length){
        recordingLength = length;
        double samplingRate = tracesProvider.getSamplingRate();
        timeStepUnit = timeStep = 1000/samplingRate;
    }

    /**Updates the cluster information presented on the display.
  * @param active true if the view is the active one, false otherwise.
  */
    void updateClusterData(bool active);

    /**Updates the display due to modification of clusters provided by the cluster provider identified
  * by @p name.
  * @param name name use to identified the cluster provider containing the clusters to show.
  * @param clustersToShow new list of clusters to be shown.
  * @param clusterColors list of colors for the clusters.
  * @param active true if the view is the active one, false otherwise.
  */
    void updateClusters(const QString& name,QList<int>& clustersToShow,ItemColors* clusterColors,bool active);

    // ── Input-binding seam (input-remapping plan) ────────────────────────────
    /** Register TraceView's primary mouse press into the one app-wide registry (called once
     *  from KlustersApp::registerInputBindings).  The press *trigger* (Left, any modifiers)
     *  is bound here; the whole mode-switched body (channel select/measure/time/event/line,
     *  with its drag continuations in move/release) stays in the view — the plan's "seam". */
    static void registerInput(input::BindingRegistry& reg);

public Q_SLOTS:
    /**Displays the data that has been retrieved.
  * @param data array of data (number of channels X number of samples).
  * @param initiator instance requesting the data.
  */
    void dataAvailable(Array<dataType>& data,QObject* initiator);

    /**Displays the cluster information that has been retrieved.
  * @param data 2 line array containing the sample index of the peak index of each spike existing in the requested time frame with the
  * corresponding cluster id. The first line contains the sample index and the second line the cluster id.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  */
    void dataAvailable(Array<dataType>& data,QObject* initiator,QString providerName);

    /**Displays the event information that has been retrieved.
  * @param times 1 line array containing the time (in recording samples) of each event existing in the requested time frame.
  * @param ids 1 line array containing the identifiers of each event existing in the requested time frame.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  */
    void dataAvailable(Array<dataType>& times,Array<int>& ids,QObject* initiator,QString providerName);

    /**Compute the cluster information that has been retrieved regarding the next cluster to display.
  * @param data 2 line array containing the sample index of the peak index of each spike existing in the requested time frame with the
  * corresponding cluster id. The first line contains the sample index and the second line the cluster id.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  * @param startingTime time from which the data have been retreived in milisesonds.
  * @param startingTimeInRecordingUnits time from which the data have been retrieved in recording units.
  */
    void nextClusterDataAvailable(Array<dataType>& data,QObject* initiator,QString providerName,long startingTime,long startingTimeInRecordingUnits);

    /**Compute the cluster information that has been retrieved regarding the previous cluster to display.
  * @param data 2 line array containing the sample index of the peak index of each spike existing in the requested time frame with the
  * corresponding cluster id. The first line contains the sample index and the second line the cluster id.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  * @param startingTime time from which the data have been retreived in milisesonds.
  * @param startingTimeInRecordingUnits time from which the data have been retrieved in recording units.
  */
    void previousClusterDataAvailable(Array<dataType>& data,QObject* initiator,QString providerName,long startingTime,long startingTimeInRecordingUnits);

    /**Compute the event information that has been retrieved regarding the next event to display.
  * @param times 1 line array containing the time (in recording samples) of each event existing in the requested time frame.
  * @param ids 1 line array containing the identifiers of each event existing in the requested time frame.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  * @param startingTime time from which the data have been retreived.
  */
    void nextEventDataAvailable(Array<dataType>& times,Array<int>& ids,QObject* initiator,QString providerName,long startingTime);

    /**Compute the event information that has been retrieved regarding the previous event to display.
  * @param times 1 line array containing the time (in recording samples) of each event existing in the requested time frame.
  * @param ids 1 line array containing the identifiers of each event existing in the requested time frame.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  * @param startingTime time from which the data have been retreived.
  */
    void previousEventDataAvailable(Array<dataType>& times,Array<int>& ids,QObject* initiator,QString providerName,long startingTime);

    /**Stores the properties for the next event to be added.
  * @param providerName name use to identified the event provider which will contain the added event.
  * @param eventDescription description of the next event to be created.
  */
    void eventToAddProperties(const QString& providerName,const QString& eventDescription){
        //If an event is being modified, this function can be called with eventDescription set to empty,
        //this should not be taken into account.
        if(!eventBeingModified){
            eventDescriptionToCreate = eventDescription;
            eventProvider = providerName;
        }
    };

    /**Updates the list of skipped channels.
  * @param skippedChannels list of skipped channels
  **/
    void skipStatusChanged(const QList<int>& skippedChannels);

Q_SIGNALS:
    void channelsSelected(const QList<int>& selectedIds);
    /** A normal-cursor click landed in the trace at @p recordingSample (the ABSOLUTE
     *  recording-unit sample under the cursor).  KlustersView searches the full spike set
     *  (the feature table's time dimension) across ALL clusters for the spike closest in
     *  time and selects its cluster — @p extend false → highlight (select only that
     *  cluster), true → mark (extend) — via doc.selectFromMatrix / addFromMatrix, the same
     *  primitives the matrix views use.  The trace view is decoupled from the clustering
     *  document, so it only reports the sample; the search lives where data() does.
     *  (Overview redesign step 6.) */
    void selectClusterFromTrace(long recordingSample, bool extend);
    /** Template Pursuit (trace.templatePursuit, Shift+right-click): the recording-unit sample
     *  clicked, whose spike is to be the template (KlustersApp::templatePursuitAt). */
    void templatePursuitAt(long recordingSample);
    void setStartAndDuration(long time,long duration);
    void eventModified(QString providerName,int selectedEventId,double time,double newTime);
    void eventRemoved(QString providerName,int selectedEventId,double time);
    void eventAdded(QString providerName,QString addedEventDescription,double time);

protected:
    /**
  * Draws the contents of the frame
  * @param painter painter used to draw the contents
  */
    void paintEvent ( QPaintEvent*ainter) override;

    /**The view responds to a mouse move event.
  * The time is display in the status bar.
  * @param event mouse move event.
  */
    void mouseMoveEvent(QMouseEvent* event) override;

    /**The view responds to a resize event.
  * The window is recomputed.
  * @param event resize event.
  */
    void resizeEvent(QResizeEvent* /*event*/) override {
        drawContentsMode = REDRAW;
        resized = true;
    }

    /**The view responds to a mouse click.
  * @param event mouse release event.
  */
    void mousePressEvent(QMouseEvent* event) override;
    /** TraceView owns its primary Left press — its whole press surface resolves through the
     *  registry as per-mode commands (tracePickSpike / traceAddEventPress / traceDrawLinePress /
     *  traceSelectEventPress / traceMeasurePress / traceChannelSelectPress), so the shared
     *  rubber-band ZOOM scope (`view.frame`) stays out; the MEASURE command still delegates to
     *  the base press to arm the measure rubber band, exactly as the old handler did.
     *  (Input-remapping plan P0d-z; per-mode decomposition.) */
    bool managesOwnPrimaryPress() const override { return true; }
    /** The normal-cursor spike pick (mode == NONE), split out of the old press body as the
     *  trace.pickSpike Action command: resolve the click geometry and, when the click is in the
     *  trace area (not the id/gain legend margin), select the nearest spike's cluster (Shift
     *  marks/extends) via normalCursorSpikePick.  The nearest-spike search + selection run in
     *  KlustersView. */
    void tracePickSpike(QMouseEvent* event);
    /** trace.templatePursuit: the click's recording-unit sample, emitted as templatePursuitAt. */
    void traceTemplatePursuit(QMouseEvent* event);
    /** The ADD_EVENT press (trace.addEvent command): record the clicked sample as the new
     *  event position (committed on release); an out-of-trace-area click sets startingIndex
     *  instead, as the old channel-else fallthrough did. */
    void traceAddEventPress(QMouseEvent* event);
    /** The DRAW_LINE press (trace.drawLine command): place the measurement line at the clicked
     *  sample (one position per shown column in multi-column layout) and draw it; an
     *  out-of-trace-area click sets startingIndex, as the old channel-else fallthrough did. */
    void traceDrawLinePress(QMouseEvent* event);
    /** The SELECT_EVENT press (trace.selectEvent command): select the shown event nearest the
     *  clicked sample and arm its drag, redrawing the previously- and newly-selected events; an
     *  out-of-trace-area click sets startingIndex, as the old channel-else fallthrough did. */
    void traceSelectEventPress(QMouseEvent* event);
    /** The MEASURE press (trace.measure command): delegate to the base press to arm the measure
     *  rubber band (guarded against re-entrant resolution), then record the measured channel +
     *  start abscissa.  The drag/commit stay in move/release. */
    void traceMeasurePress(QMouseEvent* event);
    /** The SELECT press (trace.channelSelect command): pick the nearest channel and apply the
     *  selection (plain = replace, Ctrl = toggle, Shift = range), redrawing the changed traces. */
    void traceChannelSelectPress(QMouseEvent* event);
    /** Begin a Ctrl-drag pan at viewport point @p pos (arm the ctrlPan* state, set the
     *  closed-hand cursor).  The drag body is in mouseMoveEvent and the disarm in
     *  mouseReleaseEvent — the plan's seam.  Invoked by the trace.pan Gesture command. */
    void beginCtrlPan(const QPoint& pos);
    /** One Ctrl+wheel zoom step toward the cursor at viewport point @p viewportPos:
     *  @p zoomIn true zooms in by ctrlWheelZoomStep, false zooms out by its inverse.
     *  Invoked by the trace.wheelZoomIn / trace.wheelZoomOut Action commands. */
    void wheelZoomAtCursor(bool zoomIn, const QPoint& viewportPos);
    /** True when a Ctrl+Left press should begin a pan: not re-entering the press body and
     *  not in channel SELECT mode (where Ctrl+Left toggles a channel in/out of the selection).
     *  Gates the trace.pan command so a Ctrl+click in SELECT still falls through to trace.press. */
    bool ctrlPanArmable() const { return !inTracePress_ && mode != SELECT; }

    /** Normal-cursor spike pick body (Overview redesign step 6): translate the click at
     *  @p sampleIndex (a full-resolution offset into the current window) into an ABSOLUTE
     *  recording-unit sample and emit selectClusterFromTrace.  The nearest-spike-in-time
     *  search across ALL clusters, the cluster selection and the status-bar diagnostic are
     *  done in KlustersView, which — unlike the trace view — has the clustering document.
     *  @p extend false = highlight / replace, true = mark / extend. */
    void normalCursorSpikePick(int sampleIndex, bool extend);
    /** The ABSOLUTE recording-unit sample of @p sampleIndex, a full-resolution offset into the
     *  window (what a click's geometry gives). */
    long recordingSampleOf(int sampleIndex) const;

    /**The view responds to a mouse release.
  * @param event mouse event.
  */
    void mouseReleaseEvent(QMouseEvent* event) override;

    /**The view responds to a double click.
  * @param event mouse event.
  */
    void mouseDoubleClickEvent(QMouseEvent* event) override;

    /**The view responds to a wheel event: Ctrl+wheel zooms toward the cursor (the registry
  * trace.wheelZoom* commands); a plain wheel defers to the base (unchanged scroll /
  * propagation).  The trace had no wheel handler before, so this is purely additive.
  * @param event wheel event.
  */
    void wheelEvent(QWheelEvent* event) override;

private:
    void updateCursor();
    /**Margin-correct viewport->world for the Ctrl navigation gestures: when the view is
     * unzoomed the left id/gain margin (xMargin) sits in the viewport but outside the world,
     * so the abscissa is shifted by it — the same adjustment mouseMoveEvent applies before
     * reading world coordinates.*/
    QPoint navWorldAt(const QPoint& viewportPos);

    /** Where a trace Left-press landed, resolved once by resolveClickGeometry() and shared by
     * every press-mode body.  Single-column presses leave the multi-column-only fields at their
     * defaults (groupIndex 0, labelSelected false). */
    struct TraceClickGeometry {
        QPoint current;               ///< click point in world coordinates
        int    x = 0;                 ///< abscissa relative to borderX
        int    groupIndex = 0;        ///< multi-column: the clicked column (0 in single-column)
        int    sampleIndex = 1;       ///< nearest sample along the trace
        bool   labelSelected = false; ///< multi-column: the click fell on the id/gain legend
    };
    /** The shared coordinate preamble of beginTracePress: map the viewport press position
     * @p viewportPos to the world point + column/sample it selects, for whichever layout
     * (multi- or single-column) is active.  The per-mode bodies read the returned geometry. */
    TraceClickGeometry resolveClickGeometry(const QPoint& viewportPos);
    /** The nearest-drawn-channel hit-test shared by the SELECT and MEASURE presses: the id of the
     * non-skipped channel whose trace at g.sampleIndex is closest to the click ordinate. */
    int nearestChannelAt(const TraceClickGeometry& g);
    /**Re-entrancy guard for the MEASURE press (traceMeasurePress): true while it runs, so its own
     * BaseFrame::mousePressEvent (the base-zoom / measure-rubber-band delegation, which
     * re-dispatches) does not re-resolve the trace.measure command.  trace.measure.enabled is
     * !inTracePress_, and trace.pan's ctrlPanArmable() also reads it.*/
    bool inTracePress_ = false;

    // ── Ctrl-drag pan / Ctrl+wheel zoom state (trace.pan / trace.wheelZoom*) ──────────
    /**Ctrl+Left seen; awaiting the drag threshold.*/
    bool   ctrlPanArmed = false;
    /**Threshold crossed -> actively panning.*/
    bool   ctrlPanning = false;
    /**Viewport pixel where the Ctrl-drag began.*/
    QPoint ctrlPanAnchorPx;
    /**World point under the cursor at press, kept fixed so the grab point tracks the cursor.*/
    long   ctrlPanPressWorldX = 0;
    long   ctrlPanPressWorldY = 0;
    /**Pixels of movement before a Ctrl+Left press becomes a pan.*/
    static constexpr int   ctrlPanDragThreshold = 3;
    /**Zoom factor applied per Ctrl+wheel notch.*/
    static constexpr float ctrlWheelZoomStep = 1.25f;

    /**True if the the colors are in grey-scale*/
    bool greyScaleMode;

    /**Pointer to the status bar of the application.*/
    QStatusBar* statusBar;

    /**Provider of the channels data.*/
    TracesProvider& tracesProvider;

    /**True if the traces are displayed on multiple columns, false otherwise.*/
    bool multiColumns;

    /**True if vertical lines are displayed to show the clusters, false otherwise.*/
    bool verticalLines;

    /**True if a raster is drawn to show the clusters, false otherwise.*/
    bool raster;

    /**True if waveforms are drawn on top of the traces, false otherwise.*/
    bool waveforms;

    /**List of the presented channels.*/
    QList<int> shownChannels;

    /**True if the data information needed to draw the traces are available.*/
    bool dataReady;

    /**Array containing the traces data.*/
    Array<dataType> data;

    /**List containing the offset for each channel.*/
    QList<int>& channelOffsets;

    /**List of the factors use to calculate the ordinate value to been drawn.
  * The factor equals 0.75 raised to the power of the gain (Yworld = alpha.factor.Ydata).
  */
    QList<float> channelFactors;

    /**List of the exponents used to compute the drawing gain for each channel.
  * The actual gain is 0.75 raised to the power of gain.
  */
    QList<int>& gains;

    /**Size in pixels corresponding to the vertical space allocated to a trace.*/
    int traceVspace;

    /**Number of channels used to record the data.*/
    int nbChannels;

    /**This variable keeps track of the current start time of the time window.*/
    long startTime;

    /**This variable keeps track of the current end time of the time window.*/
    long endTime;

    /**Pointer on the ChannelColors storing the color information for the channels.*/
    ChannelColors* channelColors;

    /**Map the correspondence between the channel group ids and the channel ids.
  *Pointer to the variable belonging to NeuroscopeDoc.
  */
    QMap<int, QList<int> >* groupsChannels;

    /**Stores to which group each channel belongs. Pointer to the variable belonging to
  NeuroscopeDoc.*/
    QMap<int,int>* channelsGroups;

    /**Map the correspondence between the channel group ids and the channel ids for the displayed channels.
  */
    QMap<int, QList<int> > shownGroupsChannels;

    /**Minimal abscissa in window coordinate*/
    long abscissaMin;

    /**Maximal abscissa in window coordinate*/
    long abscissaMax;

    /**Minimal ordinate in window coordinate*/
    long ordinateMin;

    /**Maximal ordinate in window coordinate*/
    long ordinateMax;

    /**The border on the left and right sides.*/
    int borderX;

    /**The border at the top and bottom.*/
    int borderY;

    /**The delta between the starting ordinates of two channels.*/
    int Yshift;

    /**The delta between the starting abcisses of two channels.*/
    int Xshift;

    /**Abscissa step between two points of a given trace.*/
    int Xstep;

    /**Abscissa space between two groups (when groups are display on several columns).*/
    int XGroupSpace;

    /**Ordinate space between two channels.*/
    int Yspace;

    /**Ordinate space between two groups (when groups are display on a single columns).*/
    int YGroupSpace;

    /**Ordinate space between the traces and the raster.*/
    int YTracesRasterSeparator;

    /**Ordinate space between two cluster trains.*/
    int YRasterSpace;

    /**The abscissa of the system coordinate center for the channel
  * which is presented at the top of the view.*/
    long X0;

    /**The ordinate of the system coordinate center for the channel
  * which is presented at the top of the view.*/
    long Y0;

    /**The ordinate for the first cluster raster.*/
    long Y0Raster;

    /**
  * Buffer to enable smooth updating, obtain flicker-free drawing.
  * Prevent from unnecessary redrawing.  (Moved to BufferedView.)
  */

    /**Time in milisseconds corresponding to a step between two points of a given trace.*/
    float timeStep;

    /**Time in milisseconds corresponding to a step between two samples.*/
    float timeStepUnit;

    /**Acquisition system gain in recording unit by milivolts.*/
    int acquisitionGain;

    /**Unit gain in recording unit by centimeters.*/
    int unitGain;

    /**Factor, in pixels by recording units, to convert the data in recording units to data
  * in pixels of the world (Yworld = alpha.factor.Ydata).
  * This factor is computed using the amplitude maximal of theta and the acquisition system gain.
  */
    float alpha;

    /**True once the one-shot amplitude auto-scale (autoScaleAmplitude) has run, so paging/panning
  * — which re-enters dataAvailable — does not keep overriding the user's manual amplitude.*/
    bool amplitudeAutoScaled_ = false;

    /**List of the gains display next to each drawn channel.
  */
    QList<float> channelDisplayGains;

    int nbClusters;

    /**Size in pixels corresponding to the height of a raster.*/
    int rasterHeight;

    /**Time amount, in millisecond, of the time frame used to display the traces.*/
    long timeFrameWidth;

    /**Stores the ordinate of the first sample of each channel.*/
    QMap<int,int> channelsStartingOrdinate;

    /**Stores the abscissa of the first sample of each channel.*/
    QMap<int,int> channelsStartingAbscissa;

    /**Default value for the border on the left and right sides inside the window (QRect corresponding
  * to the part of the drawing which will actually be drawn onto the widget).*/
    static const int XMARGIN;

    /**Default value for the border on the top and bottom sides inside the window (QRect corresponding
  * to the part of the drawing which will actually be drawn onto the widget).*/
    static const int YMARGIN;

    /**Border on the left and right sides inside the window (QRect corresponding
  * to the part of the drawing which will actually be drawn onto the widget).*/
    int xMargin;

    /**Border on the top and bottom sides inside the window (QRect corresponding
  * to the part of the drawing which will actually be drawn onto the widget).*/
    int yMargin;

    /**Boolean used to update the display after a change in the mode of display: single or multicolumns.*/
    bool columnDisplayChanged;

    /**Boolean used to update the display after a resize event.*/
    bool resized;

    /**List of the selected channels.*/
    QList<int> selectedChannels;

    /**Boolean used to update the display after a change in the number of groups.*/
    bool groupsChanged;

    /**Ordinate of the previous position while dragging an event.*/
    int previousDragOrdinate;

    /**Ordinate of the last click before dragging channels.*/
    int lastClickOrdinate;

    /*Boolean used to update the display after a change in the number of samples per trace.**/
    bool nbSamplesModified;

    /*Boolean used to update the display after a change in the selection of the traces.**/
    bool alreadySelected;

    /**Boolean used to correctly display multicolumns at startup.*/
    bool isInit;

    /**Screen resolution in pixel by centimeter, the default is 30 (equivalent to 75 pixels by inch).*/
    int screenResolution;

    /**Channel for which the voltage has to be determined.*/
    int channelforVoltageComputation;

    /**Index of the starting drag, use to determine the time when selecting a zone for measure.*/
    int startingIndex;

    /**A cursor to represent the selection of channels.*/
    QCursor selectCursor;

    /**A cursor to represent the measure state.*/
    QCursor measureCursor;

    /**A cursor to represent the selection of an event.*/
    QCursor selectEventCursor;

    /**A cursor to represent the addition of an event.*/
    QCursor addEventCursor;

    /**A cursor to represent the drawing of a line.*/
    QCursor drawLineCursor;

    /**Boolean indicating that the labels next to the traces have to be shown or hide.
  * If true, they have to be shown, if false they have to be hidden. They are hidden by default.
  */
    bool showLabels;

    /**Boolean indicating that the calibration scale has to be shown or hide.
  * If true, the scale has to be shown, if false it has to be hidden. It is hidden by default.
  */
    bool showCalibrationScale;


    /**Number of samples to leave out while drawing in order to speed the browsing of the data.
  * This number takes into account the size of the window
  * and the the size of the widget.*/
    float downSampling;

    /**Boolean indicating that the view has been zoomed.*/
    bool zoomed;

    /***Boolean indicating that the view has been zoomed for the no zoom state.*/
    bool firstZoom;

    /***Boolean indicating that the view has been zoomed and a reset has been asked.
  * If so the original down sampling has to be restore.*/
    bool doubleClick;

    /**Initial downSampling before any zoom.*/
    float initialDownSampling;

    /**Stores the current factor of zoom.*/
    float zoomFactor;

    /***Boolean indicating that the view has been zoomed to the maximum.*/
    bool maxZoomReached;

    /***Boolean indicating that the view has been zoomed out.*/
    bool zoomOut;

    /**Initial window before any zoom.*/
    QRect initialWindow;

    /**Window used before the current zoom..*/
    QRect previousWindow;

    /**The current size of a trace in the world while in multi columns mode.*/
    int traceWidth;

    /**The initial abscissa space between two groups (when groups are display on several columns) before any zoom..*/
    int initialXGroupSpace;

    /**The initial delta between the starting abcisses of two channels before any zoom.*/
    int initialXshift;

    /**The initial size of a trace in the world while in multi columns mode.*/
    int initialTraceWidth;

    /**Map between the cluster provider names and the list of selected clusters.*/
    QMap<int, QList<int> > selectedClusters;

    /**Structure representing cluster data, actual data and status.*/
    struct ClusterData{
        Array<dataType> data;
        bool ready;

        ClusterData(Array<dataType> d,bool status):data(d),ready(status){
        }
        ClusterData(){
            ready = false;
        }
        void setStatus(bool status){ready = status;}
        void setData(Array<dataType>& d){data = d;}
        bool status(){return ready;}
        Array<dataType>& getData(){return data;}

        ~ClusterData(){}
    };

    /**Dictionary between the cluster provider names and the cluster data and status.*/
    QHash<QString, ClusterData*> clustersData;

    /** Dictionary between the cluster provider names and the providers.*/
    QHash<QString, ClustersProvider*> clusterProviders;

    /**Dictionary between the provider names and the item color lists except for the TracesProvider.*/
    QHash<QString, ItemColors*> providerItemColors;

    /**Stores the cluster order used when they are presented in raster. Each cluster is identified
  * by a string build as the ClusterProvider name plus a dash plus the cluster id.
  */
    QStringList clustersOrder;

    /**Stores the cluster raster ordinate position.*/
    QList<int> rasterOrdinates;

    /**Stores the cluster raster abscissa position.*/
    QList<int> rasterAbscisses;

    /**Map given the list of cluster file containing data for a given display group.
  * This assumes that the cluster file names contain the identifier of
  * the spike group used to create them (myFile.clu.1 correspond to the
  * spike group 1).
  */
    QMap<int, QList<int> >* groupClusterFiles;

    /*Map between the channel ids and the spike group ids. */
    QMap<int,int>* channelClusterFiles;

    /*Number of samples before the sample of the peak are contained in the waveform of a spike.*/
    int nbSamplesBefore;

    /*Number of samples after the sample of the peak are contained in the waveform of a spike.*/
    int nbSamplesAfter;

    /** Detected spikes: every spike of every cluster in the window, per cluster file (the
     *  provider's name), as indices from the window's start -- drawn over the trace in a grey
     *  between the trace's colour and the background's, so that the spikes no row holds keep the
     *  trace's own colour and stand out.  The shown clusters' spikes are drawn in their colour on
     *  top, as before. */
    QHash<QString, std::vector<long>> detectedSpikes;
    /** The whole world updateWindow() last built: what is shown when nothing is zoomed. */
    QRect wholeWindow;
    /** updateWindow(), then the part of the world shown before is shown again when the whole is
     *  the same as before -- new data for the same duration and layout keep the zoom. */
    void updateWindowKeepingZoom();
    /** The collision rows' partners in the window, per cluster file: a second spike a row holds
     *  that is no row itself.  Marked by a bracket under the trace over its own span -- in its
     *  cluster's colour, grey when the cluster is not known -- so that it is not taken for a spike
     *  the detector missed.  A partner that is a row of its own is left out (it is drawn as one). */
    QHash<QString, std::vector<ClustersProvider::Partner>> collisionPartners;
    /** View > Traces > Show Collision Fits: over each partner's row, the trace with what the fit
     *  takes out of the row subtracted (the row's own spike as fitted), in collisionFitColor(). */
    static bool showCollisionFits;
    /** The colour of a fit: white on a dark background, black on a light one. */
    QColor collisionFitColor() const;
    /** The colour a partner is drawn in over a trace of colour @p trace. */
    QColor partnerColor(const ClustersProvider::Partner& p, int channelId, const QColor& trace) const;
    /** One device pixel downwards, in the coordinates @p painter draws in: drawTrace's partner
     *  columns are drawn that far below the trace, so the row's own spike shows beside them. */
    static QPointF onePixelDown(const QPainter& painter);
    /** The band of a fitted partner: how opaque; the bracket under the trace: how far below, pixels. */
    static constexpr int partnerBandAlpha = 130, partnerBracketGap = 7;
    /** Draws the partners over a full-rate @p trace of colour @p traceColor: under the trace a
     *  bracket over each partner's span with a tick at its peak; with the fits on and a fitted row,
     *  also the trace less the partner (a line in collisionFitColor()) and, between that line and
     *  the trace, a band in the partner's colour -- the row divided into its two spikes. */
    void drawPartnersOnTrace(QPainter& painter, const QPolygon& trace, int channelId, const QColor& traceColor);
    /** The same over drawTrace's columns (every other column of a partner's span; no fits). */
    void drawPartnerColumns(QPainter& painter, int limit, int basePosition, int X, int channelId, int nbSamplesToDraw, const QColor& traceColor);
    /** One span of drawTrace's columns, index - before .. index + after, with the painter's pen;
     *  @p stride 2 draws every other column. */
    void drawSpanColumns(QPainter& painter, int limit, int basePosition, int X, int channelId, int nbSamplesToDraw, long index, int stride);
    /** Takes the detected spikes of the window from the cluster providers. */
    void refreshDetectedSpikes();
    /** The grey a detected spike is drawn in over a trace of colour @p trace: half way to the
     *  background, as grey -- darker than the trace on a dark background, lighter on a light one. */
    QColor detectedSpikeColor(const QColor& trace) const;
    /** The detected spikes of @p channelId's cluster file, or nullptr. */
    const std::vector<long>* detectedOf(int channelId) const;
    /** Draws the detected spikes over a full-rate @p trace (point i - 1 is the window's sample i)
     *  with the painter's pen width, in detectedSpikeColor of the pen's colour. */
    void drawDetectedOnTrace(QPainter& painter, const QPolygon& trace, int channelId);
    /** The same over a down-sampled trace, drawn as drawTrace draws it (a column per pixel,
     *  the first at @p X). */
    void drawDetectedColumns(QPainter& painter, int limit, int basePosition, int X, int channelId, int nbSamplesToDraw);

    /*True if the view is currently been printed, false otherwise.**/
    bool printState;

    /**Map between the event provider names and the list of selected events.*/
    QMap<QString, QList<int> > selectedEvents;

    /**Structure representing event data, actual data and status.*/
    struct EventData{
        Array<dataType> times;
        Array<int> ids;
        bool ready;

        EventData(Array<int> d,Array<dataType> t,bool status):times(t),ids(d),ready(status){
        }
        EventData(){
            ready = false;
        }
        void setStatus(bool status){ready = status;}
        void setData(Array<dataType>& t,Array<int>& d){
            times = t;
            ids = d;
        }
        bool status(){return ready;}
        Array<int>& getIds(){return ids;}
        Array<dataType>& getTimes(){return times;}

        ~EventData(){}
    };

    /**Pair storing the cluster provider having a selected cluster the closer in time to the current endTime,
  * the pair stores also the starting time of the retrieve data.*/
    QPair<QString,long> nextClusterProvider;

    /**Pair storing the cluster provider having a selected cluster the closer in time to the current startTime,
  * the pair stores also the starting time of the retrieve data.*/
    QPair<QString,long> previousClusterProvider;

    /**Stores the cluster provider which contains the cluster id look up in a nextCluster or previousCluster action.*/
    QString clusterProviderToSkip;

    /**This variable keeps track of the current start time of the time window in recording unit when
  * browsing on the spikes.
  */
    long startTimeInRecordingUnits;

    /**This variable keeps track of the previous start time of the time window in recording unit when
  * browsing on the spikes.
  */
    long previousStartTimeInRecordingUnits;

    /**True if the user has just browsed spikes, false otherwise.*/
    bool spikeBrowsing;

    /**Dictionary between the event provider names and the event data and status.*/
    QHash<QString, EventData*> eventsData;

    /** Dictionary between the event provider names and the providers.*/
    QHash<QString, EventsProvider*> eventProviders;

    /**Pair storing the event provider having a selected event the closer in time to the current endTime,
  * the pair stores also the starting time of the retrieve data.*/
    QPair<QString,long> nextEventProvider;

    /**Pair storing the event provider having a selected event the closer in time to the current startTime,
  * the pair stores also the starting time of the retrieve data.*/
    QPair<QString,long> previousEventProvider;

    /**Stores the event provider which contains the event id look up in a nextEvent or previousEvent action.*/
    QString eventProviderToSkip;

    /**Length of the recording in milliseconds.*/
    long long recordingLength;

    /**Pair storing the event provider and the event id corresponding to the currently selected event.*/
    QPair<QString,int> selectedEvent;

    /**Abscissa of the previous position while dragging channels.*/
    int previousDragAbscissa;

    /**Abscissa of the last click before dragging an event.*/
    int lastClickAbscissa;

    /**Contains the original abscissa and index of the selected event.*/
    QList<int> selectedEventPosition;

    /**True if it is the beginning of an event dragging.*/
    bool startEventDragging;

    /**Stores the event providers containing events which have been modified and thus
 * needing to be update.*/
    QStringList eventProvidersToUpdate;

    /**Index of the new event to create.*/
    int newEventPosition;

    /**Label corresponding to the type of event to create at the next addEvent.*/
    QString eventDescriptionToCreate;

    /**Identifier of the event file to which a new event will be added.*/
    QString eventProvider;

    /**Boolean indicating that the modification of an event is in process.*/
    bool eventBeingModified;

    /**Map between the cluster provider names and the list of clusters to not be used for browsing.*/
    QMap<QString, QList<int> > clustersNotUsedForBrowsing;

    /**Map between the event provider names and the list of events to not be used for browsing.*/
    QMap<QString, QList<int> > eventsNotUsedForBrowsing;

    bool retrieveClusterData;

    /*List of skipped channels.*/
    QList<int> skippedChannels;

    /*List of positions for the current lines to be drawn.*/
    QList<int> linePositions;

    //***************Functions************

    /**Updates the dimension of the window.*/
    void updateWindow();

    /**
 * Updates shownGroupsChannels.
 * @param channelsToShow list of channels to shown in the display.
 */
    void updateShownGroupsChannels(const QList<int>& channelsToShow);

    /**
 * Draws the traces.
 * @param painter painter on which to draw the traces.
 */
    void drawTraces(QPainter& painter);

    /**
 * Draws the traces for a subset of channels.
 * @param channels list of channels to draw.
 * @param highlight true if the channels have to be highlighted, false otherwise.
 */
    void drawTraces(const QList<int> &channels, bool highlight);

    /**
 * Draws the trace for the channel @p channelId.
 * @param painter painter on which to draw the traces.
 * @param limit the number of pixels in the world beneath which only one pixel is drawn
 * in the viewport.
 * @param basePosition the base ordinate for the trace to be drawn.
 * @param X the starting abscissa.
 * @param channelId the id of the channel for which the trace has to be drawn.
 * @param nbSamplesToDraw number of samples to draw for the trace.
 * @param mouseMoveEvent true if the function has been called from the mouseMoveEvent function. In that
 * case no waveforms are drawn even if requested.
 */
    void drawTrace(QPainter& painter,int limit,int basePosition,int X,int channelId,int nbSamplesToDraw,bool mouseMoveEvent = false);

    /**Draws on the left side the id and the amplitude for each channel.
 * @param painter painter on which to draw the information.
 */
    void drawChannelIdsAndGain(QPainter& painter);

    /**Computes the channelDisplayGains.*/
    void computeChannelDisplayGain();

    /**Computes the channelDisplayGains for the selected channels.
 * @param selectedChannels ids of the selected channels.
 */
    void computeChannelDisplayGain(const QList<int>& selectedChannels);

    /**Draw the calibration scale.
 * @param painter painter on which to draw the information.
 */
    void drawCalibrationScale(QPainter& painter);

    /** Corrects the window due to a zoom.
 * @param r rectangle corresponding to the window.
 */
    void correctZoom(QRect& r);


    /** Draws a single event.
 * @param providerName name of the instance providing the data for the event to draw.
 * @param selectedEventId id of the event to draw.
 * @param selectedEventIndex index of the event to draw.
 * @param highlight true if the event has to be highlighted, false otherwise.
 */
    void drawEvent(QString providerName,int selectedEventId,dataType selectedEventIndex,bool highlight);

    /** Draws a vertical line at the cursor position. If the traces are displayed on multiple columns, a line is drawn in each column.
 * @param x abscissa of the cursor.
 * @param initialLine true if the line is drawn for the first time, false otherwise.
 * @param eraseLine true if the line has to be erase and not redraw.
 */
    void drawTimeLine(int x,bool initialLine,bool eraseLine = false);
};

#endif
