/***************************************************************************
                          data.h  -  description
                             -------------------
    begin                : Wed Sep 17 2003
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

#ifndef DATA_H
#define DATA_H

//Include files of the application
#include "array.h"
#include "spkreader.h"
#include "sortabletable.h"
#include "pair.h"
#include "types.h"
#include "clusteruserinformation.h"
#include "unitannotation.h"
#include "curationlogger.h"   // for ClusterSnapshot return type

//Include files for QT
#include <limits>
#include <functional>   // buildMissingClusterTemplates' progress callback

#include <QList>
#include <QSet>
#include <QHash>
#include <QRegion>
#include <QMap>
#include <QFile>
#include <QMutex>
#include <QThread>


#include <stdexcept>
#include <cstring>   // memcpy in ClusteringSnapshot::readSpk
#include <math.h>
#include <vector>
#include <utility>   // std::pair (SpikeSelection time-scope windows)
#include <atomic>
#include <memory>
#include "requestticket.h"
#include "spkoverlay.h"

namespace neurofileio { struct FetBinaryFile; }
using namespace std;

// forward declaration
class MinMaxThread;

/**Which spikes a selection gesture picked out.  Two sources, ONE membership
* policy: a polygon in the current feature projection (the scatter views), or
* an explicit set of 1-based feature rows (the t-SNE embedding, whose axes are
* not features and whose points therefore cannot be tested against a
* feature-space region).  The cluster builders take this instead of a QRegion
* so both gestures go through exactly the same table rebuild, undo and
* notification path -- the alternative, driving the embedding's lasso through
* the move primitive, silently skipped the colour registration and creation
* notice that only the create path performs.*/
class SpikeSelection {
public:
    SpikeSelection(const QRegion& region,int dimensionX,int dimensionY)
        : region_(region),dimX_(dimensionX),dimY_(dimensionY),byRows_(false){}
    /**Row-named selection.  @p algorithm is what the curation log will record;
  * the default names the gesture that introduced row-naming (the embedding's
  * lasso), and other row-named gestures pass their own so a reader can tell a
  * hand-drawn cut from a mechanical one.*/
    explicit SpikeSelection(const QSet<dataType>& featureRows,
                            const QString& algorithm = QStringLiteral("manual_lasso_tsne"))
        : rows_(featureRows),algorithm_(algorithm),byRows_(true){}

    bool byRows() const {return byRows_;}
    bool isEmpty() const {return byRows_ ? rows_.isEmpty() : region_.isEmpty();}
    const QRegion& region() const {return region_;}
    const QSet<dataType>& rows() const {return rows_;}
    int dimensionX() const {return dimX_;}
    int dimensionY() const {return dimY_;}

    /**What produced this selection, for the curation log.*/
    QString algorithm() const {
        return byRows_ ? algorithm_ : QStringLiteral("manual_polygon");
    }

    /**Optionally restrict the selection to a set of time windows (the EAP
  * temporally-restricted projection scope, claude/eap-template-class-design §7).
  * @p windows are [lo,hi] pairs in the feature table's TIME column units
  * (recording units), sorted and non-overlapping; @p timeDim is the 1-based time
  * dimension.  While set, a spike is in the selection only if it also falls in a
  * window -- so out-of-scope spikes are non-selectable without changing either
  * membership gesture.  Empty (the default) imposes no restriction.*/
    void setTimeScope(const std::vector<std::pair<double,double> >& windows, int timeDim) {
        timeScope_ = windows; timeScopeDim_ = timeDim;
    }
    /**Optionally restrict the selection to the rows a view shows (Data::setShownRows: a flag
  * per 0-based row).  While set, a spike that is not shown is not in the selection, so a
  * region drawn on a view that shows only some spikes takes only those.*/
    void setRowScope(std::shared_ptr<const std::vector<char>> shown) { rowScope_ = std::move(shown); }
    bool inRowScope(dataType featuresRowIndex) const {
        if (!rowScope_) return true;
        const std::size_t r0 = static_cast<std::size_t>(featuresRowIndex) - 1;
        return featuresRowIndex >= 1 && r0 < rowScope_->size() && (*rowScope_)[r0];
    }
    bool timeRestricted() const { return !timeScope_.empty(); }
    int  timeScopeDim()   const { return timeScopeDim_; }
    /**True iff @p t (a spike's time-column value) is in any scope window.  A
  * non-empty scope with no matching window means out of scope (not selectable).*/
    bool inTimeScope(double t) const {
        for (const std::pair<double,double>& w : timeScope_)
            if (t >= w.first && t <= w.second) return true;
        return false;
    }

private:
    std::shared_ptr<const std::vector<char>> rowScope_;
    QRegion region_;
    QSet<dataType> rows_;
    QString algorithm_;
    int dimX_ = 0;
    int dimY_ = 0;
    bool byRows_;
    std::vector<std::pair<double,double> > timeScope_;   ///< [lo,hi] time windows (recording units); empty = no restriction
    int timeScopeDim_ = -1;                              ///< 1-based time dimension for the scope test
};
class WaveformThread;
class CorrelationThread;


/** Another waveform file of the open group (another feature space's .spk): the same spikes in
 *  the same row order, nSamples x nChannels int16 per row, sample-major.  Data::pairEvidence
 *  computes the aligned-waveform matrices from it too. */
struct PairShapeSource {
    QString method;      ///< the feature space's token
    QString spkMethod;   ///< the token its .spk was found under
    QString path;        ///< the .spk
    int nSamples = 0;
    int peakIndex = 0;   ///< 0-based
};

class Data;

/**Reserve cluster ids.
 *
 * Two ids are reserved across the whole application and mean the same thing in
 * every layer: 0 is the artifact bin and 1 is noise.  They were written as bare
 * literals in at least nine places -- `id == 1`, `contains(0)`, `prepend(1)` --
 * and the reader had to infer from context whether a given 1 meant noise or an
 * index base, a count, or a metric selector.  One file has `metric == 1` a few
 * lines from `id == 1`, meaning entirely different things.
 *
 * Naming them makes the artifact/noise policy greppable, which matters because
 * it is not uniform: the error matrix keeps noise as its probability reference,
 * the template, residual and drift matrices keep it as a merge destination, and
 * all four exclude artifact because it carries no waveform.  Those are three
 * separate decisions that currently look like the same literal.
 */
namespace ClusterId {
    constexpr int Artifact = 0;   ///< no meaningful waveform; excluded from the matrices
    constexpr int Noise     = 1;  ///< the reference column, and a merge destination
}

/**
  * This class contains and manages the data.
  *@author Lynn Hazan
  */

class Data {


public:
    friend class MinMaxThread;
    friend class WaveformThread;
    friend class CorrelationThread;
    friend class GroupingAssistant;
    friend class ClustersProvider;

    Data();
    ~Data();

    // Data owns raw resources (the worker threads, caches) and is the single
    // document-model instance — held by pointer (KlustersDoc::clusteringData)
    // and never copied.  Delete the copy operations so an accidental by-value
    // copy is a compile error rather than the implicit shallow copy, which
    // would alias those owned pointers and double-free them.  (Declaring
    // ~Data() already suppresses implicit move generation, so Data is also
    // non-movable, which is what we want.)
    Data(const Data&)            = delete;
    Data& operator=(const Data&) = delete;

    /**One published edit epoch of the cluster membership: the spike/cluster
    * row table and the per-cluster bookkeeping map behind an epoch number
    * (epoch-snapshot architecture, step 1 — see the plan).  Republished on
    * every membership change; refcounting keeps a captured epoch's tables
    * alive for as long as any job holds them, however many edits follow.
    *
    * READ-ONLY BY CONTRACT: the inner pointers are shared with Data's live
    * members until the next publication.  Every published table is immutable
    * from publication on — moveSpikeSubset was the last committer that mutated a
    * current table in place, and its placeholder insert/removes were moved into a
    * local iteration copy (see publishSnapshot's carry-forward), so a captured
    * epoch never changes under a worker.  Constness is not enforced at the type
    * level (SortableTable/Array lack a const read surface), so the contract holds
    * by discipline rather than by the compiler.*/
    struct ClusteringSnapshot;

    /**The currently published snapshot.  Captured by pool jobs at enqueue
    * time (on the GUI thread), pinning the epoch's tables for the duration
    * of the job.  Never null once the Data object is constructed.*/
    std::shared_ptr<const ClusteringSnapshot> currentSnapshot() const;

    /**The exact difference between two epochs, per cluster (epoch-snapshot
    * step 5): returns the ids that exist in @p to whose spike rows are NOT
    * identical to the same CONTENT in @p from — i.e. the clusters whose
    * per-cluster model (and so any cached per-cluster result) cannot be
    * reused across the change.  Matching is by content, not by id: an id
    * that merely moved (a renumber, including its undo/redo) is matched to
    * the @p from cluster holding the identical spike rows and reported in
    * @p renamedFromTo (old id -> new id) instead of being flagged changed,
    * so callers can carry id-keyed caches across pure relabels.  The two
    * snapshots may come from DIFFERENT Data objects (the parent and a
    * child clustering): the compare is content-exact either way, and a
    * reuse it permits is mathematically sound — identical rows over the
    * same features yield the identical per-cluster model.  What it cannot
    * see is an in-place rewrite of the FEATURES behind unchanged rows (the
    * realign); that stays an explicit caller-side mark, like the
    * byte-writer drops on the display caches.  Cost O(total spikes).*/
    static QSet<int> changedClustersBetween(const std::shared_ptr<const ClusteringSnapshot>& from,
                                            const std::shared_ptr<const ClusteringSnapshot>& to,
                                            QHash<int,int>* renamedFromTo = nullptr);

    /**
  * Loads the features in data.
  * @param featureFile the .fet file
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the loading succeeded, false otherwise
  */
    bool loadFeatures(QFile &featureFile, QString& errorInformation);

    /**
  * Loads the clusters in spikesByCluster.
  * @param clusterFile the .clu.i file.
  * @param spkFileLength the length of the .spk.i file.
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the loading succeeded, false otherwise.
  */
    bool loadClusters(QFile &clusterFile, long spkFileLength, QString& errorInformation);

    /**
  * Loads the configuration parameters.
  * @param parXFile the .par.i file
  * @param parFile the .par file
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the loading succeeded, false otherwise.
  */
    bool configure(QFile& parXFile,QFile& parFile,QString& errorInformation);

    /**
  * Loads the configuration parameters from the YAML parameter file.
  * @param parFile the YAML parameter file.
  * @param electrodeGroupID the id of the electrode group currently opened.
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the loading succeeded, false otherwise.
  */
    bool configure(QFile& parFile,int electrodeGroupID,QString& errorInformation);

    /**
  * Load the features data, cluster data and configuration data when the cluster file does not exist.
  * Initialize the internal representation of the data.
  * @param featureFile the .fet file
  * @param spkFileLength the length of the .spk.i file
  * @param spkFileName the name of the .spk.i file
  * @param parXFile the .par.i file
  * @param parFile the .par file
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the initialization succeded false otherwise
  */
    bool initialize(QFile& featureFile, long spkFileLength, const QString &spkFileName, QFile& parXFile, QFile& parFile, QString& errorInformation);

    /**
  * Load the features data, cluster data and configuration data.
  * Initialize the internal representation of the data.
  * @param featureFile the .fet file
  * @param clusterFile the .clu.i file
  * @param spkFileLength the length of the .spk.i file
  * @param spkFileName the name of the .spk.i file
  * @param parXFile the .par.i file
  * @param parFile the .par file
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the initialization succeded false otherwise
  */
    bool initialize(QFile& featureFile, QFile& clusterFile, long spkFileLength, const QString &spkFileName, QFile& parXFile, QFile& parFile, QString& errorInformation);

    /**
  * Load the features data, cluster data and configuration data when the cluster file does not exist.
  * Initialize the internal representation of the data.
  * @param featureFile the .fet file
  * @param spkFileLength the length of the .spk.i file
  * @param spkFileName the name of the .spk.i file
  * @param parFile the YAML parameter file
  * @param electrodeGroupID the id of the electrode group currently opened.
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the initialization succeded false otherwise
  */
    bool initialize(QFile& featureFile, long spkFileLength, const QString &spkFileName, QFile& parFile, int electrodeGroupID, QString& errorInformation);

    /**
  * Load the features data, cluster data and configuration data.
  * Initialize the internal representation of the data.
  * @param featureFile the .fet file
  * @param clusterFile the .clu.i file
  * @param spkFileLength the length of the .spk.i file
  * @param spkFileName the name of the .spk.i file
  * @param parFile the YAML parameter file
  * @param electrodeGroupID the id of the electrode group currently opened.
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the initialization succeded false otherwise
  */
    bool initialize(QFile& featureFile,QFile& clusterFile, long spkFileLength, const QString &spkFileName, QFile& parFile, int electrodeGroupID, QString& errorInformation);

    /**Returns true if spikeIndex is valid (1-based, <= nbSpikes).*/
    bool isValidSpikeIndex(dataType spikeIndex) const {
        return spikeIndex >= 1 && spikeIndex <= nbSpikes;
    }

    /**
     * Overwrites the feature values for a single spike in memory.
     * @param spikeIndex  1-based index into the features array (row).
     * @param newValues   Array of (nbDimensions-1) feature values in order.
     *                    The timestamp column (last column) is left unchanged.
     * @return false if spikeIndex is out of range.
     */
    bool updateFeatureRow(dataType spikeIndex, const QList<dataType>& newValues);

    /**
     * Updates only the timestamp column for a spike in memory.
     * @param spikeIndex  1-based spike index.
     * @param newTimestamp New timestamp value (samples from recording start).
     * @return false if spikeIndex is out of range.
     */
    bool updateTimestamp(dataType spikeIndex, dataType newTimestamp);

    /**The ONE membership test the cluster builders use.  A polygon selection
  * is tested against the spike's position in the current projection exactly as
  * before; a row-named selection is a set lookup.*/
    bool selectionContains(const SpikeSelection& selection, dataType featuresRowIndex) const {
        // Release-mode bounds guard: a stale feature-row index against a resized
        // feature table would index features() out of range (Array's own check
        // is debug-only).  An out-of-range row is treated as not-contained, as
        // on the hardened read-only metric paths.
        if(featuresRowIndex < 1 || featuresRowIndex > static_cast<dataType>(features.nbOfRows()))
            return false;
        bool in;
        if(selection.byRows())
            in = selection.rows().contains(featuresRowIndex);
        else
            in = selection.region().contains(
                    QPoint(static_cast<dataType>(features(featuresRowIndex,selection.dimensionX())),
                           static_cast<dataType>(features(featuresRowIndex,selection.dimensionY()))));
        // Temporally-restricted projection scope: an in-region/in-set spike whose
        // time is outside the pinned basis's coverage is NOT selectable.
        if(in && selection.timeRestricted())
            in = selection.inTimeScope(
                    static_cast<double>(features(featuresRowIndex, selection.timeScopeDim())));
        // A view that shows only some rows (Show Only Collisions): the others are not selectable.
        if(in) in = selection.inRowScope(featuresRowIndex);
        return in;
    }

    /**Returns the feature value at (spikeIndex, dimension) — both 1-based.*/
    dataType featureValue(dataType spikeIndex, int dimension) const {
        return features(spikeIndex, dimension);
    }

    /**Returns the number of dimensions (including timestamp as last column).*/
    int nbOfDimensionsTotal() const { return nbDimensions; }

    /**Returns the number of channels.*/
    int nbOfChannels() const { return nbChannels; }

    /**Returns the number of samples per waveform.*/
    int nbSamplesPerWaveform() const { return nbSamplesInWaveform; }

    /**Returns the 0-based peak sample index within a waveform.*/
    int peakSampleIndex() const { return peakPositionInWaveform; }

    /** The super-sampling factor of the waveform space in use (custody token _U<factor>
     *  of the .spk's method: Klusters' super-sample mode): 1 for the recording's own
     *  sampling.  While such a space is shown nbSamplesPerWaveform() is the group's
     *  nSamples times this factor and peakSampleIndex() (1-based) is
     *  (peakSampleIndex - 1) * factor + 1: the peak's 0-based index scales. */
    int supersampleFactor() const { return supersampleFactorInUse; }
    /** The group's own geometry (the parameter file's), whatever space is shown. */
    int baseNbSamplesPerWaveform() const { return baseNbSamplesInWaveform; }
    int basePeakSampleIndex() const { return basePeakPositionInWaveform; }
    /** Adopt the waveform geometry of the .spk at @p spkPath: its method token's
     *  _U<factor> scales the group's nSamples and peak.  Called by configure() and
     *  replaceFeatureSpace(); harmless for a plain space (factor 1). */
    void applyWaveformSpaceGeometry(const QString& spkPath);

    /**Calculate the minimum and maximum for each dimension and store them in
  *dimensionMinima and dimensionMaxima respectively.
  * @param modifiedClusters list of the clusters which have been modified implying
  * the modification of the cluster 0, causing the recalculation of the minima and maxima.
  */
    /**Recomputes the per-dimension feature extrema.  @p modifiedClusters is the
    * membership-edit source list (empty = unconditional full rescan; containing
    * 0 = full rescan).  Set @p featureValuesChanged when the listed clusters'
    * FEATURE VALUES were rewritten (realign/nudge reprojection): membership-only
    * edits cannot grow the bounds, but a value change can, so skipped dimensions
    * then scan the listed clusters and widen.*/
    void minMaxDimensionCalculation(const QList<int>& modifiedClusters, bool featureValuesChanged = false);

