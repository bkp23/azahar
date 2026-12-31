// Copyright 2020-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#pragma once

#include <string>
#include <vector>
#include "common/common_types.h"

namespace Core {

struct SaveStateInfo {
    u32 slot;
    u64 time;
    enum class ValidationStatus {
        OK,
        RevisionMismatch,
        BuildMismatch,
    } status;
    std::string build_name;
    std::string build_version;
    /// Bitmask of SaveStateCompatibilityPolicy::RiskFlags (0 = no known risk).
    u32 risk_flags = 0;
    /// Concise human-readable explanation of any active risk_flags (empty when risk_flags == 0).
    std::string warning_summary{};
    /// The SaveStateFormatVersion it was made with, 0 if that was another build's format or one
    /// from before there was a number
    u32 own_format = 0;
    /// Of the file, in bytes
    u64 file_size = 0;
};

/// The layout of what a save state holds. The build version cannot tell layouts apart: it is "0"
/// for every build that is not made from a tag. Raise this with any change to what is serialized,
/// or to its order, including changes merged from other branches. States with another number are
/// refused (as BuildMismatch) before the running game is touched. States from before there was a
/// number have 0.
constexpr u32 SaveStateFormatVersion = 1;

constexpr u32 SaveStateSlotCount = 11; // Maximum count of savestate slots

std::vector<SaveStateInfo> ListSaveStates(u64 program_id, u64 movie_id);

SaveStateInfo GetSaveStateInfo(u64 program_id, u64 movie_id, u32 slot);

/// Whether this branch made the save state, in a format older than the current one: neither this
/// version nor a later one loads it. Not so for those of a newer format or of other builds.
constexpr bool IsObsolete(const SaveStateInfo& info, u32 current = SaveStateFormatVersion) {
    return info.own_format != 0 && info.own_format < current;
}

/// Deletes the obsolete save states of one title, each looked at anew right before.
/// @return how many were deleted
u32 DeleteObsoleteSaveStates(u64 program_id, u64 movie_id, u32 current = SaveStateFormatVersion);

} // namespace Core
