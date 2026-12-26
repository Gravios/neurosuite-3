/***************************************************************************
                          process_medianthreshold.cpp  -  description
                             -------------------
    copyright            : (C) 2007 by Nicolas Lebas
    email                : nicolas.lebas@college-de-france.fr


 * Description : process_medianthreshold is a program which allow us to calculate a spike threshold
 * from an electrophysiologic record.
 * The calculation of this threshold is based on the article "Unsupervised Spike Detection and Sorting
 * with Wavelets and Superparamagnetic Clustering" (R. Quiroga, Z. Nadasdy, and Y. Ben-Shaul,
 * neural computation, 2004).
 * --> Threshold = 4*sigma_n ; with : sigma_n=median{|x|/0.6745}
 *
 * Usage : process_medianthreshold [options] [input]
 *
 ***************************************************************************/

/***************************************************************************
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
#define _LARGEFILE_SOURCE64
#define _FILE_OFFSET_BITS 64
// A HIP build compiles the CUDA kernel file as HIP (ns_gpu_add_cuda_as_hip):
// the same entry points, so the CUDA path of this file serves it.
#if defined(USE_HIP) && !defined(USE_CUDA)
#  define USE_CUDA 1
#  define NS_GPU_API_NAME "HIP"
#endif
#ifndef NS_GPU_API_NAME
#  define NS_GPU_API_NAME "CUDA"
#endif

#include "process_medianthreshold.h"
#include <fstream>
#include <neurosuite/core/fileio64.hpp>
#include <neurosuite/core/fileops.hpp>
#include <neurosuite/core/signalfile.hpp>
#include <neurosuite/core/stagetimer.hpp>
#include <algorithm>
#include <vector>
#include <cstring>
#include <neurosuite/core/strsep.hpp>
#include <chrono>
#include <memory>
#include <string>
#include <cstdlib>


#ifdef USE_CUDA
extern "C" void runCudaMedianThreshold(const short* hostData,
                                        long int     nSamplesPerChannel,
                                        int          nChannels,
                                        double*      sigmasOut,
                                        bool         verbose);
#endif
#ifdef USE_METAL
#include "process_medianthreshold_metal.h"
#endif
#ifdef USE_SYCL
#include "process_medianthreshold_sycl.h"
#endif
// Medians of every channel computed up front by a GPU path that reproduces
// medianOf() exactly (Metal, SYCL); empty when the CPU computes them.
static std::vector<long double> precomputedMedians;
static bool verbose = false;
const char *program_version = "process_medianthreshold 0.3b (21-12-2007)";
long long allChannels_nbRecords = 0; // number of records in all channels
long long oneChannel_nbRecords = 0;  // number of records for a channel


/**
 * Usage error
 * @param name Name of the program
 */
void error(const char* name) {
	cerr << program_version << endl;
	cerr << "usage: " << name << " [options] [input] (type '" << name << " -h' for details)" << endl;
	exit(1);
} // error


/**
 * Usage information (~help)
 * @param name Name of the program
 */
void help(const char* name) {
	cout << "process_medianthreshold -- Computes a threshold using the median of the input." << endl;
	cout << "usage: " << name << " [options] [input]" << endl;
	cout << " -f input_file \t input file" << endl;
	cout << " -s size \t input size in bytes (ex : 32000000)" << endl;
	cout << " -o offset \t with -f: start at this byte, and read -s bytes (default: the whole file)" << endl;
	cout << " -n nb \t\t Total number of channels (ex : 10)" << endl;
	cout << " -c list \t Grouped channel list (e.g. 0,1,2:4,5,7 for 2 groups of 3 channels each)" << endl;
	cout << " -v \t\t verbose mode" << endl;
	cout << " -d data_file \t data file in text format (output)" << endl;
	cout << " -h \t\t show this message" << endl;
	cout << endl << "All the options are not mandatory except the total channel number (-n) and "
	<< "the list of channels (-c). The size (-s) is mandatory only if no input file (-f) is given."
	<< endl << "If no I/O file are given, default input and output are respectively stdin and stdout." << endl;
	exit(0);
} // help


