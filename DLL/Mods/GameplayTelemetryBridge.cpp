#ifdef TELEMETRY_BRIDGE_STANDALONE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <objbase.h>
#include <iostream>
#else
#include "../stdafx.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <objbase.h>
#endif
#include "GameplayTelemetryBridge.hpp"
#include "../Framework/AtomicSharedPtr.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Ole32.lib")

namespace {
    using Json = nlohmann::json;
    using Clock = std::chrono::steady_clock;
    using State = GameplayTelemetryBridge::StatusState;
    using Reason = GameplayTelemetryBridge::StatusReason;
    constexpr char hudCapability[] = "attempt_status_v1";
    constexpr size_t maxServerLine = 65536;
    constexpr size_t maxClientLine = 4096;
    constexpr auto connectionTimeout = std::chrono::seconds(5);

    void Report(const std::string& text) {
#ifdef TELEMETRY_BRIDGE_STANDALONE
        std::cerr << "[TelemetryTCP] " << text << std::endl;
#else
        LOG_INFO("[TelemetryTCP] " << text << std::endl);
#endif
    }

    struct Socket {
        SOCKET value = INVALID_SOCKET;
        ~Socket() { Close(); }
        void Close() {
            if (value != INVALID_SOCKET) closesocket(std::exchange(value, INVALID_SOCKET));
        }
    };

    bool Nonblocking(SOCKET socket) {
        u_long enabled = 1;
        return ioctlsocket(socket, FIONBIO, &enabled) == 0;
    }

    std::string SessionId() {
        GUID guid{};
        if (FAILED(CoCreateGuid(&guid))) throw std::runtime_error("telemetry session GUID failed");
        char text[40]{};
        std::snprintf(text, sizeof(text), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            guid.Data1, guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1], guid.Data4[2],
            guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
        return text;
    }

    bool PositiveId(const Json& message, const char* key) {
        const auto item = message.find(key);
        return item != message.end() && item->is_number_integer() && *item > 0 &&
            *item <= INT64_MAX;
    }

    bool HasHudCapability(const Json& message) {
        const auto capabilities = message.find("capabilities");
        if (capabilities == message.end() || !capabilities->is_array()) return false;

        for (const auto& capability : *capabilities) {
            if (capability == hudCapability) return true;
        }
        return false;
    }

    struct StatusCode {
        std::string_view reasonCode;
        std::string_view stateCode;
        State state;
        Reason reason;
    };

    constexpr StatusCode statusCodes[] = {
        {"identifying", "pending", State::Pending, Reason::Identifying},
        {"none", "valid", State::Valid, Reason::None},
        {"unobserved_start", "invalid", State::Invalid, Reason::UnobservedStart},
        {"song_locked", "invalid", State::Invalid, Reason::SongLocked},
        {"path_locked", "invalid", State::Invalid, Reason::PathLocked},
        {"riff_repeater", "invalid", State::Invalid, Reason::RiffRepeater},
        {"telemetry_fault", "invalid", State::Invalid, Reason::TelemetryFault},
        {"sampling_gap", "invalid", State::Invalid, Reason::SamplingGap},
        {"arrangement_changed", "invalid", State::Invalid, Reason::ArrangementChanged},
        {"catalog_unavailable", "invalid", State::Invalid, Reason::CatalogUnavailable},
        {"rerolled", "invalid", State::Invalid, Reason::Rerolled},
        {"room_changed", "invalid", State::Invalid, Reason::RoomChanged},
        {"journal_gap", "invalid", State::Invalid, Reason::JournalGap},
        {"deathlink", "invalid", State::Invalid, Reason::DeathLink},
        {"unassigned", "inactive", State::Inactive, Reason::Unassigned},
        {"no_objectives", "inactive", State::Inactive, Reason::NoObjectives},
        {"client_not_ready", "unavailable", State::Unavailable, Reason::ClientNotReady},
    };
}

struct GameplayTelemetryBridge::Impl {
    struct Frame {
        uint64_t id = 0;
        std::string line;
    };
    struct Observation {
        uint64_t snapshotId;
        uint64_t attemptId;
        Clock::time_point publishedAt;
    };
    struct SnapshotFrame {
        std::shared_ptr<const Frame> frame;
        std::optional<Observation> observation;
    };
    const std::string session = SessionId();
    // Producer is the framework thread only. Worker reads immutable copies.
    // Atomic shared_ptr operations may synchronize internally, but never hold
    // a game-thread lock across socket operations or wait on a client.
    Framework::AtomicSharedPtr<const SnapshotFrame> snapshot;
    Framework::AtomicSharedPtr<const HudPeer> hudPeer;
    const std::shared_ptr<const HudPeer> disconnectedPeer = std::make_shared<const HudPeer>(false, std::nullopt);
    std::array<std::atomic<std::shared_ptr<const Frame>>, resultCapacity> results{};
    std::atomic_uint64_t published{0};
    std::atomic_uint64_t acknowledged{0};
    uint64_t snapshotSequence = 0;
    uint64_t resultSequence = 0;
    std::jthread worker;