    /**
  * Creates a new cluster out of existing ones.
  * @param region the polygon defining the area containing the spikes for the new cluster.
  * @param clustersOfOrigin a list of the cluster numbers identifying the clusters which
  * may contain spikes in the region
  * @param dimensionX the dimension used as abscissa to display the clusters
  * @param dimensionY the dimension used as ordinate to display the clusters
  * @param fromClusters an empty list used as a return value, which will be filled
  * with the cluster numbers which really contained spikes in the region
  * @param emptyClusters an empty list used as a return value, which will be filled
  * with the cluster numbers which became empty because all their spikes were put in the new one.
  * @return the number of the newly created cluster or 0 if no cluster have been created (no spikes selected).
  * This is safe as cluster 0 (artifact) can never be created that way.
  */
    dataType createNewCluster(QRegion& region, const QList <int>& clustersOfOrigin, int dimensionX, int dimensionY, QList <int>& fromClusters,QList <int>& emptyClusters){
        return createNewCluster(SpikeSelection(region,dimensionX,dimensionY),
                                clustersOfOrigin,fromClusters,emptyClusters);
    }

    /**Same, for a selection made outside the feature projection (the t-SNE
  * embedding names spikes by row because its axes are not features).*/
    dataType createNewCluster(const SpikeSelection& selection, const QList <int>& clustersOfOrigin, QList <int>& fromClusters,QList <int>& emptyClusters);

    /**
  * Creates a new clusters out of existing ones. If the polygon of selection contains x clusters
  * x new clusters will be created.
  * @param region the polygon defining the area containing the spikes for the new cluster.
  * @param clustersOfOrigin a list of the cluster numbers identifying the clusters which
  * may contain spikes in the region
  * @param dimensionX the dimension used as abscissa to display the clusters
  * @param dimensionY the dimension used as ordinate to display the clusters
  * @param emptyClusters an empty list used as a return value, which will be filled
  * with the cluster numbers which became empty because all their spikes were put in the new one.
  * @return a map where the keys are ids of the clusters which really contained spikes in the region
  * and the values are the ids of the newly created clusters.
  */
    QMap<int,int> createNewClusters(QRegion& region, const QList <int>& clustersOfOrigin, int dimensionX, int dimensionY,QList <int>& emptyClusters){
        return createNewClusters(SpikeSelection(region,dimensionX,dimensionY),
                                 clustersOfOrigin,emptyClusters);
    }

    /**Same, for a row-named selection (see createNewCluster).*/
    QMap<int,int> createNewClusters(const SpikeSelection& selection, const QList <int>& clustersOfOrigin,QList <int>& emptyClusters);

    /** Apply a per-spike basin labeling using the existing recluster
     *  pipeline, so new clusters are renumbered to start strictly after
     *  the current maximum cluster ID and the source clusters are fully
     *  dissolved.  Mirrors what KlustaKwik output does in the recluster
     *  path, except labels come from a watershed kernel instead of an
     *  external process.
     *
     *  All spikes from `clustersToRecluster` MUST have an entry in
     *  `featureRowToBasin` (basin >= 1).  The caller is responsible for
     *  assigning unlabeled spikes to a "residual" basin so this contract
     *  holds.
     *
     *  Implementation: populates the internal reclusteringSpikesByCluster
     *  table by walking clustersToRecluster, then offsets each basin
     *  label by highestClusterId (matching loadReclusteredClusters), and
     *  finally hands off to integrateReclusteredClusters which rebuilds
     *  the spike table and pushes the undo entry.
     *
     *  @param clustersToRecluster source clusters (will be dissolved).
     *  @param featureRowToBasin   feature-row → basin label (>= 1).
     *  @param newClusterList      out: new cluster IDs, in ascending order.
     *  @return true on success. */
    bool integrateBasinLabeling(QList<int>& clustersToRecluster,
                                const QHash<dataType,int>& featureRowToBasin,
                                QList<int>& newClusterList);

    /** Split @p sourceCluster into N new clusters using a K-nearest-
     *  neighbour majority-vote classifier whose reference vocabulary is
     *  built from existing well-isolated clusters.
     *
     *  Reference pool: every cluster c with
     *      c != sourceCluster,  c > 1 (skip artifact + MUA),
     *      clusterInfoMap[c].nbSpikes() >= minRefClusterSize.
     *  Source spikes are NEVER candidates for their own classification —
     *  the algorithm asks "if I had to assign this spike to one of the
     *  existing good units, which one would it be?".
     *
     *  For each source spike s:
     *    1. Find its @p K nearest neighbours in feature space (Euclidean,
     *       dims 1..nbDimensions-1 — timestamp excluded) among the
     *       reference pool only.
     *    2. Tally neighbour cluster IDs; the dominant ID is the label
     *       iff its share of the K votes is >= @p majorityThreshold,
     *       else the spike is marked ambiguous.
     *
     *  Group source spikes by label:
     *    - Each distinct dominant-reference label becomes a new cluster
     *      at the tail of the palette (IDs starting at highestId+1).
     *    - All ambiguous spikes form an additional "residual" new
     *      cluster, IF the ambiguous group meets @p minNewClusterSize.
     *    - Any per-label group below @p minNewClusterSize is folded
     *      into the residual.
     *    - The source cluster remains in place ONLY if all per-label
     *      groups (including residual) are dropped; otherwise the
     *      source is emptied and removed.
     *
     *  Returned:
     *    @param newClusters         new cluster IDs in creation order.
     *    @param matchedReferences   parallel array — reference cluster
     *                                each new cluster matched, or -1
     *                                for the residual group.
     *    @param emptiedClusters     contains sourceCluster iff it was
     *                                fully consumed.
     *    @param errorMessage        non-empty on failure with a human-
     *                                readable cause (no reference pool,
     *                                cluster too small, etc.).
     *
     *  @return true on a committed split (prepareUndo called),
     *           false on any error or no-op (no state mutation). */
    bool splitClusterByKnnVsReferences(int sourceCluster,
                                        int K,
                                        double majorityThreshold,
                                        int minNewClusterSize,
                                        int minRefClusterSize,
                                        QList<int>& newClusters,
                                        QList<int>& matchedReferences,
                                        QList<int>& emptiedClusters,
                                        QString& errorMessage,
                                        const QList<int>* allowedReferences = nullptr);

  
    /**
  * Removes spikes from some clusters and assign them to the cluster @p destinationCluster
  * which is either the cluster 0, corresponding to the artifact, or the cluster 1, corresponding to the noise.
  * @param region the polygon defining the area containing the spikes corresponding to the noise.
  * @param clustersOfOrigin a list of the cluster numbers (in ascending order) identifying the clusters which
  * may contain spikes in the region
  * @param destinationCluster the cluster number to assign the spikes contained in the region
  * @param fromClusters an empty list used as a return value, which will be filled
  * with the cluster numbers which really contained spikes in the region
  * @param dimensionX the dimension used as abscissa to display the clusters
  * @param dimensionY the dimension used as ordinate to display the clusters
  * @param emptyClusters an empty list used as a return value, which will be filled
  * with the cluster numbers which became empty because all their spikes were put in the new one.
  */
    void deleteSpikesFromClusters(QRegion& region, const QList <int>& clustersOfOrigin, int destinationCluster, int dimensionX, int dimensionY, QList <int>& fromClusters,QList <int>& emptyClusters){
        deleteSpikesFromClusters(SpikeSelection(region,dimensionX,dimensionY),
                                 clustersOfOrigin,destinationCluster,fromClusters,emptyClusters);
    }

    /**Same, for a row-named selection (see createNewCluster).*/
    void deleteSpikesFromClusters(const SpikeSelection& selection, const QList <int>& clustersOfOrigin, int destinationCluster, QList <int>& fromClusters,QList <int>& emptyClusters);

    /**Moves a subset of spikes from @p fromCluster to @p toCluster.
     * @p featureRowSet contains the 1-based feature-file row indices of the spikes to move.
     * Creates @p toCluster if it does not yet exist. */
    void moveSpikeSubset(int fromCluster, const QSet<dataType>& featureRowSet,
                         int toCluster,
                         QList<int>& fromClusters, QList<int>& emptiedClusters);

    /** Inverse of labelByFeatureRow(): rebuild spikesByCluster + clusterInfoMap so
     *  the spike at 1-based feature row r belongs to cluster @p labels[r].  Used to
     *  revert a child-layer re-cut as one atomic step inside a parent undo/redo: it
     *  rebuilds the tables and publishSnapshot()s directly, deliberately WITHOUT a
     *  prepareUndo, so it adds no Data undo level of its own (it IS the replay half
     *  of a parent undo — see the prepareUndo-based variant below for the opposite,
     *  one-undo-level behaviour).  A label snapshot taken before the re-cut is
     *  replayed here.  Invalidates the waveform / correlation caches for every
     *  cluster whose membership may have changed. */
    void restoreClusterLabels(const QVector<dataType>& labels);

    /** Same relabelling as restoreClusterLabels(), but pushed through prepareUndo
     *  so it costs exactly ONE Data undo level and undo()/redo() reverse it.
     *
     *  restoreClusterLabels() deliberately bypasses the undo stack because it IS
     *  the replay half of a parent-layer undo.  A user-initiated bulk relabel
     *  needs the opposite: one snapshot, so a single Ctrl+Z (or one ChildEdit on
     *  the child layer) puts the whole thing back.  Used by
     *  KlustersDoc::flattenHierarchyToClu().
     *
     *  Clusters are written in ascending id order, which keeps
     *  highestClusterId() / nextFreeClusterId() honest -- both read the last
     *  physical row, so an unsorted table makes every later id allocation lie.
     *
     *  @param labels 1-based per-feature-row target ids; must hold at least
     *                nbSpikes + 1 entries or the call is a no-op. */
    bool setClusterLabels(const QVector<dataType>& labels);

    /** Atomic two-way split of a single cluster.
     *
     *  Partitions every spike of @p sourceCluster into TWO new clusters
     *  according to two disjoint row-sets, in a single rebuild of
     *  spikesByCluster + clusterInfoMap, pushing exactly ONE Data-side
     *  undo entry.  The source cluster is emptied and removed; both new
     *  IDs land at the palette tail (assuming the caller chose them as
     *  nextFreeClusterId() and nextFreeClusterId()+1).
     *
     *  Used by KlustersDoc::dipSplitApply.
     *
     *  @pre  leftRows ∪ rightRows covers every spike of sourceCluster
     *        exactly once.  No validation is performed here.
     *  @pre  leftId and rightId do not yet exist.  leftId != rightId.
     *  @pre  sourceCluster exists.
     *
     *  @param[out] fromClusters     Set to {sourceCluster}.
     *  @param[out] emptiedClusters  Set to {sourceCluster}.
     *  @param[out] newClusters      Set to {leftId, rightId} ascending.
     */
    void splitClusterTwoWays(int sourceCluster,
                              const QSet<dataType>& leftRows,
                              int leftId,
                              const QSet<dataType>& rightRows,
                              int rightId,
                              QList<int>& fromClusters,
                              QList<int>& emptiedClusters,
                              QList<int>& newClusters);

    /**
  * Deletes the clusters contained in @p clustersToDelete. The correponding spikes are assign to cluster 1 (the noise)
  * @param clustersToDelete a list of the cluster numbers (in ascending order) identifying the clusters to delete.
  */
    void moveClustersToNoise(QList <int>& clustersToDelete);

    /**
  * Deletes the clusters contained in @p clustersToDelete. The correponding spikes are assign to cluster 0 (the artifact)
  * @param clustersToDelete a list of the cluster numbers (in ascending order) identifying the clusters to delete.
  */
    void moveClustersToArtifact(QList <int>& clustersToDelete);

    /**
  * Groups the clusters contained in @p clustersToGroup. The correponding spikes are assign to a new cluster.
  * The user information of the different clusters to be grouped will be concatenated.
  * @param clustersToGroup a list of the cluster numbers (in ascending order) identifying the clusters to group
  * @return the number of the newly created cluster.
  */
    dataType groupClusters(QList <int>& clustersToGroup);

    /**Returns the number of dimensions of the data.*/
    int nbOfDimensions(){return nbDimensions;}

    /** Reverts the last user action: republishes the predecessor epoch's
  * tables, re-adopting its waveform/correlogram stores when the byte
  * context is unchanged (epoch-snapshot step 8).  The historical
  * added/updated cluster lists are gone: which cached entries survive is
  * decided by publishSnapshotAdopting()'s content rules, not by
  * caller-supplied lists.
  */
    void undo();

    /** Reverts the last undo action (the mirror of undo()).
  */
    void redo();

    /**Renumbers the clusters, so the the clusterIds will be consecutive.
  * @param clusterIdsOldNew map between old and new cluster ids.
  * @param clusterIdsNewOld map between new and old cluster ids.
  */
    void renumber(QMap<int,int>& clusterIdsOldNew,QMap<int,int>& clusterIdsNewOld);

    /** Targeted partial rename.  Each (oldId → newId) entry in `oldToNew`
     *  is applied to the spike table, clusterInfoMap, waveform/correlation
     *  caches.  Clusters not present in the map are left unchanged.
     *  Used by the palette T shortcut to renumber selected clusters to
     *  IDs greater than the current maximum, without disturbing the
     *  numbering of unrelated clusters (which is what `renumber` would do).
     *
     *  Preconditions:
     *   - new IDs in `oldToNew` must not collide with any existing
     *     cluster ID OR with any other new ID in the same map;
     *   - oldId must already exist in clusterInfoMap;
     *   - 0 and 1 (artifact / noise) must NOT be remapped.
     *
     *  Pushes the pre-rename spike table onto the undo stack via
     *  prepareUndo so Ctrl+Z reverses the operation.  Caller is
     *  responsible for the matching KlustersDoc-level undo bookkeeping
     *  (clusterColorList snapshot via prepareClusterColorUndo, etc.).
     */
    void renumberPartial(const QMap<int,int>& oldToNew);

    /**Makes all the internal changes due to a modification of the number of undo.
  * @param newNbUndo the future new number of undo.
  */
    void nbUndoChangedCleaning(int newNbUndo);

    class Iterator;
    friend class Iterator;

    /**
  * Creates and returns an iterator on the spikes of the given cluster.
  * @param clusterId the number of the cluster on which spikes the iterator will iterates.
  * @return the iterator on the spikes of the given cluster.
  */
    Iterator iterator(dataType clusterId){
        return Iterator(clusterId, *this);
    }
    /** iterator() over the spikes the views show: with setShownRows() the rows that are not
     *  shown are passed over.  For what a view draws, hit-tests and scales by. */
    Iterator shownIterator(dataType clusterId){
        return Iterator(clusterId, *this, shownRows());
    }

    /**
  * Specialized iterator which iterate on the features contained in features for
  * the cluster specified in the constructor.
  */

    class Iterator{
        //Only the method iterator of data has access to the private part of Iterator,
        //the constructor of Iterator being private, only this method con create a new Iterator
        friend Iterator Data::iterator(dataType clusterId);
        friend Iterator Data::shownIterator(dataType clusterId);

    public:
        ~Iterator(){}
        /**
    * Returns a QPoint for the given dimensions for the current spike for the cluster on which this class iterates
    * Caution: in Qt graphical coordinate system, the Y axis is inverted (increasing downwards),
    * thus a point (x,y) as to be drawn and tested as (x,-y).
    * @param dimensionX the feature used as the abscissa
    * @param dimensionY the feature used as the ordinate
    * @return a QPoint for the couple (dimensionX,dimensionY) taking the Qt graphical
    * coordinate system into consideration, the ordinate coordinate is the opposite of the raw data.
    */
        QPoint operator()(dataType dimensionX, dataType dimensionY) const{
            dataType featuresRowIndex = (*data.spikesByCluster)(1,index);
            return QPoint(data.features(featuresRowIndex,dimensionX),
                          - data.features(featuresRowIndex,dimensionY));
        }
        /** The current spike's 1-based feature row (its global index into the
    * features / .spk / .eap tables).  Lets a drawing pass map a drawn point back
    * to its spike — e.g. the EAP collision overlay looks up the spike's .eap row. */
        dataType featureRow() const { return (*data.spikesByCluster)(1,index); }
        /**
    * Returns the specified feature for the current spike for the cluster on which this class iterates.
    * @param dimension the feature requested
    * @return the value of the feature.
    */
        dataType operator()(dataType dimension) const{
            return data.features((*data.spikesByCluster)(1,index),dimension);
        }
        /**Increments the iterator.*/
        void next(){index++; skipHidden();}
        /**Check if there is more spikes*/
        bool hasNext(){return (lastIndex >= index);}

    private:
        Iterator(dataType cluster, const Data& d):data(d),clusterId(cluster){
            // value() (not operator[]) so an unknown cluster id is not inserted
            // into the map; combined with ClusterInfo's zero-init default this
            // yields an empty, crash-safe span for ids absent from this Data.
            ClusterInfo clusterInfo = data.clusterInfoMap->value(cluster);
            index = clusterInfo.firstSpikePosition();
            lastIndex = index + clusterInfo.nbSpikes() - 1;
        }
        Iterator(dataType cluster, const Data& d, std::shared_ptr<const std::vector<char>> shownRows)
            : Iterator(cluster, d) { shown = std::move(shownRows); skipHidden(); }
        /** Moves on to the next shown spike (shownIterator); nothing without a shown set. */
        void skipHidden(){
            if(!shown) return;
            while(index <= lastIndex){
                const std::size_t r0 = static_cast<std::size_t>((*data.spikesByCluster)(1,index)) - 1;
                if(r0 < shown->size() && (*shown)[r0]) break;
                ++index;
            }
        }
        std::shared_ptr<const std::vector<char>> shown;
        /**Returns true if the iterator has reach the last spike for the cluster on which it iterates,
      * false otherwise.
      */
        const Data& data;
        dataType clusterId;
        dataType index;
        dataType lastIndex;
    };

