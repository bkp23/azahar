// Copyright Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Save and load the parts of a save state whose layout Run-Ahead changed, in both the current
// layout and, where loading converts the data, the previous one.

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <vector>
#include <boost/serialization/base_object.hpp>
#include <boost/serialization/tracking.hpp>
#include <boost/serialization/unique_ptr.hpp>
#include <boost/serialization/vector.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <fmt/format.h>
#include "audio_core/hle/source.h"
#include "common/archives.h"
#include "common/file_util.h"
#include "common/scm_rev.h"
#include "common/settings.h"
#include "common/zstd_compression.h"
#include "core/arm/arm_interface.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/file_sys/ivfc_archive.h"
#include "core/hle/kernel/event.h"
#include "core/hle/kernel/handle_table.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/shared_page.h"
#include "core/hle/service/boss/online_service.h"
#include "core/memory.h"
#include "core/run_ahead_checkpoint_context.h"
#include "core/savestate.h"

namespace {

template <typename T>
std::string SaveToString(const T& value) {
    std::ostringstream stream;
    {
        oarchive ar{stream};
        ar << value;
    }
    return stream.str();
}

template <typename T>
void LoadFromString(const std::string& data, T& value) {
    std::istringstream stream{data};
    iarchive ar{stream};
    ar >> value;
}

/// IVFCFileInMemory as it was serialized before the built-in asset change (class version 0)
struct OldIVFCFileInMemory : FileSys::FileBackend {
    std::vector<u8> romfs_file;
    u64 data_offset = 0;
    u64 data_size = 0;

    ResultVal<std::size_t> Read(u64, std::size_t, u8*) const override {
        return std::size_t{0};
    }
    ResultVal<std::size_t> Write(u64, std::size_t, bool, bool, const u8*) override {
        return std::size_t{0};
    }
    u64 GetSize() const override {
        return data_size;
    }
    bool SetSize(u64) const override {
        return false;
    }
    bool Close() override {
        return false;
    }
    void Flush() const override {}

    template <class Archive>
    void serialize(Archive& ar, const unsigned int) {
        ar& boost::serialization::base_object<FileSys::FileBackend>(*this);
        ar & romfs_file;
        ar & data_offset;
        ar & data_size;
    }
};

std::vector<u8> ReadAll(const FileSys::IVFCFileInMemory& file) {
    std::vector<u8> out(file.GetSize());
    const auto result = file.Read(0, out.size(), out.data());
    REQUIRE(result.Succeeded());
    REQUIRE(*result == out.size());
    return out;
}

} // Anonymous namespace

// Exported classes are tracked, so the stand-in has to be tracked too for its bytes to match.
BOOST_CLASS_TRACKING(OldIVFCFileInMemory, boost::serialization::track_always)

TEST_CASE("ThreadContext save state round trip", "[core][savestate]") {
    Core::ARM_Interface::ThreadContext saved{};
    for (std::size_t i = 0; i < saved.cpu_registers.size(); ++i) {
        saved.cpu_registers[i] = 0x1000u + static_cast<u32>(i) * 7;
    }
    for (std::size_t i = 0; i < saved.fpu_registers.size(); ++i) {
        saved.fpu_registers[i] = 0xF0000000u ^ static_cast<u32>(i * 13);
    }
    saved.cpsr = 0x600001DF;
    saved.fpscr = 0x03C00000;
    saved.fpexc = 0x40000000;

    Core::ARM_Interface::ThreadContext loaded{};
    LoadFromString(SaveToString(saved), loaded);
    REQUIRE(loaded.cpu_registers == saved.cpu_registers);
    REQUIRE(loaded.fpu_registers == saved.fpu_registers);
    REQUIRE(loaded.cpsr == saved.cpsr);
    REQUIRE(loaded.fpscr == saved.fpscr);
    REQUIRE(loaded.fpexc == saved.fpexc);
}

