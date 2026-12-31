#include "../stdafx.h"
#include "GameplayTelemetryMod.hpp"
#include "GameplayTelemetryEvents.hpp"
#include "GameplayTelemetryConfig.hpp"

#include "../GameState.hpp"
#include "../Log.hpp"

#include "../MemUtil.hpp"
#include "../Offsets.hpp"

#include "../GameReads/GameplayTelemetryReads.hpp"
#include "../GameFolderPath.hpp"

#include <cmath>
#include <optional>
#include <sstream>
#include <algorithm>
#include <iomanip>
#include <cstdint>
#include <cctype>

namespace {
    static_assert(GameplayTelemetryConfig::defaultPort == GameplayTelemetryBridge::defaultPort);
    using Json = nlohmann::json;

    template <typename T>
    Json OptionalJson(const std::optional<T>& value) { return value ? Json(*value) : Json(nullptr); }

    uint16_t TelemetryPort(uint16_t configuredPort) {
        char value[32]{};
        const DWORD count = GetEnvironmentVariableA("RSMODS_TELEMETRY_PORT", value, sizeof(value));
        if (count == 0) return configuredPort;
        if (count < sizeof(value)) {
            bool invalid = false;
            const auto port = GameplayTelemetryConfig::ParsePort(std::string_view(value, count), configuredPort, invalid);
            if (!invalid) return port;
        }
        LOG_WARNING("[TelemetryTCP] invalid_port_environment using_configured_port=" << configuredPort << std::endl);
        return configuredPort;
    }

    Json ResultData(const GameplayTelemetryResult::Summary& result) {
        Json data = {
            {"attempt_id", result.attempt.id}, {"captured_elapsed_ms", result.capturedAtMs},
            {"completion_candidate", result.attempt.eligible}, {"invalid_reason", result.attempt.invalidReason},
            {"active_ms", result.attempt.activeMs}, {"song_event_candidate", result.songEventCandidate},
            {"arrangement_id_candidate", result.arrangementIdCandidate}, {"counters_status", result.CounterStatus()},
            {"counters_from_cache", result.usedCachedCounters}, {"review_counters_regressed", result.reviewCountersRegressed},
            {"counters_age_ms", OptionalJson(result.counterAgeMs)}, {"accuracy_percent", OptionalJson(result.accuracyPercent)},
            {"accuracy_usable", result.attempt.eligible && result.accuracyPercent.has_value()},
            {"mastery_percent", nullptr}, {"historical_best_percent", nullptr}, {"diagnostic_only", true}
        };
        if (result.finalCounters) {
            const auto& sample = *result.finalCounters;
            data["counters_source"] = GameplayTelemetryResult::SourceName(sample.source);
            data["counters_sample_elapsed_ms"] = sample.sampledAtMs;
            data["notes_hit"] = sample.counters.hits;
            data["notes_missed"] = sample.counters.misses;
            data["notes_total"] = sample.counters.Total();
        }
        else {
            for (const char* key : {"counters_source", "counters_sample_elapsed_ms", "notes_hit", "notes_missed", "notes_total"}) {
                data[key] = nullptr;
            }
        }
        return data;
    }

    GameplayTelemetryAttempt::Screen AttemptScreen(std::string_view menu) {
        using Screen = GameplayTelemetryAttempt::Screen;
        if (menu == "LearnASong_PreSongTuner") return Screen::Tuner;
        if (menu == "LearnASong_Game") return Screen::Playing;
        if (menu == "LearnASong_Pause") return Screen::Pause;
        if (menu == "LearnASong_RiffRepeater" || menu == "RiffRepeater" ||
            menu == "RiffRepeater_Pause" || menu == "RiffRepeater_AdvancedSettings") return Screen::RiffRepeater;
        if (menu == "LearnASong_SongReview") return Screen::Review;
        if (menu == "LearnASong_SongOptions") return Screen::SongOptions;
        if (menu == "LearnASong_Songs" || menu == "MainMenu") return Screen::Exit;
        return Screen::Other;
    }

    void LogAttemptChanges(const GameplayTelemetryAttempt::Changes& changes, std::string_view menu) {
        for (size_t index = 0; index < changes.count; ++index) {
            const auto& event = changes.events[index];
            LOG_INFO("[TelemetryAttempt] observed_at_uptime_ms=" << GetTickCount64()
                << " event=" << event.kind << " reason=" << event.reason
                << " attempt_id=" << event.state.id << " open=" << event.state.open
                << " eligible=" << event.state.eligible << " active_ms=" << event.state.activeMs
                << " invalid_reason=" << event.state.invalidReason
                << " menu=" << std::quoted(std::string(menu))
                << " timing=sampled diagnostic_only=1" << std::endl);
        }
    }

