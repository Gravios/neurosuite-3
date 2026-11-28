/***************************************************************************
                          neuroscopedoc.cpp  -  description
                             -------------------
    begin                : Wed Feb 25 19:05:25 EST 2004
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

// include files for Qt
#include <QDir>
#include <QDebug>
#include <QWidget>
#include <QPixmap>
#include <QImage>
#include <QRegularExpression>

#include <QList>
#include <algorithm>
#include <memory>
#include <QInputDialog>
#include <QFileDialog>
#include <QApplication>
#include <QMessageBox>
#include <QFileInfo>
#include <QDateTime>

// application specific includes
#include "neuroscopedoc.h"
#include <neurosuite/core/databank.hpp>   // findSessionFile: a group's file after the session moved
#include "neuroscope.h"
#include "neuroscopeview.h"
#include "tracesprovider.h"
#include "traceview.h"
#include <klustersshared/channelcolors.h>
#include "neuroscopeyamlreader.h"
#include "sessionyamlwriter.h"
#include "sessionyamlreader.h"
#include "parameteryamlmodifier.h"
#include "sessionInformation.h"
#include "clustersprovider.h"
#include "itemcolors.h"
#include "itempalette.h"
#include "positionsprovider.h"
#include "imagecreator.h"
#include "utilities.h"


extern QString version;

NeuroscopeDoc::NeuroscopeDoc(QWidget* parent, ChannelPalette& displayChannelPalette, ChannelPalette& spikeChannelPalette, int channelNbDefault,
                             double datSamplingRateDefault, double eegSamplingRateDefault, int initialOffset, int voltageRangeDefault,
                             int amplificationDefault, float screenGainDefault, int resolutionDefault, int eventPosition, int clusterPosition,
                             int nbSamples, int peakSampleIndex, double videoSamplingRate, int width, int height, const QString& backgroundImage,
                             const QString &traceBackgroundImage, int rotation, int flip, bool positionsBackground)
    : displayChannelPalette(displayChannelPalette),
      spikeChannelPalette(spikeChannelPalette),
      resolutionDefault(resolutionDefault),
      channelNbDefault(channelNbDefault),
      datSamplingRateDefault(datSamplingRateDefault),
      eegSamplingRateDefault(eegSamplingRateDefault),
      videoSamplingRateDefault(videoSamplingRate),
      initialOffsetDefault(initialOffset),
      screenGainDefault(screenGainDefault),
      voltageRangeDefault(voltageRangeDefault),
      amplificationDefault(amplificationDefault),
      isCommandLineProperties(false),
      channelColorList(nullptr),
      tracesProvider(nullptr),
      parent(parent),
      nbSamplesDefault(nbSamples),
      peakSampleIndexDefault(peakSampleIndex),
      eventPosition(eventPosition),
      clusterPosition(clusterPosition),
      newEventDescriptionCreated(false),
      videoWidthDefault(width),
      videoHeightDefault(height),
      backgroundImageDefault(backgroundImage),
      traceBackgroundImageDefault(traceBackgroundImage),
      rotationDefault(rotation),
      flipDefault(flip),
      drawPositionsOnBackgroundDefault(positionsBackground),
      positionFileOpenOnce(false)
{

    //Set the properties to the default values
    channelNb = channelNbDefault;
    //default to the data file sampling rate.
    datSamplingRate = samplingRate = datSamplingRateDefault;
    eegSamplingRate = eegSamplingRateDefault;

    voltageRange = voltageRangeDefault;
    amplification = amplificationDefault;
    screenGain = screenGainDefault;
    acquisitionGainDefault = static_cast<int>(0.5 +
                                              static_cast<float>(pow(static_cast<double>(2),static_cast<double>(resolutionDefault))
                                                                 / static_cast<float>(voltageRangeDefault * 1000))
                                              * amplificationDefault);

    gainDefault = static_cast<int>(0.5 + screenGainDefault * acquisitionGainDefault);

    gain = gainDefault;
    acquisitionGain = acquisitionGainDefault;
    resolution = resolutionDefault;
    this->initialOffset = initialOffsetDefault;
    this->nbSamples = nbSamplesDefault;
    this->peakSampleIndex = peakSampleIndexDefault;
    this->videoSamplingRate = videoSamplingRateDefault;
    this->rotation = rotationDefault;
    this->flip = flipDefault;
    this->backgroundImage = backgroundImageDefault;
    this->videoWidth = videoWidthDefault;
    this->videoHeight = videoHeightDefault;
    drawPositionsOnBackground = drawPositionsOnBackgroundDefault;
    this->traceBackgroundImage = traceBackgroundImageDefault;

    //Temp
    waveformLength = waveformLengthDefault = 1.6;
    indexLength = indexLengthDefault = 0.8;
}

NeuroscopeDoc::~NeuroscopeDoc(){
    // viewList, channelColorList and tracesProvider are freed automatically
    // on member destruction.
    // Overlay TracesProviders are document-owned (see addOverlayDat).
    // clear() drops the last shared_ptr to each overlay provider, freeing
    // them here — while the views still exist — so any signals they emit on
    // teardown are seen by their connected slots, not deleted views.
    mOverlayTraces.clear();
    providers.clear();
    providerItemColors.clear();

}

bool NeuroscopeDoc::canCloseDocument(NeuroscopeApp* mainWindow, const QString &callingMethod){
    //Before closing, make sure that there is no thread running.
    //Loop on all the cluster and event Providers, moving to the next one when the current one has no more thread running.
    bool threadRunning = false;

    if(!threadRunning){
        QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
        while (i.hasNext()) {
            i.next();
            threadRunning = i.value()->isThreadsRunning();
            if(threadRunning)
                break;
        }
    }

    if(threadRunning){
        //Send an event to the klusters (main window) to let it know that the document can not
        //be close because some thread are still running.
        CloseDocumentEvent* event = getCloseDocumentEvent(callingMethod);
        QApplication::postEvent(mainWindow,event);
        return false;
    } else {
        return true;
    }
}

void NeuroscopeDoc::addView(NeuroscopeView* view)
{
    viewList.append(view);
}

void NeuroscopeDoc::removeView(NeuroscopeView* view)
{
    viewList.removeAll(view);
    delete view;
}

const QString& NeuroscopeDoc::url() const
{
    return docUrl;
}

QString NeuroscopeDoc::sessionPath() const
{
    return QFileInfo(sessionUrl).absoluteFilePath();
}

void NeuroscopeDoc::closeDocument()
{
    //If a document has been open reset the members
    viewList.clear();
    docUrl.clear();
    sessionUrl.clear();
    baseName.clear();
    //Use the default values
    channelNb = channelNbDefault;
    datSamplingRate = samplingRate = datSamplingRateDefault;
    eegSamplingRate = eegSamplingRateDefault;
    voltageRange = voltageRangeDefault;
    amplification = amplificationDefault;
    screenGain = screenGainDefault;
    gain = gainDefault;
    acquisitionGain = acquisitionGainDefault;
    resolution = resolutionDefault;
    initialOffset = initialOffsetDefault;
    isCommandLineProperties = false;
    nbSamples = nbSamplesDefault;
    peakSampleIndex = peakSampleIndexDefault;
    waveformLength = waveformLengthDefault;
    indexLength = indexLengthDefault;

    newEventDescriptionCreated = false;

    videoSamplingRate = videoSamplingRateDefault;
    videoWidth = videoWidthDefault;
    videoHeight = videoHeightDefault;
    backgroundImage = backgroundImageDefault;
    transformedBackground  = QImage();
    drawPositionsOnBackground = drawPositionsOnBackgroundDefault;
    rotation = rotationDefault;
    flip = flipDefault;
    positionFileOpenOnce = false;
    traceBackgroundImage = traceBackgroundImageDefault;

    displayChannelsGroups.clear();
    channelsSpikeGroups.clear();
    displayGroupsChannels.clear();
    spikeGroupsChannels.clear();
    skipStatus.clear();

    //Variables used for cluster and event providers
    providers.clear();
    providerItemColors.clear();
    providerUrls.clear();
    displayGroupsClusterFile.clear();

    if(channelColorList){
        channelColorList.reset();
        tracesProvider.reset();
    }

    // Drop overlays so a subsequent openDocument starts clean; clear()
    // releases the shared_ptr-owned providers.
    mOverlayTraces.clear();

    channelDefaultOffsets.clear();
}

bool NeuroscopeDoc::isADocumentToClose(){
    return (channelColorList != nullptr);
}


int NeuroscopeDoc::openDocument(const QString& url)
{
    channelColorList = std::make_unique<ChannelColors>();
    docUrl = url;

    //We look for the general information:
    // - the type of file: dat or eeg
    // - the number of channels
    // - the sampling rate for the dat file
    // - the sampling rate for the eeg file
    // - the composition of the groups of electrodes
    // - the acquisition system resolution
    //in the following locations and the following order: parameter file, session file, command line, defaults.

    //If there is information from the command line and also a parameter file or a session file, warn the user that
    //the information will be taken from the file.

    //The session file also provides the following information (used only at the display level):
    // - the color of the individual electrode, their group colors (display and spike)
    // - the res, cluster and event files which have to be loaded
    // - the global offset for all the traces.
    // - the gain.
    //for each display:
    // - the display mode (single or multicolumn)
    // - the electrodes to display and their individual offset
    // - the spike display (raster, waveforms, vertical lines)
    // - which spike, cluster and event to display


    bool sessionFileExist = false;
    QFileInfo urlFileInfo(url);
    QString fileName = urlFileInfo.fileName();
    QStringList fileParts = fileName.split(QLatin1Char('.'), Qt::SkipEmptyParts);
    if(fileParts.count() < 2)
        return INCORRECT_FILE;
    //QString extension;

    //Treat the case when the selected file is a neuroscope session file or a par file.
    if(fileName.contains(QLatin1String(".nrs"))){
        if(fileParts[fileParts.count() - 1] != "nrs") {
            return INCORRECT_FILE;
        } else {
            baseName = fileParts.first();
            for(uint i = 1;i < fileParts.count() - 1; ++i)
                baseName += "." + fileParts.at(i);

            //As all the files with the same base name share the same session and par files, ask the user to selected the desire one.
            QString startUrl = urlFileInfo.absolutePath() + QDir::separator() + baseName;
            //QString filter = baseName + ".dat " +  " " + baseName + ".eeg" +  " " +  baseName + ".fil";
            QString filter(tr("Data File (*.dat *.lfp *.eeg *.fil);;All files (*.*)"));
            //filter.append(baseName + ".*");

            const QString openUrl = QFileDialog::getOpenFileName(parent, tr("Open Data File…"),startUrl,filter);
            if(!openUrl.isEmpty()) {
                docUrl = openUrl;
            } else{
                QString docFile = baseName + ".dat";
                docUrl = urlFileInfo.absolutePath() + QDir::separator() + docFile;

                if(!QFile::exists(docUrl)) {
                    return DOWNLOAD_ERROR;
                }
            }
        }
    }

    fileName = QFileInfo(docUrl).fileName();
    fileParts = fileName.split(".", Qt::SkipEmptyParts);
    baseName = fileParts[0];
    for(uint i = 1;i < fileParts.count() - 1; ++i)
        baseName += QLatin1Char('.') + fileParts.at(i);
    QString sessionFile = baseName + QLatin1String(".nrs");
    sessionUrl = QFileInfo(docUrl).absolutePath() + QDir::separator() + sessionFile;

    extension = fileParts.at(fileParts.count() - 1);

    // Parameter file: YAML only
    const QString baseParPath = QFileInfo(docUrl).absolutePath() + QDir::separator() + baseName;
    QString parFileUrl;
    if (QFileInfo(baseParPath + QLatin1String(".yaml")).exists()) {
        parFileUrl = baseParPath + QLatin1String(".yaml");
    } else if (QFileInfo(baseParPath + QLatin1String(".yml")).exists()) {
        parFileUrl = baseParPath + QLatin1String(".yml");
    } else {
        parFileUrl = baseParPath + QLatin1String(".yaml");
    }
    parameterUrl = parFileUrl;

    QFileInfo parFileInfo = QFileInfo(parFileUrl);
    QFileInfo sessionFileInfo = QFileInfo(sessionUrl);

    if(parFileInfo.exists()){
        if(isCommandLineProperties){
            QApplication::restoreOverrideCursor();
            QMessageBox::information(0, tr("Warning!"),tr("A parameter file has be found, the command line\n"
                                                          "information will be discarded and the parameter file information will be used instead."));
            QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        }

        {
            NeuroscopeYamlReader yamlReader;
            if (yamlReader.parseFile(parFileUrl, NeuroscopeYamlReader::PARAMETER)) {
                loadDocumentInformation(yamlReader);
                extensionSamplingRates = yamlReader.getSampleRateByExtension();
                yamlReader.closeFile();
            } else {
                return PARSE_ERROR;
            }
            if (sessionFileInfo.exists()) {
                // The session (.nrs) file holds display state only (window
                // layout, shown channels, colours) — nothing required to open
                // the dataset. A stale, malformed, or legacy (pre-YAML,
                // QtXml-era) session file must not block the open: if it cannot
                // be parsed, warn and continue with default session settings
                // instead of failing the whole document. The parameter file
                // (above) remains fatal, since the dataset can't open without it.
                SessionYamlReader sessReader;
                if (sessReader.parseFile(sessionUrl)) {
                    sessionFileExist = true;
                } else {
                    qWarning() << "neuroscope: session file could not be parsed; "
                                  "opening with default session settings:"
                               << sessionUrl;
                }
                // loadSession deferred until after tracesProvider is created below
            }
        }

        //If the file extension is not a .dat or .eeg look up the sampling rate for
        //the extension. If no sampling rate is available, prompt the user for the information.
        if(extension != "eeg" && extension != "dat"){
            if(extensionSamplingRates.contains(extension)) {
                samplingRate = extensionSamplingRates[extension];
                //Prompt the user
            } else {
                QApplication::restoreOverrideCursor();

                QString currentSamplingRate = QInputDialog::getText(0,tr("Sampling Rate"),tr("Type in the sampling rate for the current document"),QLineEdit::Normal,QString::number(datSamplingRate));
                QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
                if(!currentSamplingRate.isEmpty())
                    samplingRate = currentSamplingRate.toDouble();
                else
                    samplingRate = datSamplingRate;//default
                extensionSamplingRates.insert(extension,samplingRate);
            }
        } else {
            if(extension == "eeg")
                samplingRate = eegSamplingRate;
            //Assign the default, dat sampling rate
            else
                samplingRate = datSamplingRate;
        }

        //Create the tracesProvider with the information gather before.
        tracesProvider = std::make_unique<TracesProvider>(docUrl,channelNb,resolution,samplingRate,initialOffset);

        // Session file was parsed above; loadSession deferred until tracesProvider exists.
        if (sessionFileExist) {
            SessionYamlReader sessReader2;
            if (sessReader2.parseFile(sessionUrl))
                loadSession(sessReader2);
        }

    }
    //there is no parameter file
    else{
        //look up in the session file
        if(sessionFileInfo.exists()){
            // No parameter file with a YAML session file is not supported post-3.0.
            return MISSING_FILE;
        }
        //No parameter or session file. Use defaults and or command line information (any of the command line arguments have overwritten the default values).
        else{
            bool isaDatFile = true;
            if(extension != "dat")
                isaDatFile = false;
            //Show a dialog to inform the user what are the parameters which will be used.
            static_cast<NeuroscopeApp*>(parent)->displayFileProperties(channelNb,samplingRate,resolution,initialOffset,voltageRange,
                                                                       amplification,screenGain,nbSamples,peakSampleIndex,videoSamplingRate,videoWidth,videoHeight,backgroundImage,
                                                                       rotation,flip,datSamplingRate,isaDatFile,drawPositionsOnBackground,traceBackgroundImage);

            if(extension == "eeg")
                eegSamplingRate = samplingRate;
            //if the extension is not dat, the sampling rate for the dat file while be the default one.
            else if(extension == "dat")
                datSamplingRate = samplingRate;
            else
                extensionSamplingRates.insert(extension,samplingRate);

            //Create the tracesProvider with the information gather before.
            tracesProvider = std::make_unique<TracesProvider>(docUrl,channelNb,resolution,samplingRate,initialOffset);

            //No group of channels exist, put all the channels in the same group (1 for the display palette and
            //-1 (the trash group) for the spike palette) and assign them the same blue color.
            //Build the channelColorList and channelDefaultOffsets (default is 0)
            QColor color;
            QList<int> groupOne;
            color.setHsv(210,255,255);
            for(int i = 0; i < channelNb; ++i){
                channelColorList->append(i,color);
                displayChannelsGroups.insert(i,1);
                channelsSpikeGroups.insert(i,-1);
                groupOne.append(i);
                channelDefaultOffsets.insert(i,0);
            }
            displayGroupsChannels.insert(1,groupOne);
            spikeGroupsChannels.insert(-1,groupOne);

            acquisitionGain = static_cast<int>(0.5 +
                                               static_cast<float>(pow(static_cast<double>(2),static_cast<double>(resolution))
                                                                  / static_cast<float>(voltageRange * 1000))
                                               * amplification);

            gain = static_cast<int>(0.5 + screenGain * acquisitionGain);
        }
    }

    //if skipStatus is empty, set the default status to 0
    if(skipStatus.isEmpty()){
        for(int i = 0; i < channelNb; ++i)
            skipStatus.insert(i,false);
    }

    //Use the channel default offsets
    if(!sessionFileExist)
        emit noSession(channelDefaultOffsets,skipStatus);
    return OK;
}

bool NeuroscopeDoc::saveEventFiles(){
    QMap<QString,QString>::ConstIterator iterator;
    for(iterator = providerUrls.constBegin(); iterator != providerUrls.constEnd(); ++iterator){
        DataProvider* provider = providers[iterator.key()].get();
        if(qobject_cast<EventsProvider*>(provider)){
            EventsProvider* eventProvider = static_cast<EventsProvider*>(provider);
            if(eventProvider->isModified()){
                QFile eventFile(iterator.value());
                const bool status = eventFile.open(QIODevice::WriteOnly);
                if(!status)
                    return false;
                bool saveStatus = eventProvider->save(&eventFile);
                eventFile.close();
                if(!saveStatus)
                    return false;
            }
        }
    }
    return true;
}

NeuroscopeDoc::OpenSaveCreateReturnMessage NeuroscopeDoc::saveSession(){
    //Save the document information
    QFileInfo parFileInfo = QFileInfo(parameterUrl);

    {
        // YAML parameter file — always.
        if (parFileInfo.exists() && !parFileInfo.isWritable())
            return NOT_WRITABLE;

        ParameterYamlModifier yamlMod;
        if (parFileInfo.exists()) {
            if (!yamlMod.parseFile(parameterUrl))
                return PARSE_ERROR;
        }
        yamlMod.setAcquisitionSystemInformation(resolution, channelNb, datSamplingRate,
                                                 voltageRange, amplification, initialOffset);
        if (positionFileOpenOnce)
            yamlMod.setVideoInformation(videoWidth, videoHeight);
        yamlMod.setLfpInformation(eegSamplingRate);
        if (!extensionSamplingRates.empty())
            yamlMod.setSampleRateByExtension(extensionSamplingRates);
        yamlMod.setSpikeDetectionInformation(nbSamples, peakSampleIndex, spikeGroupsChannels);
        yamlMod.setAnatomicalDescription(displayGroupsChannels,
                                          displayChannelPalette.getSkipStatus());
        yamlMod.setNeuroscopeVideoInformation(rotation, flip, backgroundImage,
                                               drawPositionsOnBackground);
        yamlMod.setMiscellaneousInformation(screenGain, traceBackgroundImage);
        if (!yamlMod.setChannelDisplayInformation(channelColorList.get(),
                                                   displayChannelsGroups,
                                                   channelDefaultOffsets))
            return PARSE_ERROR;
        if (!yamlMod.writeToFile(parameterUrl))
            return CREATION_ERROR;
    }

    //Save the session
    SessionYamlWriter sessionWriter;

    //Create the list of loaded files
    QList<SessionFile> fileList;
    QMap<QString,QString>::Iterator iterator;
    for(iterator = providerUrls.begin(); iterator != providerUrls.end(); ++iterator){
        SessionFile sessionFile;
        sessionFile.setUrl(iterator.value());
        QFileInfo fileInfo = QFileInfo(iterator.value());
        sessionFile.setModification(fileInfo.lastModified());
        DataProvider* provider = providers[iterator.key()].get();

        if(qobject_cast<ClustersProvider*>(provider)){
            //Type of the file, CLUSTER is the default
            ItemColors* clusterColors = providerItemColors[iterator.key()].get();
            QList<int> clusterList = static_cast<ClustersProvider*>(provider)->clusterIdList();
            QList<int>::iterator it;
            for(it = clusterList.begin(); it != clusterList.end(); ++it){
                QColor color = clusterColors->color(*it);
                sessionFile.setItemColor(EventDescription(QString::number(*it)),color.name());
            }
        }
        else if(qobject_cast<EventsProvider*>(provider)){
            sessionFile.setType(SessionFile::EVENT);
            ItemColors* eventColors = providerItemColors[iterator.key()].get();
            QMap<EventDescription,int> eventMap = static_cast<EventsProvider*>(provider)->eventDescriptionIdMap();
            QMap<EventDescription,int>::Iterator it;
            for(it = eventMap.begin(); it != eventMap.end(); ++it){
                QColor color = eventColors->color(it.value());
                sessionFile.setItemColor(it.key(),color.name());
            }
        }
        else if(qobject_cast<PositionsProvider*>(provider)){
            sessionFile.setType(SessionFile::POSITION);
        }
        fileList.append(sessionFile);
    }

    sessionWriter.setLoadedFilesInformation(fileList);

    //Create the list of display information
    QList<DisplayInformation> displayList;

    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        DisplayInformation displayInformation;
        //the default value is SINGLE
        if(view->getMultiColumns()) displayInformation.setMode(DisplayInformation::MULTIPLE);
        displayInformation.setGreyScale(view->getGreyScale());
        displayInformation.setPositionView(view->isPositionView());
        displayInformation.setEventsInPositionView(view->isEventsInPositionView());
        displayInformation.setTabLabel(view->getTabName());
        displayInformation.setLabelStatus(view->getLabelStatus());
        displayInformation.setStartTime(view->getStartTime());
        displayInformation.setTimeWindow(view->getTimeWindow());

        if(view->getClusterRaster()) displayInformation.addSpikeDisplayType(DisplayInformation::RASTER);
        if(view->getClusterWaveforms()) displayInformation.addSpikeDisplayType(DisplayInformation::WAVEFORMS);
        if(view->getClusterVerticalLines()) displayInformation.addSpikeDisplayType(DisplayInformation::LINES);
        displayInformation.setRasterHeight(view->getRasterHeight());

        //loop on all the loaded files and set the clusters,event ids show in the current display
        QHashIterator<QString, std::shared_ptr<DataProvider>> it(providers);
        while (it.hasNext()) {
            it.next();
            const QString name = it.key();
            if(qobject_cast<ClustersProvider*>(it.value().get())){
                QList<int> clusterIds = *(view->getSelectedClusters(name));
                displayInformation.setSelectedClusters(providerUrls[name],clusterIds);
                QList<int> skippedClusterIds = *(view->getClustersNotUsedForBrowsing(name));
                displayInformation.setSkippedClusters(providerUrls[name],skippedClusterIds);
            }
            else if(qobject_cast<EventsProvider*>(it.value().get())){
                //An id has been assigned to each event, this id is used internally in NeuroScope and in the session file.
                QList<int> eventIds = *(view->getSelectedEvents(name));
                displayInformation.setSelectedEvents(providerUrls[name],eventIds);
                QList<int> skippedEventIds = *(view->getEventsNotUsedForBrowsing(name));
                displayInformation.setSkippedEvents(providerUrls[name],skippedEventIds);
            }
        }
        /***********TO DO**************************/
        //loop on all the loaded spike files and set the spikes show in the current display
        /* QValueList<QString> files;
  displayInformation.setSelectedSpikeFiles(files)*/

        displayInformation.setAutocenterChannels(view->getAutocenterChannels());

		  //loop on all the channels to store their gain and offsets
        QList<TracePosition> tracePositions;

        const QList<int>& offsets = view->getChannelOffset();
        const QList<int>& gains = view->getGains();
        for(int i = 0; i < channelNb; ++i){
            TracePosition tracePosition;
            tracePosition.setId(i);
            tracePosition.setGain(gains.at(i));
            tracePosition.setOffset(offsets.at(i));
            tracePositions.append(tracePosition);
        }

        displayInformation.setPositions(tracePositions);

        //Get the shown channels
        const QList<int>& channelsIds = view->channels();
        displayInformation.setChannelIds(channelsIds);

        //Get the selected channels
        const QList<int>& selectedChannelIds = view->getSelectedChannels();
        displayInformation.setSelectedChannelIds(selectedChannelIds);
        displayList.append(displayInformation);
    }

    sessionWriter.setDisplayInformation(displayList);

    bool status = sessionWriter.writeTofile(sessionUrl);
    if(!status) return CREATION_ERROR;
    else return OK;
}