TEST_CASE("IVFCFileInMemory save state round trip", "[core][savestate]") {
    using FileSys::BuiltInRomFS;
    using FileSys::IVFCFileInMemory;

    SECTION("built-in asset") {
        const auto asset = FileSys::GetBuiltInRomFSSpan(BuiltInRomFS::SharedFont);
        REQUIRE(!asset.empty());
        IVFCFileInMemory saved{BuiltInRomFS::SharedFont, 0, asset.size(), nullptr};
        IVFCFileInMemory loaded{std::vector<u8>{}, 0, 0, nullptr};
        const auto data = SaveToString(saved);
        // Stored by name, not by content
        REQUIRE(data.size() < 1024);
        LoadFromString(data, loaded);
        const auto bytes = ReadAll(loaded);
        REQUIRE(std::equal(bytes.begin(), bytes.end(), asset.begin(), asset.end()));
    }

    SECTION("other content") {
        std::vector<u8> content(5000);
        for (std::size_t i = 0; i < content.size(); ++i) {
            content[i] = static_cast<u8>(i * 31);
        }
        IVFCFileInMemory saved{content, 100, 4000, nullptr};
        IVFCFileInMemory loaded{std::vector<u8>{}, 0, 0, nullptr};
        LoadFromString(SaveToString(saved), loaded);
        REQUIRE(ReadAll(loaded) == std::vector<u8>(content.begin() + 100, content.begin() + 4100));
    }
}

TEST_CASE("IVFCFileInMemory loads the previous save state layout", "[core][savestate]") {
    using FileSys::BuiltInRomFS;
    using FileSys::IVFCFileInMemory;

    SECTION("built-in asset bytes") {
        const auto asset = FileSys::GetBuiltInRomFSSpan(BuiltInRomFS::MiiData);
        OldIVFCFileInMemory old;
        old.romfs_file.assign(asset.begin(), asset.end());
        old.data_size = asset.size();
        IVFCFileInMemory loaded{std::vector<u8>{}, 0, 0, nullptr};
        LoadFromString(SaveToString(old), loaded);
        const auto bytes = ReadAll(loaded);
        REQUIRE(std::equal(bytes.begin(), bytes.end(), asset.begin(), asset.end()));
    }

    SECTION("other content") {
        OldIVFCFileInMemory old;
        old.romfs_file = {1, 2, 3, 4, 5, 6, 7, 8};
        old.data_offset = 2;
        old.data_size = 4;
        IVFCFileInMemory loaded{std::vector<u8>{}, 0, 0, nullptr};
        LoadFromString(SaveToString(old), loaded);
        REQUIRE(ReadAll(loaded) == std::vector<u8>{3, 4, 5, 6});
    }
}

TEST_CASE("BossTaskProperties save state round trip", "[core][savestate]") {
    using Service::BOSS::BossTaskProperties;
    using Service::BOSS::PropertyID;

    SECTION("modified") {
        BossTaskProperties saved;
        saved.modified = true;
        saved.properties[PropertyID::Interval] = u32{1234};
        saved.properties[PropertyID::TotalTasks] = u16{3};
        BossTaskProperties loaded;
        LoadFromString(SaveToString(saved), loaded);
        REQUIRE(loaded.modified);
        REQUIRE(loaded.task_result == saved.task_result);
        REQUIRE(loaded.properties == saved.properties);
    }

    SECTION("unmodified keeps the defaults") {
        BossTaskProperties saved;
        BossTaskProperties loaded;
        loaded.modified = true;
        loaded.properties[PropertyID::Interval] = u32{99};
        LoadFromString(SaveToString(saved), loaded);
        REQUIRE_FALSE(loaded.modified);
        REQUIRE(loaded.properties[PropertyID::Interval] ==
                BossTaskProperties{}.properties.at(PropertyID::Interval));
    }
}