    /** Returns the list of cluster Ids.*/
    QList<dataType> clusterIds(){
        return clusterInfoMap->keys();
    }

    /** Returns the largest currently-allocated cluster ID, or 0 if there
     *  are no clusters at all.  Reads the bottom of column 2 in
     *  spikesByCluster (which is the canonical source — it's sorted by
     *  cluster ID, so the last spike's cluster ID is the maximum).
     *
     *  Six call sites used to compute this themselves with the
     *  `(*spikesByCluster)(2, nbSpikes)` idiom; this consolidation
     *  guarantees a uniform definition.
     *
     *  Reserved ids (isReservedClusterId: the chunks a fiber-kit chunk run
     *  left out) are skipped, so new clusters are never numbered into or
     *  past the reserved block; with reserved clusters present the answer
     *  is the highest non-reserved key of clusterInfoMap. */
    dataType highestClusterId() const {
        if (nbSpikes == 0) return 0;
        const dataType top = (*spikesByCluster)(2, nbSpikes);
        if (!isReservedClusterId(top)) return top;
        for (auto it = clusterInfoMap->constEnd(); it != clusterInfoMap->constBegin();) {
            --it;
            if (!isReservedClusterId(it.key())) return it.key();
        }
        return 0;
    }

    /** Returns the next cluster ID that's guaranteed not to collide with
     *  any existing cluster — i.e. `highestClusterId() + 1`.  This is
     *  the canonical "where do new clusters go" policy: always at the
     *  tail, never filling interior gaps.  Used by every create-cluster
     *  path so the palette ordering is predictable. */
    dataType nextFreeClusterId() const {
        return highestIdForAllocation() + 1;
    }

    /** The id new clusters are numbered above: highestClusterId(), or the id
     *  just below the layer's floor for fresh ids when that is higher.  Every
     *  path that makes ids of its own (rather than through nextFreeClusterId)
     *  starts from this. */
    dataType highestIdForAllocation() const {
        const dataType top = highestClusterId();
        return (freshIdFloor > 0 && top < freshIdFloor - 1) ? freshIdFloor - 1 : top;
    }

    /** The lowest id a newly made cluster of this layer may take (0: none).
     *  The child layer of a hierarchical session sets it, so that fresh children
     *  are numbered above the block of ids kept for self children (see
     *  hierarchyfiles.h).  It has no effect on ids already present. */
    void setFreshIdFloor(dataType floor) { freshIdFloor = floor; }
    dataType getFreshIdFloor() const { return freshIdFloor; }

    /** Whether this layer protects the reserved chunk clusters (default: yes).
     *  A protected layer refuses an edit that adds a spike to a reserved cluster
     *  (prepareUndo), and its renumbering keeps reserved ids (renumber,
     *  renumberPartial); see reservedclusters.h.  The child layer of a
     *  hierarchical session is not protected: its ids are children, a child takes
     *  its parent's id when it is the parent's only one (a reserved id
     *  included), and the parent layer carries the protection. */
    void setProtectsReservedClusters(bool on) { protectsReserved = on; }
    bool protectsReservedClusters() const { return protectsReserved; }

    /** Per-feature-row cluster label: returns a vector of size nbSpikes+1 where
     *  result[r] is the cluster id of the spike at 1-based feature row r (index 0
     *  unused).  Read-only; used by the hierarchical view to re-derive the
     *  parent<-child maps from the live clustering after an edit or undo. */
    QVector<dataType> labelByFeatureRow() const {
        QVector<dataType> out(static_cast<int>(nbSpikes) + 1, 0);
        for (auto it = clusterInfoMap->begin(); it != clusterInfoMap->end(); ++it) {
            const dataType cid = it.key();
            const dataType f = it.value().firstSpikePosition();
            for (dataType i = f; i < f + it.value().nbSpikes(); ++i) {
                const dataType row1 = (*spikesByCluster)(1, i);
                if (row1 >= 1 && row1 <= nbSpikes) out[static_cast<int>(row1)] = cid;
            }
        }
        return out;
    }

    /** 0-based .spk indices of the spikes in @p cluster (i.e. 1-based feature row
     *  minus one), the form KlustersDoc::moveSpikeSubsetToCluster expects.  Empty
     *  if the cluster is absent.  Read-only. */
    QVector<int> clusterSpkIndices(int cluster) const {
        QVector<int> out;
        const auto it = clusterInfoMap->constFind(static_cast<dataType>(cluster));
        if (it == clusterInfoMap->constEnd()) return out;
        const dataType f = it.value().firstSpikePosition();
        out.reserve(static_cast<int>(it.value().nbSpikes()));
        for (dataType i = f; i < f + it.value().nbSpikes(); ++i)
            out.append(static_cast<int>((*spikesByCluster)(1, i)) - 1);
        return out;
    }

    /** True iff `clusterInfoMap` has an entry for `clusterId` with a
     *  non-zero spike count.  createFeatureFile / integrateBasinLabeling
     *  / integrateReclusteredClusters all read this map; if the key is
     *  missing, Qt's QMap::operator[] silently inserts a default
     *  ClusterInfo (nbSpikes=0), causing the recluster temp .fet to be
     *  written with a valid header but zero data rows — KK then aborts
     *  on the very first SetSize.  KlustersApp::slotRecluster uses this
     *  predicate to refuse such launches with a useful error message. */
    bool clusterHasMembers(int clusterId) const {
        if (!clusterInfoMap) return false;
        const auto it = clusterInfoMap->constFind(
            static_cast<dataType>(clusterId));
        return it != clusterInfoMap->constEnd() && it.value().nbSpikes() > 0;
    }

    /**Returns the maximum for the dimension
  * @param dimension for which the maximum is requested. Numbering starts at 1
  * @return maximum of the dimension
  */
    dataType maxDimension(int dimension) const {
        // Under the lock minMaxDimensionCalculation writes them with: it runs on the MinMaxThread
        // and reallocates both arrays (Array::setSize), so an unlocked read could read freed memory.
        QMutexLocker lk(&mutex);
        return dimensionMaxima(dimension,1);
    }

    /**Worker thread that recomputes the dimension extrema (see
    * minMaxDimensionCalculation).  Exposed so the document can connect its
    * QThread::finished to a view refresh: the thread completes off the GUI
    * thread, and the extrema it wrote are what the feature views' world
    * bounds derive from.*/
    MinMaxThread* dimensionExtremaThread() const {return minMaxThread;}

    /**Returns the minimum for the dimension
  * @param dimension for which the minimum is requested. Numbering starts at 1
  * @return minimum of the dimension
  */
    dataType minDimension(int dimension) const {
        QMutexLocker lk(&mutex);   // see maxDimension
        return dimensionMinima(dimension,1);
    }

    /**Returns the number of points used to describe a waveform. Each point
  correspond to a diffrent instant in time.*/
    int nbOfSampleInWaveform()const{return nbSamplesInWaveform;}

    /**Returns the position of the peak among the points decribing the waveform.*/
    int positionOfPeakInWaveform()const{return peakPositionInWaveform;}

    /**Returns the number of channels used.*/
    int nbOfchannels()const{return nbChannels;}

    /**Returns the total number of PCAs used
  * (number of channels times number of PCA by channel).*/
    int totalNbOfPCAs()const{return (nbChannels*nbFeaturesbyChannel);}
    /**Number of PCA components per channel (the YAML's per-group nFeatures).
     * Needed to map a .fet column back to its channel: the PCA block is written
     * channel-major with this stride.  NB totalNbOfPCAs() above assumes the PCA
     * covers every channel, which is not true on stderiv sessions.*/
    int nbOfFeaturesByChannel()const{return nbFeaturesbyChannel;}

    /** Per-feature sample variance for all spikes belonging to @p clusterId.
     *  Returned vector has length nbDimensions-1 (timestamp column excluded).
     *  Returns empty vector when cluster has fewer than 2 spikes. */
    QVector<double> featureVariancesForCluster(int clusterId) const;

    /** Per-feature variance pooled across all spikes belonging to any cluster
     *  in @p clusterIds.  Returns an empty vector if fewer than 2 spikes are
     *  found in total across all listed clusters. */
    QVector<double> featureVariancesForClusters(const QList<int>& clusterIds) const;

    /** Compute a full ClusterSnapshot for @p clusterId from the current
     *  in-memory state.  All metrics (ISI violations, firing rate, feature
     *  variances, anisotropy) are derived from the live features / spikesByCluster
     *  tables so the snapshot is always consistent with the current curation state.
     *
     *  @param clusterId       Cluster to snapshot (1-based, must exist).
     *  @param isiThreshMs     Refractory period threshold in milliseconds (default 3 ms).
     *  @param allCentroids    Optional precomputed centroid map from computeAllCentroids().
     *                         When provided, nearest-cluster metrics are filled in.
     *                         Pass nullptr to skip nearest-cluster computation.
     *  @return                Filled ClusterSnapshot; clusterId == -1 on failure.
     */
    ClusterSnapshot computeSnapshot(int clusterId,
                                    double isiThreshMs = 3.0,
                                    const QMap<int, QVector<double>>* allCentroids = nullptr,
                                    bool liteIsolation = false) const;

    /** Pair evidence for the curation log's GROUP entry: what a merge decision
     *  rests on and what two single-cluster snapshots cannot give back.
     *    cross_refrac_ratio    pairs (one spike of a, one of b) 0.6-1.5 ms apart,
     *                          over the number expected if the trains were
     *                          independent over the span both cover: ~0 one cell,
     *                          ~1 two cells; NaN when < 3 are expected
     *    cross_refrac_expected that expected count (the test's power)
     *    template_cos          cosine of the two cached mean waveforms, max over
     *                          +-4 sample shifts, channel means removed; NaN
     *                          when either mean is not cached
     *    time_overlap          overlap of the two spans / the shorter span */
    QMap<QString, QVariant> pairEvidence(int a, int b, const QList<PairShapeSource>& more = {}) const;

    /** The labelling (as labelByFeatureRow gives it) held by the newest undo
     *  level: the state before the last committed edit.  Empty when there is no
     *  level.  KlustersDoc keeps it with a child edit so that undoing the edit
     *  restores that state itself, whatever was pushed on this history since. */
    QVector<dataType> labelsOfLastUndoLevel() const;
    /** How many undo LEVELS the histories keep (this one, the document's colour and
     *  edit lists, the views' lists -- every one trims to it at a push).
     *
     *  The undo depth of the preferences counts STEPS.  A step is one command, and
     *  a command can push many levels (Break Up: one per new parent), so the levels
     *  kept are those of the last `nbUndo` steps: the document says how many it
     *  needs (setUndoLevelsNeeded) and this is never below the depth itself.
     *  maxUndoLevels() bounds it: each level holds a labelling. */
    static int  undoLevelCap();
    static void setUndoLevelsNeeded(int levels);
    static int  maxUndoLevels();                 ///< undoLevelsPerStep x the depth
    static constexpr int undoLevelsPerStep = 10;

    /** Compute the feature-space centroid for every cluster currently in memory.
     *  Returns a map: clusterId → centroid vector of length (nbDimensions-1).
     *  Used by callers that snapshot multiple clusters so centroid computation
     *  is amortised across the full call set rather than repeated per cluster.
     */
    QMap<int, QVector<double>> computeAllCentroids() const;

    /** Diagnostic (read-only).  Verifies the invariant the centroid/snapshot passes
     *  rely on: features has exactly nbSpikes rows, and every spikesByCluster(1,·)
     *  feature-row index lies in [1, features rows].  qWarning()s the first violation,
     *  tagged with @p where, so the operation that breaks it can be localised at its
     *  own boundary instead of surfacing later in a curation-log snapshot.  Returns
     *  true when the invariant holds. */
    bool checkSpikeFeatureInvariant(const char* where) const;

    /**Read-only diagnostic: verifies clusterInfoMap (the cluster map) agrees
     * with spikesByCluster (the row table) — per-cluster counts match and every
     * row-table cluster has a map entry. Warns @p where on the first violation.
     * Localises the partial-commit op that desyncs the two structures.*/
    bool checkClusterInfoMapInvariant(const char* where) const;

    /**Rebuilds clusterInfoMap (the cluster map) from spikesByCluster (the row
     * table — the source of truth), the in-memory equivalent of save+reopen.
     * Repairs a partial-commit desync where a cluster present in the row table
     * has a stale 0 count or no map entry, without a disk round-trip.*/
    void resyncClusterInfoMapFromRowTable();

    /**Loud in-memory self-heal: if the derived clusterInfoMap disagrees with the
     * row table on entry, rebuild it (and normalise the row-table layout) from the
     * authoritative per-spike cluster assignments, then re-check.  Called at the top
     * of every tiling committer so it builds a consistent table and the edit
     * proceeds rather than being dropped by prepareUndo.  Returns final consistency.*/
    bool healClusterInfoMapIfDesynced(const char* where);

    /**Validates the feature-row (Class A) invariant on a CANDIDATE row table
     * before it is installed by prepareUndo: it must have at least nbSpikes
     * columns and row 1 must be a permutation of the feature rows — every index
     * in [1, features.nbOfRows()] and each used at most once (no in-range
     * duplicate).  Unlike checkSpikeFeatureInvariant, which inspects the
     * already-installed table, this inspects a temp table handed to prepareUndo,
     * so an internally-inconsistent table (e.g. a zeroed/short tail from a short
     * recluster/basin integrate, or a double-written source block) can be REFUSED
     * before it is committed and later saved.  Returns true if the table is safe
     * to install (or if the feature matrix is not loaded, in which case it cannot
     * judge).*/
    bool candidateSpikeTableValid(const SortableTable* candidate) const;

    /**Returns the sampling interval (time between two samples) in second.*/
    double intervalOfSampling()const{return samplingInterval;}

    /**Returns the dimension for the time.*/
    int timeDimension()const{return nbDimensions;}
    /**Returns the maximum value for the time dimension in seconds.*/
    long maxTime(){
        double maximumTimeInRecordingUnits = static_cast<double>(maxDimension(nbDimensions));
        //the cast takes the non floating part, to include the last record we add 1.
        double maxTimeInS = static_cast<double>(maximumTimeInRecordingUnits * samplingInterval) / static_cast<double>(1000000);

        return static_cast<long>(floor(0.5 + maxTimeInS));
    }

    /** Cluster ids with at least @p minSpikes spikes whose timestamp (the last
     *  feature dimension, in recording units / samples) falls within [t0,t1].
     *  Backs time-chunk curation: the set of clusters present in one chunk. */
    QList<int> clustersInTimeWindow(long t0, long t1, int minSpikes = 1) const;

    /** The timestamps (recording units) of cluster @p clusterId's spikes, in the
     *  order spikePositions() lists them.  False when the cluster is unknown. */
    bool spikeTimesInRecordingUnits(int clusterId, std::vector<long>& out) const;

    /** The 1-based feature rows of cluster @p clusterId's spikes and their
     *  timestamps (recording units), index-aligned.  False when the cluster is
     *  unknown. */
    bool spikeRowsAndTimes(int clusterId, std::vector<int64_t>& rows, std::vector<int64_t>& times) const;

    /** Largest spike timestamp in recording units (samples). */
    long maxTimeInRecordingUnits() const {return static_cast<long>(maxDimension(nbDimensions));}


    /**Gives information on how the data were recorded. True if the data where recording using a 12 or 16 bits recording system which
  * gives data coded on 2 bytes, false otherwise, (the recording is then assume to be 32 bits
  * and then the data are coded on 4 bytes).*/
    bool isRecordingTwoBytes(){return isTwoBytesRecording;}

    /**Gets a onr row SortableTable with the spike positions for the cluster @p clusterId.
  * @param clusterId d of the cluster for which the spike position are search.
  * @param subsetTable the array where the result of the search will be store.
  * @return true if the cluster exist and the data have been retreive, false otherwise.
  */
    bool spikePositions(int clusterId,SortableTable& subsetTable);

    /**Restarts the dimension-extrema worker for @p modifiedClusters.
     *
     * Fourteen edit paths performed this same four-step dance inline -- wait for
     * the running thread, clear the cluster-0 flag, hand over the list, start --
     * and the series of fixes that corrected the 0-boundary rule had to visit
     * five of them separately because each held its own copy.  One statement of
     * the launch sequence; the callers still decide WHETHER to recompute and
     * WHICH clusters changed, which is the part that legitimately differs.*/
    void restartDimensionExtrema(const QList<int>& modifiedClusters);

    /**Drops @p clusterId's entry from the CURRENT epoch's waveform store (and
     * its compact template), so the next request re-reads from the .spk file.
     * This is the API for writers that change the waveform BYTES behind an
     * unchanged membership (the realign nudge): membership edits no longer
     * need it — publishSnapshot()'s carry-forward refuses to carry an entry
     * whose spike rows changed.  Must be called with the internal mutex NOT
     * held.*/
    void invalidateWaveformCache(int clusterId);

    /** Invalidates the cached auto/cross-correlogram data for @p clusterId
     *  so the next CorrelationThread request recomputes from the (updated)
     *  in-memory spike timestamps.  Call after updating timestamps in memory.
     *  Thread-safe: uses the internal mutex.
     */
    void invalidateCorrelogramCache(int clusterId);

    /** Redirect waveform reads to @p path.
     *  Use this to point the waveform viewer at a pending .spk file before
     *  the original has been overwritten.  Call invalidateWaveformCache()
     *  for the affected cluster afterwards.
     */
    /**Redirects the spike file this layer reads (the pending-copy redirect
    * at document open, a SaveAs move): installs a FRESH reader bound to the
    * inode currently behind @p path and republishes the snapshot, so jobs
    * holding an older epoch keep their older file version through its
    * pinned descriptor (epoch-snapshot step 2).*/
    void setSpkFileName(const QString& path);
    QString getSpkFileName() const { return spkFileName; }