// Start here
int main(int argc,char *argv[]) {
	neurosuite::core::StageTimer timer;   // the run's time, by stage (with -v, on stderr)
	struct arguments arguments;
	arguments.inputSize = 0;
	arguments.totalChannelNumber = 0;
	arguments.offset = 0;

	arguments.isInputFileProvided = false;
	arguments.isOutputFileProvided = false;
	arguments.isInputSizeprovided = false;
	arguments.isTotalChannelNumberProvided = false;
	arguments.isChannelListProvided = false;
	arguments.isOffsetProvided = false;

	short *input; // datas
	FILE *inputFile, *outputFile;
	char zero = '0'; // Zero as a char (used to test arguments)

	char *groups, *currentGroup, *channels; // Groups of electrodes and channels
	int nbChannel_currentGroup = 0, channelListSize = 0; // Channels numbers
	int nbGroups = 0; // Number of electrodes groups
	int *groupChannelId = new int[MAX_CHANNO]; // Store all channels number of a group
	long double *thresholds = new long double[MAX_CHANNO]; // Threshold = 4*sigma_n (one per channel)

	parseArgs(argc, argv, arguments); // Parse command-line
	// open input & output files
	if(arguments.isInputFileProvided) {
		inputFile = neurosuite::core::openSignal(arguments.inputFileName);
		if(inputFile == NULL) {
			cerr<<"Error when opening Input File "<< arguments.inputFileName <<endl;
			exit(1);
		} // if
		if(arguments.isOffsetProvided) {
			// a window of the file: -s bytes from byte -o on
			if(!arguments.isInputSizeprovided || arguments.offset < 0) {
				cerr << "Error : -o needs a start of 0 or more, and the size of the window (-s)" << endl;
				exit(1);
			}
		} else {
			neurosuite::core::fseek64(inputFile, 0, SEEK_END);  // put the position indicator at the end of the stream
			arguments.inputSize = neurosuite::core::ftell64(inputFile); // value of the position indicator (file size)
		}
	} // if
	if(arguments.isOutputFileProvided) {
		outputFile = fopen(arguments.outputFileName,"wb");
		if(outputFile == NULL) {
			cerr<<"Error when opening Output File "<< arguments.outputFileName <<endl;
			exit(1);
		} // if
	} // if

	if ( verbose ) {
		cout << endl;
		cout << "Input File = ";
		if (arguments.isInputFileProvided) cout << arguments.inputFileName << endl;
		else cout << "Not given" << endl;

		cout << "Output File = ";
		if (arguments.isOutputFileProvided) cout << arguments.outputFileName << endl;
		else cout << "Not given" << endl;

		cout << "Input Size = ";
		if (arguments.isInputSizeprovided) cout << arguments.inputSize << endl;
		else cout << "Not given" << endl;

		cout << endl;
	} // if verbose

	// Check Input Size
	if(!checkInputs(arguments)) // check arguments value
		exit(1);

	// number of records (for all and one channels)
	allChannels_nbRecords = arguments.inputSize/RECORD_BYTE_SIZE;
	oneChannel_nbRecords = allChannels_nbRecords/arguments.totalChannelNumber;
	if(allChannels_nbRecords < 1 || oneChannel_nbRecords < 1) {
		cerr << "Error : The record number " << arguments.inputSize
		<< " is < 1 per channel !" << endl;
		exit(1);
	}

	if ( verbose ) {
		cout << "Record Size Basis : " << (RECORD_BYTE_SIZE*8) << " bits" << endl;
		cout << "Number of Records in the input : " << allChannels_nbRecords << endl;
		cout << "Number of Records/Channel : " << oneChannel_nbRecords << endl;
		cout << endl;
	}

	input = new short[allChannels_nbRecords]; // Buffer for all datas (all channels)

	if ( verbose ) cout << "Acquiring all datas..." << endl;
	// Get datas
	// The buffer holds allChannels_nbRecords shorts (checkInputs refuses a size that is not whole
	// records).  A short read is an error: it was not seen, and the thresholds came from whatever
	// the rest of the buffer held.
	const size_t wantBytes = static_cast<size_t>(allChannels_nbRecords) * RECORD_BYTE_SIZE;
	size_t gotBytes;
	auto readTime = std::make_unique<neurosuite::core::StageTimer::Scope>(timer, "read");
	if(arguments.isInputFileProvided) {
		if (neurosuite::core::fseek64(inputFile, arguments.offset, SEEK_SET) != 0) {   // rewind() would not report it
			cerr << "error: cannot seek to byte " << arguments.offset << " of the input file" << endl;
			exit(1);
		}
		gotBytes = fread(input, 1, wantBytes, inputFile);
		fclose ( inputFile );
	} else {
		gotBytes = fread(input, 1, wantBytes, stdin);
	} // else
	readTime.reset();
	if(gotBytes != wantBytes) {
		cerr << "error: read " << gotBytes << " of " << wantBytes << " bytes of input" << endl;
		exit(1);
	}

	// Output (output file)
	if(arguments.isOutputFileProvided && outputFile != NULL) {
		if ( verbose ) cout << "Generating output file..." << endl;
		for(long long i = 0; i < allChannels_nbRecords; i++)
			fprintf(outputFile,"%d\n",input[i]);
		neurosuite::core::closeOutputOrExit(outputFile, arguments.outputFileName);
	}

	if ( verbose ) cout << "Converting datas into absolute values ..." << endl;
	{
		auto t = timer.scope("abs");
		for (long long i = 0; i < allChannels_nbRecords; i++) {
			input[i] = abs(input[i]);
		} // for i
	}

	/** Computes threshold for each channel groups */
	std::string channelListCopy(arguments.channelList); // was strdupa: lives until return
	groups = channelListCopy.data(); // Split groups
	currentGroup = neurosuite::core::strsep(&groups, GROUP_SEPARATOR); // focus on the first group


#ifdef USE_CUDA
    // --- CUDA path: compute all sigmas at once, then print thresholds ---
    {
        double* sigmas = new double[arguments.totalChannelNumber]();
        {
            auto t = timer.scope("sigmas on " NS_GPU_API_NAME " GPU");
            runCudaMedianThreshold(input, oneChannel_nbRecords,
                                   arguments.totalChannelNumber, sigmas, verbose);
        }

        // Re-parse groups to print output in expected format
        std::string channelListCopy2(arguments.channelList);  // was strdupa
        char* groups2    = channelListCopy2.data();
        char* grp2       = neurosuite::core::strsep(&groups2, GROUP_SEPARATOR);
        int   grpIdx     = 0;
        int   chListSize = 0;
        while (grp2 != NULL) {
            int   localIds[MAX_CHANNO];
            int   localN = 0;
            char* ch2    = neurosuite::core::strsep(&grp2, CHANNEL_SEPARATOR);
            while (ch2 != NULL) {
                localIds[localN++] = atoi(ch2);
                ch2 = neurosuite::core::strsep(&grp2, CHANNEL_SEPARATOR);
                if (ch2 == NULL) break;
            }
            chListSize += localN;
            if (grpIdx > 0) cout << ":";
            for (int c = 0; c < localN; ++c) {
                int chId = localIds[c];
                long double thr = (long double)(4.0 * sigmas[chId]);
                if (c > 0) cout << ",";
                cout << thr;
            }
            grp2 = neurosuite::core::strsep(&groups2, GROUP_SEPARATOR);
            ++grpIdx;
            if (grp2 == NULL) break;
        }
        cout << endl;
        delete[] sigmas;
        delete[] input; delete[] groupChannelId; delete[] thresholds;
        if (verbose) cout << endl;
        if (verbose) cerr << timer.summary("process_medianthreshold", NS_GPU_API_NAME " GPU") << endl;
        return 0;
    }
#endif
#ifdef USE_METAL
	// --- Metal path: the same medians as medianOf(), for all channels at
	// once on the GPU; the group loop below is unchanged.  No device, or a
	// GPU failure, leaves precomputedMedians empty: the CPU computes them.
	{
		const auto t0 = neurosuite::core::StageTimer::Clock::now();
		metalChannelMedians(input, oneChannel_nbRecords, arguments.totalChannelNumber,
		                    precomputedMedians, verbose);
		timer.add(precomputedMedians.empty() ? "no Metal GPU (or it failed)" : "medians on Metal GPU",
		          std::chrono::duration<double>(neurosuite::core::StageTimer::Clock::now() - t0).count());
	}
	const char* gpuName = "Metal GPU";
#endif
#ifdef USE_SYCL
	// --- SYCL path: as the Metal path (an Intel GPU); none, or a failure:
	// precomputedMedians stays empty and the CPU computes them.
	{
		const auto t0 = neurosuite::core::StageTimer::Clock::now();
		syclChannelMedians(input, oneChannel_nbRecords, arguments.totalChannelNumber,
		                   precomputedMedians, verbose);
		timer.add(precomputedMedians.empty() ? "no SYCL GPU (or it failed)" : "medians on SYCL GPU",
		          std::chrono::duration<double>(neurosuite::core::StageTimer::Clock::now() - t0).count());
	}
	const char* gpuName = "SYCL GPU";
#endif
#if !defined(USE_METAL) && !defined(USE_SYCL)
	const char* gpuName = "CPU";
#endif
	// The group loop: the thresholds, and the medians themselves when no GPU computed them.
	auto thresholdTime = std::make_unique<neurosuite::core::StageTimer::Scope>(
		timer, precomputedMedians.empty() ? "thresholds (medians on CPU)" : "thresholds");
	while(currentGroup != NULL) {
		// initialization
		delete[] groupChannelId; // free memory
		nbChannel_currentGroup = 0; // init the group channels number
		groupChannelId = new int[MAX_CHANNO]; // init the group channels list

		channels = neurosuite::core::strsep(&currentGroup, CHANNEL_SEPARATOR); // split channels
		while(channels != NULL) {
			if(atoi(channels)<1 && *channels != zero) {
				cerr << "Error : The channels have to be positive integers." << endl;
				exit(1);
			}
			if(atoi(channels)>= arguments.totalChannelNumber) {
				cerr << "Error : The channel ids have to be inferior to the total number "
				<< " of channels (" << arguments.totalChannelNumber << ")." << endl;
				exit(1);
			}
			groupChannelId[nbChannel_currentGroup] = atoi(channels); // current group channel's id

			channels = neurosuite::core::strsep(&currentGroup, CHANNEL_SEPARATOR);
			nbChannel_currentGroup++;
			if(channels == NULL) {
				break;
			}
		} // while (channels)

		channelListSize += nbChannel_currentGroup; // Total number of given channels
		if ( verbose ) {
			cout << endl;
			cout << "Group #"<<(nbGroups+1)<<" : Compute threshold..." << endl;
		}
		thresholds=groupThresholds(input, arguments.totalChannelNumber,
											 groupChannelId, nbChannel_currentGroup);
		if ( verbose ) {
			cout << "**********************" << endl;
			cout << "Threshold(s) : ";
		} // if verbose
		for(int c = 0; c < nbChannel_currentGroup; c++) {
			if(nbGroups > 0 && c == 0 && !verbose) cout << ":"; // separate groups
			cout << thresholds[c];
			if(c < (nbChannel_currentGroup-1)) cout << ",";
/*			cout << "Threshold grp #" << (nbGroups+1) << ", channel #" << groupChannelId[c]
					 << " : " << thresholds[c] << endl;*/
		} // for c
		if ( verbose ) cout << endl << "**********************" << endl;

		currentGroup = neurosuite::core::strsep(&groups, GROUP_SEPARATOR);
		nbGroups++;
		if(currentGroup == NULL) {
			break;
		}
	} // while (currentGroup)
	thresholdTime.reset();
	cout << endl;

	if ( verbose ) {
		cout << endl;
		cout << "Total number of channels = " << arguments.totalChannelNumber << endl;
		cout << "List of channels = " << arguments.channelList << endl;
		cout << "Nb of Groups = " << nbGroups << endl;
		cout << "Nb of given channels = " << channelListSize << endl;
	}

	// Free Memory
	delete[] input; delete[] groupChannelId;
	delete[] currentGroup; delete[] groups; delete[] channels;
	delete[] thresholds;

	if ( verbose ) cout << endl;
	// With -v, one line on stderr for the log (standard output is the thresholds).
	if ( verbose )
		cerr << timer.summary("process_medianthreshold", precomputedMedians.empty() ? "CPU" : gpuName) << endl;

	return 0;
} // main