TEST_CASE("HandleTable save state round trip", "[core][savestate][kernel]") {
    // Objects need a running system to load, so the table is left empty, with its slot and
    // generation state moved on by creating and closing handles.
    Core::Timing timing(1, 100);
    Core::System system;
    Memory::MemorySystem memory{system};
    Kernel::KernelSystem kernel(memory, timing, [] {}, Kernel::MemoryMode::NewProd, 1);

    Kernel::HandleTable saved{kernel};
    std::vector<Kernel::Handle> handles;
    for (int i = 0; i < 5; ++i) {
        Kernel::Handle handle{};
        REQUIRE(saved.Create(&handle, kernel.CreateEvent(Kernel::ResetType::OneShot)).IsSuccess());
        handles.push_back(handle);
    }
    for (const auto handle : handles) {
        REQUIRE(saved.Close(handle).IsSuccess());
    }

    Kernel::HandleTable loaded{kernel};
    LoadFromString(SaveToString(saved), loaded);

    // The next handle depends on the free slot and the generation counters
    const auto event = kernel.CreateEvent(Kernel::ResetType::OneShot);
    Kernel::Handle from_saved{};
    Kernel::Handle from_loaded{};
    REQUIRE(saved.Create(&from_saved, event).IsSuccess());
    REQUIRE(loaded.Create(&from_loaded, event).IsSuccess());
    REQUIRE(from_saved == from_loaded);
    for (const auto handle : handles) {
        REQUIRE(loaded.GetGeneric(handle) == nullptr);
    }
}

namespace {

/// A save state file of the given format in slot 1 of title 0, in a directory of its own
struct StateFile {
    std::filesystem::path dir;
    std::string old_dir = FileUtil::GetUserPath(FileUtil::UserPath::StatesDir);

    StateFile(u32 format_version, const std::vector<u8>& payload, u16 schema_version = 0) {
        dir = std::filesystem::temp_directory_path() / "azahar_savestate_test";
        std::filesystem::create_directories(dir);
        FileUtil::UpdateUserPath(FileUtil::UserPath::StatesDir, dir.string());

        std::vector<u8> data(256);
        std::memcpy(data.data(), "CST\x1B", 4);
        const std::string revision = Common::g_scm_rev;
        for (std::size_t i = 0; i < 20 && i * 2 + 1 < revision.size(); ++i) {
            data[12 + i] = static_cast<u8>(std::stoul(revision.substr(i * 2, 2), nullptr, 16));
        }
        std::memcpy(data.data() + 40, "old-build", 9);
        data[64] = '0';
        std::memcpy(data.data() + 88, &format_version, sizeof(format_version));
        if (schema_version != 0) {
            const u16 meta_version = 1;
            std::memcpy(data.data() + 92, &meta_version, sizeof(meta_version));
            std::memcpy(data.data() + 94, &schema_version, sizeof(schema_version));
        }
        data.insert(data.end(), payload.begin(), payload.end());
        FileUtil::IOFile file{(dir / "0000000000000000.01.cst").string(), "wb"};
        REQUIRE(file.WriteBytes(data.data(), data.size()) == data.size());
    }
    ~StateFile() {
        if (!old_dir.empty() && FileUtil::IsDirectory(old_dir)) {
            FileUtil::UpdateUserPath(FileUtil::UserPath::StatesDir, old_dir);
        }
        std::filesystem::remove_all(dir);
    }
};

using Status = Core::SaveStateInfo::ValidationStatus;
using SourceConfig = AudioCore::HLE::SourceConfiguration::Configuration;

} // namespace