void NeuroscopeDoc::singleChannelColorUpdate(int channelId,NeuroscopeView* activeView){
    //Notify all the views of the modification
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView)
            view->singleChannelColorUpdate(channelId,false);
        else
            view->singleChannelColorUpdate(channelId,true);
    }

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void NeuroscopeDoc::channelGroupColorUpdate(int groupId,NeuroscopeView* activeView){
    //Notify all the views of the modification
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView)
            view->channelGroupColorUpdate(groupId,false);
        else
            view->channelGroupColorUpdate(groupId,true);
    }

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

/*void NeuroscopeDoc::channelsColorUpdate(QValueList<int>selectedChannels,NeuroscopeView& view){
}*/

void NeuroscopeDoc::showCalibration(bool show,NeuroscopeView* activeView){
    //Notify all the views of the modification
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView)
            view->showCalibration(show,false);
        else
            view->showCalibration(show,true);
    }

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void NeuroscopeDoc::groupsModified(NeuroscopeView* activeView){
    if(!providerUrls.isEmpty())
        //compute which cluster files give data for a given anatomical group
        computeClusterFilesMapping();

    //Notify all the views of the modification
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView) view->groupsModified(false);
        else view->groupsModified(true);
    }

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void NeuroscopeDoc::setBackgroundColor(const QColor& backgroundColor){

    //If a position file is loaded and all the positions are drawn on the background (without using an image as the background)
    //update the background image
    bool isPositionFileLoaded = dynamic_cast<NeuroscopeApp*>(parent)->isApositionFileLoaded();
    if(isPositionFileLoaded && backgroundImage.isEmpty() && drawPositionsOnBackground){
        transformedBackground = transformBackgroundImage();
        NeuroscopeView* view;
        //Get the active view.
        NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();
        if(rotation != 90 && rotation != 270){
            for(int i = 0; i<viewList.count(); ++i) {
                view = viewList.at(i);
                if(view != activeView)
                    view->updatePositionInformation(videoWidth,videoHeight,transformedBackground,false,false);
                else
                    view->updatePositionInformation(videoWidth,videoHeight,transformedBackground,false,true);
            }
        }
        //If there is a rotation of 90 or 270 degree, the with and height have to be inverted.
        else{
            for(int i = 0; i<viewList.count(); ++i) {
                view = viewList.at(i);
                if(view != activeView)
                    view->updatePositionInformation(videoHeight,videoWidth,transformedBackground,false,false);
                else
                    view->updatePositionInformation(videoHeight,videoWidth,transformedBackground,false,true);
            }
        }
    }

    //Notify all the views of the modification
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        view->updateBackgroundColor(backgroundColor);
    }

    //Get the active view.
    NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}