    /**Swaps in another method space's features and waveforms while keeping the
    * cluster assignment.  Row i of every method's .fet and .spk is the same
    * spike (realign and nudge never reorder rows), so spikesByCluster,
    * clusterInfoMap and the undo snapshots — which index feature rows — stay
    * valid unchanged.  Replaces the feature table (whose dimension count may
    * differ: a _D lag space has its own) — keeping the session's spike times in
    * the last column, since times belong to the shared .res — installs a fresh .spk reader, drops
    * the SpkOverlay and cluster templates keyed to the old file, and recomputes
    * the per-dimension extrema.
    *
    * Validates before touching anything: the .fet must hold exactly nbSpikes
    * rows and at least one feature column besides the timestamp, and the .spk
    * must be exactly nbSpikes records of this group's geometry.  On failure it
    * returns false with @p errorInformation set and the data unchanged.
    *
    * The caller must first stop every job that reads the feature table or the
    * .spk (KlustersView::stopAllViewThreads): the table is reallocated.*/
    bool replaceFeatureSpace(const QString& fetPath, const QString& spkPath,
                             QString& errorInformation);
    /**As above, with the feature table already in memory (@p fetName names it
    * in messages): switching to a preloaded space reads nothing from disk.*/
    bool replaceFeatureSpace(const neurofileio::FetBinaryFile& fet, const QString& fetName,
                             const QString& spkPath, QString& errorInformation);
    /**A copy of the loaded feature table in .fet layout (row-major, the time
    * in the last column), to keep in memory while another space is shown.*/
    std::shared_ptr<neurofileio::FetBinaryFile> featureTableCopy() const;

    /**Rebinds the reader to whatever inode now sits behind the CURRENT
    * spkFileName and republishes.  For writers that replace the file in
    * place by rename (the re-extract): the old epochs keep the old inode,
    * the new epoch reads the new one.*/
    void reopenSpkReader();

    /**Returns the number of points corresponding to a spike. This equals to:
  * nbChannels * nbSamplesInWaveform
  */
    int nbPtsBySpike(){return nbChannels * nbSamplesInWaveform;}

    /**Returns the number of spikes of the cluster
  * @param clusterId id of the cluster for which the number of spikes is requested.
  * @return the number of spikes of the cluster @p clusterId.
  */
    dataType nbOfSpikes(dataType clusterId){
        // value() is a const, non-detaching read: unlike operator[] it neither
        // copy-on-write-detaches nor inserts a default entry.  This accessor is
        // called lock-free from the correlogram / template-matrix / residual-
        // matrix worker threads; operator[]'s detach mutates the shared QMap's
        // control block, so two of those threads reading at once raced and freed
        // each other's tree nodes (heap-use-after-free).  A pure const read does
        // not touch the control block, so concurrent reads are safe.
        ClusterInfo currentClusterInfo = clusterInfoMap->value(clusterId);
        return currentClusterInfo.nbSpikes();
    }

    /**Returns the total number of spikes.
  * @return the total number of spikes.
  */
    dataType totalNbOfSpikes() const{return nbSpikes;}

    /** Earliest spike timestamp (feature-file time column) for every cluster,
     *  computed in a single pass over spikesByCluster.  Used by the "Sort
     *  Clusters by Time" action to order clusters by their starting edge; the
     *  value is monotonic in real time, which is all the sort needs.  Spikes
     *  whose feature row is out of range (stale spikesByCluster) are skipped so
     *  a desync degrades the ordering instead of reading past the matrix. */
    QHash<int,double> firstSpikeTimes() const;

    /** Fraction of consecutive-spike ISIs shorter than @p refractoryMs, per
     *  cluster -- the refractory contamination estimate used by "Sort Clusters
     *  by Contamination".  One pass to bucket timestamps, then a per-cluster
     *  sort; stale feature rows are skipped.  Empty if samplingRate is unset. */
    QHash<int,double> refractoryViolationFractions(double refractoryMs) const;

    /** Per-cluster waveform SNR (peak-to-trough on the best channel / 2x baseline
     *  RMS), read from the cached mean waveform -- the same computation
     *  computeSnapshot performs.  Only clusters whose mean-waveform cache is
     *  READY appear; others are absent (they sort last).  Used by "Sort Clusters
     *  by SNR". */
    QHash<int,double> clusterWaveformSnrs() const;

    /**Peak-to-trough amplitude of each cluster's mean waveform, taken on the
     * channel where that amplitude is largest.  Keyed by cluster id; clusters
     * whose mean waveform is not computed yet are absent.
     *
     * NB this is the MEAN waveform — the same per-cluster template the waveform
     * view draws and clusterWaveformSnrs() measures.  Klusters caches no median
     * template.*/
    QHash<int,double> clusterWaveformAmplitudes() const;

    /**The channel carrying each cluster's largest peak-to-trough amplitude
     * (group-local index).  Same keys as clusterWaveformAmplitudes().*/
    QHash<int,int> clusterWaveformPeakChannels() const;

    /**Overlap of two clusters' waveform envelopes: intersection-over-union of
     * their mean +/- SD bands, accumulated over every sample and channel.  1 =
     * the envelopes coincide, 0 = they never touch.  Returns false when either
     * cluster's mean waveform is not computed yet.
     *
     * This is the same band the waveform view draws, and it is symmetric by
     * construction — unlike the error and residual matrices, which are
     * asymmetric and force a choice about which direction to believe.*/
    /**Envelope overlap between two clusters' cached templates, maximised over a
     * lag of up to @p maxShift samples.
     *
     * @p maxShift = 0 is the old zero-shift comparison.  It is not the right
     * default here: spikes are extracted at a detected peak and that alignment is
     * not exact -- the realignment subsystem exists because of it -- so two halves
     * of one neuron offset by a single sample (30 us at sr=32552) scored like
     * unrelated units and were never recommended.
     *
     * @p bestShift, if non-null, receives the winning lag: positive means B sits
     * that many samples later in its extraction window than A.*/
    bool clusterEnvelopeOverlap(int clusterA, int clusterB, double& iou,
                                int maxShift = 0, int* bestShift = nullptr) const;

    /**Compact per-cluster template: the mean and SD of every sample on every
     * channel, laid out exactly like the waveform cache (sample * nChan + ch).
     *
     * Kept SEPARATE from the waveform display cache on purpose.  That cache is display-driven:
     * it holds every displayed spike for the handful of clusters the waveform
     * view is showing, and it only exists for clusters somebody selected.  This
     * one is small (mean+SD only, ~5 KB per cluster on an 8x42 octrode), covers
     * EVERY cluster, and survives selection changes -- which is what a matrix of
     * pairwise overlaps needs.*/
    struct ClusterTemplate {
        std::vector<double> mean;
        std::vector<double> sd;
        long nSpikes = 0;
    };

    /**Build templates for every cluster that lacks a current one, in a single
     * sequential pass over the .spk file.  One pass, not one seek per cluster:
     * the file is read front to back and each record accumulated into its own
     * cluster's sums, so the cost is the file size rather than the cluster count.
     *
     * Incremental: clusters whose template is already current are skipped, and
     * only those clusters' spikes are visited, so the first call after a session
     * opens pays the read and an edit costs only what it touched.
     *
     * GUI-THREAD ONLY.  It reads clusterInfoMap and spikesByCluster and writes
     * clusterTemplates, none of which are locked, and an edit mutates all three.
     * Running it on a worker would race both against edits and against
     * clusterEnvelopeOverlap reading the cache.  The codebase's answer to that
     * elsewhere is stopAllViewThreads() before an edit; this is not part of that
     * machinery, so it stays synchronous rather than pretending to be safe.
     *
     * @p progress, if set, is called periodically with (spikes done, spikes to
     * do) so a caller can drive a progress bar.  It is a plain callback rather
     * than a signal or a widget because the cold build is the only slow part and
     * Data has no business knowing what a status bar is.
     *
     * @return the number of templates built (0 = everything was current).*/
    int buildMissingClusterTemplates(
        const std::function<void(int,int)>& progress = std::function<void(int,int)>());

    /**Drop @p clusterId's template so the next build recomputes it.  Empty
     * clusterId list = drop all.*/
    void invalidateClusterTemplate(int clusterId);
    void invalidateAllClusterTemplates();

    /**How many clusters currently have a template, and how many exist.*/
    int clusterTemplateCount() const { return clusterTemplates.size(); }

    /**Whether this clustering contains @p clusterId at all.  Distinct from a
     * zero spike count: the reserve bins legitimately sit empty.*/
    bool hasCluster(int clusterId) const {
        return clusterInfoMap
            && clusterInfoMap->contains(static_cast<dataType>(clusterId));
    }

    /**Spike count of one cluster, 0 when it does not exist.  Exposed so callers
     * that only need a size do not have to reach into clusterInfoMap, which is
     * a different thing from being allowed to walk the cluster tables.*/
    dataType nbSpikesInCluster(int clusterId) const {
        if (!clusterInfoMap) return 0;
        const auto it = clusterInfoMap->constFind(static_cast<dataType>(clusterId));
        return (it == clusterInfoMap->constEnd()) ? 0 : it.value().nbSpikes();
    }

    /**Copy out one cluster's cached waveform template (mean and SD, each of
     * length nbSamplesPerWaveform() * nbOfChannels(), laid out
     * index = sample * nChan + channel).
     *
     * Exists so a worker thread can SNAPSHOT the templates it needs on the GUI
     * thread and then score without touching Data at all.  clusterEnvelopeOverlap
     * reads clusterTemplates live, which is safe only on the thread that owns
     * the edits; the merge-recommendation scan runs off-thread and cannot.
     *
     * @return false if the cluster has no current template, matching
     *         clusterEnvelopeOverlap's "no waveform -> no opinion" contract.*/
    bool clusterTemplateFor(int cluster,
                            std::vector<double>& meanOut,
                            std::vector<double>& sdOut) const {
        const auto it = clusterTemplates.constFind(cluster);
        if (it == clusterTemplates.constEnd()) return false;
        meanOut = it.value().mean;
        sdOut   = it.value().sd;
        return true;
    }

private:
    /**Peak-to-trough amplitude of cluster @p clusterId's mean waveform and the
     * channel it occurs on.  Returns false when that cluster has no mean
     * waveform ready.  Shared by the SNR, amplitude and peak-channel
     * accessors so the three cannot disagree about what "best channel" means.*/
    bool clusterBestChannelAmplitude(int clusterId, double& amplitude,
                                     int& channel) const;
public:

    /**
  * String indicating in scale mode the user is using (raw, scale by the maximum,
  * scale by the shoulder) in the correlationView.
  */
    enum ScaleMode{RAW=1,MAX=2,SHOULDER=3};

    /**Returns the current number of clusters.
  * @return the number of clusters.
  */
    int nbOfClusters(){
        mutex.lock();
        int nbClusters = clusterInfoMap->count();
        mutex.unlock();

        return nbClusters;
    }

    /** Sets every field the curator records about a cluster (unitannotation.h). */
    void setUserClusterAnnotation(int clusterId, const UnitAnnotation& annotation){
        if((*clusterInfoMap).contains(static_cast<dataType>(clusterId))){
            ClusterInfo currentClusterInfo = clusterInfoMap->value(static_cast<dataType>(clusterId));
            currentClusterInfo.setAnnotation(annotation);
            clusterInfoMap->insert(static_cast<dataType>(clusterId),currentClusterInfo);
        }
    }

    /**Gest the cluster the information given by the user.
    * @param clusterId id of the cluster for which the information are given.
    * @return array of QString containing the following information (in the following order) :
    * structure in which the cluster is supposed to be.
    * type of the cluster.
    * Isolation distance of the cluster.
    * quality of the cluster.
    * notes of any type on the cluster.
    */
    void getUserClusterInformation(int clusterId,QList<QString>& clusterInformation){

        if((*clusterInfoMap).contains(static_cast<dataType>(clusterId))){
            ClusterInfo currentClusterInfo = clusterInfoMap->value(static_cast<dataType>(clusterId));

            // All nine fields in column order (unitannotation.h); the first five
            // keep their historical positions.
            clusterInformation.append(currentClusterInfo.annotation().fields());
        }
    }

    /** Gets the map of cluster user information.
     * @param pGroup the current electrod group id.
     * @param clusterUserInformationMap map given the cluster user information, the key is the cluster id and the value an instance of ClusterUserInformation.
  */
    void getClusterUserInformation (int pGroup,QMap<int,ClusterUserInformation>& clusterUserInformationMap)const;

    /**Creates the feature file to automatically recluster the clusters contained in @p clustersToRecluster.
  * @param clustersToRecluster list of clusters to recluster.
  * @param fetFile file to which the data will be saved.
  */
    void createFeatureFile(QList<int>& clustersToRecluster,QFile& fetFile);

    /** What a recluster against references found (integrateReclusteredClusters, @c against). */
    struct ReclusterAgainstReport {
        struct Reference {
            int    id = -1;
            qint64 spikes = 0;             ///< the cluster's spikes
            qint64 pooled = 0;             ///< of them, how many went to the sorter
            QMap<int, qint64> byPiece;     ///< new cluster id -> its pooled spikes the sorter put there
            qint64 elsewhere = 0;          ///< its pooled spikes in sorter clusters without a mixed spike
            qint64 largest = 0;            ///< its pooled spikes in its largest sorter cluster
        };
        int    mixed = -1;
        qint64 mixedSpikes = 0;
        QList<Reference> references;
        QMap<int, qint64> pieces;          ///< new cluster id -> spikes of the mixed cluster in it
        QMap<int, dataType> pieceRow;      ///< new cluster id -> one feature row of it (the id may be
                                           ///< renumbered afterwards; the row says which cluster it is now)
        int    ignored = 0;                ///< sorter clusters without a spike of the mixed cluster
    };
    /** The feature file of a recluster AGAINST REFERENCES: every spike of @p mixed, pooled with the
     *  spikes of each cluster of @p references -- all of one with up to @p referenceCap spikes,
     *  else the @p referenceCap nearest in time to the mixed cluster's (those inside its time span,
     *  thinned evenly; the nearest outside it when the span holds fewer).  The integration that
     *  follows (@c against) changes the mixed cluster only. */
    void createFeatureFileAgainst(int mixed, const QList<int>& references, dataType referenceCap, QFile& fetFile);
    const ReclusterAgainstReport& reclusterAgainstReport() const { return againstReport; }

    /** The recluster table in TIME order.  Fills reclusteringSpikesByCluster with the
     *  spikes of @p clustersToRecluster -- as createFeatureFile does, but sorted by
     *  feature row (ascending spike index), so a sub-session written from it has a
     *  time-sorted .res with every file in the same order -- and writes their
     *  features to @p fetPath in the binary .fet layout.  integrateReclusteredClusters
     *  then maps the engine's .clu back through the same table.  Returns the 1-based
     *  feature rows in table order (empty on a desync, as createFeatureFile aborts). */
    QVector<dataType> createFeatureFileSorted(QList<int>& clustersToRecluster, const QString& fetPath);

    /** patch76 — Build a mean-subtracted sub-dimensional feature file for
     *  ONE cluster.  For each spike, subtract the cluster's mean feature
     *  vector to get the residual, then project the residuals onto the
     *  top K eigenvectors of the residual covariance matrix.  The output
     *  .fet has K residual-PCA dimensions plus the original timestamp
     *  column (so KKExp's chunk-by-time machinery still works).
     *  Returns the number of dimensions actually written (K + 1), or 0
     *  on failure.
     *  @param clusterId  ID of the single cluster to recluster.
     *  @param K          desired number of residual-PCA components.
     *  @param fetFile    output .fet file (will be re-opened in binary).
     *  @param eigvals    optional out: top-K eigenvalues in descending order.
     */
    int createMeanSubtractedSubdimFeatureFile(int clusterId, int K,
                                              QFile& fetFile,
                                              QVector<double>* eigvals = nullptr);

    /** Like createMeanSubtractedSubdimFeatureFile, but operates in raw
     *  waveform space and centres on the per-point MEDIAN of the spikes
     *  pooled across all @p clusterIds.  Reads each spike's waveform from the
     *  .spk file, subtracts the per-(channel,sample) median template (robust
     *  to drift/outliers), PCA-projects the residual waveforms, and writes the
     *  top-K residual components as the recluster .fet.  Returns K+1 or 0.
     *  @param clusterIds one or more clusters whose spikes are pooled.
     *  @param K          desired number of residual-PCA components.
     *  @param fetFile    output .fet file (will be re-opened in binary).
     *  @param eigvals    optional out: top-K eigenvalues in descending order.
     */
    int createMedianWaveformResidualFeatureFile(const QList<int>& clusterIds,
                                                int K, QFile& fetFile,
                                                QVector<double>* eigvals = nullptr);

    /**Integrates the clusters obtained by automatic reclustering.
  * Suppress the reclustered ones and add the newly created ones.
  * @param clustersToRecluster list of clusters reclustered.
  * @param reclusteredClusterList output parameter, the list of the newly created clusters.
  * The list will be empty if the integration is not successful.
  * @param clusterFile cluster file created by the automatic reclustering program.
  * @return true if the integration is successful, false otherwise.
  */
    bool integrateReclusteredClusters(QList<int>& clustersToRecluster, QList<int>& reclusteredClusterList, QFile &clusterFile,
                                      bool against = false);

    /**
  * Informs if the the variables need it by the traceView are available. Those variables are retrieve only from
  * the YAML parameter file (the current for
  * @return true if the variables are available, false otherwise.*/
    bool isTraceViewVariablesAvailable()const {return traceViewVariablesAvailable;}