    void LogResult(const GameplayTelemetryResult::Summary& result) {
        std::ostringstream fields;
        fields << "[TelemetryResult] result_schema=1 attempt_id=" << result.attempt.id
            << " captured_elapsed_ms=" << result.capturedAtMs
            << " observed_at_uptime_ms=" << GetTickCount64()
            << " completion_candidate=" << result.attempt.eligible
            << " invalid_reason=" << result.attempt.invalidReason
            << " active_ms=" << result.attempt.activeMs
            << " song_event_candidate=" << std::quoted(result.songEventCandidate)
            << " arrangement_id_candidate=" << std::quoted(result.arrangementIdCandidate)
            << " counters_status=" << result.CounterStatus()
            << " counters_from_cache=" << result.usedCachedCounters
            << " review_counters_regressed=" << result.reviewCountersRegressed;
        if (result.finalCounters) {
            const auto& sample = *result.finalCounters;
            fields << " counters_source=" << GameplayTelemetryResult::SourceName(sample.source)
                << " counters_sample_elapsed_ms=" << sample.sampledAtMs
                << " counters_age_ms=" << (result.counterAgeMs ? std::to_string(*result.counterAgeMs) : "unknown")
                << " notes_hit=" << sample.counters.hits << " notes_missed=" << sample.counters.misses
                << " notes_total=" << sample.counters.Total();
        }
        else {
            fields << " counters_source=unavailable counters_sample_elapsed_ms=unavailable counters_age_ms=unavailable"
                << " notes_hit=unavailable notes_missed=unavailable notes_total=unavailable";
        }
        fields << " accuracy_percent=" << (result.accuracyPercent ? std::to_string(*result.accuracyPercent) : "unavailable")
            << " accuracy_usable=" << (result.attempt.eligible && result.accuracyPercent.has_value())
            << " mastery_percent=unavailable historical_best_percent=unavailable"
            << " timing=sampled diagnostic_only=1";
        LOG_INFO(fields.str() << std::endl);
    }

    namespace Reads = GameplayTelemetryReads;

    std::string FormatTimer(const std::optional<float>& timer) {
        if (!timer) {
            return "unavailable";
        }

        return std::to_string(*timer);
    }

    struct NoteObservation {
        std::string fields;
        std::optional<int64_t> total;
        std::optional<GameplayTelemetryResult::Counters> counters = std::nullopt;
    };

    NoteObservation ReadNoteCounts(const std::string& menu) {
        const bool established = Contains(menu, GameState::learnASongModes);
        const bool experimental = menu == "LearnASong_SongReview" || menu == "RiffRepeater" ||
            menu == "LearnASong_RiffRepeater" || menu == "RiffRepeater_Pause" ||
            menu == "RiffRepeater_AdvancedSettings";
        if (!established && !experimental) return {"notes_status=skipped", std::nullopt};

        const auto snapshot = Reads::Notes(MemUtil::LiveMemory(), Offsets::baseHandle);
        if (!snapshot) {
            return {"notes_status=unavailable", std::nullopt};
        }

        const int32_t hits = snapshot->getTotalHits();
        const int32_t misses = snapshot->getTotalMisses();

        const int64_t total = static_cast<int64_t>(hits) + misses;

        const char* status = "readable";
        if (hits < 0 || misses < 0) {
            status = "invalid";
        }

        std::ostringstream fields;
        fields << "notes_status=" << status
            << " notes_window=" << (established ? "established" : "experimental")
            << " notes_hit=" << hits
            << " notes_missed=" << misses
            << " notes_total=" << total;
        if (hits < 0 || misses < 0) return {fields.str(), std::nullopt};
        return {fields.str(), total, GameplayTelemetryResult::Counters{hits, misses}};
    }

    std::optional<std::string> ReadBoundedString(uintptr_t address, size_t maxBytes) {
        if (!address) {
            return std::nullopt;
        }

        std::string name;

        for (size_t index = 0; index < maxBytes; ++index) {
            char character = '\0';

            if (!MemUtil::TryRead(address + index, character)) {
                return std::nullopt;
            }

            if (character == '\0') {
                return name;
            }

            const auto byte = static_cast<unsigned char>(character);
            if (byte < 32 || byte > 126) return std::nullopt;

            name.push_back(character);
        }

        return std::nullopt;
    }

