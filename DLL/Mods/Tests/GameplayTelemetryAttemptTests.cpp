#include "../GameplayTelemetryAttempt.hpp"
#include "../GameplayTelemetryResult.hpp"

#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace GameplayTelemetryAttempt;

void Check(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(1);
    }
}

Sample At(uint64_t time, Screen screen, float chart = 0, bool rr = false) {
    Sample sample;
    sample.nowMs = time;
    sample.screen = screen;
    sample.chartSeconds = chart;
    sample.rrActive = rr;
    sample.hooksReady = true;
    return sample;
}

Tracker Started() {
    Tracker tracker;
    tracker.Observe(At(0, Screen::Tuner));
    tracker.Observe(At(250, Screen::Playing));
    tracker.Observe(At(500, Screen::Playing)); // Initial frozen clock earns nothing.
    tracker.Observe(At(750, Screen::Playing, 0.25f));
    Check(tracker.GetState().id == 1 && tracker.GetState().activeMs == 250, "fresh launch and advancing clock");
    return tracker;
}

struct ResultScenario {
    Tracker tracker;
    GameplayTelemetryResult::Collector results;

    bool Step(const Sample& sample, std::optional<GameplayTelemetryResult::Counters> counters = std::nullopt) {
        const auto changes = tracker.Observe(sample);
        return results.Observe(changes, sample.screen, sample.nowMs, counters, sample.rrActive.value_or(false),
            "Play_Test_Preview", std::string("0123456789ABCDEF0123456789ABCDEF"));
    }

    ResultScenario() {
        Step(At(0, Screen::Tuner));
        Step(At(250, Screen::Playing));
        Step(At(500, Screen::Playing, 0.25f));
    }
};

void TestResults() {
    using Counters = GameplayTelemetryResult::Counters;
    using Source = GameplayTelemetryResult::Source;
    {
        ResultScenario run;
        run.Step(At(750, Screen::Playing, 0.5f), Counters{2, 130});
        Check(run.Step(At(1000, Screen::Review, 38), Counters{2, 135}), "review captures a result");
        const auto summary = *run.results.LastResult();
        Check(summary.attempt.eligible && summary.finalCounters->counters.Total() == 137, "eligible result retains final totals");
        Check(!summary.usedCachedCounters && summary.finalCounters->source == Source::Review && summary.counterAgeMs == 0,
            "live review counters preferred with age zero");
        Check(summary.accuracyPercent && std::abs(*summary.accuracyPercent - 200.0 / 137.0) < 0.000001,
            "accuracy uses current hits over judged total");
        Check(summary.songEventCandidate == "Play_Test_Preview" && !summary.arrangementIdCandidate.empty(), "result retains identity candidates");
        Check(!run.Step(At(1250, Screen::Review, 38)), "repeated review cannot duplicate a result");
        Check(run.results.LastResult()->finalCounters->counters.Total() == 137, "counter teardown cannot erase result");
        run.Step(At(1500, Screen::SongOptions));
        run.Step(At(1750, Screen::Playing), Counters{0, 0});
        Check(run.results.LastResult()->attempt.id == 1 && run.results.LastResult()->finalCounters->counters.Total() == 137,
            "prior result survives a new launch until next review");
        run.Step(At(2000, Screen::Review, 38), Counters{1, 9});
        Check(run.results.LastResult()->attempt.id == 2 && run.results.LastResult()->finalCounters->counters.Total() == 10,
            "next result replaces prior result without mixing counters");
    }
    {
        ResultScenario run;
        run.Step(At(750, Screen::Playing, 0.5f), Counters{4, 6});
        run.Step(At(1000, Screen::Review, 38));
        const auto& summary = *run.results.LastResult();
        Check(summary.usedCachedCounters && summary.counterAgeMs == 250 && summary.finalCounters->source == Source::Gameplay,
            "missing review object falls back to timestamped gameplay sample");
        Check(summary.accuracyPercent == 40.0 && std::string_view(summary.CounterStatus()) == "available", "fresh fallback accuracy available");
    }
    {
        ResultScenario run;
        run.Step(At(750, Screen::Playing, 0.5f), Counters{4, 6});
        run.Step(At(1000, Screen::Review, 38), Counters{0, 0});
        const auto& summary = *run.results.LastResult();
        Check(summary.reviewCountersRegressed && summary.usedCachedCounters && summary.finalCounters->counters.Total() == 10,
            "cleared review counters cannot replace intact gameplay counters");
    }
    {
        ResultScenario run;
        run.Step(At(750, Screen::Playing, 0.5f), Counters{4, 6});
        run.Step(At(2000, Screen::Review, 38), Counters{-1, 0});
        const auto& summary = *run.results.LastResult();
        Check(summary.counterAgeMs == 1250 && !summary.accuracyPercent && std::string_view(summary.CounterStatus()) == "stale",
            "stale fallback retains raw counters but withholds accuracy");
    }
    {
        ResultScenario run;
        run.Step(At(750, Screen::Review, 38), Counters{0, 0});
        Check(!run.results.LastResult()->accuracyPercent, "zero judged notes must not report 100 percent");
    }
    {
        ResultScenario run;
        run.Step(At(750, Screen::Playing, 0.5f), Counters{99, 1});
        run.Step(At(1000, Screen::SongOptions));
        Check(!run.results.LastResult(), "Exit Song cannot create completion result");
        run.Step(At(1250, Screen::Playing));
        run.Step(At(1500, Screen::Review, 38));
        Check(!run.results.LastResult()->finalCounters && !run.results.LastResult()->accuracyPercent,
            "new attempt with missing counters cannot borrow previous attempt's data");
    }
    {
        ResultScenario run;
        run.Step(At(750, Screen::Playing, 0.5f), Counters{99, 1});
        auto restart = At(1000, Screen::Playing);
        restart.restarts = 1;
        run.Step(restart);
        run.Step(At(1250, Screen::Review, 38), Counters{1, 9});
        Check(run.results.LastResult()->finalCounters->counters.Total() == 10, "restart clears per-attempt counter cache");
    }
    {
        ResultScenario run;
        run.Step(At(750, Screen::RiffRepeater, 5, true), Counters{1, 1});
        run.Step(At(1000, Screen::Playing, 37), Counters{2, 8});
        run.Step(At(1250, Screen::Review, 38));
        Check(!run.results.LastResult()->attempt.eligible && run.results.LastResult()->finalCounters->counters.Total() == 10,
            "RR-invalidated review is retained as ineligible diagnostic result");
    }
}

