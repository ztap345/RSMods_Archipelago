#pragma once

#include "GameplayTelemetryAttempt.hpp"

#include <optional>
#include <string>
#include <string_view>

// Framework-thread-only result retention. No independent game reads or AP checks.
namespace GameplayTelemetryResult {
    inline constexpr uint64_t counterFreshnessMs = 1000;

    struct Counters {
        int32_t hits = 0;
        int32_t misses = 0;
        int64_t Total() const { return static_cast<int64_t>(hits) + misses; }
        bool Valid() const { return hits >= 0 && misses >= 0; }
    };

    enum class Source { Gameplay, Pause, RiffRepeater, Review };
    inline const char* SourceName(Source source) {
        switch (source) {
        case Source::Gameplay: return "gameplay";
        case Source::Pause: return "pause";
        case Source::RiffRepeater: return "riff_repeater";
        case Source::Review: return "review";
        }
        return "unknown";
    }

    struct CounterSample {
        Counters counters;
        uint64_t sampledAtMs = 0;
        Source source = Source::Gameplay;
    };

    struct Summary {
        GameplayTelemetryAttempt::State attempt;
        uint64_t capturedAtMs = 0;
        std::optional<CounterSample> finalCounters;
        std::optional<uint64_t> counterAgeMs;
        std::optional<double> accuracyPercent;
        bool usedCachedCounters = false;
        bool reviewCountersRegressed = false;
        std::string songEventCandidate;
        std::string arrangementIdCandidate;

        const char* CounterStatus() const {
            if (!finalCounters) return "unavailable";
            return counterAgeMs && *counterAgeMs <= counterFreshnessMs ? "available" : "stale";
        }
    };

    class Collector {
    public:
        const std::optional<Summary>& LastResult() const { return lastResult; }

        // True only for a newly captured review result. Repeated review samples,
        // exits, and restarts cannot emit another result for the same attempt.
        bool Observe(const GameplayTelemetryAttempt::Changes& changes,
            GameplayTelemetryAttempt::Screen screen, uint64_t nowMs,
            const std::optional<Counters>& counters, bool rrActive,
            std::string_view songEventCandidate, const std::optional<std::string>& arrangementId) {
            using Screen = GameplayTelemetryAttempt::Screen;
            bool captured = false;
            for (size_t index = 0; index < changes.count; ++index) {
                const auto& event = changes.events[index];
                if (std::string_view(event.kind) == "started") {
                    tracking = true;
                    lastCounters.reset();
                    songCandidate.clear();
                    arrangementCandidate.clear();
                }
                if (std::string_view(event.kind) == "ended") {
                    if (std::string_view(event.reason) == "review_observed" &&
                        (!lastResult || lastResult->attempt.id != event.state.id)) {
                        RememberIdentity(songEventCandidate, arrangementId);
                        Summary result;
                        result.attempt = event.state;
                        result.capturedAtMs = nowMs;
                        result.songEventCandidate = songCandidate;
                        result.arrangementIdCandidate = arrangementCandidate;
                        result.finalCounters = lastCounters;
                        result.usedCachedCounters = lastCounters.has_value();
                        if (counters && counters->Valid()) {
                            result.reviewCountersRegressed = lastCounters && counters->Total() < lastCounters->counters.Total();
                            // A readable-but-cleared review object must not replace
                            // the last intact sample with a smaller note total.
                            if (!result.reviewCountersRegressed) {
                                result.finalCounters = CounterSample{*counters, nowMs, Source::Review};
                                result.usedCachedCounters = false;
                            }
                        }
                        if (result.finalCounters && nowMs >= result.finalCounters->sampledAtMs) {
                            result.counterAgeMs = nowMs - result.finalCounters->sampledAtMs;
                            if (*result.counterAgeMs <= counterFreshnessMs && result.finalCounters->counters.Total() > 0) {
                                result.accuracyPercent = 100.0 * result.finalCounters->counters.hits /
                                    static_cast<double>(result.finalCounters->counters.Total());
                            }
                        }
                        lastResult = result;
                        captured = true;
                    }
                    tracking = false;
                }
            }
            if (tracking) {
                RememberIdentity(songEventCandidate, arrangementId);
                if (counters && counters->Valid() &&
                    (screen == Screen::Playing || screen == Screen::Pause || screen == Screen::RiffRepeater)) {
                    const Source source = rrActive || screen == Screen::RiffRepeater ? Source::RiffRepeater :
                        (screen == Screen::Pause ? Source::Pause : Source::Gameplay);
                    lastCounters = CounterSample{*counters, nowMs, source};
                }
            }
            return captured;
        }

    private:
        bool tracking = false;
        std::optional<CounterSample> lastCounters;
        std::optional<Summary> lastResult; // Retained until another result or observer reset.
        std::string songCandidate;
        std::string arrangementCandidate;

        void RememberIdentity(std::string_view songEvent, const std::optional<std::string>& arrangement) {
            if (!songEvent.empty()) songCandidate = songEvent;
            if (arrangement) arrangementCandidate = *arrangement;
        }
    };
}