TEST_CASE("Save states of another format are refused", "[core][savestate]") {
    {
        // As written before there was a format number
        const StateFile file{0, {}};
        const auto info = Core::GetSaveStateInfo(0, 0, 1);
        REQUIRE(info.slot == 1);
        CHECK(info.status == Status::BuildMismatch);
        CHECK(info.build_name == "old-build");
        Core::System system;
        const auto refused = "Savestate has a format that this version can not load";
        CHECK_THROWS_WITH(system.LoadState(1), refused);
        CHECK_THROWS_WITH(system.LoadState(1, true), refused);
    }
    {
        const StateFile file{Core::SaveStateFormatVersion + 1, {}};
        CHECK(Core::GetSaveStateInfo(0, 0, 1).status == Status::BuildMismatch);
    }
    {
        // As written by this branch before there was metadata
        const StateFile file{Core::SaveStateFormatVersion, {}};
        const auto info = Core::GetSaveStateInfo(0, 0, 1);
        CHECK(info.status != Status::BuildMismatch);
        CHECK(info.risk_flags == 0);
    }
    {
        // Metadata of Azahar RF, whose layout is another one
        const StateFile file{0x46525A41, {}, 1};
        CHECK(Core::GetSaveStateInfo(0, 0, 1).status == Status::BuildMismatch);
    }
    {
        const StateFile file{0x46525A41, {}, 1000 + Core::SaveStateFormatVersion};
        const auto info = Core::GetSaveStateInfo(0, 0, 1);
        CHECK(info.status != Status::BuildMismatch);
    }
}

TEST_CASE("Only obsolete save states of the one title are deleted", "[core][savestate]") {
    constexpr u32 current = 5;
    constexpr u32 metadata = 0x46525A41;
    const StateFile dir{0, {}};
    std::filesystem::remove(dir.dir / "0000000000000000.01.cst");
    const auto name = [&](u64 title, u32 slot, const std::string& movie = "") {
        return dir.dir / fmt::format("{:016X}{}.{:02d}.cst", title, movie, slot);
    };
    // A save state file with nothing in it but what tells its format
    const auto put = [&](const std::filesystem::path& to, u64 title, u32 format, u16 schema = 0) {
        std::vector<u8> data(256 + 100);
        std::memcpy(data.data(), "CST\x1B", 4);
        std::memcpy(data.data() + 4, &title, sizeof(title));
        std::memcpy(data.data() + 88, &format, sizeof(format));
        const u16 meta_version = schema != 0 ? 1 : 0;
        std::memcpy(data.data() + 92, &meta_version, sizeof(meta_version));
        std::memcpy(data.data() + 94, &schema, sizeof(schema));
        FileUtil::IOFile file{to.string(), "wb"};
        REQUIRE(file.WriteBytes(data.data(), data.size()) == data.size());
    };

    // Obsolete: older numbers of this branch, with and without metadata
    put(name(7, 0), 7, metadata, 1000 + current - 1);
    put(name(7, 1), 7, 1);
    put(name(7, 11), 7, metadata, 1001);
    // To be left alone: the current format, a newer one, one from before there was a number (or of
    // base Azahar), Azahar RF's, one of a file that says it is another title's, and a damaged one
    put(name(7, 2), 7, metadata, 1000 + current);
    put(name(7, 3), 7, metadata, 1000 + current + 1);
    put(name(7, 4), 7, 0);
    put(name(7, 5), 7, metadata, 1);
    put(name(7, 6), 8, metadata, 1001);
    REQUIRE(FileUtil::WriteStringToFile(false, name(7, 7).string(), "CST") == 3);
    put(name(7, 8), 7, current);
    // Another title's, and those of a movie
    put(name(8, 1), 8, metadata, 1001);
    put(name(7, 1, ".movie0000000000000009"), 7, metadata, 1001);

    const auto listed = Core::ListSaveStates(7, 0);
    const auto obsolete = [&](const auto& info) { return Core::IsObsolete(info, current); };
    REQUIRE(std::ranges::count_if(listed, obsolete) == 3);
    for (const auto& info : listed) {
        CHECK(info.file_size == 356);
    }

    REQUIRE(Core::DeleteObsoleteSaveStates(7, 0, current) == 3);
    for (const u32 slot : {0, 1, 11}) {
        CHECK_FALSE(std::filesystem::exists(name(7, slot)));
    }
    for (const u32 slot : {2, 3, 4, 5, 6, 7, 8}) {
        CAPTURE(slot);
        CHECK(std::filesystem::exists(name(7, slot)));
    }
    CHECK(std::filesystem::exists(name(8, 1)));
    CHECK(std::filesystem::exists(name(7, 1, ".movie0000000000000009")));
    CHECK(Core::DeleteObsoleteSaveStates(7, 0, current) == 0);

    // None of the present format or of an unknown one is ever taken for obsolete
    CHECK_FALSE(Core::IsObsolete(Core::SaveStateInfo{.own_format = Core::SaveStateFormatVersion}));
    CHECK_FALSE(Core::IsObsolete(Core::SaveStateInfo{}));
}

