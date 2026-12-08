// stagetimer.hpp: stages add up in the order first seen, the summary line names the
// total, the path and each stage, and the time outside the stages; a scope adds its
// own lifetime.  NEGATIVE CONTROL: a summary of other numbers differs.
#include <neurosuite/core/stagetimer.hpp>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

static int failures = 0;
static void check(bool ok, const char* what, const std::string& got = {})
{
    std::printf("  %s %s%s%s\n", ok ? "[PASS]" : "[FAIL]", what, ok ? "" : ": ", ok ? "" : got.c_str());
    failures += !ok;
}

int main()
{
    using neurosuite::core::StageTimer;
    StageTimer t;
    t.add("read", 1.0);
    t.add("filter", 10.0);
    t.add("read", 0.25);
    t.add("write", 1.0);
    const std::string s = t.summary("process_x", "SYCL GPU", 12.5);
    check(s == "process_x: time 12.50 s (path: SYCL GPU): read 1.25 s, filter 10.00 s, write 1.00 s, other 0.250 s",
          "stages add up, in the order first seen, with the rest as other", s);
    check(t.seconds("read") == 1.25 && t.seconds("none") == 0.0, "seconds(): a stage's sum, 0 for an unknown one");
    const std::string m = t.summary("p", "", 125.0);
    check(m.rfind("p: time 2 min 05.0 s: ", 0) == 0, "minutes past 60 s; no path when empty", m);
    StageTimer e;
    check(e.summary("p", "CPU", 0.5) == "p: time 0.500 s (path: CPU)", "no stages: the total and the path only",
          e.summary("p", "CPU", 0.5));
    {
        auto sc = e.scope("sleep");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    check(e.seconds("sleep") >= 0.025 && e.seconds("sleep") < 5.0, "a scope adds its lifetime");
    check(e.total() >= e.seconds("sleep"), "total() covers the stages");
    check(t.summary("process_x", "SYCL GPU", 13.5) != s, "NEGATIVE CONTROL: another total, another line");
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