void NeuroscopeDoc::setTraceBackgroundImage(const QString& traceBackgroundImagePath){
    traceBackgroundImage = traceBackgroundImagePath;
    if(tracesProvider){
        QImage traceBackgroundImage(traceBackgroundImagePath);

        //The views are updated. If the image is null, the background will be a plain color (no image)
        //Get the active view and make it the first to take the modification into account.
        NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();

        //Notify all the views of the modification
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);

            if(view != activeView)
                view->updateTraceBackgroundImage(traceBackgroundImage,false);
            else
                view->updateTraceBackgroundImage(traceBackgroundImage,true);
        }
    }
}


void NeuroscopeDoc::setInitialOffset(int offset){
    initialOffset = offset;

    if(tracesProvider){
        //Inform the tracesProvider
        tracesProvider->setOffset(offset);

        //Get the active view and make it the first to take the modification into account.
        NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();
        activeView->documentFeaturesModified();

        //Notify all the views of the modification
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);
            if(view != activeView) view->documentFeaturesModified();
        }

        //Ask the active view to take the modification into account immediately
        activeView->updateViewContents();
    }
}

void NeuroscopeDoc::setGains(int voltageRange,int amplification,float screenGain){  
    this->voltageRange = voltageRange;
    this->amplification = amplification;
    this->screenGain = screenGain;

    acquisitionGain = static_cast<int>(0.5 +
                                       static_cast<float>(pow(static_cast<double>(2),static_cast<double>(resolution))
                                                          / static_cast<float>(voltageRange * 1000))
                                       * amplification);

    gain = static_cast<int>(0.5 + screenGain * acquisitionGain);

    if(tracesProvider){
        //Get the active view and make it the first to take the modification into account.
        NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();
        activeView->setGains(gain,acquisitionGain);

        //Notify all the views of the modification
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);

            if(view != activeView) view->setGains(gain,acquisitionGain);
        }

        //Ask the active view to take the modification into account immediately
        activeView->updateViewContents();
    }
}

void NeuroscopeDoc::setResolution(int resolution){
    this->resolution = resolution;
    if(tracesProvider){
        //Inform the tracesProvider
        tracesProvider->setResolution(resolution);

        //Get the active view and make it the first to take the modification into account.
        NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();
        activeView->documentFeaturesModified();

        //Notify all the views of the modification

        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);
            if(view != activeView) view->documentFeaturesModified();
        }

        //Ask the active view to take the modification into account immediately
        activeView->updateViewContents();
    }
}

void NeuroscopeDoc::setSamplingRate(double rate){
    samplingRate = rate;
    if(extension == "eeg") eegSamplingRate = rate;
    else if(extension == "dat") datSamplingRate = rate;
    else extensionSamplingRates.insert(extension,samplingRate);

    //update the cluster and event providers
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        if(qobject_cast<ClustersProvider*>(i.value().get())){
            static_cast<ClustersProvider*>(i.value().get())->updateSamplingRate(samplingRate);
        }
        if(qobject_cast<EventsProvider*>(i.value().get())){
            static_cast<EventsProvider*>(i.value().get())->updateSamplingRate(samplingRate);
        }
    }

    if(tracesProvider){
        //Inform the tracesProvider
        tracesProvider->setSamplingRate(rate);
        qlonglong length = tracesProvider->recordingLength();

        //Get the active view and make it the first to take the modification into account.
        NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();
        activeView->samplingRateModified(length);

        //Notify all the views of the modification
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);
            if(view != activeView)
                view->samplingRateModified(length);
        }

        //Ask the active view to take the modification into account immediately
        activeView->updateViewContents();
    }
}

void NeuroscopeDoc::setAcquisitionSystemSamplingRate(double rate){
    datSamplingRate = rate;
    //update the cluster providers
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();

        if(qobject_cast<ClustersProvider*>(i.value().get())){
            static_cast<ClustersProvider*>(i.value().get())->updateAcquisitionSystemSamplingRate(datSamplingRate,samplingRate);
        }
    }

    if(tracesProvider){
        //Get the active view and make it the first to take the modification into account.
        NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();

        //Notify all the views of the modification
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);
            if(view != activeView)
                view->updateClusterData(false);
            else
                view->updateClusterData(true);
        }
    }
}


void NeuroscopeDoc::setChannelNb(int nb){
    channelNb = nb;

    if(tracesProvider){
        //All existing electrode-group information will be deleted and
        //all the channels will be put in the same group (1 for the display palette and
        //-1 (the trash group) for the spike palette) and assign them the same blue color.
        //Constructs the channelColorList
        displayChannelsGroups.clear();
        channelsSpikeGroups.clear();
        displayGroupsChannels.clear();
        spikeGroupsChannels.clear();
        channelColorList->removeAll();
        displayChannelPalette.reset();
        spikeChannelPalette.reset();

        //Refill the channelColorList
        QColor color;
        QList<int> groupOne;
        color.setHsv(210,255,255);
        for(int i = 0; i < channelNb; ++i){
            channelColorList->append(i,color);
            displayChannelsGroups.insert(i,1);
            channelsSpikeGroups.insert(i,-1);
            groupOne.append(i);
        }
        displayGroupsChannels.insert(1,groupOne);
        spikeGroupsChannels.insert(-1,groupOne);


        //Update and show the channel Palettes.
        displayChannelPalette.createChannelLists(channelColorList.get(),&displayGroupsChannels,&displayChannelsGroups);
        displayChannelPalette.updateShowHideStatus(groupOne,false);
        spikeChannelPalette.createChannelLists(channelColorList.get(),&spikeGroupsChannels,&channelsSpikeGroups);
        spikeChannelPalette.updateShowHideStatus(groupOne,false);

        //Resize the panel
        dynamic_cast<NeuroscopeApp*>(parent)->resizePalettePanel();

        //Inform the tracesProvider
        tracesProvider->setNbChannels(nb);

        //Get the active view and make it the first to take the modification into account.
        NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();
        activeView->setChannelNb(nb);

        //Notify all the views of the modification
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);

            if(view != activeView)
                view->setChannelNb(nb);
        }

        //Ask the active view to take the modification into account immediately
        activeView->showAllWidgets();
    }
}


void NeuroscopeDoc::computeClusterFilesMapping(){
    displayGroupsClusterFile.clear();
    //compute which cluster files give data for a given anatomical group
    QMap<int, QList<int> >::Iterator iterator;
    for(iterator = displayGroupsChannels.begin(); iterator != displayGroupsChannels.end(); ++iterator){
        QList<int> clusterFileList;
        QList<int> anatomicalList = iterator.value();
        QMap<int, QList<int> >::Iterator spikeGroupIterator;
        for(spikeGroupIterator = spikeGroupsChannels.begin(); spikeGroupIterator != spikeGroupsChannels.end(); ++spikeGroupIterator){
            QList<int> channels = spikeGroupIterator.value();
            QList<int>::iterator channelIterator;
            for(channelIterator = channels.begin(); channelIterator != channels.end(); ++channelIterator){
                if(anatomicalList.contains(*channelIterator)){
                    clusterFileList.append(spikeGroupIterator.key());
                    break;
                }
            }
        }
        //The trash group (index 0) is always at the bottom in the display, so reindex it with the highest index.
        if(iterator.key() == 0) displayGroupsClusterFile.insert(displayGroupsChannels.count(),clusterFileList);
        else displayGroupsClusterFile.insert(iterator.key(),clusterFileList);
    }
}


void NeuroscopeDoc::setProviders(NeuroscopeView* activeView){  
    //the new view is the last one in the list of view (viewList)
    NeuroscopeView* newView = viewList.last();
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        const QString name = i.key();
        if(qobject_cast<ClustersProvider*>(i.value().get())){
            QList<int> clusterIds = *(activeView->getSelectedClusters(name));
            QList<int> clusterIdsToSkip = *(activeView->getClustersNotUsedForBrowsing(name));
            newView->setClusterProvider(static_cast<ClustersProvider*>(i.value().get()),name,providerItemColors[name].get(),true
                                        ,clusterIds,&displayGroupsClusterFile,&channelsSpikeGroups,peakSampleIndex - 1,nbSamples - peakSampleIndex,clusterIdsToSkip);
        }
        if(qobject_cast<EventsProvider*>(i.value().get())){
            QList<int> eventIds = *(activeView->getSelectedEvents(name));
            QList<int> eventIdsToSkip = *(activeView->getEventsNotUsedForBrowsing(name));
            newView->setEventProvider(static_cast<EventsProvider*>(i.value().get()),name,providerItemColors[name].get(),true,eventIds,eventIdsToSkip);
        }
        if(qobject_cast<PositionsProvider*>(i.value().get())){
            if(activeView->isPositionView()){
                if(rotation != 90 && rotation != 270)
                    newView->addPositionView(static_cast<PositionsProvider*>(i.value().get()),transformedBackground, dynamic_cast<NeuroscopeApp*>(parent)->getBackgroundColor(),
                                             videoWidth,videoHeight);

                //If there is a rotation of 90 or 270 degree, the with and height have to be inverted.
                else newView->addPositionView(static_cast<PositionsProvider*>(i.value().get()),transformedBackground, dynamic_cast<NeuroscopeApp*>(parent)->getBackgroundColor(),
                                              videoHeight,videoWidth);
            }
        }
    }

    // Replay any overlay traces into the new view so it sees the same
    // overlays as every other view in the doc.  Overlays were not
    // registered into the `providers` hash above (they are tracked
    // separately in mOverlayTraces), so they need an explicit pass.
    for (const OverlayTrace &ov : mOverlayTraces)
        newView->addOverlayProvider(ov.provider.get(), ov.label, ov.color);
}

void NeuroscopeDoc::setWaveformInformation(int nb,int index,NeuroscopeView* activeView){
    nbSamples = nb;
    peakSampleIndex = index;

    const int nbView = viewList.count();
    for(int i = 0; i<nbView; ++i) {
        NeuroscopeView* view = viewList.at(i);

        if(view != activeView)
            view->updateWaveformInformation(peakSampleIndex - 1,nbSamples - peakSampleIndex,false);
        else
            view->updateWaveformInformation(peakSampleIndex - 1,nbSamples - peakSampleIndex,true);
    }
}


void NeuroscopeDoc::setPositionInformation(double newVideoSamplingRate, int newWidth, int newHeight, const QString &newBackgroundImage,
                                           int newRotation,int newFlip,bool positionsBackground,NeuroscopeView* activeView){

    videoSamplingRate = newVideoSamplingRate;
    bool newOrientation = false;
    if(rotation != newRotation || flip != newFlip) newOrientation = true;
    rotation = newRotation;
    flip = newFlip;
    backgroundImage = newBackgroundImage;
    videoWidth = newWidth;
    videoHeight = newHeight;
    drawPositionsOnBackground = positionsBackground;

    //Update the position provider
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        if(qobject_cast<PositionsProvider*>(i.value().get())){
            static_cast<PositionsProvider*>(i.value().get())->updateVideoInformation(videoSamplingRate,rotation,flip,videoWidth,videoHeight);
            break;
        }
    }

    //if a position file is open, update the sampling rate for the corresponding extension
    if(extensionSamplingRates.contains(positionFileExtension))
        extensionSamplingRates.insert(positionFileExtension,videoSamplingRate);

    if(!backgroundImage.isEmpty() || (backgroundImage.isEmpty() && drawPositionsOnBackground))
        transformedBackground = transformBackgroundImage();
    else
        transformedBackground = QImage();

    //Update the views
    if(rotation != 90 && rotation != 270){
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);
            if(view != activeView) view->updatePositionInformation(videoWidth,videoHeight,transformedBackground,newOrientation,false);
            else view->updatePositionInformation(videoWidth,videoHeight,transformedBackground,newOrientation,true);
        }
    }
    //If there is a rotation of 90 or 270 degree, the with and height have to be inverted.
    else{
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);

            if(view != activeView) view->updatePositionInformation(videoHeight,videoWidth,transformedBackground,newOrientation,false);
            else view->updatePositionInformation(videoHeight,videoWidth,transformedBackground,newOrientation,true);
        }
    }
}

QImage NeuroscopeDoc::transformBackgroundImage(bool useWhiteBackground){
    QImage image;

    //Draw the positions on the background if need it
    if(drawPositionsOnBackground){
        //Get the PositionProvider
        PositionsProvider* positionsProvider;
        QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
        while (i.hasNext()) {
            i.next();
            if(qobject_cast<PositionsProvider*>(i.value().get())){
                positionsProvider = static_cast<PositionsProvider*>(i.value().get());
                break;
            }
        }
        //Create the image with the positions
        if(useWhiteBackground){
            ImageCreator creator(*positionsProvider,videoWidth,videoHeight,"",Qt::white);
            image = creator.createImage();
        }
        else{
            ImageCreator creator(*positionsProvider,videoWidth,videoHeight,backgroundImage,dynamic_cast<NeuroscopeApp*>(parent)->getBackgroundColor());
            image = creator.createImage();
        }
    }
    else image = QImage(backgroundImage);

    if(!image.isNull()){
        //apply first the rotation and then the flip
        QImage rotatedImage = image;
        QTransform rot;
        //KDE counts clockwise, to have a counterclock-wise rotation 90 and 270 are inverted
        if(rotation == 90)
            rot.rotate(90);
        else if(rotation == 180)
            rot.rotate(180);
        else if(rotation == 270)
            rot.rotate(270);
        rotatedImage = image.transformed(rot);
        QImage flippedImage = rotatedImage;
        // 0 stands for none, 1 for vertical flip and 2 for horizontal flip.
        int flip = getFlip();
        if(flip != 0){
            bool horizontal;
            bool vertical;
            if(flip == 1){
                horizontal = false;
                vertical = true;
            }
            else{
                horizontal = true;
                vertical = false;
            }
            flippedImage = rotatedImage.mirrored(horizontal,vertical);
        }
        return flippedImage;
    }

    return image;
}


