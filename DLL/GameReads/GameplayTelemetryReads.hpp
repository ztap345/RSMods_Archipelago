#pragma once

#include "../Framework/GameMemory.hpp"
#include "../NoteData.h"

#include <cmath>

// Remastered only. The observer installation checks the image before sampling.
// Keep the review-screen reads independent of the lifetime of the active player.
namespace GameplayTelemetryReads {
    using Framework::GameAddress;
    using Framework::GameMemory;

    inline constexpr GameAddress kSongRoot = 0x00F5F62C;
    inline constexpr GameAddress kRareRoot = 0x00F5F54C;
    inline constexpr unsigned int kNoteData[] = {0xB0, 0x18, 0x4, 0x84, 0x0};
    inline constexpr unsigned int kArrangement[] = {0x18, 0x18, 0x0C, 0x1C0, 0x0};
    inline constexpr unsigned int kBaseTimer[] = {0xB0, 0x538, 0x8};
    inline constexpr unsigned int kRareTimer[] = {0x20, 0x28, 0x0, 0x24, 0xC, 0x3B4};
    inline constexpr unsigned int kGreyTimer[] = {0x68, 0x10, 0x2C, 0x28, 0x3DC};

    inline std::optional<LearnASongNoteData> Notes(const GameMemory& memory, GameAddress image) {
        const auto address = memory.FollowChain(image + kSongRoot, kNoteData);
        return memory.Read<LearnASongNoteData>(address.value_or(0));
    }

    inline std::optional<float> Timer(const GameMemory& memory, GameAddress root,
        std::span<const unsigned int> offsets) {
        const auto address = memory.FollowChain(root, offsets);
        const auto seconds = memory.Read<float>(address.value_or(0));
        if (!seconds || !std::isfinite(*seconds))
            return std::nullopt;

        return seconds;
    }
}
