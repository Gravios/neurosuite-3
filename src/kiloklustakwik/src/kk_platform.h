// kk_platform.h — the few operating-system calls KiloKlustaKwik makes, for POSIX and Windows
//
// KiloKlustaKwik was written against POSIX: mmap for the random-access .spk reads of the
// time-shift probe, fseeko/ftello and off_t for files past 2 GB, stat() for a file's size and
// time, readlink("/proc/self/exe"), popen, mkdtemp/realpath/symlink for the re-extraction's
// scratch directory, and rename() onto an existing file.  MSVC has none of these, or has them
// with 32-bit offsets (its off_t is long), or (rename) refuses an existing destination.  This
// header gives each one a name that works on both; on POSIX it is the call it replaces.
//
// Where libneurosuite-core already has the portable call, this header uses it:
//   64-bit offsets   neurosuite/core/fileio64.hpp   (fseek64 / ftell64)
//   map a file       neurosuite/core/mappedfile.hpp (MappedFile; KK compiles mappedfile.cpp)
// replace_file() is core's replaceFile plus a copy across file systems and errno, as rename();
// the rest is here.  No <windows.h>: its macros (near, far, ERROR, min, max) would leak into
// every KK source; the one call that needs it, executable_path(), is in kk_platform.cpp.
#pragma once

#include <neurosuite/core/fileio64.hpp>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

#include <sys/stat.h>
#include <sys/types.h>
#if !defined(_WIN32)
#  include <unistd.h>
#endif

// 64-bit file offsets everywhere: off_t is 32 bits on Windows.
using kk_off_t = std::int64_t;
inline int kk_fseeko(FILE* f, kk_off_t off, int whence) { return neurosuite::core::fseek64(f, off, whence); }
inline kk_off_t kk_ftello(FILE* f) { return neurosuite::core::ftell64(f); }
#if defined(_WIN32)
inline FILE* kk_popen(const char* cmd, const char* mode) { return _popen(cmd, mode); }
inline int kk_pclose(FILE* f) { return _pclose(f); }
#else
inline FILE* kk_popen(const char* cmd, const char* mode) { return popen(cmd, mode); }
inline int kk_pclose(FILE* f) { return pclose(f); }
#endif

namespace kk {

// The null device, for "> /dev/null" in a command line.
inline const char* null_device() {
#if defined(_WIN32)
    return "NUL";
#else
    return "/dev/null";
#endif
}

// One word of a command line for system() / kk_popen(), whatever it holds.  A session path is a
// directory name someone chose: inside "..." the shell still runs $(...) and `...` and stops at
// a ", so a path is quoted here and nowhere by hand.  POSIX: '...', a ' written as '\''.
// Windows (cmd.exe): "...", a " doubled; cmd still expands %NAME% inside quotes, which no
// quoting stops, so a word with a % is refused (empty), and the caller does not run it.
inline std::string shell_quote(const std::string& s) {
#if defined(_WIN32)
    if (s.find('%') != std::string::npos) return {};
    std::string q = "\"";
    for (char c : s) q += (c == '"') ? std::string("\"\"") : std::string(1, c);
    return q + "\"";
#else
    std::string q = "'";
    for (char c : s) q += (c == '\'') ? std::string("'\\''") : std::string(1, c);
    return q + "'";
#endif
}

inline bool file_exists(const char* path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

// A file's size in bytes and its modification time in seconds since the epoch (the stat()
// pair a cache key takes).  false when the file cannot be read.
inline bool file_size_mtime(const char* path, std::uint64_t* size, std::uint64_t* mtime) {
#if defined(_WIN32)
    struct _stat64 st{};
    if (_stat64(path, &st) != 0) return false;
#else
    struct stat st{};
    if (stat(path, &st) != 0) return false;
#endif
    if (size) *size = static_cast<std::uint64_t>(st.st_size);
    if (mtime) *mtime = static_cast<std::uint64_t>(st.st_mtime);
    return true;
}

// errno for a std::filesystem error: its portable condition (a Windows error code is not
// an errno value, and strerror() of one names the wrong error).
inline int errno_of(const std::error_code& ec) {
    const int e = ec.default_error_condition().value();
    return (ec.default_error_condition().category() == std::generic_category() && e) ? e : EIO;
}

// rename() that replaces an existing destination on Windows too (MSVC's rename() refuses one;
// std::filesystem::rename uses MoveFileEx with MOVEFILE_REPLACE_EXISTING).  0 on success, else
// -1 with errno set, like rename().
// Across file systems (a scratch directory in /tmp, a tmpfs) a rename cannot work; the file is
// copied beside the destination (<to>.kkpart) and that copy renamed over it, so the
// destination is never left half-written: it is the old file or the new one.
inline int replace_file(const char* from, const char* to) {
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (!ec) return 0;
    if (ec == std::errc::cross_device_link) {
        const std::string part = std::string(to) + ".kkpart";
        std::error_code ec2;
        std::filesystem::copy_file(from, part, std::filesystem::copy_options::overwrite_existing, ec2);
        if (!ec2) std::filesystem::rename(part, to, ec2);
        if (!ec2) {
            std::filesystem::remove(from, ec2);
            return 0;
        }
        std::error_code ignored;
        std::filesystem::remove(part, ignored);
        ec = ec2;
    }
    errno = errno_of(ec);
    return -1;
}

// The running program's own path; empty when it cannot be found (always on macOS).
// In kk_platform.cpp: on Windows it needs <windows.h>.
std::string executable_path();

// A new, empty scratch directory named <prefix>XXXXXX in `parent` (the system's temporary
// directory when empty); empty on failure.  mkdtemp on POSIX.
inline std::string make_temp_dir(const std::string& prefix, const std::string& parent = {}) {
    std::error_code ec;
    std::filesystem::path base = parent.empty() ? std::filesystem::temp_directory_path(ec)
                                                : std::filesystem::path(parent);
    if (ec) { errno = errno_of(ec); return {}; }
#if defined(_WIN32)
    std::random_device rd;
    static const char kAlnum[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (int attempt = 0; attempt < 64; ++attempt) {
        std::string name = prefix;
        for (int i = 0; i < 6; ++i) name += kAlnum[rd() % (sizeof(kAlnum) - 1)];
        const std::filesystem::path p = base / name;
        if (std::filesystem::create_directory(p, ec) && !ec) return p.string();
        if (ec) break;                            // not a name clash: give up
    }
    errno = ec ? errno_of(ec) : EEXIST;
    return {};
#else
    std::string tmpl = (base / (prefix + "XXXXXX")).string();
    if (!mkdtemp(tmpl.data())) return {};
    return tmpl;
#endif
}

// `link` -> `target`: a symbolic link where the system allows one, else a hard link (Windows
// needs a privilege or developer mode for symbolic links; a hard link needs the same volume).
// 0 on success, else -1 with errno set.
inline int link_file(const std::string& target, const std::string& link) {
    std::error_code ec;
    std::filesystem::create_symlink(target, link, ec);
    if (!ec) return 0;
    std::error_code ec2;
    std::filesystem::create_hard_link(target, link, ec2);
    if (!ec2) return 0;
    errno = errno_of(ec2);
    return -1;
}

// The absolute, normalised path of an existing file; empty when it does not exist.
inline std::string absolute_path(const char* path) {
    std::error_code ec;
    const std::filesystem::path p = std::filesystem::canonical(path, ec);
    return ec ? std::string() : p.string();
}

inline void remove_file(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

}  // namespace kk
