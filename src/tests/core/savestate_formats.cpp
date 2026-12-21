// Copyright Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Save and load the parts of a save state whose layout Run-Ahead changed, in both the current
// layout and, where loading converts the data, the previous one.

#include <cstring>
#include <filesystem>
#include <sstream>
#include <vector>
#include <boost/serialization/base_object.hpp>
#include <boost/serialization/tracking.hpp>
#include <boost/serialization/unique_ptr.hpp>
#include <boost/serialization/vector.hpp>
#include <catch2/catch_test_macros.hpp>
#include "common/archives.h"
#include "common/file_util.h"
#include "common/settings.h"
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

TEST_CASE("SharedPage keeps the console clock across a save state load", "[core][savestate]") {
    const auto old_clock = Settings::values.init_clock.GetValue();
    const auto old_time = Settings::values.init_time.GetValue();
    Settings::values.init_clock = Settings::InitClock::FixedTime;
    Settings::values.init_time = 1'600'000'000;

    Core::Timing timing(1, 100);
    Core::Timing load_timing(1, 100, timing.GetTicks());
    SharedPage::Handler booted{timing, 0};
    // Memory that is not zero, as the save state loader may be given
    alignas(SharedPage::Handler) static u8 storage[sizeof(SharedPage::Handler)];
    std::memset(storage, 0xA5, sizeof(storage));
    auto* const loaded =
        ::new (storage) SharedPage::Handler(load_timing, SharedPage::Handler::DeserializeTag{}, 0);
    const u64 booted_time = booted.GetSystemTimeSince2000();
    const u64 loaded_time = loaded->GetSystemTimeSince2000();
    loaded->~Handler();

    Settings::values.init_clock = old_clock;
    Settings::values.init_time = old_time;

    REQUIRE(booted_time != 0);
    REQUIRE(loaded_time == booted_time);
}

TEST_CASE("SharedPage is restored in place by a Run-Ahead rollback", "[core][run_ahead]") {
    Core::Timing timing(1, 100);
    SharedPage::Handler page{timing, 1'600'000'000};
    page.Set3DSlider(0.25f);
    const std::string checkpoint = SaveToString(page);
    const u64 time = page.GetSystemTimeSince2000();

    page.Set3DSlider(0.75f);
    LoadFromString(checkpoint, page);
    REQUIRE(page.GetSharedPage().sliderstate_3d == 0.25f);
    REQUIRE(page.GetSystemTimeSince2000() == time);
}

TEST_CASE("Run-Ahead rollback keeps the pages the game has mapped", "[core][run_ahead][kernel]") {
    Core::Timing timing(1, 100);
    Core::System system;
    Memory::MemorySystem memory{system};
    Kernel::KernelSystem kernel(memory, timing, [] {}, Kernel::MemoryMode::NewProd, 1);

    // Page tables survive a rollback and hold pointers to these
    auto* const shared_page = &kernel.GetSharedPageHandler();
    auto* const config_mem = &kernel.GetConfigMemHandler();
    kernel.PrepareForRunAheadRestore();
    REQUIRE(&kernel.GetSharedPageHandler() == shared_page);
    REQUIRE(&kernel.GetConfigMemHandler() == config_mem);
}

TEST_CASE("Run-Ahead does not hand back a closed file", "[core][run_ahead]") {
    const std::string path =
        (std::filesystem::temp_directory_path() / "azahar_run_ahead_closed_file.tmp").string();
    Core::RunAheadCheckpointContext context;

    context.StashDiskFile(1, std::make_unique<FileUtil::IOFile>(path, "wb"));
    REQUIRE(context.TakeDiskFile(1) != nullptr);

    auto closed = std::make_unique<FileUtil::IOFile>(path, "r+b");
    REQUIRE(closed->Close());
    context.StashDiskFile(1, std::move(closed));
    REQUIRE(context.TakeDiskFile(1) == nullptr);

    FileUtil::Delete(path);
}