    Json Envelope(const char* type) const {
        return {{"type", type}, {"protocol", 1}, {"session_id", session}};
    }

    std::shared_ptr<const Frame> Encode(Json message, uint64_t id) const {
        auto frame = std::make_shared<Frame>();
        frame->id = id;
        frame->line = message.dump(-1, ' ', false, Json::error_handler_t::replace) + '\n';
        if (frame->line.size() > maxServerLine) throw std::length_error("telemetry frame exceeds 64 KiB");
        return frame;
    }

    void Snapshot(Json data) {
        auto message = Envelope("snapshot");
        message["snapshot_id"] = ++snapshotSequence;
        std::optional<Observation> observation;
        const auto attempt = data.find("attempt");
        if (attempt != data.end() && attempt->is_object() && (*attempt)["open"] == true && PositiveId(*attempt, "id")) {
            observation = Observation{snapshotSequence, (*attempt)["id"].get<uint64_t>(), Clock::now()};
        }
        message["data"] = std::move(data);
        snapshot.store(std::make_shared<const SnapshotFrame>(Encode(std::move(message), snapshotSequence), observation));
    }

    void Result(Json data) {
        const uint64_t id = resultSequence + 1;
        auto message = Envelope("result");
        message["event_id"] = id;
        message["data"] = std::move(data);
        auto frame = Encode(std::move(message), id);
        results[id % resultCapacity].store(std::move(frame));
        resultSequence = id;
        published.store(id);
    }

    uint64_t Oldest(uint64_t last) const {
        return last > resultCapacity ? last - resultCapacity + 1 : 1;
    }

    void ReceiveHudStatus(const Json& message, const std::deque<Observation>& sent, uint64_t& lastAccepted) {
        const auto sessionId = message.find("session_id");
        const auto state = message.find("state");
        const auto reason = message.find("reason");
        const auto apConnected = message.find("ap_connected");
        if (sessionId == message.end() || *sessionId != session ||
            !PositiveId(message, "attempt_id") || !PositiveId(message, "snapshot_id") ||
            state == message.end() || !state->is_string() || reason == message.end() || !reason->is_string() ||
            apConnected == message.end() || !apConnected->is_boolean()) return;

        const auto snapshotId = message["snapshot_id"].get<uint64_t>();
        const auto attemptId = message["attempt_id"].get<uint64_t>();
        if (snapshotId <= lastAccepted) return;

        const auto latest = snapshot.load();
        if (!latest || !latest->observation || latest->observation->attemptId != attemptId) return;

        const auto now = Clock::now();
        for (const auto& observation : sent) {
            if (observation.snapshotId != snapshotId || observation.attemptId != attemptId ||
                now - observation.publishedAt >= statusLifetime) continue;

            const auto& stateCode = state->get_ref<const std::string&>();
            const auto& reasonCode = reason->get_ref<const std::string&>();
            for (const auto& code : statusCodes) {
                if (code.stateCode != stateCode || code.reasonCode != reasonCode) continue;

                const AttemptStatus status{attemptId, observation.publishedAt, code.state, code.reason,
                                           apConnected->get<bool>()};
                hudPeer.store(std::make_shared<const HudPeer>(true, status));
                lastAccepted = snapshotId;
                return;
            }
            return;
        }
    }

