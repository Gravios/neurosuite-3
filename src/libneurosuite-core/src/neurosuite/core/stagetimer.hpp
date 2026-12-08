// stagetimer.hpp — where a program's run time went, for its log.
//
// Header-only (std only), so the processing programs use it by #include alone.
//
//   neurosuite::core::StageTimer timer;
//   { auto t = timer.scope("read");   ...read a chunk... }
//   { auto t = timer.scope("filter"); ...filter it... }      // added up over chunks
//   std::fprintf(stderr, "%s\n", timer.summary("process_x", "SYCL GPU").c_str());
//
// prints one line, the wall-clock total since the timer was made and each stage
// in the order first seen, with what is not in a stage:
//
//   process_x: time 12.34 s (path: SYCL GPU): read 1.20 s, filter 10.10 s, write 1.00 s, other 0.040 s
//
// (milliseconds below a second, two decimals below a minute, then minutes and seconds)
//
// Times are wall clock (std::chrono::steady_clock): a GPU stage includes its
// copies to and from the device, and a parallel CPU stage counts once.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef NEUROSUITE_CORE_STAGETIMER_HPP
#define NEUROSUITE_CORE_STAGETIMER_HPP

#include <chrono>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace neurosuite {
namespace core {

class StageTimer {
public:
    using Clock = std::chrono::steady_clock;

    StageTimer() : start(Clock::now()) {}

    /** Adds @p seconds to @p stage (made, at the end of the list, on first use). */
    void add(const std::string& stage, double seconds)
    {
        for (auto& s : stages)
            if (s.first == stage) { s.second += seconds; return; }
        stages.emplace_back(stage, seconds);
    }

    /** Times its own lifetime into a stage. */
    class Scope {
    public:
        Scope(StageTimer& timer, std::string stage)
            : t(timer), name(std::move(stage)), t0(Clock::now()) {}
        ~Scope() { t.add(name, std::chrono::duration<double>(Clock::now() - t0).count()); }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    private:
        StageTimer& t;
        std::string name;
        Clock::time_point t0;
    };
    Scope scope(std::string stage) { return Scope(*this, std::move(stage)); }

    /** Seconds since the timer was made. */
    double total() const { return std::chrono::duration<double>(Clock::now() - start).count(); }

    /** Seconds in @p stage so far (0 when never timed). */
    double seconds(const std::string& stage) const
    {
        for (const auto& s : stages)
            if (s.first == stage) return s.second;
        return 0.0;
    }

    /** The log line; @p path (the compute path) is left out when empty.  @p totalSeconds
     *  < 0 means total(); a test passes its own. */
    std::string summary(const std::string& program, const std::string& path,
                        double totalSeconds = -1.0) const
    {
        const double all = totalSeconds < 0 ? total() : totalSeconds;
        std::string out = program + ": time " + fmt(all);
        if (!path.empty()) out += " (path: " + path + ")";
        double inStages = 0.0;
        const char* sep = ": ";
        for (const auto& s : stages) {
            out += sep + s.first + " " + fmt(s.second);
            sep = ", ";
            inStages += s.second;
        }
        if (!stages.empty() && all - inStages >= 0.0005) out += ", other " + fmt(all - inStages);
        return out;
    }

private:
    static std::string fmt(double s)
    {
        char buf[32];
        if (s < 1.0) std::snprintf(buf, sizeof buf, "%.3f s", s);
        else if (s < 60.0) std::snprintf(buf, sizeof buf, "%.2f s", s);
        else std::snprintf(buf, sizeof buf, "%d min %04.1f s", static_cast<int>(s / 60.0),
                           s - 60.0 * static_cast<int>(s / 60.0));
        return buf;
    }

    Clock::time_point start;
    std::vector<std::pair<std::string, double>> stages;
};

}  // namespace core
}  // namespace neurosuite

#endif