    std::optional<std::string> ReadPreviewEvent() {
        return ReadBoundedString(MemUtil::LiveMemory().FollowChain(
            Offsets::baseHandle + Offsets::ptr_previewName, Offsets::ptr_previewNameOffsets).value_or(0), 256);
    }

    struct ArrangementObservation {
        std::string fields;
        std::optional<std::string> id;
    };

    ArrangementObservation ReadArrangement() {
        // Observed 32-hex arrangement candidate on the tested Remastered build.
        // The external catalog resolves this ID to the arrangement's route/variant.
        // The memory layout remains specific to the tested Remastered executable.
        // https://github.com/kokolihapihvi/RockSnifferLib/blob/master/RSHelpers/MemoryOffsets.cs
        const auto address = MemUtil::LiveMemory().FollowChain(Offsets::baseHandle + Reads::kSongRoot,
            Reads::kArrangement);
        const auto arrangement = ReadBoundedString(address.value_or(0), 64);
        const bool arrangementHex32 = arrangement && arrangement->size() == 32 &&
            std::all_of(arrangement->begin(), arrangement->end(), [](unsigned char character) {
                return std::isxdigit(character) != 0;
            });
        std::ostringstream fields;
        fields << "arrangement_status=" << (arrangement ? "readable" : "unavailable")
            << " arrangement_raw=" << std::quoted(arrangement.value_or(""))
            << " arrangement_hex32=" << arrangementHex32
            << " internal_layout=experimental";
        return {fields.str(), arrangementHex32 ? arrangement : std::nullopt};
    }

}

using Framework::ModContext;

Framework::SettingDefs GameplayTelemetryMod::Settings() const {
    return {
        Framework::Toggle("EnableTelemetry", "Archipelago")
            .Ini("Archipelago", "EnableTelemetry").Default("0")
            .Heading(Framework::SettingHeading::GameAndWindow)
            .Hint("Send gameplay data to the local Archipelago client on Remastered. Restart Rocksmith to apply."),
        Framework::Numeric("TelemetryPort", "TCP port")
            .Ini("Archipelago", "TelemetryPort").Default(std::to_string(GameplayTelemetryConfig::defaultPort))
            .Range(1, 65535).ListedUnder("EnableTelemetry")
            .Hint("Match the Archipelago client's telemetry port. Restart Rocksmith to apply."),
        Framework::Toggle(GameplayTelemetryHud::setting, "Show Archipelago attempt status")
            .Ini("Archipelago", GameplayTelemetryHud::setting).Default("on").ListedUnder("EnableTelemetry")
            .Hint("Show whether the current attempt is eligible for Archipelago credit.")
    };
}

bool GameplayTelemetryMod::IsEnabled(const ModContext&) const {
    return startupEnabled;
}

void GameplayTelemetryMod::OnInitialize(ModContext&) {
#ifdef _DEBUG
    constexpr bool debugBuild = true;
#else
    constexpr bool debugBuild = false;
#endif
    const auto config = GameplayTelemetryConfig::Read(RSModsIniPath().c_str());
    startupEnabled = config.enabled;
    startupVerbose = config.verbose;
    startupPort = TelemetryPort(config.port);
    if (config.invalidVerbose) {
        LOG_WARNING("[TelemetryConfig] invalid VerboseTelemetry; expected 0 or 1; verbose logging disabled" << std::endl);
    }
    if (config.invalidPort) {
        LOG_WARNING("[TelemetryConfig] invalid TelemetryPort; expected 1..65535; using_default=53513" << std::endl);
    }
    if (config.invalidValue) {
        LOG_WARNING("[TelemetryConfig] invalid EnableTelemetry; expected 0 or 1; disabled" << std::endl);
    }
    if (startupEnabled && !GameplayTelemetryEvents::Install()) {
        startupEnabled = false;
        LOG_WARNING("[TelemetryConfig] enabled=0 reason=required_hooks_unavailable sampling=skipped tcp=skipped" << std::endl);
    }
    LOG_INFO("[TelemetryConfig] startup_schema=2 enabled=" << startupEnabled
        << " requested_enabled=" << config.enabled << " debug_build=" << debugBuild << " ini_loaded=" << config.fileLoaded
        << " invalid_value=" << config.invalidValue << " port=" << startupPort
        << " invalid_port=" << config.invalidPort << " verbose=" << startupVerbose
        << " invalid_verbose=" << config.invalidVerbose << " restart_required=1" << std::endl);
    if (!config.enabled) {
        LOG_INFO("[TelemetryConfig] hooks=skipped sampling=skipped tcp=skipped" << std::endl);
    }
}

