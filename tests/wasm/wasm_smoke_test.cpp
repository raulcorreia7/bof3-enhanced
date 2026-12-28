#include "compat/psx/memcard/memcard.h"
#include "engine/core/jobs/task_pool.h"
#include "engine/core/memory/arena.h"
#include "engine/core/memory/scratch_arena.h"
#include "engine/platform/os/os.h"
#include "engine/runtime/saves/save_store.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <doctest.h>
#include <filesystem>
#include <string>
#include <vector>

namespace
{

void TestCoreArenasAndLoop()
{
    alignas(std::max_align_t) std::array<std::byte, 4096U> storage{};
    core::memory::Arena arena(storage.data(), storage.size());
    void* bytes = arena.AllocBytes(128U);
    CHECK(bytes != nullptr);
    CHECK(arena.Used() >= 128U);
    arena.Reset();
    CHECK(arena.Used() == 0U);

    core::memory::ScratchLease lease;
    lease.Acquire();
    CHECK(lease.IsHeld());
    CHECK(core::memory::SharedScratchCapacity() > 0U);
    lease.Release();
    CHECK(!lease.IsHeld());

    core::jobs::TaskPool pool(0U);
    std::atomic<int> counter{0};
    pool.ParallelFor(8U, 2U,
                     [&counter](std::size_t /*begin*/, std::size_t end)
                     {
                         (void)end;
                         counter.fetch_add(1, std::memory_order_relaxed);
                     });
    CHECK(counter.load(std::memory_order_relaxed) > 0);

    int ticks = 0;
    core::os::RunMainLoopPlatform(
        [](void* ctx) -> bool
        {
            auto* count = static_cast<int*>(ctx);
            ++(*count);
            return *count < 3;
        },
        &ticks);
    CHECK(ticks == 3);

    core::os::MountPersistentSavesPlatform("/tmp/bof3-wasm-saves");
    core::os::FlushPersistentSavesPlatform();
    CHECK(!core::os::SharedLibraryExtension().empty());
}

void TestFileAndMapIO(const std::filesystem::path& temp_dir)
{
    const std::filesystem::path test_file = temp_dir / "sample.bin";
    const std::string payload = "bof3-wasm-mmap-roundtrip";
    {
        std::FILE* fp = core::os::OpenFilePlatform(test_file, "wb");
        CHECK(fp != nullptr);
        if (fp != nullptr)
        {
            CHECK(std::fwrite(payload.data(), 1U, payload.size(), fp) == payload.size());
            std::fclose(fp);
        }
    }

    platform::memory::MappedFileView view{};
    CHECK(platform::memory::MapReadOnlyFile(test_file, view, true));
    CHECK(view.data != nullptr);
    CHECK(view.size == payload.size());
    if (view.data != nullptr && view.size == payload.size())
    {
        const std::string got(reinterpret_cast<const char*>(view.data), view.size);
        CHECK(got == payload);
    }
    platform::memory::UnmapReadOnlyFile(view);
    CHECK(view.data == nullptr);
}

void TestMemCardAndSaveStore(const std::filesystem::path& temp_dir)
{
    std::vector<std::uint8_t> card;
    psx::FormatBlankMemCard(card);
    CHECK(card.size() == psx::kMemCardSize);
    CHECK(psx::ValidateMemCardImage(card));
    CHECK(psx::IsMemCardExtension(".mcr"));
    CHECK(psx::IsMemCardExtension(".mcd"));
    CHECK(psx::IsMemCardExtension(".srm"));

    const std::vector<std::uint8_t> block_payload(psx::kMemCardBlockSize, 0x5AU);
    CHECK(psx::WriteMemCardSlotPayload(card, 1, "BASLUS-00422BOF301", block_payload));
    const auto read_back = psx::ReadMemCardSlotPayload(card, 1);
    CHECK(read_back.has_value());
    if (read_back.has_value())
    {
        CHECK(*read_back == block_payload);
    }

    runtime::ModernSaveStore store(temp_dir / "modern-card");
    runtime::SaveRecord rec{};
    rec.meta.slot_id = "slot-wasm-1";
    rec.meta.title = "WASM Smoke Slot";
    rec.meta.ps1_filename = "BASLUS-00422BOF301";
    rec.retail_payload = block_payload;
    rec.meta.preview.area = "McNeil Village";
    rec.meta.preview.currency = 1234;
    rec.meta.preview.party.push_back(
        runtime::SavePartyMemberPreview{.name = "Ryu", .level = 12, .hp = 95, .max_hp = 95});
    rec.sections.push_back(
        runtime::SaveSection{.id = "mod.demo", .schema_version = 1U, .payload = {1U, 2U, 3U, 4U}});

    const auto save_res = store.SaveSlot(rec);
    CHECK(save_res.has_value());
    const auto loaded = store.LoadSlot("slot-wasm-1");
    CHECK(loaded.has_value());
    if (loaded.has_value())
    {
        CHECK(loaded->meta.preview.area == "McNeil Village");
        CHECK(loaded->meta.preview.currency == 1234);
        CHECK(loaded->retail_payload == block_payload);
        CHECK(loaded->sections.size() == 1U);
    }
    const auto slots = store.ListSlots();
    CHECK((slots.has_value() && slots->size() == 1U));
}

} // namespace

TEST_CASE("wasm_smoke_test: arenas, file io, memcard, and save store")
{
    const std::filesystem::path temp_dir =
        std::filesystem::temp_directory_path() / "bof3-wasm-smoke-test";
    std::error_code ec;
    std::filesystem::remove_all(temp_dir, ec);
    std::filesystem::create_directories(temp_dir, ec);
    CHECK(!ec);

    TestCoreArenasAndLoop();
    TestFileAndMapIO(temp_dir);
    TestMemCardAndSaveStore(temp_dir);

    std::filesystem::remove_all(temp_dir, ec);
}
