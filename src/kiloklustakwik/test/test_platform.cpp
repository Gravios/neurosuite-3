// KiloKlustaKwik's operating-system layer (kk_platform.h / kk_platform.cpp): each call does on
// this system what the POSIX call it stands for did, so the Windows build (where the calls
// differ) and the Linux / macOS build share one code path.
//
//   1. replace_file moves a file onto an existing one (MSVC's rename() refuses that) and
//      removes the source, also across file systems (/dev/shm, where there is one) without
//      leaving its <to>.kkpart; NEGATIVE CONTROL: a missing source is an error with errno set.
//   2. make_temp_dir gives a new, empty directory under the parent asked for, a different one
//      each call.
//   3. link_file: the link reads as the target.
//   4. file_size_mtime: the size, and a modification time near now; false for a missing file.
//   5. absolute_path: a relative path comes back absolute; a missing file comes back empty.
//   6. executable_path names this program (Linux / Windows; empty on macOS by design).
//   7. kk_fseeko / kk_ftello: an offset past 4 GiB (32 bits on Windows' off_t) round-trips.
//   8. null_device opens for writing; kk_popen reads a command's output.
//   9. shell_quote: a path with ', ", $(...), `...`, ; and blanks reaches the command as itself
//      (POSIX); NEGATIVE CONTROL: the "..." quoting it replaced runs the $(...) in the path.
//      Windows: a word with a % is refused, a " is doubled.
#include "kk_platform.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

static int fails = 0;
static void check(bool ok, const char* what)
{
    std::printf("  %s %s\n", ok ? "[PASS]" : "[FAIL]", what);
    fails += !ok;
}

static void write_text(const fs::path& p, const std::string& text)
{
    std::ofstream(p, std::ios::binary) << text;
}