void NeuroscopeDoc::selectAllChannels(NeuroscopeView& activeView,bool editMode){
    const QList<int> channelsSelected = displayChannelsGroups.keys();

    //The new selection of channels only means for the active view
    if(editMode) {
        activeView.setSelectedChannels(channelsSelected);
    } else {
        activeView.shownChannelsUpdate(channelsSelected);
    }
}

void NeuroscopeDoc::showAllClustersExcept(ItemPalette* clusterPalette,NeuroscopeView* activeView, const QList<int> &clustersToHide){
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        const QString providerName = i.key();
        if(qobject_cast<ClustersProvider*>(i.value().get())){
            QList<int> clusterList = static_cast<ClustersProvider*>(i.value().get())->clusterIdList();
            QList<int> clustersToShow;

            if(clustersToHide.isEmpty()){
                //The new selection of clusters only means for the active view
                activeView->shownClustersUpdate(providerName,clusterList);
            }
            else{
                QList<int>::iterator clustersToAdd;
                for(clustersToAdd = clusterList.begin(); clustersToAdd != clusterList.end(); ++clustersToAdd ){
                    if(!clustersToHide.contains(*clustersToAdd))
                        clustersToShow.append(*clustersToAdd);
                }

                const QList<int>* skippedClusterIds = activeView->getClustersNotUsedForBrowsing(providerName);
                clusterPalette->selectItems(providerName,clustersToShow,*skippedClusterIds);
                //The new selection of clusters only means for the active view
                activeView->shownClustersUpdate(providerName,clustersToShow);
            }
        }
        if(clustersToHide.isEmpty()) clusterPalette->selectAllItems();
    }
}

void NeuroscopeDoc::deselectAllClusters(ItemPalette* clusterPalette,NeuroscopeView* activeView){
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();

        const QString providerName = i.key();
        if(qobject_cast<ClustersProvider*>(i.value().get())){
            QList<int> clustersToShow;
            //The new selection of clusters only means for the active view
            activeView->shownClustersUpdate(providerName,clustersToShow);
        }
    }
    clusterPalette->deselectAllItems();
}

void NeuroscopeDoc::showAllEvents(ItemPalette* eventPalette,NeuroscopeView* activeView){
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        const QString providerName = i.key();
        if(qobject_cast<EventsProvider*>(i.value().get())){
            QMap<EventDescription,int> events = static_cast<EventsProvider*>(i.value().get())->eventDescriptionIdMap();
            QList<int> eventList = events.values();
            //The new selection of events only means for the active view
            activeView->shownEventsUpdate(providerName,eventList);
        }
    }
    eventPalette->selectAllItems();
}

void NeuroscopeDoc::deselectAllEvents(ItemPalette* eventPalette,NeuroscopeView* activeView){
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        QString providerName = i.key();
        if(qobject_cast<EventsProvider*>(i.value().get())){
            QList<int> eventsToShow;
            //The new selection of events only means for the active view
            activeView->shownEventsUpdate(providerName,eventsToShow);
        }
    }
    eventPalette->deselectAllItems();
}

void NeuroscopeDoc::deselectAllChannels(NeuroscopeView& activeView,bool editMode){
    QList<int> channelsSelected;

    //The new selection of channels only means for the active view
    if(editMode) activeView.setSelectedChannels(channelsSelected);
    else activeView.shownChannelsUpdate(channelsSelected);
}

void NeuroscopeDoc::synchronize(){
    //The information for spikes detection become the same as the one for displaying the field potentials.
    channelsSpikeGroups.clear();
    spikeGroupsChannels.clear();

    QMap<int,int>::Iterator iterator;
    QMap<int,int>::ConstIterator end(displayChannelsGroups.end());
    for(iterator = displayChannelsGroups.begin(); iterator != end; ++iterator){
        //set the color for the spike group to the one for the display group.
        QColor color = channelColorList->groupColor(iterator.key());
        channelColorList->setSpikeGroupColor(iterator.key(),color);
        channelsSpikeGroups.insert(iterator.key(),iterator.value());
    }

    QMap<int, QList<int> >::Iterator iterator2;
    for(iterator2 = displayGroupsChannels.begin(); iterator2 != displayGroupsChannels.end(); ++iterator2){
        spikeGroupsChannels.insert(iterator2.key(),iterator2.value());
    }
}

qlonglong NeuroscopeDoc::recordingLength() const{
    return tracesProvider->recordingLength();
}

void NeuroscopeDoc::setNoneEditMode(NeuroscopeView* activeView){
    //Notify all the views of the modification
    //In none edit mode, the shown channels becom the selected ones.
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView){
            view->setMode(TraceView::ZOOM,false);
            //view->setSelectedChannels(view->channels());
        }
        else{
            view->setMode(TraceView::ZOOM,true);
            view->setSelectedChannels(view->channels());
        }
    }
}


NeuroscopeDoc::OpenSaveCreateReturnMessage NeuroscopeDoc::loadClusterFile(const QString &clusterUrl,NeuroscopeView* activeView){
    //Check that the selected file is a cluster file
    QString fileName = clusterUrl;
    if(fileName.indexOf(".clu") == -1)
        return INCORRECT_FILE;

    ClustersProvider* clustersProvider = new ClustersProvider(clusterUrl,datSamplingRate,samplingRate,tracesProvider->getTotalNbSamples(),clusterPosition);
    std::unique_ptr<ClustersProvider> clustersProviderGuard(clustersProvider);
    QString name = clustersProvider->getName();

    //The name should only contains digits
    if(name.contains(QRegularExpression("[^\\d]")) != 0){
        return INCORRECT_FILE;
    }

    if(providers.contains(name) && qobject_cast<ClustersProvider*>(providers[name].get())){
        return ALREADY_OPENED;
    }

    int returnStatus = clustersProvider->loadData();
    if(returnStatus == ClustersProvider::OPEN_ERROR){
        return OPEN_ERROR;
    }
    else if(returnStatus == ClustersProvider::MISSING_FILE){
        return MISSING_FILE;
    }
    else if(returnStatus == ClustersProvider::COUNT_ERROR){
        return CREATION_ERROR;
    }
    else if(returnStatus == ClustersProvider::INCORRECT_CONTENT){
        return INCORRECT_CONTENT;
    }

    lastLoadedProvider = name;
    providers.insert(name,std::shared_ptr<DataProvider>(clustersProviderGuard.release()));
    providerUrls.insert(name,clusterUrl);

    ItemColors* clusterColors = new ItemColors();
    QList<int> clustersToSkip;
    //Constructs the clusterColorList and clustersToSkip
    QList<int> clusterList = clustersProvider->clusterIdList();
    QList<int>::iterator it;
    for(it = clusterList.begin(); it != clusterList.end(); ++it){
        QColor color;
        if(*it == 1) color.setHsv(0,0,220);//Cluster 1 is always gray
        else if(*it == 0) color.setHsv(0,255,255);//Cluster 0 is always red
        else color.setHsv(static_cast<int>(fmod(static_cast<double>(*it)*7,36))*10,255,255);
        clusterColors->append(static_cast<int>(*it),color);
        clustersToSkip.append(static_cast<int>(*it));
    }

    providerItemColors.insert(name,std::shared_ptr<ItemColors>(clusterColors));


    if(displayGroupsClusterFile.isEmpty())
        //compute which cluster files give data for a given anatomical group
        computeClusterFilesMapping();

    //Informs the views than there is a new cluster provider.
    QList<int> clustersToShow;
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView) view->setClusterProvider(clustersProvider,name,clusterColors,false,clustersToShow,&displayGroupsClusterFile,&channelsSpikeGroups,peakSampleIndex - 1,nbSamples - peakSampleIndex,clustersToSkip);
        else view->setClusterProvider(clustersProvider,name,clusterColors,true,clustersToShow,&displayGroupsClusterFile,&channelsSpikeGroups,peakSampleIndex - 1,nbSamples - peakSampleIndex,clustersToSkip);
    }

    return OK;
}

