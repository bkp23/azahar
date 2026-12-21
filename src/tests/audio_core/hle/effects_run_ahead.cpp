// Copyright Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "audio_core/hle/effects.h"
#include "core/run_ahead_archive.h"

namespace AudioCore::HLE {

namespace {

using Config = DspConfiguration;

Config::DelayEffect MakeDelay(bool enable, u16 frame_count) {
    Config::DelayEffect config{};
    config.enable_dirty.Assign(1);
    config.other_dirty.Assign(1);
    config.enable = enable ? 1 : 0;
    config.outputs = 4;
    config.frame_count = frame_count;
    config.g = 40;
    config.a = 90;
    config.b = 60;
    return config;
}

Config::ReverbEffect MakeReverb(bool enable) {
    Config::ReverbEffect config{};
    config.enable_dirty.Assign(1);
    config.other_dirty.Assign(1);
    config.enable = enable ? 1 : 0;
    config.outputs = 4;
    config.early_delay_frame_count = 2;
    config.pre_delay_frame_count = 3;
    config.comb_frame_count = {4, 5};
    config.all_pass_frame_count = 2;
    config.early_g = 50;
    config.fused_g = 70;
    config.all_pass_coef = 30;
    config.comb_coef = {80, 60};
    config.a = 64;
    config.b = 40;
    return config;
}

/// Deterministic input that differs every frame and channel
QuadFrame32 InputFrame(u32 n) {
    QuadFrame32 frame{};
    u32 x = 0x9E3779B9u * (n + 1);
    for (auto& sample : frame) {
        for (auto& channel : sample) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            channel = static_cast<s32>(x % 60001) - 30000;
        }
    }
    return frame;
}

template <typename Effect>
std::vector<QuadFrame32> Run(Effect& effect, u32 first, u32 count) {
    std::vector<QuadFrame32> out;
    for (u32 n = first; n < first + count; ++n) {
        QuadFrame32 frame = InputFrame(n);
        effect.ProcessFrame(frame);
        out.push_back(frame);
    }
    return out;
}

template <typename Effect>
std::vector<u8> Save(const Effect& effect) {
    std::vector<u8> buffer;
    Core::RunAheadWriter writer{buffer};
    effect.SaveRunAhead(writer);
    return buffer;
}

template <typename Effect>
bool Load(Effect& effect, const std::vector<u8>& buffer) {
    Core::RunAheadReader reader{buffer};
    return effect.LoadRunAhead(reader);
}

} // Anonymous namespace

TEST_CASE("DelayEffect Run-Ahead rollback replays identically", "[audio_core][hle][run_ahead]") {
    DelayEffect delay;
    auto config = MakeDelay(true, 3);
    delay.ParseConfig(config, 0);
    Run(delay, 0, 10);

    const auto saved = Save(delay);
    const auto first = Run(delay, 10, 12);
    REQUIRE(Load(delay, saved));
    const auto replay = Run(delay, 10, 12);
    REQUIRE(first == replay);
}

TEST_CASE("ReverbEffect Run-Ahead rollback replays identically", "[audio_core][hle][run_ahead]") {
    ReverbEffect reverb;
    auto config = MakeReverb(true);
    reverb.ParseConfig(config, 0);
    Run(reverb, 0, 10);

    const auto saved = Save(reverb);
    const auto first = Run(reverb, 10, 12);
    REQUIRE(Load(reverb, saved));
    const auto replay = Run(reverb, 10, 12);
    REQUIRE(first == replay);
}

TEST_CASE("Effect rollback restores a line reset while disabled", "[audio_core][hle][run_ahead]") {
    // Disabling keeps the line, but a configuration change while disabled resets it: rolling
    // back over such a change must bring the old line back.
    DelayEffect reference;
    DelayEffect delay;
    for (auto* effect : {&reference, &delay}) {
        auto config = MakeDelay(true, 3);
        effect->ParseConfig(config, 0);
        Run(*effect, 0, 10);
        Config::DelayEffect disable{};
        disable.enable_dirty.Assign(1);
        disable.enable = 0;
        effect->ParseConfig(disable, 0);
    }

    const auto saved = Save(delay);
    auto reset = MakeDelay(false, 5);
    delay.ParseConfig(reset, 0);
    REQUIRE(Load(delay, saved));

    for (auto* effect : {&reference, &delay}) {
        Config::DelayEffect enable{};
        enable.enable_dirty.Assign(1);
        enable.enable = 1;
        effect->ParseConfig(enable, 0);
    }
    REQUIRE(Run(reference, 10, 12) == Run(delay, 10, 12));
}

TEST_CASE("Effect Run-Ahead load rejects truncated data", "[audio_core][hle][run_ahead]") {
    ReverbEffect reverb;
    auto config = MakeReverb(true);
    reverb.ParseConfig(config, 0);
    auto saved = Save(reverb);
    saved.resize(saved.size() / 2);
    REQUIRE_FALSE(Load(reverb, saved));
}

} // namespace AudioCore::HLE