static std::string read_text(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

int main(int, char** argv)
{
    const fs::path base = kk::make_temp_dir("kk_test_platform-");
    check(!base.empty() && fs::is_directory(base), "make_temp_dir: a directory in the system's temporary directory");
    if (base.empty()) return 1;

    // 1. replace_file
    const fs::path from = base / "from", to = base / "to";
    write_text(from, "new");
    write_text(to, "old contents");
    check(kk::replace_file(from.string().c_str(), to.string().c_str()) == 0, "replace_file: onto an existing file succeeds");
    check(read_text(to) == "new" && !fs::exists(from), "replace_file: the destination has the source's bytes; the source is gone");
    errno = 0;
    check(kk::replace_file((base / "missing").string().c_str(), to.string().c_str()) == -1 && errno == ENOENT,
          "NEGATIVE CONTROL: replace_file from a missing file fails with errno ENOENT (an errno, not a system code)");
    check(read_text(to) == "new", "NEGATIVE CONTROL: ... and leaves the destination alone");

    // 1b. across file systems (a tmpfs, where there is one on another device): copied beside
    // the destination and renamed over it, so no partial file is ever the destination.
    {
        std::error_code ec;
        const fs::path shm = "/dev/shm";
        if (fs::is_directory(shm, ec)) {
            const fs::path xfrom = shm / ("kk_test_platform_" + fs::path(base).filename().string());
            write_text(xfrom, "across");
            const int rc = kk::replace_file(xfrom.string().c_str(), to.string().c_str());
            check(rc == 0 && read_text(to) == "across" && !fs::exists(xfrom),
                  "replace_file across file systems (/dev/shm): replaced, source gone");
            check(!fs::exists(to.string() + ".kkpart"), "... no .kkpart left behind");
            fs::remove(xfrom, ec);
        } else {
            std::printf("  ....  no /dev/shm: the cross-file-system replace is not exercised\n");
        }
    }

    // 2. make_temp_dir under a parent
    const std::string d1 = kk::make_temp_dir("rxn-", base.string());
    const std::string d2 = kk::make_temp_dir("rxn-", base.string());
    check(!d1.empty() && !d2.empty() && d1 != d2, "make_temp_dir: two calls, two directories");
    check(fs::path(d1).parent_path() == base && fs::path(d1).filename().string().rfind("rxn-", 0) == 0,
          "make_temp_dir: under the parent, named <prefix>...");
    check(fs::is_directory(d1) && fs::is_empty(d1), "make_temp_dir: empty");

    // 3. link_file
    const fs::path target = base / "target.fil", link = fs::path(d1) / "x.fil";
    write_text(target, "recording");
    check(kk::link_file(fs::absolute(target).string(), link.string()) == 0 && read_text(link) == "recording",
          "link_file: the link reads as the target");

    // 4. file_size_mtime
    std::uint64_t size = 0, mtime = 0;
    const bool got = kk::file_size_mtime(target.string().c_str(), &size, &mtime);
    const auto now = static_cast<std::uint64_t>(std::time(nullptr));
    check(got && size == 9, "file_size_mtime: the size");
    check(got && mtime + 600 >= now && mtime <= now + 600, "file_size_mtime: a modification time near now");
    check(!kk::file_size_mtime((base / "missing").string().c_str(), &size, &mtime),
          "NEGATIVE CONTROL: file_size_mtime of a missing file is false");
    check(kk::file_exists(target.string().c_str()) && !kk::file_exists((base / "missing").string().c_str()),
          "file_exists: yes for the file, no for a missing one");

    // 5. absolute_path
    const fs::path cwd = fs::current_path();
    fs::current_path(base);
    const std::string abs = kk::absolute_path("target.fil");
    fs::current_path(cwd);
    check(!abs.empty() && fs::path(abs).is_absolute() && fs::equivalent(abs, target),
          "absolute_path: a relative path comes back absolute");
    check(kk::absolute_path((base / "missing").string().c_str()).empty(), "absolute_path: a missing file comes back empty");

    // 6. executable_path
#if defined(__APPLE__)
    check(kk::executable_path().empty(), "executable_path: empty on macOS (callers fall back to PATH)");
#else
    const std::string exe = kk::executable_path();
    check(!exe.empty() && fs::exists(exe) && fs::path(exe).stem() == fs::path(argv[0]).stem(),
          "executable_path: this program");
#endif
    (void)argv;

    // 7. 64-bit offsets (a sparse file: nothing is written below the offset)
    {
        const fs::path big = base / "big";
        FILE* f = std::fopen(big.string().c_str(), "wb");
        const kk_off_t off = (kk_off_t{1} << 32) + 12345;   // past 4 GiB
        bool ok = f && kk_fseeko(f, off, SEEK_SET) == 0 && std::fputc('x', f) == 'x'
                  && kk_ftello(f) == off + 1;
        if (f) std::fclose(f);
        if (ok) {
            f = std::fopen(big.string().c_str(), "rb");
            ok = f && kk_fseeko(f, off, SEEK_SET) == 0 && std::fgetc(f) == 'x' && kk_ftello(f) == off + 1;
            if (f) std::fclose(f);
        }
        check(ok, "kk_fseeko / kk_ftello: an offset past 4 GiB round-trips");
        check(sizeof(kk_off_t) == 8, "kk_off_t is 64 bits");
        std::error_code ec;
        fs::remove(big, ec);
    }

    // 8. null_device, kk_popen
    FILE* nul = std::fopen(kk::null_device(), "w");
    check(nul && std::fputs("x", nul) >= 0, "null_device opens for writing");
    if (nul) std::fclose(nul);
    std::string out;
    if (FILE* p = kk_popen("echo kk-popen", "r")) {
        char buf[64];
        while (std::fgets(buf, sizeof(buf), p)) out += buf;
        check(kk_pclose(p) == 0, "kk_pclose: the command's status is 0");
    }
    check(out.rfind("kk-popen", 0) == 0, "kk_popen: reads the command's output");

    // 9. shell_quote
    auto run = [](const std::string& cmd) {
        std::string got;
        if (FILE* p = kk_popen(cmd.c_str(), "r")) {
            char buf[256];
            while (std::fgets(buf, sizeof(buf), p)) got += buf;
            kk_pclose(p);
        }
        return got;
    };
#if defined(_WIN32)
    check(kk::shell_quote("a%PATH%b").empty(), "shell_quote: a word with a % is refused (cmd.exe)");
    check(kk::shell_quote("a\"b c") == "\"a\"\"b c\"", "shell_quote: a \" is doubled, the word in \"...\"");
#else
    const std::string nasty = "/data/rat 1/it's \"$(echo INJECTED)\" `echo TICK`; x/s";
    check(run("printf '%s' " + kk::shell_quote(nasty)) == nasty,
          "shell_quote: a path with ' \" $(...) `...` ; and blanks arrives as itself");
    check(kk::shell_quote("") == "''", "shell_quote: an empty word stays one word");
    check(run("printf '%s' \"" + nasty + "\"").find("INJECTED") != std::string::npos,
          "control: the old \"...\" quoting runs the $(...) in the path");
#endif

    std::error_code ec;
    fs::remove_all(base, ec);
    std::printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
