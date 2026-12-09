// KiloKlustaKwik's parameter manager (param.c): a long string value ends with a NUL, and a flag
// that no parameter names is reported instead of being ignored without a word.
//
//   1. change_param on a STRING parameter with a value of STRLEN characters or more: the buffer
//      holds STRLEN-1 of them and a NUL (strncpy of STRLEN bytes left none, so the next strlen
//      ran past the buffer).
//   2. report_unknown_params: "-Bogus" (named by no add_param) is reported, once, and counted;
//      the value after a known flag ("-1", a word) is not taken for a flag; -help is known.
//   3. NEGATIVE CONTROL: a command line of known flags reports nothing.
#include "param.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

char HelpString[] = "test";              // C linkage from param.h

static int fails = 0;
static void check(bool ok, const char* what)
{
    std::printf("  %s %s\n", ok ? "[PASS]" : "[FAIL]", what);
    fails += !ok;
}

static char  Name[STRLEN + 16];   // STRLEN is the size of every STRING_PARAM buffer; the rest guards
static int   MaxClusters = 0;
static float PenaltyMix  = 0;

static std::string reportOf(std::vector<const char*> args, int* count)
{
    std::vector<char*> av;
    for (const char* a : args) av.push_back(const_cast<char*>(a));   // param.c takes char**; it only reads
    init_params(static_cast<int>(av.size()), av.data());
    std::FILE* f = std::tmpfile();
    *count = report_unknown_params(f);
    std::rewind(f);
    std::string out;
    char buf[512];
    while (std::fgets(buf, sizeof buf, f)) out += buf;
    std::fclose(f);
    return out;
}

int main()
{
    // Register the parameters once, on a command line that sets none of them.
    char prog[] = "KK";
    char* none[] = {prog};
    init_params(1, none);
    std::memset(Name, 'x', sizeof Name - 1);
    Name[sizeof Name - 1] = '\0';
    STRING_PARAM(Name);
    INT_PARAM(MaxClusters);
    FLOAT_PARAM(PenaltyMix);

    // 1.
    const std::string longValue(STRLEN + 5, 'a');
    check(change_param("Name", longValue.c_str()) == 1, "change_param sets a STRING parameter");
    check(std::strlen(Name) == static_cast<size_t>(STRLEN - 1),
          "a value of STRLEN characters or more is cut to STRLEN-1 and ends with a NUL");
    check(change_param("Name", "short") == 1 && std::strcmp(Name, "short") == 0,
          "a short value is copied whole");

    // 2.
    int n = -1;
    std::string out = reportOf({"KK", "base", "1", "-MaxClusters", "5", "-Bogus", "3", "-PenaltyMix", "-1",
                                "-Name", "-word", "-help"}, &n);
    check(n == 1, "one unknown flag counted");
    check(out.find("unknown flag -Bogus ignored") != std::string::npos, "it is named on the stream");
    check(out.find("-PenaltyMix") == std::string::npos && out.find("-1") == std::string::npos
              && out.find("-word") == std::string::npos && out.find("-help") == std::string::npos,
          "known flags, their values (-1, -word) and -help are not reported");

    // 3.
    out = reportOf({"KK", "base", "1", "-MaxClusters", "5", "-PenaltyMix", "0.5"}, &n);
    check(n == 0 && out.empty(), "NEGATIVE CONTROL: known flags only -> nothing reported");

    std::printf(fails ? "FAILED (%d)\n" : "PASSED\n", fails);
    return fails ? 1 : 0;
}
