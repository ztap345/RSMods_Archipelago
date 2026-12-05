#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

// Framework-thread-only diagnostic policy. No game reads, hooks, or AP checks.
namespace GameplayTelemetryAttempt {
    enum class Screen { Other, Tuner, SongOptions, Playing, Pause, RiffRepeater, Review, Exit };

    struct Sample {
        uint64_t nowMs = 0; // Monotonic elapsed time, independent of chart position.
        Screen screen = Screen::Other;
        std::optional<float> chartSeconds;
        std::optional<bool> rrActive;
        bool hooksReady = false;
        uint32_t resumes = 0;
        uint32_t restarts = 0;
        uint32_t rrEntries = 0;
    };

    struct State {
        uint64_t id = 0; // Observation-session ID, never a persistent identity.
        uint64_t activeMs = 0;
        bool open = false;
        bool eligible = false;
        const char* invalidReason = "none";
    };

    struct Event {
        State state;
        const char* kind = "none";
        const char* reason = "none";
    };

    struct Changes {
        std::array<Event, 3> events{}; // End old attempt, start new, invalidate new.
        size_t count = 0;
        void Add(const State& state, const char* kind, const char* reason) {
            if (count < events.size()) events[count++] = {state, kind, reason};
        }
    };

    class Tracker {
    public:
        const State& GetState() const { return state; }

        Changes Stop(const char* reason) {
            Changes changes;
            End(changes, reason);
            previousCountable = false;
            launchArmed = false;
            return changes;
        }

        Changes Observe(const Sample& sample) {
            Changes changes;
            const bool songScreen = sample.screen == Screen::Playing || sample.screen == Screen::Pause ||
                sample.screen == Screen::RiffRepeater;
            const bool ambiguousActions = sample.restarts > 1 || (sample.restarts && sample.resumes);
            bool began = false;
            if (sample.restarts == 1 && !ambiguousActions && (state.open || songScreen)) {
                End(changes, "full_song_restart");
                Begin(changes, "full_song_restart", true);
                // An RR presentation state/menu can linger briefly after Restart.
                // Count only once full-song state is observed. Fresh RR entries
                // still invalidate immediately, including ambiguous same-tick order.
                waitingForFullSongState = true;
                began = true;
            }
            else if (!state.open && songScreen) {
                Begin(changes, launchArmed ? "fresh_launch" : "unobserved_start", launchArmed);
                waitingForFullSongState = false;
                began = true;
            }
            if (began) launchArmed = false;

            if (state.open) {
                if (ambiguousActions) Invalidate(changes, "ambiguous_native_actions");
                if (sample.rrEntries || (!waitingForFullSongState &&
                    (sample.screen == Screen::RiffRepeater || sample.rrActive.value_or(false)))) {
                    Invalidate(changes, "riff_repeater_opened");
                }
                if (!sample.hooksReady || !sample.rrActive.has_value()) {
                    Invalidate(changes, "telemetry_unavailable");
                }
                if (sample.rrActive == false &&
                    (sample.screen == Screen::Playing || sample.screen == Screen::Pause)) {
                    waitingForFullSongState = false;
                }
                if (!began && havePrevious &&
                    (sample.nowMs < previous.nowMs || sample.nowMs - previous.nowMs > maxGapMs)) {
                    Invalidate(changes, "sampling_gap");
                }
            }

            if (sample.screen == Screen::Tuner || sample.screen == Screen::SongOptions || sample.screen == Screen::Exit ||
                sample.screen == Screen::Review) {
                End(changes, sample.screen == Screen::Review ? "review_observed" : "left_song");
                // Rocksmith can skip the tuner on a subsequent launch of the
                // same song. Observed Song Options also establishes a new launch.
                launchArmed = sample.screen == Screen::Tuner || sample.screen == Screen::SongOptions;
            }

            const bool chartReadable = sample.chartSeconds && std::isfinite(*sample.chartSeconds) &&
                *sample.chartSeconds >= 0;
            if (state.open && sample.screen == Screen::Playing && sample.rrActive == false && !chartReadable) {
                Invalidate(changes, "chart_timer_unavailable");
            }
            const bool countable = state.open && state.eligible && !waitingForFullSongState &&
                sample.screen == Screen::Playing && sample.rrActive == false && chartReadable;
            // Both endpoints must be advancing, eligible full-song playback.
            // Drop boundary intervals, stopped clocks, rewinds, and native action
            // intervals. Credit steady elapsed milliseconds, never chart deltas.
            if (!began && countable && previousCountable && !sample.resumes && !sample.restarts &&
                havePrevious && sample.nowMs >= previous.nowMs &&
                sample.nowMs - previous.nowMs <= maxGapMs && previous.chartSeconds &&
                *sample.chartSeconds > *previous.chartSeconds) {
                state.activeMs += sample.nowMs - previous.nowMs;
            }
            previous = sample;
            havePrevious = true;
            previousCountable = countable;
            return changes;
        }

    private:
        // Diagnostic guard: do not bridge a stalled framework/unknown interval.
        static constexpr uint64_t maxGapMs = 2000;
        State state;
        Sample previous;
        bool havePrevious = false;
        bool previousCountable = false;
        bool launchArmed = false;
        bool waitingForFullSongState = false;

        void Begin(Changes& changes, const char* reason, bool eligible) {
            ++state.id;
            state.activeMs = 0;
            state.open = true;
            state.eligible = eligible;
            state.invalidReason = eligible ? "none" : "unobserved_start";
            changes.Add(state, "started", reason);
            previousCountable = false;
        }

        void Invalidate(Changes& changes, const char* reason) {
            if (!state.open || !state.eligible) return;
            state.eligible = false;
            state.invalidReason = reason;
            changes.Add(state, "invalidated", reason);
        }

        void End(Changes& changes, const char* reason) {
            if (!state.open) return;
            state.open = false;
            changes.Add(state, "ended", reason);
            previousCountable = false;
        }
    };
}