int main() {
    {
        auto tracker = Started();
        tracker.Observe(At(1000, Screen::Pause, 0.25f));
        for (uint64_t time = 1250; time <= 10000; time += 250) tracker.Observe(At(time, Screen::Pause, 0.25f));
        auto resume = At(10250, Screen::Playing, 0);
        resume.resumes = 1;
        tracker.Observe(resume);
        Check(tracker.GetState().id == 1 && tracker.GetState().activeMs == 250, "pause and resume rewind preserve time");
        tracker.Observe(At(10500, Screen::Playing, 0.25f));
        Check(tracker.GetState().activeMs == 500, "time continues after resume");
        tracker.Observe(At(10750, Screen::Playing, 0.25f));
        Check(tracker.GetState().activeMs == 500, "stalled chart adds no active time");
        tracker.Observe(At(11000, Screen::Playing, 100));
        Check(tracker.GetState().activeMs == 750, "forward chart jump cannot award chart delta");
    }
    {
        auto tracker = Started();
        auto rr = At(1000, Screen::RiffRepeater, 60, true);
        rr.rrEntries = 1;
        tracker.Observe(rr);
        tracker.Observe(At(1250, Screen::Playing, 150, true));
        auto resumeSong = At(1500, Screen::Playing, 146, true);
        resumeSong.resumes = 1;
        tracker.Observe(resumeSong);
        tracker.Observe(At(1750, Screen::Playing, 147));
        Check(!tracker.GetState().eligible && tracker.GetState().activeMs == 250, "RR invalidation survives Resume Song");
        Check(std::string_view(tracker.GetState().invalidReason) == "riff_repeater_opened", "RR reason is latched");
        auto restart = At(2000, Screen::Playing, 4.199f);
        restart.restarts = 1;
        const auto changes = tracker.Observe(restart);
        Check(changes.count == 2 && changes.events[0].state.activeMs == 250, "restart logs old summary and new attempt");
        Check(tracker.GetState().id == 2 && tracker.GetState().eligible && tracker.GetState().activeMs == 0, "restart restores fresh eligibility");
        tracker.Observe(At(2250, Screen::Playing, 4.449f));
        Check(tracker.GetState().activeMs == 250, "new attempt time begins at zero");
        tracker.Observe(At(2500, Screen::Exit));
        tracker.Observe(At(2750, Screen::Playing, 5));
        Check(!tracker.GetState().eligible, "unobserved launch cannot restore eligibility");
        tracker.Observe(At(3000, Screen::Exit));
        tracker.Observe(At(3250, Screen::Tuner));
        tracker.Observe(At(3500, Screen::Playing));
        Check(tracker.GetState().eligible && tracker.GetState().activeMs == 0, "fresh launch restores eligibility");
    }
    {
        auto tracker = Started();
        auto shortRR = At(1000, Screen::Playing, 120);
        shortRR.rrEntries = 1; // Latest loft state is already back to normal.
        tracker.Observe(shortRR);
        Check(!tracker.GetState().eligible, "RR entry between ticks is retained");
    }
    {
        auto tracker = Started();
        tracker.Observe(At(1000, Screen::RiffRepeater, 30, true));
        tracker.Observe(At(1250, Screen::Playing, 100));
        Check(!tracker.GetState().eligible, "returning from RR cannot re-arm a launch");
        tracker.Observe(At(1500, Screen::SongOptions));
        tracker.Observe(At(1750, Screen::SongOptions));
        tracker.Observe(At(2000, Screen::Playing));
        Check(tracker.GetState().id == 2 && tracker.GetState().eligible && tracker.GetState().activeMs == 0,
            "direct launch from Song Options recovers eligibility without a tuner");
        tracker.Observe(At(2250, Screen::Playing, 0.25f));
        Check(tracker.GetState().activeMs == 250, "direct-launch time accumulates");
        tracker.Observe(At(2500, Screen::SongOptions));
        tracker.Observe(At(2750, Screen::Exit));
        tracker.Observe(At(3000, Screen::Playing, 100));
        Check(!tracker.GetState().eligible, "leaving song options cancels the launch context");
    }
    {
        auto tracker = Started();
        auto restart = At(1000, Screen::RiffRepeater, 4.199f, true);
        restart.restarts = 1;
        tracker.Observe(restart);
        tracker.Observe(At(1250, Screen::Playing, 4.449f, true));
        Check(tracker.GetState().eligible && tracker.GetState().activeMs == 0, "restart waits out stale RR state");
        tracker.Observe(At(1500, Screen::Playing, 4.699f));
        tracker.Observe(At(1750, Screen::Playing, 4.949f));
        Check(tracker.GetState().eligible && tracker.GetState().activeMs == 250, "restart counts once full-song state returns");
    }
    {
        auto tracker = Started();
        auto ambiguous = At(1000, Screen::Playing, 4.199f);
        ambiguous.restarts = 1;
        ambiguous.rrEntries = 1;
        tracker.Observe(ambiguous);
        Check(!tracker.GetState().eligible, "unordered RR/restart cannot restore eligibility");
    }
    {
        auto tracker = Started();
        auto missing = At(1000, Screen::Playing, 0.5f);
        missing.rrActive.reset();
        tracker.Observe(missing);
        tracker.Observe(At(1250, Screen::Playing, 0.75f));
        Check(!tracker.GetState().eligible, "unknown RR state latches ineligibility");
    }
    {
        auto tracker = Started();
        tracker.Observe(At(4000, Screen::Playing, 3.5f));
        Check(!tracker.GetState().eligible && tracker.GetState().activeMs == 250, "sampling gaps cannot add time");
    }
    {
        auto tracker = Started();
        auto missing = At(1000, Screen::Playing, 0.5f);
        missing.hooksReady = false;
        tracker.Observe(missing);
        Check(!tracker.GetState().eligible, "missing native hook prevents eligibility");
    }
    {
        auto tracker = Started();
        auto missing = At(1000, Screen::Playing, 0.5f);
        missing.chartSeconds.reset();
        tracker.Observe(missing);
        Check(!tracker.GetState().eligible, "missing playback clock prevents eligibility");
    }
    {
        auto tracker = Started();
        auto restart = At(1000, Screen::Playing);
        restart.restarts = 1;
        tracker.Observe(restart);
        restart.nowMs = 1250;
        tracker.Observe(restart);
        Check(tracker.GetState().id == 3 && tracker.GetState().activeMs == 0 && tracker.GetState().eligible,
            "repeated early zero-note restarts create distinct attempts");
    }
    {
        auto tracker = Started();
        tracker.Observe(At(1000, Screen::Review, 200));
        tracker.Observe(At(1250, Screen::Review, 200));
        Check(!tracker.GetState().open && tracker.GetState().activeMs == 250, "review closes attempt and freezes summary");
        Check(tracker.Stop("disabled").count == 0, "ending an already-closed attempt is idempotent");
    }
    TestResults();
    std::cout << "GameplayTelemetryAttemptTests and result tests passed\n";
}