void GameplayTelemetryMod::OnEnabled(ModContext&) {
    if (!startupEnabled) return;
    startedAt = std::chrono::steady_clock::now();
    nextHeartbeat = startedAt;

    previousMenu.clear();
    previousArrangementFields.clear();
    previousLoftState.reset();

    previousTimerSource.clear();
    previousPosition.reset();
    previousGreyTimer.reset();
    previousNoteTotal.reset();
    havePreviousMenu = false;
    attemptTracker = GameplayTelemetryAttempt::Tracker{};
    resultCollector = GameplayTelemetryResult::Collector{};
    bridge.Start(startupPort);

    previousObservedPreview.reset();
    cachedPreviewEvent.reset();
    candidateLastSeenMenu.clear();
    candidateLastSeenAt = {};

    GameplayTelemetryEvents::SetEnabled(true);
    LOG_INFO("[Telemetry] Observation started. marker_schema=7 attempt_schema=2 result_schema=1 tcp_protocol=1 uptime_ms=" << GetTickCount64() << std::endl);
}

void GameplayTelemetryMod::OnTick(ModContext& context) {
    if (!startupEnabled) return;
    const auto native = GameplayTelemetryEvents::Drain(GameState::currentMenu, startupVerbose);
    if (context.phase == Framework::GamePhase::Loading || !GameState::GameLoaded.load()) {
        LogAttemptChanges(attemptTracker.Stop("game_not_loaded"), GameState::currentMenu);
        hud.Clear(context);
        const auto loadingNow = std::chrono::steady_clock::now();
        if (loadingNow >= nextHeartbeat) {
            bridge.PublishSnapshot({{"status", "loading"}, {"menu", GameState::currentMenu}});
            nextHeartbeat = loadingNow + std::chrono::seconds(1);
        }
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const std::string menu = GameState::currentMenu;

    const auto previewEvent = ReadPreviewEvent();
    const auto arrangementObservation = ReadArrangement();
    const std::string& arrangement = arrangementObservation.fields;
    const bool arrangementChanged = arrangement != previousArrangementFields;
    previousArrangementFields = arrangement;

    const bool previewChanged =
        previewEvent != previousObservedPreview;

    previousObservedPreview = previewEvent;

    if (previewEvent) {
        const bool supportedSuffix =
            previewEvent->ends_with("_Preview") ||
            previewEvent->ends_with("_Invalid");

        if (previewEvent->starts_with("Play_") &&
            supportedSuffix &&
            previewEvent->size() > 13) {

            cachedPreviewEvent = previewEvent;
            candidateLastSeenAt = now;
            candidateLastSeenMenu = menu;
        }
    }

    const bool menuChanged = !havePreviousMenu || menu != previousMenu;

    const bool inSongModes = Contains(menu, GameState::songModes);
    const bool inReview = Contains(menu, GameState::scoreScreens);
    const bool inPreSongTuner = Contains(menu, GameState::preSongTuners);
    const bool observeMarkers = inSongModes || inReview || inPreSongTuner;

    std::optional<float> baseTimer;
    std::optional<float> rareTimer;
    std::optional<float> selectedTimer;

    const char* timerSource = "skipped";

    if (inPreSongTuner) {
        selectedTimer = 0.0f;
        timerSource = "pre_song_tuner";
    }
    else if (inSongModes || inReview) {
        const auto& memory = MemUtil::LiveMemory();
        baseTimer = Reads::Timer(memory, Offsets::baseHandle + Reads::kSongRoot, Reads::kBaseTimer);
        rareTimer = Reads::Timer(memory, Offsets::baseHandle + Reads::kRareRoot, Reads::kRareTimer);

        timerSource = "unavailable";

        if (baseTimer) {
            selectedTimer = baseTimer;
            timerSource = "base";

            if (inSongModes && *baseTimer == 0.0f && rareTimer && *rareTimer != 0.0f) {
                selectedTimer = rareTimer;
                timerSource = "rare";
            }
        }
    }

    // Copy counters before transition logging can outlive the short review window.
    const NoteObservation noteCounts = ReadNoteCounts(menu);
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - startedAt).count();
    GameplayTelemetryAttempt::Sample attemptSample;
    attemptSample.nowMs = static_cast<uint64_t>(elapsedMs);
    attemptSample.screen = AttemptScreen(menu);
    attemptSample.chartSeconds = selectedTimer;
    if (native.loftState) attemptSample.rrActive = *native.loftState == 19;
    attemptSample.hooksReady = native.resumeHookInstalled && native.restartHookInstalled && native.rrHookInstalled;
    attemptSample.resumes = native.resumeCount;
    attemptSample.restarts = native.restartCount;
    attemptSample.rrEntries = native.rrEntries;
    const auto attemptChanges = attemptTracker.Observe(attemptSample);
    const bool capturedResult = resultCollector.Observe(attemptChanges, attemptSample.screen,
        attemptSample.nowMs, noteCounts.counters, attemptSample.rrActive.value_or(false),
        cachedPreviewEvent.value_or(""), arrangementObservation.id);
    LogAttemptChanges(attemptChanges, menu);
    const auto& retainedResult = resultCollector.LastResult();
    if (capturedResult && retainedResult) {
        bridge.PublishResult(ResultData(*retainedResult));
        LogResult(*retainedResult);
    }

    const auto& attempt = attemptTracker.GetState();
    // Split screen uses the original HUD positions for both players.
    if (GameState::IsMultiplayer()) {
        hud.Clear(context);
    }
    else {
        const auto hudPeer = bridge.ReadHudPeer();
        hud.Update(context, attempt, attemptSample.screen, hudPeer.get(), now);
    }

    const char* phase = context.phase == Framework::GamePhase::Song ? "Song" : "Menu";

    std::optional<float> greyTimer;
    if (observeMarkers) {
        greyTimer = Reads::Timer(MemUtil::LiveMemory(), Offsets::baseHandle + Reads::kSongRoot, Reads::kGreyTimer);
    }

    const bool nativeChanged = attemptChanges.count != 0 || native.loftState != previousLoftState || native.loftTransitions != 0 ||
        native.resumeCount != 0 || native.restartCount != 0;
    const bool greyRegressed = previousGreyTimer && greyTimer && *greyTimer < *previousGreyTimer;
    const bool markerChanged = greyRegressed || greyTimer.has_value() != previousGreyTimer.has_value() ||
        previousTimerSource != timerSource || noteCounts.total.has_value() != previousNoteTotal.has_value();
    const bool positionRegressed = previousPosition && selectedTimer && *selectedTimer < *previousPosition;
    const bool noteCountDecreased = previousNoteTotal && noteCounts.total && *noteCounts.total < *previousNoteTotal;
    previousPosition = selectedTimer;
    previousGreyTimer = greyTimer;
    previousNoteTotal = noteCounts.total;
    previousTimerSource = timerSource;
    previousLoftState = native.loftState;

    int64_t candidateAgeMs = -1;

    if (cachedPreviewEvent) {
        candidateAgeMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now - candidateLastSeenAt).count();
    }

    if (startupVerbose && (previewChanged || arrangementChanged || !havePreviousMenu)) {
        LOG_INFO("[TelemetryIdentity] elapsed_ms=" << elapsedMs << " uptime_ms=" << GetTickCount64()
            << " menu=" << std::quoted(menu)
            << " raw_preview_status=" << (previewEvent ? "readable" : "unavailable")
            << " raw_preview_event=" << std::quoted(previewEvent.value_or(""))
            << " cached_preview_event=" << std::quoted(cachedPreviewEvent.value_or(""))
            << " candidate_age_ms=" << candidateAgeMs
            << " candidate_last_seen_menu=" << std::quoted(candidateLastSeenMenu)
            << " " << arrangement << std::endl);
    }
    if (!menuChanged && !previewChanged && !arrangementChanged && !nativeChanged &&
        !markerChanged && !positionRegressed && !noteCountDecreased && now < nextHeartbeat) return;

    const char* event = "heartbeat";
    if (markerChanged || nativeChanged || previewChanged || arrangementChanged) event = "marker_change";
    if (positionRegressed) event = "position_regressed";
    if (noteCountDecreased) event = "note_count_decreased";
    if (menuChanged) event = "menu_change";

    Json snapshot = {
        {"status", "observing"}, {"elapsed_ms", elapsedMs}, {"uptime_ms", GetTickCount64()}, {"menu", menu},
        {"identity", {{"song_event_candidate", cachedPreviewEvent.value_or("")},
            {"arrangement_id", OptionalJson(arrangementObservation.id)}}},
        {"timer", {{"chart_s", OptionalJson(selectedTimer)}, {"source", timerSource},
            {"grey_note_s", OptionalJson(greyTimer)}}},
        {"rr_active", native.loftState ? Json(*native.loftState == 19) : Json(nullptr)},
        {"hooks", {{"resume", native.resumeHookInstalled}, {"restart", native.restartHookInstalled},
            {"rr", native.rrHookInstalled}}},
        {"attempt", {{"id", attempt.id}, {"open", attempt.open}, {"eligible", attempt.eligible},
            {"active_ms", attempt.activeMs}, {"invalid_reason", attempt.invalidReason}}},
        {"last_result", retainedResult ? ResultData(*retainedResult) : Json(nullptr)}
    };
    snapshot["notes"] = noteCounts.counters ? Json{{"hits", noteCounts.counters->hits},
        {"misses", noteCounts.counters->misses}, {"total", noteCounts.counters->Total()}} : Json(nullptr);
    bridge.PublishSnapshot(std::move(snapshot));

    if (startupVerbose) {
        LOG_INFO(
            "[Telemetry] elapsed_ms=" << elapsedMs
            << " uptime_ms=" << GetTickCount64()
            << " phase=" << phase
            << " event=" << event
            << " previous_menu=\"" << previousMenu << "\""
            << " menu=\"" << menu << "\""
            << " selected_s=" << FormatTimer(selectedTimer)
            << " timer_source=" << timerSource
            << " grey_note_s=" << FormatTimer(greyTimer)
            << " " << noteCounts.fields
            << " loft_state=" << (native.loftState ? std::to_string(*native.loftState) : "unknown")
            << " rr_active=" << (native.loftState ? (*native.loftState == 19 ? "1" : "0") : "unknown")
            << " rr_source=loft_state"
            << " resume_hook=" << native.resumeHookInstalled
            << " restart_hook=" << native.restartHookInstalled
            << " rr_hook=" << native.rrHookInstalled
            << " attempt_id=" << attempt.id
            << " attempt_open=" << attempt.open
            << " attempt_eligible=" << attempt.eligible
            << " attempt_active_ms=" << attempt.activeMs
            << " attempt_invalid_reason=" << attempt.invalidReason
            << " retained_result_attempt_id=" << (retainedResult ? retainedResult->attempt.id : 0)
            << " retained_result_completion_candidate=" << (retainedResult && retainedResult->attempt.eligible)
            << " retained_result_counters_status=" << (retainedResult ? retainedResult->CounterStatus() : "none")
            << " grey_note_regressed=" << greyRegressed
            << " position_regressed=" << positionRegressed
            << " note_count_decreased=" << noteCountDecreased
            << std::endl);
    }

    previousMenu = menu;
    havePreviousMenu = true;
    nextHeartbeat = now + std::chrono::seconds(1);
}

void GameplayTelemetryMod::OnDisabled(ModContext& context) {
    if (!startupEnabled) return;
    hud.Clear(context);
    LogAttemptChanges(attemptTracker.Stop("observer_disabled"), GameState::currentMenu);
    GameplayTelemetryEvents::Drain(GameState::currentMenu, startupVerbose);
    GameplayTelemetryEvents::SetEnabled(false);
    bridge.Stop();
    LOG_INFO("[Telemetry] Observation stopped." << std::endl);

    previousMenu.clear();
    previousArrangementFields.clear();
    havePreviousMenu = false;

    previousObservedPreview.reset();
    cachedPreviewEvent.reset();
    candidateLastSeenMenu.clear();
    candidateLastSeenAt = {};
}

void GameplayTelemetryMod::OnShutdown(ModContext&) {
    if (!startupEnabled) return;
    LogAttemptChanges(attemptTracker.Stop("observer_shutdown"), GameState::currentMenu);
    GameplayTelemetryEvents::Drain(GameState::currentMenu, startupVerbose);
    GameplayTelemetryEvents::SetEnabled(false);
    bridge.Stop();
}

static Framework::ModRegistrar<GameplayTelemetryMod> gameplayTelemetryRegistrar;
