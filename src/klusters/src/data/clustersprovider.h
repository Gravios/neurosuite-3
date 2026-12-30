/***************************************************************************
                          clustersprovider.h  -  description
                             -------------------
    begin                : Wed Apr 14 2004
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

#ifndef CLUSTERSPROVIDER_H
#define CLUSTERSPROVIDER_H

//include files for the application
#include <dataprovider.h>
#include <array.h>
#include <types.h>
#include "data.h"

// include files for QT
#include <QObject>

#include <QList>

#include <functional>
#include <vector>


/**
  *@author Lynn Hazan
  */

class ClustersProvider : public DataProvider  {
    Q_OBJECT
public:

    /**Information retun after a call to openFile/saveDocument/createFeatureFile*/
    enum loadReturnMessage {OK=0,OPEN_ERROR=1,MISSING_FILE=3,COUNT_ERROR=4,INCORRECT_CONTENT=5};

    /**Constructor.
  * @param fileUrl the url of the cluster file containing the cluster ids.
  * @param samplingRate sampling rate used to record the data (of the acquisition system).
  * @param currentSamplingRate sampling rate of the current file.
  * @param clusteringData object containing all the document data.
  * @param dataFileMaxTime maximum time of the data file in recording units.
  */
    explicit ClustersProvider(const QString &fileUrl, double samplingRate, double currentSamplingRate, Data& clusteringData, dataType dataFileMaxTime);
    ~ClustersProvider();

    /**Triggers the retrieve of the cluster information included in the time interval given by @p startTime and @p endTime.
  * @param startTime beginning of the time interval from which to retrieve the data in milliseconds.
  * @param endTime end of the time interval from which to retrieve  the data.
  * @param initiator instance requesting the data.
  * @param startTimeInRecordingUnits beginning of the time interval from which to retrieve the data in recording units.
  */
    void requestData(long startTime,long endTime,QObject* initiator,long startTimeInRecordingUnits);


    /**Looks up for the first of the clusters included in the list @p selectedIds existing after the time @p startTime.
  * All the clusters included in the time interval given by @p timeFrame are retrieved. The time interval start time is
  * computed in order to have the first cluster found located at @p clusterPosition percentage of the time interval.
  * @param startTime starting time, in milliseconds, for the look up.
  * @param timeFrame time interval for which to retrieve  the data.
  * @param selectedIds list of cluster ids to look up for.
  * @param initiator instance requesting the data.
  * @param startTimeInRecordingUnits starting time, in recording units, for the look up.
  */
    void requestNextClusterData(long startTime,long timeFrame,const QList<int>& selectedIds,QObject* initiator,long startTimeInRecordingUnits);


    /**Looks up for the first of the clusters included in the list @p selectedIds existing before the time @p endTime.
  * All the clusters included in the time interval given by @p timeFrame are retrieved. The time interval start time is
  * computed in order to have the first cluster found located at @p clusterPosition percentage of the time interval.
  * @param startTime starting time, in milliseconds, for the look up.
  * @param timeFrame time interval for which to retrieve  the data.
  * @param selectedIds list of cluster ids to look up for.
  * @param initiator instance requesting the data.
  * @param startTimeInRecordingUnits starting time, in recording units, for the look up.
  */
    void requestPreviousClusterData(long startTime,long timeFrame,const QList<int>& selectedIds,QObject* initiator,long startTimeInRecordingUnits);


    /**Sets the list of cluster Ids to be used when providing data.*/
    void setClusterIdList(QList<int>* list){clusterIds = list;}

    /** The times of every spike, of every cluster, between @p startTime and @p endTime (ms), as
     *  indices from the window's start (the convention of the data requestData emits), ascending:
     *  what the trace view draws as detected (TraceView::refreshDetectedSpikes). */
    std::vector<long> allSpikeIndices(long startTime, long endTime, long startTimeInRecordingUnits);