    void Connection(std::stop_token stop, SOCKET socket) {
        bool negotiated = false;
        bool hudNegotiated = false;
        struct ResetHudPeer {
            Impl& bridge;
            const bool& supported;
            ~ResetHudPeer() {
                if (supported) bridge.hudPeer.store(bridge.disconnectedPeer);
            }
        } resetHudPeer{*this, hudNegotiated};

        bool greeting = false;
        bool initialSnapshot = true;
        uint64_t snapshotSent = 0;
        uint64_t lastHudResponse = 0;
        std::deque<Observation> sentObservations;
        std::optional<Observation> sendingObservation;
        uint64_t cursor = acknowledged.load() + 1;
        std::optional<uint64_t> awaitingAck;
        std::optional<uint64_t> sendingEvent;
        std::string input;
        std::string output;
        size_t offset = 0;
        const auto connectedAt = Clock::now();
        auto writeStarted = connectedAt;
        auto ackStarted = connectedAt;

        while (!stop.stop_requested()) {
            const auto now = Clock::now();
            if ((!negotiated && now - connectedAt > connectionTimeout) ||
                (!output.empty() && now - writeStarted > connectionTimeout) ||
                (awaitingAck && now - ackStarted > connectionTimeout)) {
                Report("client_disconnected reason=timeout");
                return;
            }
            if (negotiated && output.empty()) {
                Json control;
                sendingEvent.reset();
                sendingObservation.reset();
                if (greeting) {
                    control = Envelope("hello");
                    control["read_only"] = true;
                    control["result_capacity"] = resultCapacity;
                    control["last_event_id"] = published.load();
                    control["acknowledged_through"] = acknowledged.load();
                    control["oldest_event_id"] = Oldest(published.load());
                    if (hudNegotiated) control["capabilities"] = Json::array({hudCapability});
                    greeting = false;
                }
                else if (initialSnapshot) {
                    const auto latest = snapshot.load();
                    if (latest) {
                        output = latest->frame->line;
                        snapshotSent = latest->frame->id;
                        sendingObservation = latest->observation;
                    }
                    initialSnapshot = false;
                }
                else if (!awaitingAck && cursor <= published.load()) {
                    const uint64_t oldest = Oldest(published.load());
                    if (cursor < oldest) {
                        // Python invalidates the session on a gap. Retire every observation
                        // sent before it, including the initial snapshot on reconnect.
                        if (hudNegotiated) {
                            lastHudResponse = snapshotSent;
                            std::optional<AttemptStatus> invalid;
                            if (!sentObservations.empty()) {
                                invalid = AttemptStatus{sentObservations.back().attemptId, now,
                                    State::Invalid, Reason::JournalGap, false};
                            }
                            sentObservations.clear();
                            hudPeer.store(std::make_shared<const HudPeer>(true, invalid));
                        }
                        control = Envelope("gap");
                        control["from_event_id"] = cursor;
                        control["through_event_id"] = oldest - 1;
                        cursor = oldest;
                        Report("retention_gap through_event_id=" + std::to_string(oldest - 1));
                    }
                    else {
                        const auto frame = results[cursor % resultCapacity].load();
                        if (frame && frame->id == cursor) { output = frame->line; sendingEvent = cursor; }
                    }
                }
                else {
                    const auto latest = snapshot.load();
                    if (latest && latest->frame->id != snapshotSent) {
                        output = latest->frame->line;
                        snapshotSent = latest->frame->id;
                        sendingObservation = latest->observation;
                    }
                }
                if (!control.is_null()) output = control.dump() + '\n';
                if (!output.empty()) { offset = 0; writeStarted = now; }
            }

            fd_set reads;
            fd_set writes;
            FD_ZERO(&reads);
            FD_ZERO(&writes);
            FD_SET(socket, &reads);
            if (!output.empty()) FD_SET(socket, &writes);
            timeval timeout{0, 50000};
            if (select(0, &reads, &writes, nullptr, &timeout) == SOCKET_ERROR) return;
            if (FD_ISSET(socket, &writes)) {
                const int count = send(socket, output.data() + offset,
                    static_cast<int>(output.size() - offset), 0);
                if (count > 0) {
                    offset += static_cast<size_t>(count);
                    if (offset == output.size()) {
                        output.clear();
                        if (sendingEvent) { awaitingAck = sendingEvent; ackStarted = Clock::now(); }
                        if (hudNegotiated && sendingObservation) {
                            // Keep a bounded record of observations actually sent on this connection.
                            constexpr size_t observationLimit = 128;
                            while (!sentObservations.empty() && (sentObservations.size() >= observationLimit ||
                                now - sentObservations.front().publishedAt >= statusLifetime)) {
                                sentObservations.pop_front();
                            }
                            sentObservations.push_back(*sendingObservation);
                        }
                    }
                }
                else if (count == 0 || WSAGetLastError() != WSAEWOULDBLOCK) return;
            }
            if (FD_ISSET(socket, &reads)) {
                std::array<char, 2048> bytes{};
                const int count = recv(socket, bytes.data(), static_cast<int>(bytes.size()), 0);
                if (count == 0) return;
                if (count < 0) {
                    if (WSAGetLastError() != WSAEWOULDBLOCK) return;
                    continue;
                }
                input.append(bytes.data(), static_cast<size_t>(count));
                size_t newline = 0;
                while ((newline = input.find('\n')) != std::string::npos) {
                    if (newline > maxClientLine) return;
                    auto message = Json::parse(input.begin(), input.begin() + static_cast<ptrdiff_t>(newline), nullptr, false);
                    input.erase(0, newline + 1);
                    if (!message.is_object() || !message.contains("protocol") ||
                        !message["protocol"].is_number_integer() || message["protocol"] != 1 ||
                        !message.contains("type") || !message["type"].is_string()) {
                        Report("client_rejected reason=invalid_protocol");
                        return;
                    }
                    if (!negotiated && message["type"] == "hello") {
                        negotiated = true;
                        greeting = true;
                        hudNegotiated = HasHudCapability(message);
                        hudPeer.store(hudNegotiated ? std::make_shared<const HudPeer>(true, std::nullopt) : nullptr);
                        Report("client_connected session_id=" + session);
                    }
                    else if (negotiated && message["type"] == "ack" && awaitingAck &&
                        message.value("session_id", std::string()) == session && PositiveId(message, "event_id") &&
                        message["event_id"].get<uint64_t>() == *awaitingAck) {
                        acknowledged.store(*awaitingAck);
                        cursor = *awaitingAck + 1;
                        awaitingAck.reset();
                    }
                    else if (hudNegotiated && message["type"] == "attempt_status") {
                        ReceiveHudStatus(message, sentObservations, lastHudResponse);
                    }
                    else {
                        Report("client_rejected reason=unexpected_message_or_ack");
                        return;
                    }
                }
                if (input.size() > maxClientLine) return;
            }
        }
    }