NeuroscopeDoc::OpenSaveCreateReturnMessage NeuroscopeDoc::loadClusterFile(const QString &clusterUrl, QMap<EventDescription,QColor>& itemColors, const QDateTime &lastModified, bool firstFile){
    //Check that the selected file is a cluster file (should always be the case as the file has
    //already be loaded once).
    QString fileName = clusterUrl;
    if(fileName.indexOf(".clu") == -1){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical(0, tr("Error!"),tr("The requested cluster file %1 has an incorrect name, it has to be of the form baseName.n.clu or baseName.clu.n, with n a number identifier."
                                                 "Therefore will not be loaded.").arg(clusterUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return INCORRECT_FILE;
    }


    //check if the file still exist before trying to load it
    QFileInfo fileInfo = QFileInfo(clusterUrl);

    if(!fileInfo.exists()){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The file %1 does not exist anymore.").arg(clusterUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return OPEN_ERROR;
    }


    bool modified = false;
    //check if the file has been modified since the last session.
    if(fileInfo.lastModified() != lastModified) modified = true;

    ClustersProvider* clustersProvider = new ClustersProvider(clusterUrl,datSamplingRate,samplingRate,tracesProvider->getTotalNbSamples(),clusterPosition);
    std::unique_ptr<ClustersProvider> clustersProviderGuard(clustersProvider);
    QString name = clustersProvider->getName();

    //The name should only contains digits
    if(name.contains(QRegularExpression("[^\\d]")) != 0){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical(0, tr("Error!"),tr("The requested cluster file %1 has an incorrect name, it has to be of the form baseName.n.clu or baseName.clu.n, with n a number identifier. Therefore will not be loaded.").arg(clusterUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return INCORRECT_FILE;
    }

    int returnStatus = clustersProvider->loadData();
    if(returnStatus == ClustersProvider::OPEN_ERROR){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("Could not load the file %1").arg(clusterUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return OPEN_ERROR;
    }
    else if(returnStatus == ClustersProvider::MISSING_FILE){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("There is no time file (.res) corresponding to the requested file %1"
                                                  ", therefore this file will not be loaded.").arg(clusterUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return MISSING_FILE;
    } else if(returnStatus == ClustersProvider::COUNT_ERROR) {
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The number of spikes of the requested file %1 could not be determined."
                                                  " Therefore this file will not be loaded.").arg(clusterUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return CREATION_ERROR;
    } else if(returnStatus == ClustersProvider::INCORRECT_CONTENT) {
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The number of spikes read in the requested file %1 or the corresponding time file (.res) does not correspond to number of spikes computed."
                                                  " Therefore this file will not be loaded.").arg(clusterUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return INCORRECT_CONTENT;
    }

    providers.insert(name,std::shared_ptr<DataProvider>(clustersProviderGuard.release()));
    providerUrls.insert(name,clusterUrl);
    lastLoadedProvider = name;

    ItemColors* clusterColors = new ItemColors();
    //Build the clusterColorList
    QList<int> clusterList = clustersProvider->clusterIdList();
    QList<int>::iterator it;
    QList<int>::iterator end(clusterList.end());
    for(it = clusterList.begin(); it != end; ++it){
        if(itemColors.contains(QString::number(*it))){
            clusterColors->append(static_cast<int>(*it),itemColors[QString::number(*it)]);
        } else {
            modified = true;
            QColor color;
            if(*it == 1)
                color.setHsv(0,0,220);//Cluster 1 is always gray
            else if(*it == 0)
                color.setHsv(0,255,255);//Cluster 0 is always red
            else
                color.setHsv(static_cast<int>(fmod(static_cast<double>(*it)*7,36))*10,255,255);
            clusterColors->append(static_cast<int>(*it),color);
        }
    }

    providerItemColors.insert(name,std::shared_ptr<ItemColors>(clusterColors));

    if(modified == true){
        QApplication::restoreOverrideCursor();
        QMessageBox::information(0, tr("Error!"),tr("The requested file %1 has been modified since the last session,"
                                                    " therefore some session information may be lost.").arg(clusterUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
    }

    if(firstFile) {
        static_cast<NeuroscopeApp*>(parent)->createClusterPalette(name);
    } else {
        static_cast<NeuroscopeApp*>(parent)->addClusterFile(name);
    }
    return OK;
}

void NeuroscopeDoc::removeClusterFile(QString providerName,NeuroscopeView* activeView){  
    //Informs the views than the cluster provider will be removed.
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView)
            view->removeClusterProvider(providerName,false);
        else
            view->removeClusterProvider(providerName,true);
    }

    providers.remove(providerName);
    providerItemColors.remove(providerName);
    providerUrls.remove(providerName);
}

void NeuroscopeDoc::clusterColorUpdate(const QString &providerName,int clusterId,NeuroscopeView* activeView, const QColor &color){
    //Notify all the views of the modification
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView)
            view->clusterColorUpdate(color, providerName,clusterId,false);
        else
            view->clusterColorUpdate(color, providerName,clusterId,true);
    }

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void NeuroscopeDoc::setClusterPosition(int position){
    clusterPosition = position;
    QMap<QString,QString>::Iterator iterator;
    for(iterator = providerUrls.begin(); iterator != providerUrls.end(); ++iterator){
        DataProvider* provider = providers[iterator.key()].get();
        if(qobject_cast<ClustersProvider*>(provider))
            static_cast<ClustersProvider*>(provider)->setClusterPosition(position);
    }
}

NeuroscopeDoc::OpenSaveCreateReturnMessage NeuroscopeDoc::loadEventFile(const QString &eventUrl,NeuroscopeView*activeView){
    //Check that the selected file is a event file
    QString fileName = eventUrl;
    if(fileName.indexOf(".evt") == -1)
        return INCORRECT_FILE;

    EventsProvider* eventsProvider = new EventsProvider(eventUrl,samplingRate,eventPosition);
    std::unique_ptr<EventsProvider> eventsProviderGuard(eventsProvider);
    QString name = eventsProvider->getName();

    //The name should contains 3 characters with at least one none digit character.
    if(name.length() != 3 || name.contains(QRegularExpression("\\d{3}"))){
        return INCORRECT_FILE;
    }

    if(providers.contains(name) && qobject_cast<EventsProvider*>(providers[name].get())){
        return ALREADY_OPENED;
    }

    int returnStatus = eventsProvider->loadData();
    if(returnStatus == EventsProvider::OPEN_ERROR){
        return OPEN_ERROR;
    }
    else if(returnStatus == EventsProvider::COUNT_ERROR){
        return CREATION_ERROR;
    }
    else if(returnStatus == EventsProvider::INCORRECT_CONTENT){
        return INCORRECT_CONTENT;
    }

    lastLoadedProvider = name;
    lastEventProviderGridX = eventsProvider->getDescriptionLength();
    providers.insert(name,std::shared_ptr<DataProvider>(eventsProviderGuard.release()));
    providerUrls.insert(name,eventUrl);

    ItemColors* eventColors = new ItemColors();
    QList<int> eventsToSkip;
    //Constructs the eventColorList and eventsToSkip
    //An id is assign to each event, this id will be used internally in NeuroScope and in the session file.
    QMap<EventDescription,int> eventMap = eventsProvider->eventDescriptionIdMap();
    QMap<EventDescription,int>::Iterator it;
    for(it = eventMap.begin(); it != eventMap.end(); ++it){
        QColor color;
        color.setHsv(static_cast<int>(fmod(static_cast<double>(it.value())*7,36))*10,255,255);
        eventColors->append(static_cast<int>(it.value()),static_cast<QString>(it.key()),color);
        eventsToSkip.append(static_cast<int>(it.value()));
    }

    providerItemColors.insert(name,std::shared_ptr<ItemColors>(eventColors));

    //Install the connections with the provider
    connect(eventsProvider, &EventsProvider::newEventDescriptionCreated,this, &NeuroscopeDoc::slotNewEventDescriptionCreated);
    connect(eventsProvider, &EventsProvider::eventDescriptionRemoved,this, &NeuroscopeDoc::slotEventDescriptionRemoved);

    //Informs the views than there is a new event provider.
    QList<int> eventsToShow;
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);

        if(view != activeView) view->setEventProvider(eventsProvider,name,eventColors,false,eventsToShow,eventsToSkip);
        else view->setEventProvider(eventsProvider,name,eventColors,true,eventsToShow,eventsToSkip);
    }

    return OK;
}

NeuroscopeDoc::OpenSaveCreateReturnMessage NeuroscopeDoc::loadEventFile(const QString &eventUrl,QMap<EventDescription,QColor>& itemColors, const QDateTime& lastModified,bool firstFile){
    //Check that the selected file is a event file (should always be the case as the file has
    //already be loaded once).
    QString fileName = eventUrl;
    if(fileName.indexOf(".evt") == -1){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The requested event file %1 has an incorrect name, it has to be of the form baseName.id.evt or baseName.evt.id (with id a 3 character identifier). Therefore it will not be loaded.").arg(eventUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return INCORRECT_FILE;
    }

    //check if the file still exist before trying to load it
    QFileInfo fileInfo = QFileInfo(eventUrl);

    if(!fileInfo.exists()){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The file %1 does not exist anymore.").arg(eventUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return OPEN_ERROR;
    }

    bool modified = false;
    if(fileInfo.lastModified() != lastModified) modified = true;

    EventsProvider* eventsProvider = new EventsProvider(eventUrl,samplingRate,eventPosition);
    std::unique_ptr<EventsProvider> eventsProviderGuard(eventsProvider);
    QString name = eventsProvider->getName();

    //The name should be of 3 characters length with at least one none digit character.
    if(name.length() != 3 || name.contains(QRegularExpression("\\d{3}"))){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The requested event file %1 has an incorrect name, it has to be of the form baseName.id.evt or baseName.evt.id (with id a 3 character identifier). Therefore it will not be loaded.").arg(eventUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return INCORRECT_FILE;
    }

    int returnStatus = eventsProvider->loadData();

    if(returnStatus == EventsProvider::OPEN_ERROR){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("Could not load the file %1").arg(eventUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return OPEN_ERROR;
    }
    else if(returnStatus == EventsProvider::COUNT_ERROR){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The number of events of the requested file %1 could not be determined. Therefore this file will not be loaded.").arg(eventUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return CREATION_ERROR;
    }
    else if(returnStatus == EventsProvider::INCORRECT_CONTENT){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The content of the requested file %1 is incorrect. Therefore this file will not be loaded.").arg(eventUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return INCORRECT_CONTENT;
    }

    providers.insert(name,std::shared_ptr<DataProvider>(eventsProviderGuard.release()));
    providerUrls.insert(name,eventUrl);
    lastLoadedProvider = name;
    lastEventProviderGridX = eventsProvider->getDescriptionLength();

    //Buil the eventColors
    ItemColors* eventColors = new ItemColors();
    QMap<EventDescription,int> eventMap = eventsProvider->eventDescriptionIdMap();
    //if possible, use the data from the session file to build the eventColorList.
    //The iterator gives the keys sorted.
    //An id is assign to each event, this id will be used internally in NeuroScope and in the session file.
    QMap<EventDescription,int>::Iterator it;
    for(it = eventMap.begin(); it != eventMap.end(); ++it){
        if(itemColors.contains(it.key())){
            eventColors->append(static_cast<int>(it.value()),static_cast<QString>(it.key()),itemColors[it.key()]);
        }
        else{
            modified = true;
            QColor color;
            color.setHsv(static_cast<int>(fmod(static_cast<double>(it.value())*7,36))*10,255,255);
            eventColors->append(static_cast<int>(it.value()),static_cast<QString>(it.key()),color);
        }
    }

    providerItemColors.insert(name,std::shared_ptr<ItemColors>(eventColors));

    if(modified == true){
        QApplication::restoreOverrideCursor();
        QMessageBox::information(0, tr("Error!"),tr("The requested file %1 has been modified since the last session,"
                                                    " therefore some session information may be lost.").arg(eventUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
    }

    //Install the connections with the provider
    connect(eventsProvider, &EventsProvider::newEventDescriptionCreated,this, &NeuroscopeDoc::slotNewEventDescriptionCreated);
    connect(eventsProvider, &EventsProvider::eventDescriptionRemoved,this, &NeuroscopeDoc::slotEventDescriptionRemoved);

    if(firstFile) dynamic_cast<NeuroscopeApp*>(parent)->createEventPalette(name);
    else dynamic_cast<NeuroscopeApp*>(parent)->addEventFile(name);

    return OK;
}

void NeuroscopeDoc::removeEventFile(const QString& providerName,NeuroscopeView* activeView,bool lastFile){
    //Informs the views than the event provider will be removed.
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);

        if(view != activeView)
            view->removeEventProvider(providerName,false,lastFile);
        else
            view->removeEventProvider(providerName,true,lastFile);
    }

    providers.remove(providerName);
    providerItemColors.remove(providerName);
    providerUrls.remove(providerName);
}

void NeuroscopeDoc::eventColorUpdate(const QColor &color, const QString& providerName,int eventId,NeuroscopeView* activeView){
    //Notify all the views of the modification
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);

        if(view != activeView)
            view->eventColorUpdate(color, providerName,eventId,false);
        else
            view->eventColorUpdate(color, providerName,eventId,true);
    }

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void NeuroscopeDoc::setEventPosition(int position){
    eventPosition = position;
    QMap<QString,QString>::Iterator iterator;
    for(iterator = providerUrls.begin(); iterator != providerUrls.end(); ++iterator){
        DataProvider* provider = providers[iterator.key()].get();
        if(qobject_cast<EventsProvider*>(provider)) static_cast<EventsProvider*>(provider)->setEventPosition(position);
    }
}

void NeuroscopeDoc::eventModified(const QString& providerName,int selectedEventId,double time,double newTime,NeuroscopeView* activeView){
    //clear the undo/redo data of all the event providers except providerName
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        QString name = i.key();
        if(qobject_cast<EventsProvider*>(i.value().get()) && name != providerName){
            static_cast<EventsProvider*>(i.value().get())->clearUndoRedoData();
        }
    }

    //Informs the views than an event has been modified.
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);

        if(view != activeView)
            view->updateEvents(providerName,selectedEventId,time,newTime,false);
    }

    //Prepare the undo/redo mechanism
    undoRedoProviderName = providerName;
    undoRedoEventId = selectedEventId;
    undoRedoEventTime = time;
    modifiedEventTime = newTime;
}


void NeuroscopeDoc::eventRemoved(const QString& providerName,int selectedEventId,double time,NeuroscopeView* activeView){
    //clear the undo/redo data of all the event providers except providerName
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        QString name = i.key();
        if(qobject_cast<EventsProvider*>(i.value().get()) && name != providerName){
            static_cast<EventsProvider*>(i.value().get())->clearUndoRedoData();
        }
    }

    //Informs the views than an event has been removed.
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView) view->updateEventsAfterRemoval(providerName,selectedEventId,time,false);
        else view->updateEventsAfterRemoval(providerName,selectedEventId,time,true);
    }

    //Prepare the undo/redo mechanism
    undoRedoProviderName = providerName;
    undoRedoEventId = selectedEventId;
    undoRedoEventTime = time;
    modifiedEventTime = -1;
}


void NeuroscopeDoc::eventAdded(const QString &providerName,const QString &addEventDescription,double time,NeuroscopeView* activeView){
    int addedEventId = 0;

    //clear the undo/redo data of all the event providers except providerName and lookup for the selectedEventId
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        QString name = i.key();
        if(qobject_cast<EventsProvider*>(i.value().get()) && name != providerName){
            static_cast<EventsProvider*>(i.value().get())->clearUndoRedoData();
        }
        else if(qobject_cast<EventsProvider*>(i.value().get()) && name == providerName){
            QMap<EventDescription,int> eventMap = static_cast<EventsProvider*>(i.value().get())->eventDescriptionIdMap();
            addedEventId = eventMap[addEventDescription];
        }
    }

    //Informs the views than an event has been added only if the added event in not of a new type.
    //In that case the views have already be informed by a call to updateSelectedEventsIds (via slotNewEventDescriptionCreated)
    if(!newEventDescriptionCreated){
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);

            if(view != activeView)
                view->updateEventsAfterAddition(providerName,addedEventId,time,false);
            else
                view->updateEventsAfterAddition(providerName,addedEventId,time,true);

        }
    }
    else newEventDescriptionCreated = false;


    //Update the event palette
    ItemPalette* eventPalette = static_cast<NeuroscopeApp*>(parent)->getEventPalette();
    const QList<int>* selectedEvents = activeView->getSelectedEvents(providerName);
    const QList<int>* skippedEvents = activeView->getEventsNotUsedForBrowsing(providerName);
    eventPalette->selectItems(providerName,*selectedEvents,*skippedEvents);

    //Prepare the undo/redo mechanism
    undoRedoProviderName = providerName;
    undoRedoEventId = addedEventId;
    undoRedoEventTime = time;
    modifiedEventTime = -1;
}

void NeuroscopeDoc::undo(NeuroscopeView* activeView){
    float time = modifiedEventTime;
    modifiedEventTime = undoRedoEventTime;
    undoRedoEventTime = time;

    static_cast<EventsProvider*>(providers[undoRedoProviderName].get())->undo();
    newEventDescriptionCreated = false;
    if(undoRedoEventTime != -1){
        //Informs the views than an event has been modified.
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);

            if(view != activeView) view->updateEvents(undoRedoProviderName,undoRedoEventId,undoRedoEventTime,modifiedEventTime,false);
            else view->updateEvents(undoRedoProviderName,undoRedoEventId,undoRedoEventTime,modifiedEventTime,true);
        }
    }
    else{
        //Informs the views than an event has been added back (event previously removed) or added (event previously removed).
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);
            if(view != activeView)
                view->updateEvents(undoRedoProviderName,undoRedoEventId,modifiedEventTime,false);
            else
                view->updateEvents(undoRedoProviderName,undoRedoEventId,modifiedEventTime,true);
        }
    }
}

void NeuroscopeDoc::redo(NeuroscopeView* activeView){
    float time = modifiedEventTime;
    modifiedEventTime = undoRedoEventTime;
    undoRedoEventTime = time;

    static_cast<EventsProvider*>(providers[undoRedoProviderName].get())->redo();
    newEventDescriptionCreated = false;
    if(modifiedEventTime != -1){
        //Informs the views than an event has been modified.
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);
            if(view != activeView) view->updateEvents(undoRedoProviderName,undoRedoEventId,undoRedoEventTime,modifiedEventTime,false);
            else view->updateEvents(undoRedoProviderName,undoRedoEventId,undoRedoEventTime,modifiedEventTime,true);
        }
    }
    else{
        //Informs the views than an event has been added back (event previously removed) or removed (event previously added).
        for(int i = 0; i<viewList.count(); ++i) {
            NeuroscopeView* view = viewList.at(i);
            if(view != activeView) view->updateEvents(undoRedoProviderName,undoRedoEventId,undoRedoEventTime,false);
            else view->updateEvents(undoRedoProviderName,undoRedoEventId,undoRedoEventTime,true);
        }
    }
}

QList<EventDescription> NeuroscopeDoc::eventIds(const QString &providerName){
    QMap<EventDescription,int> eventMap;

    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();

        QString name = i.key();
        if(qobject_cast<EventsProvider*>(i.value().get()) && name == providerName){
            eventMap = static_cast<EventsProvider*>(i.value().get())->eventDescriptionIdMap();
            break;
        }
    }
    return eventMap.keys();
}