/**
 * Compute median of a short array using nth_element (O(N) average, modifies copy)
 */
static long double medianOf(short* data, long long size) {
    std::vector<short> tmp(data, data + size);
    long long mid = size / 2;
    std::nth_element(tmp.begin(), tmp.begin() + mid, tmp.end());
    if (size % 2 == 1)
        return tmp[mid];
    // Even: average of two middle elements
    std::nth_element(tmp.begin(), tmp.begin() + mid - 1, tmp.end());
    return (tmp[mid - 1] + tmp[mid]) / 2.0L;
}

/**
 * Compute the threshold of all channels in given group
 * @param allRecords the list of all records (all channels)
 * @param allChannelsNb total number of channels
 * @param groupChannelId list of the group channels id
 * @param groupChannelNb number of channel in the group
 * @return The threshold as a double precision variable
 */
long double* groupThresholds(const short* allRecords, int allChannelsNb,
							const int* groupChannelId, const int groupChannelNb) {

	// records for each channel in current group
	short **records = new short* [groupChannelNb];
	for(int c = 0; c < groupChannelNb; c++)
		records[c] = new short[oneChannel_nbRecords];
	// Thresholds for each channel
	long double *thres = new long double[groupChannelNb];
	// sigma_n = median{abs(x)/0.6745}
	long double sigma_n = 0;
	// Loop counter
	long long index = 0;

	// store current group records
	for (long long i = 0; i < allChannels_nbRecords; i += allChannelsNb) {
		for (int j = 0; j < groupChannelNb; j++) {
			records[j][index] = allRecords[i+groupChannelId[j]];
		} // for j
		index++;
	} // for i

	if ( verbose ) {
		cout << "Group Records Number : " << oneChannel_nbRecords*groupChannelNb << endl;
		cout << "Group Channels Number : " << groupChannelNb<< endl;
		cout << "Group Channels ID : ";
		for (int i = 0; i < groupChannelNb; i++)
			cout << groupChannelId[i] << " ";
		cout << endl << endl;
	}

	if ( verbose ) cout << "Computing medians..." << endl;
	for(int i = 0; i < groupChannelNb; i++) {
		// O(N) median via nth_element instead of O(N log N) full sort
		const long double median = precomputedMedians.empty()
			? medianOf(records[i], oneChannel_nbRecords)
			: precomputedMedians[groupChannelId[i]];
		sigma_n = median / SIGMA_DIVISOR;

		thres[i] = (4*sigma_n); // Threshold = 4*sigma_n
		if ( verbose) {
			cout << "Index of the half : " << (oneChannel_nbRecords/2) << endl;
			cout << "Sigma_n of the datas : " << sigma_n << endl;
			cout << "Threshold for channel #" << i << " : " << thres[i] << endl;
		} // verbose

	} // if i

	for(int c = 0; c < groupChannelNb; c++)
	 	delete[] records[c]; // free tmp records array
	delete[] records;

	return thres; // Threshold = 4*sigma_n
} // groupThresholds