    /**
  *Returns the acquisition system resolution.
  */
    int getResolution()const{return nbBits;}
    /**Returns the total number of channels used during the recording.*/
    int getTotalNbChannels()const{return totalNbChannels;}
    /**Returns the sampling rate in Hz.*/
    double getSamplingRate()const{return samplingRate;}
    /**Returns the acquisition system voltage range.*/
    int getVoltageRange()const{return voltageRange;}
    /**Returns the acquisition system offset.*/
    int getOffset()const{return initialOffset;}
    /**Returns the acquisition system amplification.*/
    int getAmplification()const{return amplification;}
    /**Returns the number of samples used to describe a waveform.*/
    int getNbSamplesInWaveform()const{return nbSamplesInWaveform;}
    /**Returns the sample index of the peak.*/
    int getPeakPositionInWaveform()const{return peakPositionInWaveform;}
    /**Returns the list of channels of the current electrode.*/
    QList<int>& getCurrentChannels(){return currentChannels;}

private:

    /** See setProtectsReservedClusters. */
    bool protectsReserved = true;
    dataType freshIdFloor = 0;        ///< see setFreshIdFloor

    /** Native-width implementation of createMedianWaveformResidualFeatureFile.
     *  T is the acquisition sample type (int16 for two-byte recordings,
     *  int32 otherwise); the in-memory waveform store uses T so an exact
     *  per-point median costs half the memory of a double store. */
    template <class T>
    int medianWaveformResidualImpl(const QList<int>& clusterIds, int K,
                                   QFile& fetFile, QVector<double>* eigvalsOut);

    /**
  * String indicating what is the status of the processing of the waveform information.
  */
    enum Status{NOT_AVAILABLE=1,IN_PROCESS=2,READY=3};

    MinMaxThread* minMaxThread;

    int nbChannels = 0;
    int nbSamplesInWaveform = 0;
    int peakPositionInWaveform = 0;
    int baseNbSamplesInWaveform = 0;        // the parameter file's, before any super-sampling
    int basePeakPositionInWaveform = 0;
    int supersampleFactorInUse = 1;
    QList<int> channelIds;
    int nbRefactorySample = 0;
    int RMSIntWindowLength = 0;
    float firingRate = 0.0f;
    int nbSampleBeforePeak = 0;
    int nbSampleAfterPeak = 0;
    int windowLengthToRealign = 0;
    int peakPositionToRealign = 0;
    int nbFeaturesbyChannel = 0;
    int nbSamplesByPCA = 0;
    float HighPassFilterFreq = 0.0f;
    int nbDimensions = 0;
    long nbSpikes;
    int lowPassFilterFreq = 0;
    /**Sampling rate (time between two samples) in micro seconds.*/
    double samplingInterval = 0.0;
    double samplingRate = 0.0;
    int nbTotalElectrodes = 0;
    int nbBits = 0;
    QString spkFileName;
    /**The CURRENT file version's reader (epoch-snapshot step 2): shared
    * into every published snapshot, replaced — never mutated — when the
    * file behind spkFileName changes (see installSpkReader).*/
    std::shared_ptr<SpkReader> spkReaderInstance;
    int voltageRange = 0;
    int amplification = 0;
    int initialOffset = 0;
    int totalNbChannels = 0;
    bool traceViewVariablesAvailable;
    QList<int> currentChannels;

    /**
  * A array which contains the coefficients  to apply the spike samples in
  * order to upsample the waveform.
  * the principal componants
  * the Valley to peak amplitude
  * the peak to valley amplitude
  * the max of the to previous data
  * the width of the spike
  * the time of the spike
  */
    // Array<dataType> coeff;

    /**
  * A array which contains the features for each spike:
  * the principal componants
  * the Valley to peak amplitude
  * the peak to valley amplitude
  * the max of the to previous data
  * the width of the spike
  * the time of the spike
  */

    Array<dataType> features;
    /**
  * A two line array which contains sorted by cluster numbers and then by time:
  * the row index of the spike in features
  * the id of the cluster
  *
  * Held by shared_ptr since the epoch-snapshot conversion (step 1): every
  * published ClusteringSnapshot shares ownership of the table that was
  * current at its epoch, so an edit swapping in a successor can never free
  * a table a captured snapshot (a running job) still reads.
  */
    std::shared_ptr<SortableTable> spikesByCluster;

    /**
  * Represents information on a cluster:
  * the index of the first spike of a given cluster number in spikesByCluster
  * the number of spikes of the cluster
  * and optionnally information added by the user:
  * the structure where the cluster is located
  * the type of the unit
  * the isolation distance
  * the quality
  * notes
  */
    class ClusterInfo {

    public:
        explicit ClusterInfo(const QString& pStructure = QString(), const QString& pType = QString(),const QString& pID = QString(),const QString& pQuality = QString(),const QString& pNotes = QString())
            { ann.structure = pStructure; ann.type = pType; ann.isolationDistance = pID; ann.quality = pQuality; ann.notes = pNotes; }
        ClusterInfo(dataType pos, dataType nb,const QString& pStructure = QString(),const QString& pType = QString(),const QString& pID = QString(),const QString& pQuality = QString(),const QString& pNotes = QString())
            :position(pos),spikeNb(nb)
            { ann.structure = pStructure; ann.type = pType; ann.isolationDistance = pID; ann.quality = pQuality; ann.notes = pNotes; }
        /** A cluster span carrying an existing unit's annotation (every field). */
        ClusterInfo(dataType pos, dataType nb, const UnitAnnotation& pAnnotation)
            :position(pos),spikeNb(nb),ann(pAnnotation){}
        ~ClusterInfo(){}
         dataType firstSpikePosition() const {return position;}
         dataType nbSpikes() const {return spikeNb;}
         void setNbSpikes(dataType nbSpikes){spikeNb = nbSpikes;}
         void setFirstSpikePosition(dataType pos){this->position = pos;}

         /** Everything the curator recorded about the unit. */
         const UnitAnnotation& annotation() const { return ann; }
         void setAnnotation(const UnitAnnotation& a) { ann = a; }

         QString getStructure() const { return ann.structure; }
         QString getType() const { return ann.type; }
         QString getId() const { return ann.isolationDistance; }
         QString getQuality() const { return ann.quality; }
         QString getNotes() const { return ann.notes; }

         void setStructure(const QString& pStructure) { ann.structure = pStructure; }
         void setType(const QString& pType) { ann.type = pType; }
         void setId(const QString& pId) { ann.isolationDistance = pId; }
         void setQuality(const QString& pQuality) { ann.quality = pQuality; }
         void setNotes(const QString& pNotes) { ann.notes = pNotes; }

    private:
        // Zero-initialised so a default-constructed ClusterInfo — e.g. the one
        // QMap returns/inserts for a missing cluster id — has a benign empty
        // span (firstSpikePosition 0, nbSpikes 0) instead of garbage.  Without
        // this, iterating a cluster id absent from the active clustering (which
        // happens transiently when the parent<->child active clustering is
        // switched) reads spikesByCluster/features out of bounds and segfaults.
        dataType position = 0;
        dataType spikeNb = 0;

        /** Structure, type, isolation distance, quality, notes, region,
         *  division, atlas, region id (unitannotation.h). */
        UnitAnnotation ann;
    } ;

    typedef QMap<dataType,ClusterInfo> ClusterInfoMap;

    /**Contains ClusterInfo
  * key: cluster number
  * value: a ClusterInfo (which gives:
  * the index of the first spike in spikesByCluster and the number of spikes for a given cluster)
  *
  * Held by shared_ptr since the epoch-snapshot conversion (step 1); see
  * spikesByCluster above.
  */
    std::shared_ptr<ClusterInfoMap> clusterInfoMap;

    /**The undo and redo histories as SNAPSHOTS (epoch-snapshot step 8):
  * prepareUndo pushes the pre-edit epoch, undo/redo move epochs between
  * the two lists and re-adopt the popped epoch's tables.  Replacing the
  * four parallel table lists, a snapshot carries everything its epoch
  * owned — so when the byte context is unchanged (same reader, same
  * overlay generation) an undo re-adopts the epoch's waveform and
  * correlogram stores wholesale (publishSnapshotAdopting) and the caches
  * come back INSTANTLY, instead of the carry-forward recomputing what
  * that epoch already held.  dimensionChangedUndo/Redo stay parallel:
  * per-ACTION metadata, not epoch state.*/
    QList<std::shared_ptr<const ClusteringSnapshot>> undoSnapshots;
    QList<std::shared_ptr<const ClusteringSnapshot>> redoSnapshots;

    /**Builds a fresh ClusteringSnapshot from the current tables under the
    * mutex and publishes it.  Called at the end of every operation that
    * changed the membership: the two core initialize() overloads, the
    * prepareUndo() commit point every forward edit funnels through,
    * undo()/redo(), and the paths that swap outside the undo protocol
    * (restoreClusterLabels, resyncClusterInfoMapFromRowTable,
    * moveSpikeSubset's trailing cleanup).  Must be called with the mutex
    * NOT held.*/
    void publishSnapshot();

    /**Installs a fresh, eagerly-opened reader for @p path as the current
    * one.  Callers that changed which FILE the layer reads republish
    * afterwards (setSpkFileName / reopenSpkReader); initialize() relies on
    * its own later publication.*/
    void installSpkReader(const QString& path, bool inMemory = true);

    /**Publishes the re-adopted tables as a new epoch, taking @p source's
    * waveform and correlogram stores with them when @p source's byte
    * context is still the live one (same reader, same overlay
    * generation) — the undo/redo fast path (epoch-snapshot step 8).  A
    * moved byte context (a realign/nudge batch, a file redirect since
    * that epoch) falls back to publishSnapshot() and its carry-forward.*/
    void publishSnapshotAdopting(const std::shared_ptr<const ClusteringSnapshot>& source);

public:
    /**Publishes a batch of rewritten .spk records into the overlay
    * (epoch-snapshot step 7): the new generation = the previous one's
    * entries (shared) plus @p batch, the previous generation goes onto the
    * history stack for revertLastSpkOverlayBatch(), and a new epoch is
    * published so readers from here on see the batch.  Keys are byte
    * offsets, values whole records — see spkoverlay.h.  Called by the
    * byte writers (realign, nudge) after writing the same records into
    * the pending file (which stays the journal for Save and for the
    * writers' own readbacks).  @p revertible: true pushes the previous
    * generation onto the history stack, so that revertLastSpkOverlayBatch()
    * can pop it; the nudge passes false, so a pop can only ever take a
    * realign's batch.  (Nothing pops one today: a realign is not undoable,
    * doc/dev/ROADMAP.md.)*/
    void applySpkOverlayBatch(const QHash<qint64, std::shared_ptr<const QByteArray>>& batch,
                              bool revertible);

    /**Restores the overlay generation from before the last
    * applySpkOverlayBatch() and republishes — the reject path.  Earlier
    * uncommitted batches stay readable (the historical reseed-and-forget
    * lost their bytes while their in-memory features stayed applied).*/
    void revertLastSpkOverlayBatch();

    /**Drops the overlay and its history and republishes — the Save path:
    * the committed base now holds the same bytes, so reads fall through
    * to the descriptor.*/
    void clearSpkOverlay();

    /**Installs the corrected collision rows (keys: byte offsets in the .spk
    * this layer reads now, values: whole records; null or empty = none),
    * drops the waveform caches of @p clusters -- every cluster holding a
    * row that is, or was, corrected -- and publishes a new epoch.*/
    void setSpkcOverlay(std::shared_ptr<const SpkOverlay> overlay, const QList<int>& clusters);
    bool isSpkcShown() const { return spkcShown; }
    /**Corrected rows a read is served from now (0 when hidden or stale).*/
    qint64 spkcActiveRecordCount() const;
    /**The RESIDUAL records of collision rows (KlustersDoc::rebuildResiduals: the partner's spike of
    * each, .spkr) for the waveform view to show in place of those rows' records.  Read by the
    * waveform TABLES only (WaveformData::read) -- never by the mean and median templates, the
    * features or any tool: a residual is another unit's spike and must not be taken for the row's.
    * Null turns the display off.  Drops every cluster's waveform table so the views reload.*/
    void setResidualRecords(std::shared_ptr<const SpkOverlay> overlay);
    /**Fills cluster @p clusterId's sample waveform table (up to @p nbSpkToDisplay spikes) on the
    * calling thread, as the waveform view's worker does: for the self-tests, which then walk
    * it with sampleWaveformIterator().  True when the table is ready.*/
    bool loadSampleWaveformTable(int clusterId, dataType nbSpkToDisplay){
        return getSampleWaveformPoints(currentSnapshot(), clusterId, nbSpkToDisplay) == READY;
    }
    /**For the self-tests: the published epoch's number, and what its waveform
    * store holds for @p clusterId in the sample (@p sampleMode) or time-frame
    * mode — the spikes' and the mean's Status.  False when the epoch has no
    * entry for the cluster.*/
    bool waveformEntryStatus(int clusterId, bool sampleMode, qint64& epoch, int& spikes, int& mean) const;
    /**The residual records now shown, or null.*/
    std::shared_ptr<const SpkOverlay> residualRecords() const;
    /**The rows the waveform and cluster views show (View > Show Only Collisions): a flag per
    * spike row, 0-based; a row past its end is not shown.  Null: every row.  Read by the
    * waveform TABLES (which spikes of a cluster are sampled, and so the mean and the spread
    * drawn from them) and by the cluster view's drawing and selecting -- never by a template,
    * a correlogram, a count or any tool.  Drops every cluster's waveform table so the views
    * reload.*/
    void setShownRows(std::shared_ptr<const std::vector<char>> rows);
    std::shared_ptr<const std::vector<char>> shownRows() const;
    /**How many spikes of @p clusterId the views show: all of them without setShownRows().*/
    dataType nbOfShownSpikes(dataType clusterId){
        if(!shownRows()) return nbOfSpikes(clusterId);
        dataType n = 0;
        for(Iterator it = shownIterator(clusterId); it.hasNext(); it.next()) ++n;
        return n;
    }
    /**Whether the 1-based feature row @p featuresRowIndex is in @p shown (null: every row is).*/
    static bool rowShownIn(const std::shared_ptr<const std::vector<char>>& shown, dataType featuresRowIndex){
        if(!shown) return true;
        const std::size_t r0 = static_cast<std::size_t>(featuresRowIndex) - 1;
        return featuresRowIndex >= 1 && r0 < shown->size() && (*shown)[r0];
    }
    /**Takes the rows that are not shown out of @p positions (one row of 1-based feature rows,
    * as spikePositions() fills it).  Nothing is done without setShownRows().*/
    void keepShownRows(SortableTable& positions) const;
    /**True when corrected rows are held but were built against another
    * .spk than the one read now (a space switch, a re-opened file).*/
    bool spkcIsStale() const;

private:
    /**The live overlay generation (guarded by mutex; published into every
    * snapshot).  Null until the first batch.*/
    std::shared_ptr<const SpkOverlay> spkOverlayLive;
    /**Superseded generations, one per uncommitted batch, for the reject
    * path; cleared at Save.*/
    QList<std::shared_ptr<const SpkOverlay>> spkOverlayHistory;
    /**The corrected collision rows (guarded by mutex), the reader they were
    * built against, and whether they are shown.  A snapshot carries them
    * only while that reader is still the live one: after a space switch or
    * a re-opened file the same byte offsets are other waveforms.*/
    std::shared_ptr<const SpkOverlay> spkcLive;
    std::shared_ptr<SpkReader> spkcReader;
    bool spkcShown = true;
    /**spkcLive when it applies to what is read now (call with mutex held).*/
    std::shared_ptr<const SpkOverlay> spkcForSnapshot() const {
        return (spkcShown && spkcLive && spkcReader == spkReaderInstance) ? spkcLive : nullptr;
    }

    /**The published snapshot (guarded by mutex; read via currentSnapshot()).*/
    std::shared_ptr<const ClusteringSnapshot> snapshot;
    /**Monotonic epoch source for publishSnapshot().*/
    quint64 snapshotEpochCounter = 0;

    /**List of the maximum of each dimension*/
    Array<dataType> dimensionMaxima;
    /**List of the minimum of each dimension*/
    Array<dataType> dimensionMinima;

    /**Feature row (spike) giving the maximum of each dimension (sorted by dimension).
    * Rows are stable spike identities: unlike cluster ids they survive renumbering,
    * merges and every other relabel, so the incremental skip in
    * minMaxDimensionCalculation stays sound without any committer keeping these
    * in step.  What the skip needs to know is only whether the extremal spikes
    * are still outside cluster 0 after the edit.*/
    QList<dataType> rowsGivingMaximum;

    /**Feature row (spike) giving the minimum of each dimension (sorted by dimension)*/
    QList<dataType> rowsGivingMinimum;

    /**QT object providing access serialization between threads*/
    mutable QMutex mutex;  // mutable: locked in const methods called from worker threads

    /**List containing the the dimension change status of each action of the undo list*/
    QList<bool> dimensionChangedUndo;

    /**List containing the the dimension change status of each action of the redo list*/
    QList<bool> dimensionChangedRedo;

    /**True is the data where recording using a 12 or 16 bits recording system which
  * gives data coded on 2 bytes, false otherwise (the recording is then assume to be 32 bits
  * and then the data are coded on 4 bytes.*/
    bool isTwoBytesRecording = false;

    /**
  * String indicating in which presentation mode the user is (sample, time frame).
  */
    enum WaveformMode{SAMPLE=1,TIME_FRAME=2};