void NeuroscopeDoc::slotNewEventDescriptionCreated(const QString &providerName,QMap<int,int> oldNewEventIds,QMap<int,int> newOldEventIds, const QString& eventDescriptionAdded){
    newEventDescriptionCreated = true;
    EventsProvider* eventsProvider = static_cast<EventsProvider*>(providers[providerName].get());

    //Constructs the new eventColorList
    //An id is assign to each event, this id will be used internally in NeuroScope and in the session file.
    ItemColors* eventColors = new ItemColors();
    QMap<EventDescription,int> eventMap = eventsProvider->eventDescriptionIdMap();
    ItemColors* currentEventColors = providerItemColors[providerName].get();
    int addedEventId = eventMap[EventDescription(eventDescriptionAdded)];
    QMap<EventDescription,int>::Iterator it;
    for(it = eventMap.begin(); it != eventMap.end(); ++it){
        //use the current color
        if(it.key() != eventDescriptionAdded){
            QColor color = currentEventColors->color(newOldEventIds[static_cast<int>(it.value())]);
            eventColors->append(static_cast<int>(it.value()),static_cast<QString>(it.key()),color);
        }
        else{
            QColor color;
            if(eventDescriptionAdded == removedDescription.first){
                color = QColor(removedDescription.second);
            }
            else color.setHsv(static_cast<int>(fmod(static_cast<double>(it.value())*7,36))*10,255,255);
            eventColors->append(static_cast<int>(it.value()),static_cast<QString>(it.key()),color);
        }
    }

    currentEventColors->removeAll();
    for(it = eventMap.begin(); it != eventMap.end(); ++it){
        QColor color = eventColors->color(static_cast<int>(it.value()));
        currentEventColors->append(static_cast<int>(it.value()),static_cast<QString>(it.key()),color);
    }


    //Update the event palette
    ItemPalette* eventPalette = static_cast<NeuroscopeApp*>(parent)->getEventPalette();
    eventPalette->removeGroup(providerName);
    eventPalette->createItemList(currentEventColors,providerName,eventsProvider->getDescriptionLength());
    eventPalette->selectGroup(providerName);

    //Informs the views than the event ids have changed.
    NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView)
            view->updateSelectedEventsIds(providerName,oldNewEventIds,addedEventId,false,true);
        else
            view->updateSelectedEventsIds(providerName,oldNewEventIds,addedEventId,true,true);
    }

    //Get the active view and update the eventPalette with the selected events.
    const QList<int>* selectedEvents = activeView->getSelectedEvents(providerName);
    const QList<int>* skippedEvents = activeView->getEventsNotUsedForBrowsing(providerName);
    eventPalette->selectItems(providerName,*selectedEvents,*skippedEvents);
}

void NeuroscopeDoc::slotEventDescriptionRemoved(const QString &providerName,QMap<int,int> oldNewEventIds,QMap<int,int> newOldEventIds,int eventIdToRemove, const QString &eventDescriptionToRemove){
    EventsProvider* eventsProvider = static_cast<EventsProvider*>(providers[providerName].get());

    //Constructs the new eventColorList
    ItemColors* eventColors = new ItemColors();
    QMap<EventDescription,int> eventMap = eventsProvider->eventDescriptionIdMap();
    ItemColors* currentEventColors = providerItemColors[providerName].get();

    removedDescription.first = eventDescriptionToRemove;
    removedDescription.second = currentEventColors->color(eventIdToRemove).name();

    QMap<EventDescription,int>::Iterator it;
    for(it = eventMap.begin(); it != eventMap.end(); ++it){
        //use the current color
        QColor color = currentEventColors->color(newOldEventIds[static_cast<int>(it.value())]);
        eventColors->append(static_cast<int>(it.value()),static_cast<QString>(it.key()),color);
    }

    currentEventColors->removeAll();
    for(it = eventMap.begin(); it != eventMap.end(); ++it){
        QColor color = eventColors->color(static_cast<int>(it.value()));
        currentEventColors->append(static_cast<int>(it.value()),static_cast<QString>(it.key()),color);
    }


    //Update the event palette
    ItemPalette* eventPalette = static_cast<NeuroscopeApp*>(parent)->getEventPalette();
    eventPalette->removeGroup(providerName);
    eventPalette->createItemList(currentEventColors,providerName,eventsProvider->getDescriptionLength());
    eventPalette->selectGroup(providerName);

    //Informs the views than the event ids have changed.
    NeuroscopeView* activeView = dynamic_cast<NeuroscopeApp*>(parent)->activeView();
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView) view->updateSelectedEventsIds(providerName,oldNewEventIds,eventIdToRemove,false,false);
        else view->updateSelectedEventsIds(providerName,oldNewEventIds,eventIdToRemove,true,false);
    }
    //Get the active view and update the eventPalette with the selected events.
    const QList<int>* selectedEvents = activeView->getSelectedEvents(providerName);
    const QList<int>* skippedEvents = activeView->getEventsNotUsedForBrowsing(providerName);
    eventPalette->selectItems(providerName,*selectedEvents,*skippedEvents);
}

NeuroscopeDoc::OpenSaveCreateReturnMessage NeuroscopeDoc::createEventFile(const QString &eventUrl,NeuroscopeView*activeView){
    //Check that the selected file is a event file name
    const QString fileName = eventUrl;
    if(fileName.indexOf(QLatin1String(".evt")) == -1)
        return INCORRECT_FILE;

    EventsProvider* eventsProvider = new EventsProvider(eventUrl,samplingRate,eventPosition);
    std::unique_ptr<EventsProvider> eventsProviderGuard(eventsProvider);
    const QString name = eventsProvider->getName();

    //The name should be of 3 characters length with at least one none digit character.
    if(name.length() != 3 || name.contains(QRegularExpression("\\d{3}"))){
        return INCORRECT_FILE;
    }

    if(providers.contains(name)){
        return ALREADY_OPENED;
    }

    lastLoadedProvider = name;
    eventsProvider->initializeEmptyProvider();
    lastEventProviderGridX = eventsProvider->getDescriptionLength();
    providers.insert(name,std::shared_ptr<DataProvider>(eventsProviderGuard.release()));
    providerUrls.insert(name,eventUrl);

    ItemColors* eventColors = new ItemColors();
    providerItemColors.insert(name,std::shared_ptr<ItemColors>(eventColors));

    //Install the connections with the provider
    connect(eventsProvider, &EventsProvider::newEventDescriptionCreated,this, &NeuroscopeDoc::slotNewEventDescriptionCreated);
    connect(eventsProvider, &EventsProvider::eventDescriptionRemoved,this, &NeuroscopeDoc::slotEventDescriptionRemoved);

    //Informs the views than there is a new event provider.
    QList<int> eventsToShow;
    QList<int> eventsToSkip;
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);

        if(view != activeView)
            view->setEventProvider(eventsProvider,name,eventColors,false,eventsToShow,eventsToSkip);
        else
            view->setEventProvider(eventsProvider,name,eventColors,true,eventsToShow,eventsToSkip);
    }

    return OK;

}

NeuroscopeDoc::OpenSaveCreateReturnMessage NeuroscopeDoc::loadPositionFile(const QString &url, NeuroscopeView* activeView){
    //get the sampling rate for the given position file extension, if there is none already set, use the default
    QString positionFileName = url;
    QStringList fileParts = positionFileName.split(".", Qt::SkipEmptyParts);
    if(fileParts.count() < 2) return INCORRECT_FILE;
    positionFileExtension = fileParts[fileParts.count() - 1];

    if(extensionSamplingRates.contains(positionFileExtension)) videoSamplingRate = extensionSamplingRates[positionFileExtension];
    else extensionSamplingRates.insert(positionFileExtension,videoSamplingRate);

    PositionsProvider* positionsProvider = new PositionsProvider(url,videoSamplingRate,videoWidth,videoHeight,rotation,flip);
    std::unique_ptr<PositionsProvider> positionsProviderGuard(positionsProvider);
    QString name = positionsProvider->getName();
    if(providers.contains(name)){
        return ALREADY_OPENED;
    }

    int returnStatus = positionsProvider->loadData();
    if(returnStatus == PositionsProvider::OPEN_ERROR){
        return OPEN_ERROR;
    }

    lastLoadedProvider = name;
    providers.insert(name,std::shared_ptr<DataProvider>(positionsProviderGuard.release()));
    providerUrls.insert(name,url);
    positionFileOpenOnce = true;

    if(!backgroundImage.isEmpty() || (backgroundImage.isEmpty() && drawPositionsOnBackground))
        transformedBackground = transformBackgroundImage();

    //Informs the views than there is a new position provider.
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view == activeView){
            if(rotation != 90 && rotation != 270)
                view->addPositionView(positionsProvider,transformedBackground,dynamic_cast<NeuroscopeApp*>(parent)->getBackgroundColor(),videoWidth,videoHeight);
            //If there is a rotation of 90 or 270 degree, the with and height have to be inverted.
            else
                view->addPositionView(positionsProvider,transformedBackground,dynamic_cast<NeuroscopeApp*>(parent)->getBackgroundColor(),videoHeight,videoWidth);
        }
    }
    return OK;
}

NeuroscopeDoc::OpenSaveCreateReturnMessage NeuroscopeDoc::loadPositionFile(const QString& fileUrl) {
    //get the sampling rate for the given position file extension, if there is none already set, use the default
    QString positionUrl = fileUrl;
    QString positionFileName = positionUrl;
    QStringList fileParts = positionFileName.split(QLatin1String("."), Qt::SkipEmptyParts);
    if(fileParts.count() < 2)
        return INCORRECT_FILE;
    positionFileExtension = fileParts[fileParts.count() - 1];

    //check if the file still exist before trying to load it
    QFileInfo fileInfo = QFileInfo(fileUrl);

    if(!fileInfo.exists()){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (0, tr("Error!"),tr("The file %1 does not exist anymore.").arg(fileUrl));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return OPEN_ERROR;
    }

    if(extensionSamplingRates.contains(positionFileExtension)) videoSamplingRate = extensionSamplingRates[positionFileExtension];
    else extensionSamplingRates.insert(positionFileExtension,videoSamplingRate);

    PositionsProvider* positionsProvider = new PositionsProvider(fileUrl,videoSamplingRate,videoWidth,videoHeight,rotation,flip);
    std::unique_ptr<PositionsProvider> positionsProviderGuard(positionsProvider);
    QString name = positionsProvider->getName();

    int returnStatus = positionsProvider->loadData();
    if(returnStatus == PositionsProvider::OPEN_ERROR){
        return OPEN_ERROR;
    }

    lastLoadedProvider = name;
    providers.insert(name,std::shared_ptr<DataProvider>(positionsProviderGuard.release()));
    providerUrls.insert(name,fileUrl);
    positionFileOpenOnce = true;

    return OK;
}

void NeuroscopeDoc::addPositionView(NeuroscopeView* activeView,const QColor& backgroundColor){
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        if(qobject_cast<PositionsProvider*>(i.value().get())){
            if(rotation != 90 && rotation != 270)
                activeView->addPositionView(static_cast<PositionsProvider*>(i.value().get()),transformedBackground,
                                            backgroundColor,videoWidth,videoHeight);

            //If there is a rotation of 90 or 270 degree, the with and height have to be inverted.
            else activeView->addPositionView(static_cast<PositionsProvider*>(i.value().get()),transformedBackground,
                                             backgroundColor,videoHeight,videoWidth);
            break;
        }
    }
}


void NeuroscopeDoc::removePositionFile(NeuroscopeView* activeView){
    QString name;
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        name = i.key();
        if(qobject_cast<PositionsProvider*>(i.value().get()))
            break;
    }

    //Informs the views than the position provider will be removed.
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        if(view != activeView) view->removePositionProvider(name,false);
        else view->removePositionProvider(name,true);
    }

    providers.remove(name);
    providerUrls.remove(name);
}

void NeuroscopeDoc::setDefaultPositionInformation(double videoSamplingRate, int width, int height, const QString &backgroundImage,
                                                  int rotation,int flip,bool positionsBackground){

    videoSamplingRateDefault = videoSamplingRate;
    videoWidthDefault = width;
    videoHeightDefault = height;
    backgroundImageDefault = backgroundImage;
    rotationDefault = rotation;
    flipDefault = flip;
    drawPositionsOnBackgroundDefault = positionsBackground;

    //Update the current values if no position file is currently opened
    bool exists = false;
    QHashIterator<QString, std::shared_ptr<DataProvider>> i(providers);
    while (i.hasNext()) {
        i.next();
        if(qobject_cast<PositionsProvider*>(i.value().get())){
            exists = true;
            break;
        }
    }
    if(!exists){
        this->videoSamplingRate = videoSamplingRate;
        this->rotation = rotation;
        this->flip = flip;
        this->backgroundImage = backgroundImage;
        this->videoWidth = width;
        this->videoHeight = height;
        drawPositionsOnBackground = positionsBackground;
    }
}

void NeuroscopeDoc::updateSkippedChannelColors(bool whiteBackground, const QColor &backgroundColor){
    QColor color;
    if(whiteBackground) color = Qt::white;
    else color = backgroundColor;
    skipStatus = displayChannelPalette.getSkipStatus();
}

void NeuroscopeDoc::updateSkipStatus(){
    QList<int> skippedChannels;
    skipStatus = displayChannelPalette.getSkipStatus();
    QMap<int,bool>::const_iterator iterator;
    for(iterator = skipStatus.begin(); iterator != skipStatus.end(); ++iterator) {
        if(iterator.value()) {
            skippedChannels.append(iterator.key());
        }
    }

    //Informs the views than the Skip Status has changed.
    for(int i = 0; i<viewList.count(); ++i) {
        NeuroscopeView* view = viewList.at(i);
        view->updateSkipStatus(skippedChannels);
    }
}

void NeuroscopeDoc::setDefaultOffsets(NeuroscopeView* activeView){
    channelDefaultOffsets.clear();
    const QList<int>& offsets = activeView->getChannelOffset();
    for(int i = 0; i < channelNb; ++i)
        channelDefaultOffsets.insert(i,offsets[i]);
}

void NeuroscopeDoc::resetDefaultOffsets(){
    channelDefaultOffsets.clear();
    for(int i = 0; i < channelNb; ++i)
        channelDefaultOffsets.insert(i,0);
}

bool NeuroscopeDoc::isCurrentFileAdatFile() const{
    if(extension == "dat")
        return true;
    else
        return false;
}

QImage NeuroscopeDoc::getWhiteTrajectoryBackground() {
    if(!drawPositionsOnBackground)
        return QImage();
    return transformBackgroundImage(true);
}