    void Run(std::stop_token stop, uint16_t port) {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) { Report("startup_failed reason=winsock"); return; }
        struct WinsockCleanup { ~WinsockCleanup() { WSACleanup(); } } winsockCleanup;
        {
            Socket listener;
            listener.value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            BOOL exclusive = TRUE;
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = htons(port);
            if (listener.value == INVALID_SOCKET ||
                setsockopt(listener.value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                    reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == SOCKET_ERROR ||
                bind(listener.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
                listen(listener.value, 1) == SOCKET_ERROR || !Nonblocking(listener.value)) {
                Report("startup_failed reason=bind_or_listen port=" + std::to_string(port) +
                    " error=" + std::to_string(WSAGetLastError()));
            }
            else {
                Report("listening address=127.0.0.1 port=" + std::to_string(port) + " protocol=1 session_id=" + session);
                while (!stop.stop_requested()) {
                    fd_set reads;
                    FD_ZERO(&reads);
                    FD_SET(listener.value, &reads);
                    timeval timeout{0, 50000};
                    const int ready = select(0, &reads, nullptr, nullptr, &timeout);
                    if (ready == SOCKET_ERROR) break;
                    if (ready == 0) continue;
                    Socket client;
                    client.value = accept(listener.value, nullptr, nullptr);
                    if (client.value == INVALID_SOCKET) continue;
                    if (!Nonblocking(client.value)) continue;
                    try { Connection(stop, client.value); }
                    catch (const std::exception& error) { Report("client_disconnected reason=" + std::string(error.what())); }
                    Report("client_disconnected");
                }
            }
        }
        Report("stopped");
    }
};

GameplayTelemetryBridge::GameplayTelemetryBridge() = default;
GameplayTelemetryBridge::~GameplayTelemetryBridge() { Stop(); }

void GameplayTelemetryBridge::Start(uint16_t port) {
    Stop();
    impl = std::make_unique<Impl>();
    impl->Snapshot({{"status", "starting"}});
    auto* state = impl.get();
    impl->worker = std::jthread([state, port](std::stop_token stop) {
        try { state->Run(stop, port); }
        catch (const std::exception& error) { Report("worker_failed reason=" + std::string(error.what())); }
    });
}

void GameplayTelemetryBridge::Stop() {
    if (!impl) return;
    impl->worker.request_stop();
    if (impl->worker.joinable()) impl->worker.join();
    impl.reset();
}

void GameplayTelemetryBridge::PublishSnapshot(nlohmann::json data) {
    if (impl) impl->Snapshot(std::move(data));
}

void GameplayTelemetryBridge::PublishResult(nlohmann::json data) {
    if (impl) impl->Result(std::move(data));
}

std::shared_ptr<const GameplayTelemetryBridge::HudPeer> GameplayTelemetryBridge::ReadHudPeer() const {
    return impl ? impl->hudPeer.load() : nullptr;
}