    /** Per-cluster waveform-cache status flags.
     *  Tracks whether each of the four cached views (sample-form raw,
     *  time-frame-form raw, sample-form mean, time-frame-form mean) is
     *  currently AVAILABLE, NOT_AVAILABLE, or IN_PROGRESS for a given
     *  cluster.  One instance per cluster, in its epoch's
     *  WaveformCacheStore.  (The historical `clusterModified` dirty bit is
     *  gone with the live cache it protected: an epoch's membership is
     *  immutable, so an entry can never be stale within its store —
     *  epoch-snapshot step 3b.)
     */
    class WaveformStatus{
    public:
        explicit WaveformStatus(Status sampleSt = NOT_AVAILABLE,Status timeFrameSt = NOT_AVAILABLE,Status sampleMeanSt = NOT_AVAILABLE,Status timeFrameMeanSt = NOT_AVAILABLE )
            :sample(sampleSt),timeFrame(timeFrameSt),sampleMean(sampleMeanSt),timeFrameMean(timeFrameMeanSt){}
        WaveformStatus(const WaveformStatus& s):sample(s.sample),timeFrame(s.timeFrame),sampleMean(s.sampleMean),timeFrameMean(s.timeFrameMean){}
        ~WaveformStatus(){}
        void setSampleStatus(Status status){sample = status;}
        Status sampleStatus() const {return sample;}
        void setTimeFrameStatus(Status status){timeFrame = status;}
        Status timeFrameStatus() const {return timeFrame;}
        void setSampleMeanStatus(Status status){sampleMean = status;}
        Status sampleMeanStatus() const {return sampleMean;}
        void setTimeFrameMeanStatus(Status status){timeFrameMean = status;}
        Status timeFrameMeanStatus() const {return timeFrameMean;}
        bool isInProcess() const {
            if(sample == IN_PROCESS || timeFrame == IN_PROCESS || sampleMean == IN_PROCESS || timeFrameMean == IN_PROCESS) return true;
            else return false;
        }
    private:
        Status sample;
        Status timeFrame;
        Status sampleMean;
        Status timeFrameMean;
    };

    class Waveforms;
    friend class Waveforms;

    /**
  * Represents waveform data for a cluster:
  * This class is the purely virtual parent.
  */
    class Waveforms{

    public:
        virtual ~Waveforms(){}
        dataType indexOfTimeEnd() const {return timeEndIndex;}
        void setIndexOfTimeEnd(dataType index){timeEndIndex = index;}
        dataType startTime() const {return timeStart;}
        void setStartTime(dataType time){timeStart = time;}
        dataType endTime() const {return timeEnd;}
        void setEndTime(dataType time){timeEnd = time;}
        // A getter, read by several jobs at once: it stored the mode asked into a member nothing read
        // (a data race between two waveform jobs).
        dataType nbOfSpikes(WaveformMode waveformMode) const {
            if(waveformMode == SAMPLE) return nbSampleSpikes;
            else return nbTimeFrameSpikes;
        }
        dataType nbOfSpikesAsked() const {return nbSpikesAsked;}
        void setNbOfSpikesAsked(dataType nb) {nbSpikesAsked = nb;}

        virtual void setSize(dataType size,WaveformMode waveformMode) = 0;
        virtual dataType getSample(dataType index) const = 0;
        virtual dataType getTimeFrame(dataType index) const  = 0;
        virtual dataType getSampleMean(dataType index) const  = 0;
        virtual dataType getTimeFrameMean(dataType index) const  = 0;
        virtual dataType getSampleStDeviation(dataType index) const  = 0;
        virtual dataType getTimeFrameStDeviation(dataType index) const  = 0;

        /** Read up to @p nbSpkToDisplay waveform records from @p spikeFile
         *  for the spikes whose row indices are listed in @p positionOfSpikes.
         *  Stores the samples into the implementation's internal buffer
         *  (sample-mode storage; see setSize / getSample for layout).
         *
         *  Used for "all spikes" mode where the caller wants every member
         *  of the cluster up to a display cap.  @p nbSpikesOfCluster is
         *  the total cluster size (a hint for buffer sizing).
         *  Reads through the epoch's snapshot — its overlay of rewritten
         *  records first, its pinned descriptor otherwise (positioned reads,
         *  no seek state) — so any number of loaders run concurrently and
         *  every epoch sees its own bytes (epoch-snapshot step 7).
         */
        virtual void read(SortableTable& positionOfSpikes,dataType nbSpikesOfCluster,const ClusteringSnapshot& snap,dataType nbSpkToDisplay) = 0;

        /** Read the contiguous range [@p currentSpikeIndex .. @p end] of
         *  spike records from @p spikeFile into the implementation's
         *  time-frame buffer.  Used for time-frame display where only
         *  spikes within a time window are shown; @p currentSpikeIndex
         *  is updated on return to point past the last record read so
         *  the caller can resume scanning.  Snapshot access, as above.
         */
        virtual void read(SortableTable& positionOfSpikes,dataType nbSpikesOfCluster,const ClusteringSnapshot& snap,dataType& currentSpikeIndex,dataType end) = 0;

        virtual void calculateMean(WaveformMode waveformMode) = 0;

        /** The normalised residual variance of the spikes held for
         *  @p waveformMode about their median waveform (waveformquality.h),
         *  as calculateMean() last computed it; NaN before that, or when
         *  there were too few spikes. */
        double residualVariance(WaveformMode waveformMode) const {
            return waveformMode == SAMPLE ? sampleResidualVariance : timeFrameResidualVariance;
        }

    protected:
        Waveforms(Data& d,dataType nbSample = 0,dataType nbTimeFrame = 0,dataType index = 0,dataType startTime = 0,dataType endTime = 0)
            :data(d),
             timeEndIndex(index),
             timeStart(startTime),
             timeEnd(endTime),
             nbSampleSpikes(nbSample),       // were left uninitialized (cppcheck)
             nbTimeFrameSpikes(nbTimeFrame),
             nbPtsBySpike(data.nbChannels * data.nbSamplesInWaveform),
             nbSpikesAsked(0){
        }

    protected:
        Data& data;
        dataType timeEndIndex;
        dataType timeStart;
        dataType timeEnd;
        dataType nbSampleSpikes;
        dataType nbTimeFrameSpikes;
        int nbPtsBySpike;
        dataType nbSpikesAsked;
        double sampleResidualVariance = std::numeric_limits<double>::quiet_NaN();
        double timeFrameResidualVariance = std::numeric_limits<double>::quiet_NaN();
    } ;

    template <class T>
    class WaveformData;

    friend class WaveformData<class T>;

    /**
  * Represents waveform data for a cluster. Has the spike information format
  * relyes on the recording system (either a 12 or 16 bits recording system),
  * this class is a template to allow the internal use type to be a short or a long int.
  */
    template <class T>
    class WaveformData : public Waveforms {

    public:
        explicit WaveformData(Data& d,dataType nbSample = 0,dataType nbTimeFrame = 0,dataType index = 0,dataType startTime = 0,dataType endTime = 0):
            Waveforms(d,nbSample,nbTimeFrame,index,startTime,endTime){
            // std::vector members are default-constructed empty
        }
        ~WaveformData(){
            // std::vector members clean up automatically
        }
        /**Specifies the number of spikes which can be store.*/
        void setSize(dataType size,WaveformMode waveformMode = SAMPLE) override;
        dataType getSample(dataType index) const override {
            return static_cast<dataType>(sampleSpikesTable[index]);
        }
        dataType getTimeFrame(dataType index) const override {
            return static_cast<dataType>(timeFrameSpikesTable[index]);
        }
        dataType getSampleMean(dataType index) const override {
            return static_cast<dataType>(sampleMeanTable[index]);
        }
        dataType getTimeFrameMean(dataType index) const override {
            return static_cast<dataType>(timeFrameMeanTable[index]);
        }
        dataType getSampleStDeviation(dataType index) const override {
            return static_cast<dataType>(sampleStDeviationTable[index]);
        }
        dataType getTimeFrameStDeviation(dataType index) const override {
            return static_cast<dataType>(timeFrameStDeviationTable[index]);
        }
        void read(SortableTable& positionOfSpikes,dataType currentSpikeIndex,const ClusteringSnapshot& snap,dataType nbSpkToDisplay) override;
        void read(SortableTable& positionOfSpikes,dataType nbSpikesOfCluster,const ClusteringSnapshot& snap,dataType& currentSpikeIndex,dataType end) override;
        void calculateMean(WaveformMode waveformMode = SAMPLE) override;
    private:
        std::vector<T> sampleSpikesTable;
        std::vector<T> timeFrameSpikesTable;
        std::vector<T> sampleMeanTable;
        std::vector<T> timeFrameMeanTable;
        std::vector<T> sampleStDeviationTable;
        std::vector<T> timeFrameStDeviationTable;
    } ;


    /**A parked waveform waiter (subscribe-don't-wait, epoch-snapshot step
    * 3a): completes its ticket share when the computation it overlapped
    * with reaches a terminal.  Kept per (cluster, mode) in its epoch's
    * WaveformCacheStore, guarded by the store mutex.*/
    struct WaveformWaiter {
        std::shared_ptr<RequestTicket> ticket;
        bool     wantsMean = false;   ///< completes on mean-ready, else on spikes-ready
        dataType p1 = 0;              ///< SAMPLE: nbSpkToDisplay; TIME_FRAME: start
        dataType p2 = 0;              ///< TIME_FRAME: end
        bool     failMarksTicket = false;
    };

    /**The waveform display cache of ONE epoch (epoch-snapshot step 3b).
    * Owned by the ClusteringSnapshot it was published with and internally
    * synchronized; jobs fill the store of the snapshot they captured, the
    * display reads the current snapshot's store.  Because the epoch's
    * membership is immutable, the whole invalidation vocabulary of the old
    * Data-owned cache — the clusterModified flag, the delete-or-flag walks
    * in every edit committer — has no referent anymore: an edit publishes a
    * new store, carrying over (see publishSnapshot) the entries of clusters
    * whose spikes are unchanged, and everything else simply dies with its
    * epoch.  The only in-epoch removal left is dropWaveformEntry(), for
    * writers that change the waveform BYTES without touching membership
    * (the realign nudge).  Waveforms objects are shared_ptr-held: a display
    * iterator or a mid-compute owner keeps its object alive across a drop
    * or an epoch change.*/
    struct WaveformCacheStore {
        mutable QMutex m;
        QMap<int,WaveformStatus> status;
        QHash<int, std::shared_ptr<Waveforms>> byCluster;
        QHash<QPair<int,int>, QList<WaveformWaiter>> waiters; // key (clusterId, mode)
    };

    /**Completes/serves the waiters parked on (@p clusterId, @p mode) in
    * @p snap's store after a computation terminal.  @p meanEvent tells which
    * computation ended (the mean, or the spike fetch); @p ok whether it
    * succeeded.  On a successful SPIKE terminal, plain waiters complete and
    * mean waiters are SERVED: the caller (the spike computation's owner)
    * computes the mean with each waiter's own parameters, completing,
    * failing or re-parking them by the outcome.  Must be called with the
    * store mutex NOT held (it may run a mean computation).*/
    void flushWaveformWaiters(const std::shared_ptr<const ClusteringSnapshot>& snap,
                              int clusterId, int mode, bool meanEvent, bool ok);

    /**The computation bodies of the four waveform functions, against
    * @p snap's membership, reader and store; the public names are thin
    * wrappers that flush the waiters at the terminals.*/
    Status getSampleWaveformPointsInner(const std::shared_ptr<const ClusteringSnapshot>& snap,int clusterId,dataType nbSpkToDisplay);
    Status getTimeFrameWaveformPointsInner(const std::shared_ptr<const ClusteringSnapshot>& snap,int clusterId,dataType start,dataType end);
    Status calculateSampleMeanInner(const std::shared_ptr<const ClusteringSnapshot>& snap,int clusterId,dataType nbSpkToDisplay);
    Status calculateTimeFrameMeanInner(const std::shared_ptr<const ClusteringSnapshot>& snap,int clusterId,dataType start,dataType end);

    /**Removes @p clusterId's entry (status and Waveforms object) from the
    * CURRENT epoch's store and fails the waiters parked on it — the entry's
    * owner, if one is mid-flight, no longer reaches them: its terminals are
    * contains-guarded, so its result is discarded and its own completion
    * still posts.  The one in-epoch removal (see WaveformCacheStore); the
    * public face is invalidateWaveformCache().  Must be called with
    * Data::mutex NOT held (it reads the current snapshot).*/
    void dropWaveformEntry(int clusterId);

    /**Compact mean/SD template per cluster; see buildMissingClusterTemplates().
     * Independent of the waveform display cache, which only covers displayed
     * clusters.*/
    QHash<int, ClusterTemplate> clusterTemplates;

    /**Boolean use to inform the MinMaxThread that an undo or a redo is in process and that it has to stop.*/
    std::atomic_bool undoRedoInProcess;
    std::shared_ptr<const SpkOverlay> residualShown;   // guarded by mutex; see setResidualRecords
    std::shared_ptr<const std::vector<char>> shownRowFlags;   // guarded by mutex; see setShownRows

    /**Boolean use to inform the MinMaxThread that the cluster 0 has changed and that it has to stop.*/
    std::atomic_bool clusterZeroJustModified;

    class Correlation;
    friend class Correlation;

    /**
  * Represents correlation data for a pair of clusters.
  */
    class Correlation{

    public:
        explicit Correlation(Data& d):data(d){
            reset();
        }
        Correlation(Data& d,int size,int timeWindow):data(d),status(IN_PROCESS),binSize(size),timeFrame(timeWindow){
            max = 0;
            asymptote = 0;
            nbBins = 0;
            firingRate = 0;
        }
        ~Correlation(){
        }
        void reset(){
            max = 0;
            asymptote = 0;
            binSize = 0;
            timeFrame = 0;
            nbBins = 0;
            firingRate = 0;
        }
        void setStatus(Status s){status = s;}
        Status getStatus() const {return status;}
        Status getStatus(int size,int timeWindow) const {
            if(binSize != size || timeFrame != timeWindow) return NOT_AVAILABLE;
            else return status;
        }
        /**Returns the size of a bin in milliseconds*/
        int getBinSize() const {return binSize;}
        void setBinSize(int size){binSize = size;}
        /**Returns the size of the time window in milliseconds*/
        int getTimeWindow() const {return timeFrame;}
        void setTimeWindow(int timeWindow){timeFrame = timeWindow;}
        uint getMaximum() const {return max;}
        void setMaximum(uint m){max = m;}
        float getShoulder() const {return asymptote;}
        void setShoulder(float s){asymptote = s;}
        /** Compute the cross-correlogram (or auto-correlogram) of the
         *  spike-time sequences in @p spikesOfCluster1 and @p spikesOfCluster2.
         *
         *  Bins time-lag offsets between every spike pair into 2*halfBins+1
         *  buckets of width @p binSizeInRU recording units, restricted to
         *  lags in [-timeWindowInRU, +timeWindowInRU].  Counts are stored
         *  in `values`; firing rate is updated.
         *
         *  @param spikesOfCluster1   Reference (centre-of-window) spike train.
         *  @param spikesOfCluster2   Probe spike train.  Same as cluster 1
         *                            for an autocorrelogram.
         *  @param binSizeInRU        Bin width in recording sample units.
         *  @param timeWindowInRU     Half-width of the histogram in recording units.
         *  @param halfBins           Number of bins per side (so total bins = 2*halfBins+1).
         *  @param autoCorrelogram    If true, the centre bin is zeroed
         *                            (suppress trivial lag-zero self-pairs).
         */
        void calculateCorrelation(SortableTable& spikesOfCluster1,SortableTable& spikesOfCluster2,double binSizeInRU,double timeWindowInRU,int halfBins,bool autoCorrelogram);
        int getNbBins(){return nbBins;}
        void setNbBins(int nb){nbBins = nb;}
        uint getValue(int index){return values[index];}
        float getFiringRate() const {return firingRate;}

    private:
        Data& data;
        std::vector<uint> values;
        Status status = NOT_AVAILABLE;
        int binSize;
        int timeFrame;
        uint max;
        float asymptote;
        int nbBins;
        float firingRate;
    } ;

    /**A parked correlogram waiter (subscribe-don't-wait, epoch-snapshot
    * step 4, the correlogram twin of WaveformWaiter): completes its ticket
    * share when the computation it overlapped with reaches its terminal.
    * No failure flag: a pair that cannot be delivered is a skip — the old
    * poll simply moved on — so every terminal completes the waiter the
    * same way.*/
    struct CorrelationWaiter {
        std::shared_ptr<RequestTicket> ticket;
    };

    /**The correlogram cache of ONE epoch (epoch-snapshot step 4), the
    * correlogram counterpart of WaveformCacheStore: owned by the
    * ClusteringSnapshot it was published with, internally synchronized,
    * filled by the jobs that captured the snapshot, read by the display
    * through the current one, dead with the last reference.  Entries of
    * pairs whose two clusters hold unchanged spike rows are carried over at
    * publication; everything else — including the CorrelationsInProcess
    * process-counting and the pair re-keying at renumber — died with the
    * live cache this replaces (renamed ids simply recompute).  The only
    * in-epoch removal is dropCorrelationEntries(), for timestamp writers.
    *
    * Outer key: the cluster pair, first >= second (correlograms are
    * calculated and stored only for (A,B) with A >= B, never (B,A)).
    * Inner key: pairKey(binSize, timeWindow) — one entry per parameter set.
    * A recompute replaces the inner entry with a FRESH Correlation, so a
    * reader pinning the previous object keeps a consistent correlogram.
    * A slot is only ever IN_PROCESS (its owner is computing) or READY.*/
    struct CorrelationCacheStore {
        mutable QMutex m;
        QHash<Pair, QHash<QString, std::shared_ptr<Correlation>>> byPair;
        /**Waiters keyed by the OWNING Correlation object — the computation
        * instance, not (pair, params) — so a drop-and-reclaim can never
        * hand one owner another owner's waiters.  A waiter parks only on a
        * slot it saw IN_PROCESS under the mutex, and every path that ends
        * that computation (the READY terminal, the unclaim, a drop) takes
        * and completes the object's list.*/
        QHash<Correlation*, QList<CorrelationWaiter>> waiters;
    };