// ---------------------------------------------------------------------------
// YAML reader overloads — delegate to identical implementations
// ---------------------------------------------------------------------------

void NeuroscopeDoc::loadDocumentInformation(NeuroscopeYamlReader reader){
    int resolutionRead = reader.getResolution();
    if(resolutionRead != 0) resolution = resolutionRead;
    int channelNbRead = reader.getNbChannels();
    if(channelNbRead != 0) channelNb = channelNbRead;
    double datSamplingRateRead = reader.getSamplingRate();
    if(datSamplingRateRead != 0) datSamplingRate =  datSamplingRateRead;
    upsamplingRate = reader.getUpsamplingRate();
    double eegSamplingRateRead = reader.getLfpInformation();
    if(eegSamplingRateRead != 0) eegSamplingRate = eegSamplingRateRead;
    //the sampling rate for the video is store in the section file extension/sampling rate
    int videoWidthRead = reader.getVideoWidth();
    if(videoWidthRead != 0) videoWidth = videoWidthRead;
    int videoHeightRead = reader.getVideoHeight();
    if(videoHeightRead != 0) videoHeight = videoHeightRead;
    drawPositionsOnBackground = reader.getTrajectory();

    //The background image information is stored in the parameter file starting with the version 1.2.3
    if(reader.getType() == NeuroscopeYamlReader::PARAMETER){
        if(reader.getBackgroundImage() != "-")
            backgroundImage = reader.getBackgroundImage();

        if(!backgroundImage.isEmpty()){
            QFileInfo fileInfo = QFileInfo(backgroundImage);
            if(!fileInfo.exists()){
                QString imageUrl(backgroundImage);
                QString fileName = QFileInfo(imageUrl).fileName();
                imageUrl = docUrl + QDir::separator() + fileName;
                backgroundImage = QFileInfo(imageUrl).absolutePath();
            }
        }
    }

    //The background image information for the trace view is stored in the parameter file starting with the version 1.3.4
    if(reader.getType() == NeuroscopeYamlReader::PARAMETER){

        if(reader.getTraceBackgroundImage() != "-")
            traceBackgroundImage = reader.getTraceBackgroundImage();

        if(!traceBackgroundImage.isEmpty()){
            QFileInfo fileInfo = QFileInfo(traceBackgroundImage);
            if(!fileInfo.exists()){
                QString imageUrl = traceBackgroundImage;
                QString fileName = QFileInfo(imageUrl).fileName();
                imageUrl = docUrl + QDir::separator() + fileName;
                traceBackgroundImage = QFileInfo(imageUrl).absolutePath();
            }
        }
    }


    if(reader.getVoltageRange() != 0) voltageRange = reader.getVoltageRange();
    //Neuroscope for the moment uses a unique amplification for all the channels
    if(reader.getAmplification() != 0) amplification = reader.getAmplification();
    // offset 0 is a real value, not "absent": testing != 0 let a non-zero
    // offset preference replace it, and the save on close wrote that back.
    if(reader.hasOffset()) initialOffset = reader.getOffset();

    acquisitionGain = static_cast<int>(0.5 +
                                       static_cast<float>(pow(static_cast<double>(2),static_cast<double>(resolution))
                                                          / static_cast<float>(voltageRange * 1000))
                                       * amplification);

    reader.getAnatomicalDescription(channelNb,displayChannelsGroups,displayGroupsChannels,skipStatus);

    if(displayGroupsChannels.contains(0))
        spikeGroupsChannels.insert(0,displayGroupsChannels[0]);
    reader.getSpikeDescription(channelNb,channelsSpikeGroups,spikeGroupsChannels);

    //compute which cluster files give data for a given anatomical group
    computeClusterFilesMapping();

    //Build the channelColorList
    //the checkColors will be used that their is a color information for each channel.
    QList<int> checkColors;
    for(int i = 0; i < channelNb; ++i) checkColors.append(i);
    QList<ChannelDescription> colorsList = reader.getChannelDescription();
    if(!colorsList.isEmpty()){
        QList<ChannelDescription>::iterator colorIterator;
        for(colorIterator = colorsList.begin(); colorIterator != colorsList.end(); ++colorIterator){
            int channelId = static_cast<ChannelDescription>(*colorIterator).getId();
            int removed = checkColors.removeAll(channelId);
            //it is a duplicate
            if(removed ==0)
                continue;
            QColor color = static_cast<ChannelDescription>(*colorIterator).getColor();
            QColor groupColor = static_cast<ChannelDescription>(*colorIterator).getGroupColor();
            QColor spikeGroupColor = static_cast<ChannelDescription>(*colorIterator).getSpikeGroupColor();
            channelColorList->append(channelId,color,groupColor,spikeGroupColor);
        }
        //if a channel does not have color information, set the default (everything to blue)
        if(!checkColors.isEmpty()){
            QColor color;
            color.setHsv(210,255,255);
            for(int i = 0; i < channelNb; ++i){
                if(!channelColorList->contains(i)){
                    channelColorList->insert(i,i,color,color,color);
                }
            }
        }
    }
    //if no color are available in the file, set the default (everything to blue)
    else{
        QColor color;
        color.setHsv(210,255,255);
        for(int i = 0; i < channelNb; ++i){
            channelColorList->append(i,color);
        }
    }

    //Build the list of channel default offsets
    reader.getChannelDefaultOffset(channelDefaultOffsets);
    //if no default offset are available in the file, set the default offset to 0
    if(channelDefaultOffsets.isEmpty()){
        for(int i = 0; i < channelNb; ++i)
            channelDefaultOffsets.insert(i,0);
    }
    //if a channel does not have a default offset, assign it the value 0
    if(channelDefaultOffsets.size() != channelNb){
        for(int i = 0; i < channelNb; ++i){
            if(!channelDefaultOffsets.contains(i))
                channelDefaultOffsets.insert(i,0);
        }
    }

    if(reader.getScreenGain() != 0)
        screenGain = reader.getScreenGain();
    gain = static_cast<int>(0.5 + screenGain * acquisitionGain);

    //For the moment Neuroscope stores it own values for the nbSamples and the peakSampleIndex inside the specific neuroscope tag.
    //Therefore Neuroscope uses the same values for all the groups
    //If the data do not exist in the session file a zero is return by the reader.

    //Old way: the nbSamples and peakSampleIndex are given directly
    //New way: the nbSamples and peakSampleIndex are given in time. The sampling rate is used to compute the information.

    //If no upsampling exists <=> Old way
    if(upsamplingRate == 0){
        //the upsampling is set to the sampling rate.
        upsamplingRate = datSamplingRate;
        int nbSamplesRead = reader.getNbSamples();
        int peakSampleIndexRead = reader.getPeakSampleIndex();
        if(nbSamplesRead != 0) nbSamples = nbSamplesRead;
        if(peakSampleIndexRead != 0) peakSampleIndex = peakSampleIndexRead;
    } else {
        float waveformLengthRead = reader.getWaveformLength();
        float indexLengthRead = reader.getPeakSampleLength();
        if(waveformLengthRead != 0) waveformLength = waveformLengthRead;
        if(indexLengthRead != 0) indexLength = indexLengthRead;

        //Compute the number of samples using the datSamplingRate.
        nbSamples = static_cast<int>(static_cast<float>(datSamplingRate / 1000) * waveformLength);

        //Compute the peak index using the datSamplingRate.
        peakSampleIndex = static_cast<int>(static_cast<float>(datSamplingRate / 1000) * indexLength);
    }
}