/**
 * Check argument values
 * @param arguments Values of user's arguments
 * @return TRUE if everything is Ok, FALSE else.
 */
bool checkInputs(const arguments arguments) {
	// Make sure we get the correct arguments.
	if(!arguments.isTotalChannelNumberProvided) {
		cerr << "Error : The total number of channels has not been provided." << endl;
		return false;
	} // if
	if(!arguments.isChannelListProvided)  {
		cerr << "Error : The list of channels has not been provided." << endl;
		return false;
	} // if
	if(!arguments.isInputSizeprovided) {
		if(!arguments.isInputFileProvided) {
			cerr << "Error : There is no Input Size for stdin !" << endl;
			return false;
		}
	} // if

	if(arguments.inputSize < 1) {
		cerr << "Error : Input Size " << arguments.inputSize << " is incorrect !" << endl;
		return false;
	} else if(arguments.inputSize > MAX_INPUT_SIZE) {
		cerr << "Error : Input Size " << arguments.inputSize << " is too long (>"
				<< MAX_INPUT_SIZE << ") !" << endl;
		return false;
	} else if(arguments.inputSize%RECORD_BYTE_SIZE != 0) {
		cerr << "Error : Input Size " << arguments.inputSize << " is not a multiple of record base size "
				<< RECORD_BYTE_SIZE << " !" << endl;
		return false;
	}

	return true;
} // checkInputs