    /** A collision row's partner for the trace view: the second spike of a row, no row of its own. */
    struct Partner {
        long index = 0;          ///< the partner's peak, as an index from the window's start
        long rowIndex = 0;       ///< its row's time, the same way
        int  cluster = -1;       ///< the partner's cluster (-1: not known)
        int  rowCluster = 0;     ///< the row's cluster
        /** What the fit takes out of the row, in the row's window (sample-major, nSamp x nChan,
         *  the row's time at sample peak), in the order of recordChannels(); empty when not asked
         *  for or not drawable. */
        std::vector<float> part;
        int nSamp = 0, nChan = 0, peak = 0;
    };
    using PartnerSource = std::function<std::vector<Partner>(dataType start, dataType end, bool withFit)>;
    /** Who knows the partners (the document), and the group's channels in the order of a record. */
    void setPartnerSource(PartnerSource source, const QList<int>& channels) { partnerSource = std::move(source); channels_ = channels; }
    /** The partners whose peak is in the window, by time; none without a source. */
    std::vector<Partner> collisionPartners(long startTime, long endTime, long startTimeInRecordingUnits, bool withFit);
    const QList<int>& recordChannels() const { return channels_; }


    /**Returns the name of the provider which is the cluster file number.
  * @return provider'name.
  */
    QString getName() const {return name;}


Q_SIGNALS:
    /**Signals that the data have been retrieved.
  * @param data 2 line array containing the sample index of the peak index of each spike existing in the requested time frame with the
  * corresponding cluster id. The first line contains the sample index and the second line the cluster id.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  */
    void dataReady(Array<dataType>& data,QObject* initiator,QString providerName);

    /**Signals that the data for the next cluster have been retrieved.
  * @param data 2 line array containing the sample index of the peak index of each spike existing in the requested time frame with the
  * corresponding cluster id. The first line contains the sample index and the second line the cluster id.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  * @param startingTime time from which the data have been retrieved in milliseconds.
  * @param startingTimeInRecordingUnits time from which the data have been retrieved in recording units.
  */
    void nextClusterDataReady(Array<dataType>& data,QObject* initiator,QString providerName,long startingTime,long startingTimeInRecordingUnits);

    /**Signals that the data for the previous cluster have been retrieved.
  * @param data 2 line array containing the sample index of the peak index of each spike existing in the requested time frame with the
  * corresponding cluster id. The first line contains the sample index and the second line the cluster id.
  * @param initiator instance requesting the data.
  * @param providerName name of the instance providing the data.
  * @param startingTime time from which the data have been retrieved.
  * @param startingTimeInRecordingUnits time from which the data have been retrieved in recording units.
  */
    void previousClusterDataReady(Array<dataType>& data,QObject* initiator,QString providerName,long startingTime,long startingTimeInRecordingUnits);


private:

    /**Provider's name.*/
    QString name;

    /**Sampling rate used to record the data.*/
    double samplingRate;

    /**List of the cluster ids to be used when looking up for the data.*/
    QList<int>* clusterIds = nullptr;

    /**The maximum time of the file in recording units.*/
    dataType fileMaxTime;

    /**Represents the percentage from the beginning of the window where the clusters are display when browsing.*/
    float clusterPosition;

    /**Reference on the object containing all the document information.*/
    Data& clusteringData;

    /**Total number of dimensions of the data.*/
    int nbOfDimensions;

    /** Takes the column count and the last time from the feature space shown now. */
    void syncWithFeatureSpace();

    PartnerSource partnerSource;     // the collision rows' partners (the document)
    QList<int> channels_;            // the group's channels, in the order of a record

    /**The start time in recording units for the previously requested data.*/
    long previousStartTime;

    /**The maximum time of the data file in recording units.*/
    dataType dataFileMaxTime;

    //Functions

    /**Retrieves the peak index of each spike included in the time frame given by @p startTime and @p endTime.
  * @param startTime beginning of the time frame from which to retrieve the data, given in millisecond.
  * @param endTime end of the time frame from which to retrieve the data, given in millisecond.
  * @param initiator instance requesting the data.
  * @param startTimeInRecordingUnits beginning of the time interval from which to retrieve  the data in recording units.
  */
    void retrieveData(long startTime,long endTime,QObject* initiator,long startTimeInRecordingUnits);

};


#endif