TEST_CASE("An audio source plays on the same after a save state load", "[core][savestate]") {
    const bool adpcm = GENERATE(true, false);
    CAPTURE(adpcm);
    Core::System system;
    Memory::MemorySystem memory{system};
    const PAddr base = Memory::FCRAM_PADDR;
    u8* const data = memory.GetPhysicalPointer(base);
    u32 random = 1;
    for (std::size_t i = 0; i < 0x8000; ++i) {
        random = random * 1103515245 + 12345;
        // Every 8th byte is the header of an ADPCM frame
        data[i] = adpcm && i % 8 == 0 ? 0x06 : static_cast<u8>(random >> 16);
    }

    s16_le coeffs[16]{};
    coeffs[0] = 0x0780;
    SourceConfig config;
    std::memset(static_cast<void*>(&config), 0, sizeof(config));
    config.enable = 1;
    config.enable_dirty.Assign(1);
    config.rate_multiplier = 0.7f;
    config.rate_multiplier_dirty.Assign(1);
    config.interpolation_mode = SourceConfig::InterpolationMode::Linear;
    config.interpolation_dirty.Assign(1);
    config.gain[0][0] = 1.0f;
    config.gain_0_dirty.Assign(1);
    config.adpcm_coefficients_dirty.Assign(1);
    config.format.Assign(adpcm ? SourceConfig::Format::ADPCM : SourceConfig::Format::PCM16);
    config.mono_or_stereo.Assign(SourceConfig::MonoOrStereo::Mono);
    config.simple_filter_enabled.Assign(1);
    config.biquad_filter_enabled.Assign(1);
    config.filters_enabled_dirty.Assign(1);
    config.simple_filter.b0 = 0x4000;
    config.simple_filter.a1 = 0x4000;
    config.simple_filter_dirty.Assign(1);
    config.biquad_filter.b0 = 0x2000;
    config.biquad_filter.b1 = 0x0800;
    config.biquad_filter.b2 = 0x0400;
    config.biquad_filter.a1 = 0x1000;
    config.biquad_filter.a2 = 0x0800;
    config.biquad_filter_dirty.Assign(1);
    config.physical_address = base;
    config.length = 14 * 40;
    config.buffer_id = 1;
    config.embedded_buffer_dirty.Assign(1);
    config.buffers[0].physical_address = base + 0x2000;
    config.buffers[0].length = 14 * 400;
    config.buffers[0].buffer_id = 2;
    config.buffers_dirty = 1;
    config.buffer_queue_dirty.Assign(1);

    AudioCore::HLE::Source source{0};
    source.SetMemory(memory);
    source.Tick(config, coeffs);
    source.Tick(config, coeffs);

    std::ostringstream stream;
    {
        oarchive ar{stream};
        ar & source;
    }
    AudioCore::HLE::Source loaded{0};
    loaded.SetMemory(memory);
    std::istringstream in{stream.str()};
    iarchive ar{in};
    ar & loaded;

    // On into the second buffer, which is decoded from where the first one ended
    bool heard = false;
    for (int frame = 0; frame < 20; ++frame) {
        source.Tick(config, coeffs);
        loaded.Tick(config, coeffs);
        AudioCore::QuadFrame32 expected{};
        AudioCore::QuadFrame32 actual{};
        source.MixInto(expected, 0);
        loaded.MixInto(actual, 0);
        CHECK(actual == expected);
        heard |= expected != AudioCore::QuadFrame32{};
    }
    CHECK(heard);
}
