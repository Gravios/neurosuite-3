/***************************************************************************
 *   Copyright (C) 2004-2011 by Michael Zugaro                             *
 *   michael.zugaro@college-de-france.fr                                   *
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
 *   along with this program. If not, see <http://www.gnu.org/licenses/>.  *
 *                                                                         *
 ***************************************************************************/

#ifndef NLX_EXTRACTOR
#define NLX_EXTRACTOR

#include "customtypes.h"
#include "ncsfilecollection.h"
#include "nvtfile.h"
#include "nevfile.h"
#include "smifilecollection.h"
#include "outputfile.h"

#include <fstream>

using namespace std;

/**
@author Michael Zugaro
*/
class NLXExtractor : public ifstream
{
	public:
		/**
			Constructor
			@param	info_	show file headers?
			@param	wideband_	convert wideband signals?
			@param	spots_	convert tracking data?
			@param	events_	convert events?
			@param	timestamps_	generate timestamp files?
			@param	sync_	generate sync file?
			@param	restart_ generate restart file?
			@param	force_	force overwrite?
			@param	reverse_	should wideband signals be reversed?
			@param	threshold_ max time gap between successive records
			@param	frameDuration_	approx. duration of a video frame
		*/
		NLXExtractor(bool info_,bool wideband_,bool spots_,bool events_,bool timestamps_,bool sync_,bool restart_,bool force_,bool reverse_,Time threshold_,Time frameDuration_) : info(info_),wideband(wideband_),spots(spots_),events(events_),timestamps(timestamps_),sync(sync_),restart(restart_),force(force_),reverse(reverse_),threshold(threshold_),frameDuration(frameDuration_),ncsProvided(false),nvtProvided(false),nevProvided(false),nRestarts(0),syncsProvided(false),restartsProvided(false),restartsUndefined(true) { smiFiles.set(frameDuration_); };
		/**
			Destructor
		*/
		virtual ~NLXExtractor() { ncsFiles.close(); nvtFile.close(); nevFile.close(); };
		/**
			Initialization
			@param	inputs	input file names
			@param	nInputs	number of input files
			@param	output	output file base name
		*/
		virtual void init(char *inputs[],int nInputs,char *output);
		/**
			Extract to .dat
		*/
		virtual void extractWideband();
		/**
			Read sync info from file
		*/
		virtual void readSyncs(string filename);
		/**
			Browse .ncs files to find sync info
		*/
		virtual void findSyncs();
		/**
			Extract to .spots
		*/
		virtual void extractSpots();
		/**
			Resynchronize .spots file (using .smi file)
		*/
		virtual void syncSpots();
		/**
			Extract to .evt
		*/
		virtual void extractEvents();
		/**
			Read 'restart acquisition' events from file
		*/
		virtual void readRestarts(string filename);
		/**
			Find 'restart acquisition' events
		*/
		virtual void findRestarts();
		/**
			Does a given timestamp correspond to a restart?
		*/
		virtual bool isRestart(Time gap,Time timestamp);
		/**
			Extract
		*/
		virtual void extract();
		/**
			Show file headers
		*/
		virtual void showFileHeaders();

	private:

		// Which operations should be performed?
		bool						info;
		bool						wideband;
		bool						spots;
		bool						events;
		bool						timestamps;
		bool						sync;
		bool						restart;
		bool						force;
		bool						reverse;

		// Processing parameters
		Time						threshold;
		Time						frameDuration;

		// Input and output files
		string					basename;
		bool						ncsProvided;	// ncs file(s) provided in command-line
		bool						nvtProvided;	// nvt file provided in command-line
		bool						nevProvided;	// nev file provided in command-line
		bool						smiProvided;	// smi file(s) provided in command-line
		NCSFileCollection 	ncsFiles;
		NVTFile 					nvtFile;
		SMIFileCollection		smiFiles;
		NEVFile 					nevFile;
		OutputFile				widebandFile;
		OutputFile				spotsFile;
		OutputFile				eventFile;
		OutputFile				spotsTimestampFile;
		OutputFile				ncsTimestampFile;
		OutputFile				nvtTimestampFile;
		OutputFile				nevTimestampFile;
		OutputFile				syncFile;
		OutputFile				restartFile;

		// Sync info and restart events
		Time						syncs[MAX_N_RESTARTS];
		int						nSyncs;
		Time						restarts[MAX_N_RESTARTS];
		int						nRestarts;
		bool						syncsProvided;			// sync file provided in command-line
		bool						restartsProvided;		// restart file provided in command-line
		bool						restartsUndefined;	// restarts cannot be determined (no restart file, no nev file)
};

#endif