    /**Completes the waiters parked on @p owner's computation in @p store,
    * after its terminal.  Must be called with the store mutex NOT held.*/
    void flushCorrelationWaiters(CorrelationCacheStore& store, Correlation* owner);

    /**Excerpt of spikesByCluster for the clusters selected to be recluster.*/
    SortableTable reclusteringSpikesByCluster;
    /** A recluster against references: the cluster each entry of reclusteringSpikesByCluster came
     *  from, in the order written (createFeatureFileAgainst), and what the integration found. */
    std::vector<dataType> reclusteringOrigin;
    ReclusterAgainstReport againstReport;

    /** Map given the cluster user information, the key is the cluster id and the value an instance of ClusterUserInformation.
  This map is only used to store the data read from or write to the parameter file (YAML).
  */
    QMap<int,ClusterUserInformation> clusterUserInformationMap;

    //Methods
    /**
  * Pushes the pre-edit epoch onto undoSnapshots to prepare for a future undo.
  * @param spikesByClusterTemp the newly created spikesByCluster array
  * @param clusterInfoMapTemp the newly created ClusterInfoMap map
  */
    void prepareUndo(SortableTable* spikesByClusterTemp,ClusterInfoMap* clusterInfoMapTemp, bool dimensionChanged = false);

    /**Returns the reserved cluster (isReservedClusterId) the candidate tables
     * would put a spike into that it was not in before, or -1 when there is
     * none.  A reserved cluster may lose spikes but never gain them
     * (reservedclusters.h); prepareUndo refuses an edit for which this is not -1.*/
    dataType reservedClusterGaining(const SortableTable& spikesByClusterTemp,
                                    const ClusterInfoMap& clusterInfoMapTemp) const;

    /**
  * Moves the clusters contained in @p clustersToDelete to a the cluster @p destinationId. The correponding spikes are assign to cluster @p destinationId
  * @param clustersToDelete a list of the cluster numbers (in ascending order) identifying the clusters to delete.
  * @param spikesByClusterTemp the new spikesByCluster which will contain the new distribution of the spikes among the clusters
  * @param clusterInfoMapTemp the new clusterInfoMap which will contain the information on the new clusters
  * @param upperInsertionIndex the starting position in spikesByCluster where to insert the spikes which are moved
  * @param nbSpikesInNewCluster the current number of spikes in the new cluster
  * @param destinationId the cluster id of destination (0 for artifact or 1for noise)
  * @param positions list containing, for each cluster to delete,
  * the position of its first spike in the new cluster's spikes (starting from the first spike of the new cluster).
  * @param nbOfspikes list containing, for each cluster to delete, its number of spikes.
  */
    void moveClusters(QList<int>& clustersToDelete,SortableTable* spikesByClusterTemp,ClusterInfoMap* clusterInfoMapTemp,long upperInsertionIndex,long& nbSpikesInNewCluster,int destinationId,QList<long>& positions,QList<long>& nbOfspikes);

    /**Creates a new thread to calculate the min and max of the dimensions when the cluster 0 is modified.*/
    MinMaxThread* minMaxCalculator();

    /**
  * Gets the waveform points for cluster @p clusterId in the sample mode.
  * Take a sample of the spikes evenly distributed on all the recording.
  * @param clusterId id of the cluster to get waveform information for.
  * @param nbSpkToDisplay number of spikes to display.
  * @return the status, READY if the data have already been collected or the current collection is finish,
  * and IN_PROCESS if an other thread is already treating @p clusterId.
  */
    Status getSampleWaveformPoints(const std::shared_ptr<const ClusteringSnapshot>& snap,int clusterId,dataType nbSpkToDisplay);

    /**
  * Gets the waveform points for cluster @p clusterId in time frame mode.
  * Take all the spikes in a given time frame.
  * @param clusterId id of the cluster to get waveform information for.
  * @param start starting time in second
  * @param end ending time in second.
  * @return the status, READY if the data have already been collected or the current collection is finish,
  * and IN_PROCESS if an other thread is already treating that cluster.
  */
    Status getTimeFrameWaveformPoints(const std::shared_ptr<const ClusteringSnapshot>& snap,int clusterId,dataType start,dataType end);

    /**
  * Calculates the mean and the standard deviation for cluster @p clusterId in the sample mode.
  * In that mode, the spikes used are a sample of the spikes evenly distributed on all the recording.
  * @param clusterId id of the cluster to calculate the data for.
  * @param nbSpkToDisplay number of spikes diplayed.
  * @return the status, READY if the data have already been calculated or the current calculation is finish,
  * IN_PROCESS if an other thread is already treating that cluster and NOT_AVAILABLE
  * if the spikes have not been collected yet.
  */
    Status calculateSampleMean(const std::shared_ptr<const ClusteringSnapshot>& snap,int clusterId,dataType nbSpkToDisplay);

    /**
  * Calculates the mean and the standard deviation for cluster @p clusterId in the time frame mode.
  * In that mode, all the spikes in a given time frame are selected.
  * @param clusterId id of the cluster to calculate the data for.
  * @param start starting time in second
  * @param end ending time in second.
  * @return the status, READY if the data have already been calculated or the current calculation is finish,
  * IN_PROCESS if an other thread is already treating that cluster and NOT_AVAILABLE
  * if the spikes have not been collected yet.
  */
    Status calculateTimeFrameMean(const std::shared_ptr<const ClusteringSnapshot>& snap,int clusterId,dataType start,dataType end);

    /**Outcome of subscribeWaveform() (epoch-snapshot step 3a).*/
    enum class WaveformSubscribe {
        Parked,   ///< waiter registered: a completion share was added to the ticket
        DoneOk,   ///< already satisfied — nothing was registered
        DoneFail, ///< the cluster is gone — nothing was registered
        Retry     ///< state moved on (spikes landed): re-run the calculate step
    };

    /**Registers a waiter for a waveform computation another job owns, in
    * place of the old sleep(1) polling (subscribe-don't-wait, epoch-snapshot
    * step 3a).  Called by a waveform job after one of the four functions
    * above returned IN_PROCESS (or, for @p wantsMean, after the
    * calculate/fetch dance found the spikes in flight).  Re-checks the state
    * under the mutex: when the wait is still real the waiter is parked — the
    * OWNER of the computation completes it from its terminal (a mean waiter
    * parked on the spike fetch is served by the owner computing the mean
    * with the waiter's own parameters before completing it) — otherwise the
    * outcome is returned inline and nothing is parked.
    * @param wantsMean  the waiter completes when the MEAN is ready (else
    *                   when the spikes are).
    * @param p1,p2      the waiter's parameters: (nbSpkToDisplay, unused) in
    *                   SAMPLE mode, (start, end) in TIME_FRAME mode.
    * @param failMarksTicket  a failed completion marks the ticket failed
    *                   (single-cluster request semantics).*/
    WaveformSubscribe subscribeWaveform(const std::shared_ptr<const ClusteringSnapshot>& snap,
                                        int clusterId, WaveformMode mode,
                                        bool wantsMean, dataType p1, dataType p2,
                                        const std::shared_ptr<RequestTicket>& ticket,
                                        bool failMarksTicket);

    /**Removes every pair involving @p clusterId (status and Correlation
    * objects) from the CURRENT epoch's correlogram store — the correlogram
    * counterpart of dropWaveformEntry(), for writers that change the spike
    * TIMESTAMPS behind an unchanged membership (the realign), which
    * publishSnapshot()'s carry-forward equality cannot see.  A mid-compute
    * owner keeps its object alive through its shared_ptr and its
    * identity-guarded terminal discards the result.  The public face is
    * invalidateCorrelogramCache().  Must be called with Data::mutex NOT
    * held (it reads the current snapshot).*/
    void dropCorrelationEntries(int clusterId);

    /**Returns the time corresponding to a spike.
  * @param spikesOfCluster one row SortableTable corresponding to the position of the cluser's spikes in
  * features sorted by position.
  * @param spike position.
  */
    double spikeTime(SortableTable& spikesOfCluster,dataType spike){
        // Guard the snapshot-column index against the clusterInfoMap/row-table
        // count desync.  A stale clusterInfoMap[id].nbSpikes()==0 makes
        // spikePositions() build the snapshot with subset(.,1,first,first-1) --
        // a zero-length subset (a 1x0 SortableTable whose buffer is null) -- yet
        // still return true, so an empty snapshot reaches calculateCorrelation.
        // It then calls this with spike==cluster2NbSpikes==0 (the break test) and
        // spike==1 (the autocorrelogram time), and spikesOfCluster(1,spike) runs
        // Array::operator() with an out-of-range column: array[(0)*0 + (spike-1)]
        // == array[-1] on a null buffer -> segfault, on the background
        // CorrelationThread.  Array::operator()'s assert is a release no-op so it
        // is not caught.  0074 clamped the *feature-row* index below but left this
        // *snapshot-column* index unguarded, which is why the correlogram crash
        // survived it.  Clamp into range; an empty snapshot has no spike time, so
        // return 0.0 (the same bail the featRows<1 branch takes).  Hot per-spike
        // read path, so no qWarning; the desync is surfaced by the
        // checkClusterInfoMapInvariant / checkSpikeFeatureInvariant probes.
        const dataType nbSnapshotSpikes = static_cast<dataType>(spikesOfCluster.nbOfColumns());
        if(nbSnapshotSpikes < 1) return 0.0;
        if(spike < 1)                     spike = 1;
        else if(spike > nbSnapshotSpikes) spike = nbSnapshotSpikes;
        dataType currentPositionInFeatures = spikesOfCluster(1,spike);
        // Guard the feature-row index against the spikesByCluster/features
        // desync (a stale spikesByCluster(1,*) value that exceeds the feature
        // matrix) which also crashes the centroid and snapshot paths.  Array::
        // operator()'s assert is a release no-op, so an out-of-range row reads
        // past the matrix and segfaults this reader — fatal here because it runs
        // on a background CorrelationThread.  Clamp into range: a desynced spike
        // then lands in a slightly-wrong correlogram bin instead of crashing.
        // The desync itself is surfaced by checkSpikeFeatureInvariant /
        // checkClusterInfoMapInvariant; this is the hot read path, so no warn.
        const dataType featRows = static_cast<dataType>(features.nbOfRows());
        if(featRows < 1) return 0.0;
        if(currentPositionInFeatures < 1)             currentPositionInFeatures = 1;
        else if(currentPositionInFeatures > featRows) currentPositionInFeatures = featRows;
        return static_cast<double>(features(currentPositionInFeatures,nbDimensions));
    }

    /**Sorts by time the spikes of a newly created cluster created from other clusters, knowing
  * that the spikes from the other clusters are already sorted.
  * @param clusterInfoMapTemp the new clusterInfoMap which will contain the information on the new clusters.
  * @param spikesByClusterTemp the new spikesByCluster which will contain the new distribution of the spikes among the clusters.
  * @param clusterId the id of the cluster to sort.
  * @param positions list containing, for each contributing cluster,
  * the position of either its last spike (if @p fromTop is false) or its first spike (if @p fromTop is true)
  * in the new cluster's spikes.
  * @param nbOfspikes list containing, for each contributing cluster, its number of spikes.
  * @param step equals -1 if the contributing clusters are sorted from the bigger to the smaller
  * and equals 1 if the contributing clusters are sorted from the smaller to the bigger.
  * @param fromTop true if the position is given starting from the first spike of the new cluster, false if
  * it is given starting from the last spike of the new cluster. The default is false.
  */
    void sortCluster(ClusterInfoMap* clusterInfoMapTemp,SortableTable* spikesByClusterTemp,dataType clusterId,QList<dataType> positions,QList<dataType> nbOfspikes,int step,bool fromTop = false);

    /**
  * Sorts by time the spikes of a newly created cluster created from other clusters.
  * The function is an overload of the previous one for the cases where the cluster to sort is
  * either the cluster 0 or the cluster 1. In that case the spikes coming from those clusters
  * are sorted from the smaller time to the bigger whereas the other clusters still
  * sorted from the bigger to the smaller.
  * @param clusterInfoMapTemp the new clusterInfoMap which will contain the information on the new clusters.
  * @param spikesByClusterTemp the new spikesByCluster which will contain the new distribution of the spikes among the clusters.
  * @param clusterId the id of the cluster to sort.
  * @param lastPositions list containing, for each contributing cluster,
  * the position of its last spike in the new cluster's spikes (starting from the last spike
  * of the new cluster).
  * @param nbOfspikes list containing, for each contributing cluster, tits number of spikes.e
  * @param firstPosition position of the first spike of the cluster 0 or 1.
  * @param number number of spikes of either the cluster 0 or 1.
  */
    void sortCluster(ClusterInfoMap* clusterInfoMapTemp,SortableTable* spikesByClusterTemp,dataType clusterId,QList<dataType> lastPositions,QList<dataType> nbOfspikes,dataType firstPosition,dataType number);


    /**
  * Finds the closest spike to a given time @p time among the pikes contain in @p spikesOfCluster.
  * @param time the time look up.
  * @param spikesOfCluster array of sorted spikes in which to look up.
  */
    long findSpikePosition(double time,SortableTable& spikesOfCluster);

    /**
  * Makes a copy of the internal variables, spikesOfCluster and clusterInfoMap, used to store
  * insformation about the clusters.
  * @param spikesOfClusterTemp pointer on a SortableTable which will point on a copy of the internal variable spikesOfCluster.
  * @param clusterInfoMapTemp pointer on a ClusterInfoMap which will point on a copy of the internal variable clusterInfoMap.
  */
    void duplicate(SortableTable* & spikesOfClusterTemp,ClusterInfoMap* & clusterInfoMapTemp);

public:

    /**This class a wrapper to waveform information (spikes, mean value and standard deviation).
  */
    class WaveformIterator{
    public:
        virtual ~WaveformIterator(){}
        void setSpikesAvailable(bool available){spikesAvailable = available;}
        bool areSpikesAvailable(){return spikesAvailable;}
        void setMeanAvailable(bool available){meanAvailable = available;}
        bool isMeanAvailable(){return meanAvailable;}
        virtual dataType nextSpike(){return 0;}
        virtual dataType nextMeanValue(){return 0;}
        virtual dataType nextStDeviationValue(){return 0;}
        virtual dataType nbOfSpikes() const{return 0;}
        /** Waveforms::residualVariance() of the spikes this iterator walks. */
        virtual double residualVariance() const{return std::numeric_limits<double>::quiet_NaN();}

        WaveformIterator(){init();}

    protected:
        explicit WaveformIterator(const std::shared_ptr<Waveforms>& waveformsData){
            init();
            waveforms = waveformsData;
        }
        void init(){
            waveforms = nullptr;
            spikesIndex = -1;
            meanIndex = -1;
            stDeviationIndex = -1;
            spikesAvailable = false;
            meanAvailable = false;
        };

        /**Shared with the epoch's cache store (epoch-snapshot step 3b), so
        * the data this iterator walks stays alive across an in-epoch drop
        * (a nudge) or an epoch change mid-paint.*/
        std::shared_ptr<Waveforms> waveforms;
        dataType spikesIndex;
        dataType meanIndex;
        dataType stDeviationIndex;
        bool spikesAvailable;
        bool meanAvailable;
    };



    class SampleWaveformIterator;
    friend class SampleWaveformIterator;

    /**
  * Creates and returns an sampleWaveformIterator on the spikes of the given cluster with the specified @p nbSampleSpikes number of spikes.
  * This iterator iterates on the spikes selected for the sample mode presentation of the waveforms.
  * In that mode, only a sample of the spikes evenly distributed on all the recording are available.
  * @param clusterId the number of the cluster on which spikes the iterator will iterates.
  * @param nbSampleSpikes number of spikes selected for the sample mode presentation.
  * @return the sampleWaveformIterator on the spikes of the given cluster.
  */
    /**Defined after ClusteringSnapshot below: it reads the CURRENT epoch's
    * store, under the store mutex (the old direct map reads ran unlocked
    * against the worker threads), and the iterator shares ownership of the
    * Waveforms object it walks (epoch-snapshot step 3b).*/
    SampleWaveformIterator* sampleWaveformIterator(dataType clusterId,dataType nbSampleSpikes);

    /** Returns an iterator on the latest waveform data stored by a request of
   * a waveformTread for a given cluster. The data correspond to the sample display mode
   * (only a sample of the spikes evenly distributed on all the recording were collected).
   * Caution: in Qt graphical coordinate system, the Y axis is inverted (increasing downwards),
   * thus a point (x,y) as to be drawn and tested as (x,-y).
   * The value returns by the iterator is the spike sample value taking the Qt graphical
    * coordinate system into consideration, the ordinate coordinate is the opposite of the raw data.
  */
    class SampleWaveformIterator: public WaveformIterator{
        //Only the method iterator of data has access to the protected part of Iterator,
        //the constructor of Iterator being private, only this method con create a new Iterator
        friend SampleWaveformIterator* Data::sampleWaveformIterator(dataType clusterId,dataType nbSampleSpikes);

