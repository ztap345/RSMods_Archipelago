#include "GameplayTelemetryHud.hpp"
#include "../Framework/ModContext.hpp"

namespace {
    using State = GameplayTelemetryBridge::StatusState;
    using Reason = GameplayTelemetryBridge::StatusReason;
    using Screen = GameplayTelemetryAttempt::Screen;

    constexpr Framework::HudSlot kStatus{"ap-attempt",
        {Framework::HudAnchor::TopRight, 20, Framework::SongPanelSlot::Status}};
    constexpr Framework::HudSlot kDetail{"ap-attempt-reason",
        {Framework::HudAnchor::TopRight, 30, Framework::SongPanelSlot::Detail}};

    struct Style {
        const char* label;
        int color;
    };

    Style StatusStyle(State state) {
        switch (state) {
        case State::Pending: return {"AP Checking", static_cast<int>(0xFFFFE39A)};
        case State::Valid: return {"AP Eligible", static_cast<int>(0xFFACEDB7)};
        case State::Invalid: return {"AP Invalid", static_cast<int>(0xFFFFA9A9)};
        case State::Inactive: return {"AP Inactive", static_cast<int>(0xFFE0E0E0)};
        case State::Unavailable: return {"AP Unavailable", static_cast<int>(0xFFFFD09F)};
        }
        return {"AP Unavailable", static_cast<int>(0xFFFFFFFF)};
    }

    const char* DetailText(Reason reason) {
        switch (reason) {
        case Reason::ClientNotReady: return "Client not ready";
        case Reason::UnobservedStart: return "Restart song";
        case Reason::SongLocked: return "Song locked";
        case Reason::PathLocked: return "Path locked";
        case Reason::Unassigned: return "Unassigned song";
        case Reason::NoObjectives: return "No objectives left";
        case Reason::RiffRepeater: return "Riff Repeater opened";
        case Reason::TelemetryFault: return "Gameplay tracking lost";
        case Reason::SamplingGap: return "Tracking interrupted";
        case Reason::ArrangementChanged: return "Arrangement changed";
        case Reason::CatalogUnavailable: return "Check local catalog";
        case Reason::Rerolled: return "Song replaced";
        case Reason::RoomChanged: return "AP room changed";
        case Reason::JournalGap: return "Result history lost";
        case Reason::DeathLink: return "DeathLink received";
        case Reason::ClientDisconnected: return "Client disconnected";
        case Reason::None:
        case Reason::Identifying:
        case Reason::StatusExpired: return nullptr;
        }
        return nullptr;
    }

    Reason NativeReason(std::string_view reason) {
        if (reason == "riff_repeater_opened") return Reason::RiffRepeater;
        if (reason == "unobserved_start") return Reason::UnobservedStart;
        if (reason == "sampling_gap") return Reason::SamplingGap;

        return Reason::TelemetryFault;
    }
}

void GameplayTelemetryHud::Update(Framework::ModContext& context,
    const GameplayTelemetryAttempt::State& attempt, Screen screen,
    const GameplayTelemetryBridge::HudPeer* peer, std::chrono::steady_clock::time_point now) {
    if (!context.IsOn(setting)) {
        Clear(context);
        return;
    }

    // Keep the timer and accuracy in place across restarts and client disconnects.
    if (!panelEnabled) {
        context.Hud().SetSongPanel(true);
        panelEnabled = true;
    }

    const bool inAttempt = attempt.open &&
        (screen == Screen::Playing || screen == Screen::Pause || screen == Screen::RiffRepeater);
    if (!inAttempt || !peer) {
        ClearStatus(context);
        return;
    }

    if (attempt.id != attemptId) {
        attemptId = attempt.id;
        pendingSince = now;
    }

    if (!attempt.eligible) {
        Publish(context, {State::Invalid, NativeReason(attempt.invalidReason)});
        return;
    }

    if (!peer->connected) {
        pendingSince = now;
        Publish(context, {State::Unavailable, Reason::ClientDisconnected});
        return;
    }

    if (peer->status && peer->status->attemptId == attemptId) {
        const auto& status = *peer->status;
        if (now - status.observedAt >= GameplayTelemetryBridge::statusLifetime) {
            Publish(context, {State::Unavailable, Reason::StatusExpired});
        }
        else {
            Publish(context, {status.state, status.reason, status.state == State::Valid && !status.apConnected});
        }
        return;
    }

    if (now - pendingSince >= GameplayTelemetryBridge::statusLifetime) {
        Publish(context, {State::Unavailable, Reason::StatusExpired});
    }
    else {
        Publish(context, {State::Pending, Reason::Identifying});
    }
}

void GameplayTelemetryHud::Publish(Framework::ModContext& context, Display display) {
    if (displayed == display) return;

    const auto style = StatusStyle(display.state);
    kStatus.Set(context, style.label, style.color);
    const char* detail = display.offline ? "Server offline" : DetailText(display.reason);
    if (detail) {
        kDetail.Set(context, detail);
    }
    else {
        kDetail.Clear(context);
    }
    displayed = display;
}

void GameplayTelemetryHud::Clear(Framework::ModContext& context) {
    ClearStatus(context);
    if (!panelEnabled) return;

    context.Hud().SetSongPanel(false);
    panelEnabled = false;
}

void GameplayTelemetryHud::ClearStatus(Framework::ModContext& context) {
    attemptId = 0;
    if (!displayed) return;

    kStatus.Clear(context);
    kDetail.Clear(context);
    displayed.reset();
}