/**
 * Fill arguments values from user's argv
 * @param argc number of arguments
 * @param argv list of arguments
 * @param arguments user arguments to fill
 */
void parseArgs(const int argc, char **argv, arguments &arguments) {
	if ( argc == 2 && strlen(argv[1]) == 2 && !strcmp(argv[1],"-h") ) help(argv[0]);
	if ( argc < 2) error(argv[0] );
	int nOptions = argc-1;
	for ( int i = 1 ; i <= nOptions ; ++i ) {
		if ( strlen(argv[i]) < 2 || argv[i][0] != '-' ) error(argv[0]);
		switch ( argv[i][1] ) {
			case 'f': // input file
				if ( i+1 > nOptions ) error(argv[0]);
				arguments.inputFileName = argv[++i];
				arguments.isInputFileProvided = true;
				break;

				case 'o': // first byte of the window, with -f
					if ( i+1 > nOptions ) error(argv[0]);
					arguments.offset = atoll(argv[++i]);
					arguments.isOffsetProvided = true;
					break;

				case 's': // input size
					if ( i+1 > nOptions ) error(argv[0]);
					arguments.inputSize = atoll(argv[++i]);
					arguments.isInputSizeprovided = true;
					break;

					case 'n': // Total number of channels
						if ( i+1 > nOptions ) error(argv[0]);
						arguments.totalChannelNumber = atoi(argv[++i]);
						arguments.isTotalChannelNumberProvided = true;
						break;

						case 'c': // List of channels for each group
							if ( i+1 > nOptions ) error(argv[0]);
							arguments.channelList = argv[++i];
							arguments.isChannelListProvided = true;
							break;


								case 'v': // verbose mode
									verbose = true;
									break;

									case 'd': // text data file ouput
										if ( i+1 > nOptions ) error(argv[0]);
										arguments.outputFileName = argv[++i];
										arguments.isOutputFileProvided = true;
										break;

			default:
				error(argv[0]);
				break;
		}
	} // for

} // parseArgs