template<typename SessionReader>
void NeuroscopeDoc::loadSession(SessionReader reader){
    //Get the file video information
    if(reader.getRotation() != 0) {
        rotation = reader.getRotation();
    }
    if(reader.getFlip() != 0) {
        flip = reader.getFlip();
    }

    QList<SessionFile> filesToLoad = reader.getFilesToLoad();
    QStringList loadedClusterFiles;
    QStringList loadedEventFiles;
    QString loadedPositionFile;
    QMap< QString, QMap<EventDescription,int> > loadedEventItems;

    //Get the displays information
    QList<DisplayInformation> displayList = reader.getDisplayInformation();

    bool first = true;
    for (const DisplayInformation& di : displayList) {
		  QList<int> offsets;
        QList<int> channelGains;
        QList<int>* channelsToDisplay = new QList<int>();
        QList<int> selectedChannels;
        bool verticalLines = false;
        bool raster = false;
        bool waveforms = false;
        bool multipleColumns = false;

        //Get the information store in DisplayInformation
        DisplayInformation::mode presentationMode = di.getMode();
        bool autocenterChannels = di.getAutocenterChannels();
        long startTime = di.getStartTime();
        long duration = di.getTimeWindow();
        bool greyMode = di.getGreyScale();
        QList<DisplayInformation::spikeDisplayType> spikeDisplayTypes = di.getSpikeDisplayTypes();
        int rasterHeight = di.getRasterHeight();
        QMap<QString, QList<int> > selectedClusters = di.getSelectedClusters();
        //An id has been assigned to each event, this id will be used internally in NeuroScope and in the session file.
        QMap<QString, QList<int> > selectedEvents = di.getSelectedEvents();
        //QStringList shownSpikeFiles = di.getSelectedSpikeFiles();
        QMap<QString, QList<int> > skippedClusters = di.getSkippedClusters();
        QMap<QString, QList<int> > skippedEvents = di.getSkippedEvents();
        QList<TracePosition> positions = di.getPositions();
        QList<int> channelIds = di.getChannelIds();
        QList<int> selectedChannelIds = di.getSelectedChannelIds();
        QString tabLabel = di.getTabLabel();
        bool showLabels = di.getLabelStatus();
        bool showEventsInPositionView = di.isEventsDisplayedInPositionView();

        //info on the trace presentation
        if(presentationMode == DisplayInformation::MULTIPLE)
            multipleColumns = true;

        //info on the spike presentation
        for (DisplayInformation::spikeDisplayType sdt : spikeDisplayTypes) {
            if (sdt == DisplayInformation::LINES)    verticalLines = true;
            if (sdt == DisplayInformation::RASTER)   raster = true;
            if (sdt == DisplayInformation::WAVEFORMS) waveforms = true;
        }

        //Info regarding the positionView
        bool isAPositionView = di.isAPositionView();

        /*****************TO FINISH***************************/

        //Get the information concerning the channel positions (gain and offset)
        for (const TracePosition& pos : positions) {
            offsets.append(pos.getOffset());
            channelGains.append(pos.getGain());
        }

        //Get the information concerning the channels shown in the display
        for (int ch : channelIds)
            channelsToDisplay->append(ch);

        //Get the information concerning the channels selected in the display
        for (int ch : selectedChannelIds)
            selectedChannels.append(ch);

        //Create the displays
        if(first){
            first = false;

            emit loadFirstDisplay(channelsToDisplay,verticalLines,raster,waveforms,showLabels,multipleColumns,greyMode,autocenterChannels,offsets,
                                  channelGains,selectedChannels,skipStatus,startTime,duration,tabLabel,isAPositionView,rasterHeight,showEventsInPositionView);

            //Now that the channel palettes are created, load the files and create the palettes
            bool fistClusterFile = true;
            bool fistEventFile = true;
            QList<SessionFile>::iterator sessionIterator;
            for(sessionIterator = filesToLoad.begin(); sessionIterator != filesToLoad.end(); ++sessionIterator){
                SessionFile sessionFile = static_cast<SessionFile>(*sessionIterator);
                QString fileUrl = sessionFile.getUrl().path();
                SessionFile::type fileType = sessionFile.getType();
                QDateTime lastModified = sessionFile.getModification();
                QMap<EventDescription,QColor> itemColors = sessionFile.getItemColors();
                if(fileType == SessionFile::CLUSTER){
                    //If the file does not exist in the location specified in the session file (absolute path), look up in the directory
                    //where the session file is. This is useful if you moved your file or you backup them (<=> the absolute path is not good anymore)
                    //A group's file may be in its group's directory instead: the session's databank layout
                    //(doc/ndmanager-plugins/formats/databank.md), e.g. after ndm_databank migrate.
                    QFileInfo fileInfo = QFileInfo(fileUrl);
                    if(!fileInfo.exists()){
                        QList<int> ids = selectedClusters[fileUrl];
                        QList<int> skippedIds = skippedClusters[fileUrl];
                        selectedClusters.remove(fileUrl);
                        skippedClusters.remove(fileUrl);
                        QString fileName = QFileInfo(fileUrl).fileName();
                        fileUrl = QFileInfo(sessionUrl).absolutePath() + QDir::separator() + fileName;
                        const QFileInfo sessionInfo(sessionUrl);
                        const std::string found = neurosuite::databank::findSessionFile(
                            neurosuite::databank::sessionOfBase(
                                (sessionInfo.absolutePath() + QLatin1Char('/') + sessionInfo.completeBaseName()).toStdString()),
                            fileName.toStdString());
                        if (!found.empty()) fileUrl = QString::fromStdString(found);
                        selectedClusters.insert(fileUrl,ids);
                        skippedClusters.insert(fileUrl,skippedIds);
                    }
                    OpenSaveCreateReturnMessage status = loadClusterFile(fileUrl,itemColors,lastModified,fistClusterFile);
                    if(status == OK){
                        loadedClusterFiles.append(lastLoadedProvider);
                        fistClusterFile = false;
                    }
                }
                if(fileType == SessionFile::EVENT){
                    //If the file does not exist in the location specified in the session file (absolute path), look up in the directory
                    //where the session file is. This is useful if you moved your file or ypu backup them (<=> the absolute path is not good anymore)
                    QFileInfo fileInfo = QFileInfo(fileUrl);
                    if(!fileInfo.exists()){
                        QList<int> ids = selectedEvents[fileUrl];
                        QList<int> skippedIds = skippedEvents[fileUrl];
                        selectedEvents.remove(fileUrl);
                        skippedEvents.remove(fileUrl);
                        QString fileName = QFileInfo(fileUrl).fileName();
                        fileUrl = QFileInfo(sessionUrl).absolutePath() + QDir::separator() + fileName;
                        selectedEvents.insert(fileUrl,ids);
                        skippedEvents.insert(fileUrl,skippedIds);
                    }
                    OpenSaveCreateReturnMessage status = loadEventFile(fileUrl,itemColors,lastModified,fistEventFile);
                    if(status == OK){
                        loadedEventFiles.append(lastLoadedProvider);
                        fistEventFile = false;
                        QMap<EventDescription,int> loadedItems;
                        QMap<EventDescription,QColor>::ConstIterator it;
                        QMap<EventDescription,QColor>::ConstIterator endColor(itemColors.constEnd());
                        int index = 1;
                        for(it = itemColors.constBegin(); it != endColor; ++it){
                            loadedItems.insert(it.key(),index);
                            index++;
                        }
                        loadedEventItems.insert(lastLoadedProvider,loadedItems);
                    }
                }
                if(fileType == SessionFile::POSITION){
                    //If the file does not exist in the location specified in the session file (absolute path), look up in the directory
                    //where the session file is. This is useful if you moved your file or you backup them (<=> the absolute path is not good anymore)
                    QFileInfo fileInfo = QFileInfo(fileUrl);
                    if(!fileInfo.exists()){
                        QString fileName = QFileInfo(fileUrl).fileName();
                        fileUrl = QFileInfo(sessionUrl).absolutePath()+QDir::separator() + fileName;
                    }

                    //Create the transformedBackground
                    //The background image information is stored in the parameter file starting with the version 1.2.3
                    if(reader.getVersion().isEmpty() || reader.getVersion() == "1.2.2"){
                        if(reader.getBackgroundImage() != "-")
                            backgroundImage = sessionFile.getBackgroundPath();
                        if(!backgroundImage.isEmpty()){
                            fileInfo = QFileInfo(backgroundImage);
                            if(!fileInfo.exists()){
                                QString imageUrl= backgroundImage;
                                QString fileName = QFileInfo(imageUrl).fileName();
                                imageUrl = sessionUrl + QDir::separator() + fileName;
                                backgroundImage = QFileInfo(imageUrl).absolutePath();
                            }
                        }
                    }

                    OpenSaveCreateReturnMessage status = loadPositionFile(fileUrl);
                    if(status == OK){
                        loadedPositionFile = lastLoadedProvider;
                        if(!backgroundImage.isEmpty() || (backgroundImage.isEmpty() && drawPositionsOnBackground))
                            transformedBackground = transformBackgroundImage();
                        static_cast<NeuroscopeApp*>(parent)->positionFileLoaded();
                    }
                }
            }
        } else {
            static_cast<NeuroscopeApp*>(parent)->createDisplay(channelsToDisplay,verticalLines,raster,waveforms,showLabels,multipleColumns,
                                                                greyMode,autocenterChannels,offsets,channelGains,selectedChannels,startTime,duration,rasterHeight,tabLabel);
        }


        //the new view is the last one in the list of view (viewList)
        NeuroscopeView* view = viewList.last();

        //If the data file is not a dat file, do not display the waveforms but keep the information
        if(extension != "dat")
            view->ignoreWaveformInformation();

        //Inform the view of the available providers
        QStringList::iterator providerIterator;
        //Cluster files
        for(providerIterator = loadedClusterFiles.begin(); providerIterator != loadedClusterFiles.end(); ++providerIterator){
            QString name = *providerIterator;
            QString fileURL = providerUrls[name];
            QList<int> clustersIds;
            QList<int> clustersIdsToSkip;
            QList<int> ids = selectedClusters[fileURL];
            QList<int> skippedIds = skippedClusters[fileURL];
            QList<int> clusterList = static_cast<ClustersProvider*>(providers[name].get())->clusterIdList();
            //only keep the cluster ids which are still present
            QList<int>::iterator shownClustersIterator;
            for(shownClustersIterator = ids.begin(); shownClustersIterator != ids.end(); ++shownClustersIterator)
                if(clusterList.contains(*shownClustersIterator)) clustersIds.append(*shownClustersIterator);
            QList<int>::iterator skippedClustersIterator;
            for(skippedClustersIterator = skippedIds.begin(); skippedClustersIterator != skippedIds.end(); ++skippedClustersIterator)
                if(clusterList.contains(*skippedClustersIterator)) clustersIdsToSkip.append(*skippedClustersIterator);

            //an unselected cluster has to be skipped, check and correct if need it
            QList<int>::iterator iterator;
            for(iterator = clusterList.begin(); iterator != clusterList.end(); ++iterator)
                if(!clustersIds.contains(*iterator) && !clustersIdsToSkip.contains(*iterator)) clustersIdsToSkip.append(*iterator);
            std::sort(clustersIdsToSkip.begin(), clustersIdsToSkip.end());
            view->setClusterProvider(static_cast<ClustersProvider*>(providers[name].get()),name,providerItemColors[name].get(),true,clustersIds,
                                     &displayGroupsClusterFile,&channelsSpikeGroups,peakSampleIndex - 1,nbSamples - peakSampleIndex,clustersIdsToSkip);
        }
        //Event files
        for(providerIterator = loadedEventFiles.begin(); providerIterator != loadedEventFiles.end(); ++providerIterator){
            QString name = *providerIterator;
            QString fileURL = providerUrls[name];
            QList<int> eventsIds;
            QList<int> eventsIdsToSkip;
            QList<int> ids = selectedEvents[fileURL];
            QList<int> skippedIds = skippedEvents[fileURL];
            QMap<int,EventDescription> eventMap = static_cast<EventsProvider*>(providers[name].get())->eventIdDescriptionMap();
            //only keep the event ids which are still present
            QMap<EventDescription,int> loadedItems = loadedEventItems[name];
            ItemColors* eventColors = providerItemColors[name].get();
            QList<int>::iterator shownEventsIterator;
            for(shownEventsIterator = ids.begin(); shownEventsIterator != ids.end(); ++shownEventsIterator){
                EventDescription description = EventDescription(eventColors->itemLabelById(*shownEventsIterator));
                if(eventMap.contains(*shownEventsIterator) && loadedItems.contains(description) && loadedItems[description] == *shownEventsIterator)
                    eventsIds.append(*shownEventsIterator);
            }
            QList<int>::iterator skippedEventsIterator;
            for(skippedEventsIterator = skippedIds.begin(); skippedEventsIterator != skippedIds.end(); ++skippedEventsIterator){
                EventDescription description = EventDescription(eventColors->itemLabelById(*skippedEventsIterator));
                if(eventMap.contains(*skippedEventsIterator) && loadedItems.contains(description) && loadedItems[description] == *skippedEventsIterator)
                    eventsIdsToSkip.append(*skippedEventsIterator);
            }

            //an unselected event has to be skipped, check and correct if need it
            QMap<int,EventDescription>::iterator iterator;
            for(iterator = eventMap.begin(); iterator != eventMap.end(); ++iterator)
                if(!eventsIds.contains(iterator.key()) && !eventsIdsToSkip.contains(iterator.key())) eventsIdsToSkip.append(iterator.key());
            std::sort(eventsIdsToSkip.begin(), eventsIdsToSkip.end());

            view->setEventProvider(static_cast<EventsProvider*>(providers[name].get()),name,providerItemColors[name].get(),true,eventsIds,eventsIdsToSkip);
        }
        //Position file
        if(!loadedPositionFile.isEmpty()){
            if(isAPositionView){
                if(rotation != 90 && rotation != 270)
                    view->addPositionView(static_cast<PositionsProvider*>(providers[loadedPositionFile].get()),transformedBackground, dynamic_cast<NeuroscopeApp*>(parent)->getBackgroundColor(),
                                          startTime,duration,videoWidth,videoHeight,showEventsInPositionView);

                //If there is a rotation of 90 or 270 degree, the with and height have to be inverted.
                else
                    view->addPositionView(static_cast<PositionsProvider*>(providers[loadedPositionFile].get()),transformedBackground, dynamic_cast<NeuroscopeApp*>(parent)->getBackgroundColor(),
                                          startTime,duration,videoHeight,videoWidth,showEventsInPositionView);

            }
        }
    }
}

// =============================================================================
//  Overlay traces
// =============================================================================

bool NeuroscopeDoc::addOverlayDat(const QString &path, QString *errorOut)
{
    auto fail = [errorOut](const QString &msg) -> bool {
        if (errorOut) *errorOut = msg;
        return false;
    };

    if (!tracesProvider)
        return fail(NeuroscopeDoc::tr("No base recording is open."));

    // ----- Canonicalise the path so duplicate-add check is reliable -----
    QFileInfo info(path);
    if (!info.exists() || !info.isReadable())
        return fail(NeuroscopeDoc::tr("Cannot read file: %1").arg(path));
    const QString canonical = info.canonicalFilePath();

    // Reject loading the base recording back as an overlay of itself.
    if (QFileInfo(docUrl).canonicalFilePath() == canonical)
        return fail(NeuroscopeDoc::tr(
            "The file you selected is the base recording — it is already displayed."));

    // Reject duplicate overlay
    for (const OverlayTrace &ov : mOverlayTraces)
        if (ov.path == canonical)
            return fail(NeuroscopeDoc::tr(
                "This file is already loaded as an overlay."));

    // ----- Validate file size against base recording's parameters --------
    //
    // Per-sample byte size: 2 for 12/14/16-bit, 4 for 32-bit.  The file
    // must be a whole number of samples × channels.  We don't insist on
    // matching length — the user may overlay a shorter -emgclean.dat
    // generated from a subrange — but we DO require the geometry to be
    // self-consistent.
    int dataSize = 0;
    if (resolution == 12 || resolution == 14 || resolution == 16) dataSize = 2;
    else if (resolution == 32) dataSize = 4;
    else
        return fail(NeuroscopeDoc::tr(
            "Base recording has unsupported resolution (%1 bit).").arg(resolution));

    const qint64 fileSize = info.size();
    if (fileSize <= 0)
        return fail(NeuroscopeDoc::tr("Overlay file is empty."));

    const qint64 bytesPerFrame = static_cast<qint64>(channelNb) * dataSize;
    if (fileSize % bytesPerFrame != 0)
        return fail(NeuroscopeDoc::tr(
            "Overlay file size (%1 bytes) is not a multiple of the frame size "
            "(%2 channels × %3 bytes = %4 bytes).  This file does not have the "
            "same channel count as the base recording.")
            .arg(fileSize).arg(channelNb).arg(dataSize).arg(bytesPerFrame));

    // ----- Construct the provider ----------------------------------------
    //
    // Sampling rate of the overlay is the base recording's *current*
    // samplingRate (datSamplingRate or eegSamplingRate depending on which
    // is the base).  If the user wants to overlay an .lfp/.eeg over a
    // .dat (or vice versa) the sampling rates would differ — we don't
    // currently support that.  Document it with a clear error rather
    // than silently misalign samples in time.
    const QString baseExt = QFileInfo(docUrl).suffix().toLower();
    const QString ovExt   = info.suffix().toLower();
    auto isLfpExt = [](const QString &e){
        return e == QLatin1String("eeg") || e == QLatin1String("lfp");
    };
    if (baseExt == QLatin1String("dat") && isLfpExt(ovExt))
        return fail(NeuroscopeDoc::tr(
            "Cannot overlay an .%1 file on a .dat — sampling rates differ. "
            "Open the .%1 as the base recording and overlay the .dat instead.")
            .arg(ovExt));
    if (isLfpExt(baseExt) && ovExt == QLatin1String("dat"))
        return fail(NeuroscopeDoc::tr(
            "Cannot overlay a .dat file on an .%1 — sampling rates differ.")
            .arg(baseExt));

    std::shared_ptr<TracesProvider> prov = std::make_shared<TracesProvider>(
                                              canonical, channelNb,
                                              resolution, samplingRate,
                                              initialOffset);

    OverlayTrace overlay;
    overlay.provider = prov;
    overlay.path     = canonical;
    overlay.label    = info.fileName();
    overlay.visible  = true;

    // Cycle through a small palette of high-contrast hues so successive
    // overlays are visually distinguishable from each other and from the
    // base channel colours (which are typically blueish on black).  Hue
    // is the primary axis; saturation/value are kept high so the overlay
    // is salient even on dark backgrounds.
    static const QColor kPalette[] = {
        QColor( 255,  90,  90),   // red
        QColor(  90, 255, 130),   // green
        QColor( 255, 200,  60),   // amber
        QColor( 200, 130, 255),   // violet
        QColor(  90, 220, 255),   // cyan
        QColor( 255, 130, 200),   // pink
    };
    constexpr int N = sizeof(kPalette) / sizeof(kPalette[0]);
    overlay.color = kPalette[mOverlayTraces.size() % N];

    prov->setDisplayName(overlay.label);

    mOverlayTraces.append(overlay);

    // ----- Notify every existing view ------------------------------------
    for (NeuroscopeView *v : viewList) {
        if (v) v->addOverlayProvider(prov.get(), overlay.label, overlay.color);
    }

    return true;
}

void NeuroscopeDoc::removeOverlay(const QString &path)
{
    QFileInfo info(path);
    const QString canonical = info.canonicalFilePath().isEmpty()
                              ? path : info.canonicalFilePath();

    for (int i = 0; i < mOverlayTraces.size(); ++i) {
        if (mOverlayTraces[i].path != canonical) continue;

        // Tell views first so they disconnect from the provider before
        // it goes away — otherwise an in-flight dataReady emission could
        // hit a freed slot target.
        for (NeuroscopeView *v : viewList) {
            if (v) v->removeOverlayProvider(mOverlayTraces[i].provider.get());
        }
        // removeAt destroys the OverlayTrace, dropping the last shared_ptr to
        // the provider and freeing it — after the views have disconnected.
        mOverlayTraces.removeAt(i);
        return;
    }
}

// Explicit template instantiations for loadSession<>
#include "sessionyamlreader.h"
template void NeuroscopeDoc::loadSession<NeuroscopeYamlReader>(NeuroscopeYamlReader);
template void NeuroscopeDoc::loadSession<SessionYamlReader>(SessionYamlReader);