    public:
        ~SampleWaveformIterator(){}
        dataType nextSpike() override {
            ++spikesIndex;
            return - static_cast<dataType>(waveforms->getSample(spikesIndex));
        }
        dataType nextMeanValue() override {
            ++meanIndex;
            return - static_cast<dataType>(waveforms->getSampleMean(meanIndex));
        }
        dataType nextStDeviationValue() override {
            ++stDeviationIndex;
            return - static_cast<dataType>(waveforms->getSampleStDeviation(stDeviationIndex));
        }
        dataType nbOfSpikes() const override {
            return waveforms->nbOfSpikes(SAMPLE);
        }
        double residualVariance() const override {
            return waveforms->residualVariance(SAMPLE);
        }
    private:
        SampleWaveformIterator(): WaveformIterator(){}
        explicit SampleWaveformIterator(const std::shared_ptr<Waveforms>& waveformsData): WaveformIterator(waveformsData){}
        void updateStatus(dataType nbSampleSpikes){
            if(waveforms->nbOfSpikesAsked() != nbSampleSpikes){
                setSpikesAvailable(false);
                setMeanAvailable(false);
            }
        }

    };

    class TimeFrameWaveformIterator;
    friend class TimeFrameWaveformIterator;

    /**
  * Creates and returns an TimeFrameWaveformIterator on the spikes of the given cluster.
  * This iterator iterates on the spikes selected for the time frame mode presentation of the waveforms.
  * In that mode, all the spikes in a given time frame are available.
  * @param clusterId the number of the cluster on which spikes the iterator will iterates.
  * @param startTime starting time selected for the time frame mode.
  * @param endTime ending time selected for the time frame mode.
  * @return the TimeFrameWaveformIterator on the spikes of the given cluster.
  */
    /**Defined after ClusteringSnapshot below; see sampleWaveformIterator.*/
    TimeFrameWaveformIterator* timeFrameWaveformIterator(dataType clusterId,dataType startTime,dataType endTime);

    /** Returns an iterator on the latest waveform data stored by a request of
   * a waveformTread for a given cluster. The data correspond to the time frame display mode
   * (ll the spikes in a given time frame are available).
   * Caution: in Qt graphical coordinate system, the Y axis is inverted (increasing downwards),
   * thus a point (x,y) as to be drawn and tested as (x,-y).
   * The value returns by the iterator is the spike sample value taking the Qt graphical
    * coordinate system into consideration, the ordinate coordinate is the opposite of the raw data.
  */
    class TimeFrameWaveformIterator: public WaveformIterator{
        //Only the method iterator of data has access to the protected part of Iterator,
        //the constructor of Iterator being private, only this method con create a new Iterator
        friend TimeFrameWaveformIterator* Data::timeFrameWaveformIterator(dataType clusterId,dataType startTime,dataType endTime);

    public:
        ~TimeFrameWaveformIterator(){}
        dataType nextSpike() override {
            ++spikesIndex;
            return - static_cast<dataType>(waveforms->getTimeFrame(spikesIndex));
        }
        dataType nextMeanValue() override {
            ++meanIndex;
            return - static_cast<dataType>(waveforms->getTimeFrameMean(meanIndex));
        }
        dataType nextStDeviationValue() override {
            ++stDeviationIndex;
            return - static_cast<dataType>(waveforms->getTimeFrameStDeviation(stDeviationIndex));
        }
        dataType nbOfSpikes() const override {
            return waveforms->nbOfSpikes(TIME_FRAME);
        }
        double residualVariance() const override {
            return waveforms->residualVariance(TIME_FRAME);
        }

    private:
        TimeFrameWaveformIterator(): WaveformIterator(){}
        explicit TimeFrameWaveformIterator(const std::shared_ptr<Waveforms>& waveformsData): WaveformIterator(waveformsData){}
        void updateStatus(dataType start,dataType end){
            if(waveforms->startTime() != start || waveforms->endTime() != end){
                setSpikesAvailable(false);
                setMeanAvailable(false);
            }
        }

    };
    /**
  * Calculates the correlograms for each pair of clusters given in pairs.
  * @param pair pair of clusters for which a correlogram has to be compute.
  * @param binSize size of the bins to compute given in milliseconds.
  * @param timeWindow time frame use to compute the correlograms, given in milliseconds.
  * @param binSizeInRU size of the bins to compute given in recording units.
  * @param timeWindowInRU half of the time frame use to compute the correlograms, given in recording units.
  * @param halfBins  the number of bins to compute are so there are a total of nBins = 1+2*halfBins bins
  * (halfBins.5 for each halfTimeWindow).
  * @return the status, READY if the data have already been calculated or the asked computation is finish,
  * and IN_PROCESS if an other thread is already treating the pairs the thread has to do.
  *
  * Runs against @p snap's membership and correlogram store (epoch-snapshot
  * step 4); the spike times themselves still come from the shared features
  * table (plan step 5).
  */
    Status getCorrelograms(const std::shared_ptr<const ClusteringSnapshot>& snap,Pair& pair,int binSize,int timeWindow,double binSizeInRU,float timeWindowInRU,int halfBins);

    /**Outcome of subscribeCorrelogram() (epoch-snapshot step 4).*/
    enum class CorrelationSubscribe {
        Parked,   ///< waiter registered; the owner's terminal completes the share
        DoneOk,   ///< already READY — nothing to wait for
        Retry     ///< the computation ended without a result — call getCorrelograms again
    };

    /**Parks a waiter on the in-flight computation of (@p pair, @p binSize,
    * @p timeWindow) in @p snap's store, adding a completion share to
    * @p ticket.  Called by a job whose getCorrelograms() returned
    * IN_PROCESS, in place of the old sleep(1) poll; the state is re-checked
    * under the store mutex, so a terminal racing the subscription is never
    * missed.*/
    CorrelationSubscribe subscribeCorrelogram(const std::shared_ptr<const ClusteringSnapshot>& snap,
                                              const Pair& pair, int binSize, int timeWindow,
                                              const std::shared_ptr<RequestTicket>& ticket);

    class CorrelogramIterator;
    friend class CorrelogramIterator;

    /**
  * Creates and returns an iterator on the correlogram data of the given pair of clusters (@p pair).
  * @param pair the pair of clusters on which correlogram data the iterator will iterates.
  * @param scale the scale to applied to the correlogram's data (maximum value, shoulder value or no scale).
  * @param binSize size of the bin used to compute the correlogram.
  * @param timeframe time frame used to compute the correlogram.
  * @return the iterator on the correlogram data of the given pair.
  */
    CorrelogramIterator correlogramIterator(Pair pair,ScaleMode scale,int binSize,int timeframe){
        return CorrelogramIterator(*this,pair,scale,binSize,timeframe);
    }

    /** Specialized iterator on the latest correlation data stored by a request of
   * a correlationTread for a given pair of clusters. The data correspond to the binSize and
   * timeFrame specified by the correlationTread.
   * Caution: in Qt graphical coordinate system, the Y axis is inverted (increasing downwards),
   * thus a point (x,y) as to be drawn and tested as (x,-y).
   * The value returns by the iterator is either the raw correlogram value or the values scaled
   * either the maximum of the correlogram or the shoulder. The values return take the Qt graphical
   * coordinate system into consideration, the ordinate coordinate is the opposite of the raw data.
  */
    class CorrelogramIterator{
        //Only the method correlogramIterator of data has access to the private part of CorrelogramIterator,
        //the constructor of CorrelogramIterator being private, only this method con create a new CorrelogramIterator
        friend CorrelogramIterator Data::correlogramIterator(Pair pair,ScaleMode scale,int binSize,int timeframe);

    public:
        ~CorrelogramIterator(){}
        /**Returns the current value and increments the iterator.*/
        float next(){
            float value =  - (static_cast<float>(correlation->getValue(index)) / static_cast<float>(scale));
            index++;
            return value;
        }
        /**Check if there is more values.*/
        bool hasNext(){return (lastIndex >= index);}
        /**Returns true if there is data corresponding to the parameters given
    * in the iterator constructor.
    */
        bool isDataAvailable(){return dataAvailable;}

        float getShoulder() const {return - correlation->getShoulder();}

        float getScaledShoulder() const {return - correlation->getShoulder() / static_cast<float>(scale);}

        float getFiringRate() const {return correlation->getFiringRate(); }
    private:
        /**Defined after ClusteringSnapshot below: it reads the CURRENT
        * epoch's store, under the store mutex (the old direct dict read ran
        * unlocked against the worker jobs), and shares ownership of the
        * Correlation it walks, so the data survives a drop or an epoch
        * change mid-paint (epoch-snapshot step 4).*/
        CorrelogramIterator(const Data& d,Pair pair,ScaleMode scaleMode,int binSize,int timeframe);

        const Data& data;
        long index;
        long lastIndex;
        bool dataAvailable;
        std::shared_ptr<Correlation> correlation;
        float scale;
    };

    /**
  * Loads the clusters created by the automatic reclustering program.
  * @param clusterFile the cluster file created by the automatic reclustering program.
  * @return true if the loading succeeded, false otherwise
  */
    bool loadReclusteredClusters(QFile &clusterFile);

    /**
  * Load the features data and configuration data when the cluster file does not exist.
  * Initialize the internal representation of the data.
  * @param featureFile the .fet file
  * @param spkFileLength the length of the .spk.i file
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the initialization succeded false otherwise
  */
    bool initialize(QFile &featureFile, long spkFileLength, QString& errorInformation);

    /**
  * Load the features data, cluster data and configuration data.
  * Initialize the internal representation of the data.
  * @param featureFile the .fet file
  * @param clusterFile the .clu.i file
  * @param spkFileLength the length of the .spk.i file
  * @param errorInformation string which, in case of an error, will contain detail about it.
  * @return true if the initialization succeded false otherwise
  */
    bool initialize(QFile &featureFile, QFile &clusterFile, long spkFileLength, QString& errorInformation);

};

/**See the in-class declaration for the contract.  Defined out of line so the
 * private nested types (ClusterInfo, ClusterInfoMap) are in scope; as a
 * member of Data it may use them, and its accessors below are the public
 * read surface pool jobs use in place of the mutex-taking Data methods —
 * the tables are immutable once published, so no locking is needed.*/
struct Data::ClusteringSnapshot {
    /**Monotonic edit-epoch number this snapshot was published under.*/
    quint64 epoch = 0;
    /**The membership tables current at this epoch (read-only by contract;
    * shared with Data's live members until the next publication).*/
    std::shared_ptr<SortableTable> spikesByCluster;
    std::shared_ptr<ClusterInfoMap> clusterInfoMap;
    /**The spike-file reader current at this epoch (epoch-snapshot step 2).
    * Holding it pins the file VERSION: the descriptor was opened at
    * install, so a later rename that replaces the file behind the path
    * leaves this epoch reading its own inode.  In-place writes (the nudge)
    * still show through — their epoch story is plan step 7.*/
    std::shared_ptr<SpkReader> spk;
    /**This epoch's waveform display cache (epoch-snapshot step 3b): filled
    * by the jobs that captured this snapshot, read by the display through
    * the current snapshot, dead with the last reference.  Entries of
    * clusters whose spikes are unchanged are carried over from the previous
    * epoch at publication.*/
    std::shared_ptr<WaveformCacheStore> waveforms;
    /**This epoch's correlogram cache (epoch-snapshot step 4), same
    * lifecycle as the waveform store; a pair carries over when BOTH its
    * clusters hold unchanged spike rows.*/
    std::shared_ptr<CorrelationCacheStore> correlations;
    /**This epoch's view of the rewritten .spk records (epoch-snapshot
    * step 7): the overlay generation current when this epoch published —
    * null until the first realign/nudge batch.  readSpk() serves reads
    * from it before the pinned descriptor, so in-place rewrites by LATER
    * batches never show through to this epoch.*/
    std::shared_ptr<const SpkOverlay> spkOverlay;
    /**The CORRECTED collision rows as this epoch shows them (Data::
    * setSpkcOverlay): the records of the spike rows whose .eap row names a
    * partner unit, with that partner subtracted.  Never written into the
    * .spk -- which stays the raw cut of the recording -- and null when
    * there are none, when they are switched off, or when they were built
    * against another .spk than this epoch reads.*/
    std::shared_ptr<const SpkOverlay> spkcOverlay;

    /**Positioned .spk read for this epoch: a corrected collision row first,
    * then the overlay's record at exactly (@p offset, @p bytes) when one
    * exists, the pinned descriptor otherwise.  Every caller reads one whole
    * record at a record-aligned offset, so a real read either hits exactly
    * or misses entirely.*/
    bool readSpk(void* dst, qint64 bytes, qint64 offset) const {
        if(spkcOverlay){
            const auto it = spkcOverlay->records.constFind(offset);
            if(it != spkcOverlay->records.constEnd() &&
               static_cast<qint64>((*it)->size()) == bytes){
                memcpy(dst, (*it)->constData(), static_cast<size_t>(bytes));
                return true;
            }
        }
        return readSpkRaw(dst, bytes, offset);
    }

    /**readSpk() without the corrected collision rows: what the recording
    * holds at the row's time (the rewritten record of an uncommitted
    * realign / nudge included).  What the correction itself is built from.*/
    bool readSpkRaw(void* dst, qint64 bytes, qint64 offset) const {
        if(spkOverlay){
            const auto it = spkOverlay->records.constFind(offset);
            if(it != spkOverlay->records.constEnd() &&
               static_cast<qint64>((*it)->size()) == bytes){
                memcpy(dst, (*it)->constData(), static_cast<size_t>(bytes));
                return true;
            }
        }
        return spk->read(dst, bytes, offset);
    }

    /**Mirror of Data::clusterIds().*/
    QList<dataType> clusterIds() const { return clusterInfoMap->keys(); }

    /**True if @p clusterId exists at this epoch.*/
    bool hasCluster(dataType clusterId) const {
        return clusterInfoMap->contains(clusterId);
    }

    /**Mirror of Data::nbOfSpikes(): value() is a const, non-detaching read.*/
    dataType nbOfSpikes(dataType clusterId) const {
        return clusterInfoMap->value(clusterId).nbSpikes();
    }

    /**Mirror of Data::spikePositions(), against this epoch's tables and
    * without the mutex.  Returns false if the cluster does not exist at
    * this epoch.*/
    bool spikePositions(int clusterId, SortableTable& subsetTable) const {
        if(!clusterInfoMap->contains(static_cast<dataType>(clusterId)))
            return false;
        ClusterInfo clusterInfo = clusterInfoMap->value(static_cast<dataType>(clusterId));
        const dataType firstSpikePosition = clusterInfo.firstSpikePosition();
        const dataType nbSpikesOfCluster = clusterInfo.nbSpikes();
        spikesByCluster->subset(subsetTable,1,firstSpikePosition,firstSpikePosition + nbSpikesOfCluster - 1);
        return true;
    }
};

inline Data::CorrelogramIterator::CorrelogramIterator(const Data& d,Pair pair,ScaleMode scaleMode,int binSize,int timeframe):data(d){
    index = 0;
    lastIndex = -1;
    dataAvailable = false;
    scale = 1;
    const std::shared_ptr<const ClusteringSnapshot> snap = d.currentSnapshot();
    CorrelationCacheStore& store = *snap->correlations;

    QMutexLocker lk(&store.m);
    const auto pairIt = store.byPair.constFind(pair);
    if(pairIt == store.byPair.constEnd()) return;
    correlation = pairIt.value().value(pairKey(binSize, timeframe));
    if(!correlation) return;
    if(correlation->getStatus(binSize,timeframe) == READY){
        dataAvailable = true;
        lastIndex = correlation->getNbBins() - 1;
        switch(scaleMode){
        case RAW:
            scale = 1;
            break;
        case MAX:
            scale = static_cast<float>(correlation->getMaximum());
            break;
        case SHOULDER:
            scale = correlation->getShoulder();
            break;
        }
    }
}

inline Data::SampleWaveformIterator* Data::sampleWaveformIterator(dataType clusterId,dataType nbSampleSpikes){
    const int clusterIdInt = static_cast<int>(clusterId);
    SampleWaveformIterator* waveformIterator;
    const std::shared_ptr<const ClusteringSnapshot> snap = currentSnapshot();
    WaveformCacheStore& store = *snap->waveforms;

    QMutexLocker lk(&store.m);
    if(store.status.contains(clusterIdInt)){
        waveformIterator = new SampleWaveformIterator(store.byCluster.value(clusterIdInt));
        const WaveformStatus st = store.status.value(clusterIdInt);
        if(st.sampleMeanStatus() == READY)
            waveformIterator->setMeanAvailable(true);
        if(st.sampleStatus() == READY){
            waveformIterator->setSpikesAvailable(true);
            waveformIterator->updateStatus(nbSampleSpikes);
        }
    }
    else{
        //No data are available for this cluster at the current epoch: the
        //iterator reports both availability booleans false.
        waveformIterator = new SampleWaveformIterator();
    }
    return waveformIterator;
}

inline Data::TimeFrameWaveformIterator* Data::timeFrameWaveformIterator(dataType clusterId,dataType startTime,dataType endTime){
    const int clusterIdInt = static_cast<int>(clusterId);
    TimeFrameWaveformIterator* waveformIterator;
    const std::shared_ptr<const ClusteringSnapshot> snap = currentSnapshot();
    WaveformCacheStore& store = *snap->waveforms;

    QMutexLocker lk(&store.m);
    if(store.status.contains(clusterIdInt)){
        waveformIterator = new TimeFrameWaveformIterator(store.byCluster.value(clusterIdInt));
        const WaveformStatus st = store.status.value(clusterIdInt);
        if(st.timeFrameMeanStatus() == READY) waveformIterator->setMeanAvailable(true);
        if(st.timeFrameStatus() == READY){
            waveformIterator->setSpikesAvailable(true);
            waveformIterator->updateStatus(startTime,endTime);
        }
    }
    else{
        waveformIterator = new TimeFrameWaveformIterator();
    }
    return waveformIterator;
}

#endif
