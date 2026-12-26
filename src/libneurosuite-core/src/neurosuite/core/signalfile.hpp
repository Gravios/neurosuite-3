// signalfile.hpp — open a filtered recording, with or without its .fil.
//
//   std::FILE* f = neurosuite::core::openSignal("rat01-e.fil");
//
// While rat01-e.fil exists this is std::fopen(path, "rb").  Without it the
// stream is made from the recording: rat01-e.dat is filtered, block by block,
// as it is read, with the settings in rat01-e.fil.params (ndm_hipass writes
// them, and they stay when the .fil is removed).  Nothing is written.
//
// The stream holds what the .fil would: the same blocks go through the same
// code (butterworth.hpp) as in process_butterworth on the CPU, so the values
// are the same, sample for sample, in double precision (the default there).  In
// single precision (a GPU's .fil, or precision: single) a few values per ten
// thousand differ by one count.
//
// The settings can name another recording, and records of what a strip took out
// (subrecord.hpp), which are subtracted before the filter:
//
//   recording<TAB>rat01-e.dat
//   subtract<TAB>rat01-es1.sub.6          (one line per record)
//
// The stream is then the filtered recording after the strip, without a .dat of it.
//
// It is a FILE*: fread, fseek64 (SEEK_SET / CUR / END), ftell64, feof and
// fclose work as on the file; fileno() does not.  Two streams on one recording
// are independent.  A read behind the last one is served from the last few
// blocks (3); a jump costs one block, whatever it reads, so read forward in
// time.  Each pass over the stream filters the recording again.
//
// A read of the recording that fails part way ends the program with a message:
// fread would only show it as an early end of the file.  So this is for the
// command-line programs.
//
// Needs fopencookie (Linux) or funopen (macOS).  On Windows a missing .fil
// stays an error.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef NEUROSUITE_CORE_SIGNALFILE_HPP
#define NEUROSUITE_CORE_SIGNALFILE_HPP

#include "neurosuite_core_export.h"

#include <cstdio>
#include <string>

namespace neurosuite {
namespace core {

/** Opens the filtered recording @p path (<stem>.fil) for reading, from the file
 *  or, when there is none, from the recording it is made of.  @p path may be a
 *  link to a .fil that is gone: the settings and the recording are the target's.
 *  Returns nullptr when neither can be read; the reason goes to @p error, or to
 *  stderr without it.  Says on stderr, once per recording, when it filters. */
NEUROSUITE_CORE_EXPORT std::FILE* openSignal(const std::string& path, std::string* error = nullptr);

}  // namespace core
}  // namespace neurosuite

#endif  // NEUROSUITE_CORE_SIGNALFILE_HPP
