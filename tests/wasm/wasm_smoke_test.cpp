#include "console/memcard.h"

#include "../suite.h"
#include "base/arena.h"
#include "base/os.h"
#include "base/scratch_arena.h"
#include "base/task_pool.h"
#include "runtime/saves/save_store.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace
{

int g_failures = 0;

void Expect(bool cond, const char* expr, int line)
{
    if (!cond)
    {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK_EXPR(expr) Expect((expr), #expr, __LINE__)

void TestCoreArenasAndLoop()
{
    alignas(std::max_align_t) std::array<std::byte, 4096U> storage{};
    core::Arena arena(storage.data(), storage.size());
    void* bytes = arena.AllocBytes(128U);
    CHECK_EXPR(bytes != nullptr);
    CHECK_EXPR(arena.Used() >= 128U);
    arena.Reset();
    CHECK_EXPR(arena.Used() == 0U);

    core::ScratchLease lease;
    lease.Acquire();
    CHECK_EXPR(lease.IsHeld());
    CHECK_EXPR(core::SharedScratchCapacity() > 0U);
    lease.Release();
    CHECK_EXPR(!lease.IsHeld());

    core::TaskPool pool(0U);
    std::atomic<int> counter{0};
    pool.ParallelFor(8U, 2U,
                     [&counter](std::size_t /*begin*/, std::size_t end)
                     {
                         (void)end;
                         counter.fetch_add(1, std::memory_order_relaxed);
                     });
    CHECK_EXPR(counter.load(std::memory_order_relaxed) > 0);

    int ticks = 0;
    core::RunMainLoopPlatform(
        [](void* ctx) -> bool
        {
            auto* count = static_cast<int*>(ctx);
            ++(*count);
            return *count < 3;
        },
        &ticks);
    CHECK_EXPR(ticks == 3);

    core::MountPersistentSavesPlatform("/tmp/bof3-wasm-saves");
    core::FlushPersistentSavesPlatform();
    CHECK_EXPR(!core::SharedLibraryExtension().empty());
}

void TestFileAndMapIO(const std::filesystem::path& temp_dir)
{
    const std::filesystem::path test_file = temp_dir / "sample.bin";
    const std::string payload = "bof3-wasm-mmap-roundtrip";
    {
        std::FILE* fp = core::OpenFilePlatform(test_file, "wb");
        CHECK_EXPR(fp != nullptr);
        if (fp != nullptr)
        {
            CHECK_EXPR(std::fwrite(payload.data(), 1U, payload.size(), fp) == payload.size());
            std::fclose(fp);
        }
    }

    core::MappedFileView view{};
    CHECK_EXPR(core::MapReadOnlyFilePlatform(test_file, view, true));
    CHECK_EXPR(view.data != nullptr);
    CHECK_EXPR(view.size == payload.size());
    if (view.data != nullptr && view.size == payload.size())
    {
        const std::string got(reinterpret_cast<const char*>(view.data), view.size);
        CHECK_EXPR(got == payload);
    }
    core::UnmapReadOnlyFilePlatform(view);
    CHECK_EXPR(view.data == nullptr);
}

void TestMemCardAndSaveStore(const std::filesystem::path& temp_dir)
{
    std::vector<std::uint8_t> card;
    psx::FormatBlankMemCard(card);
    CHECK_EXPR(card.size() == psx::kMemCardSize);
    CHECK_EXPR(psx::ValidateMemCardImage(card));
    CHECK_EXPR(psx::IsMemCardExtension(".mcr"));
    CHECK_EXPR(psx::IsMemCardExtension(".mcd"));
    CHECK_EXPR(psx::IsMemCardExtension(".srm"));

    const std::vector<std::uint8_t> block_payload(psx::kMemCardBlockSize, 0x5AU);
    CHECK_EXPR(psx::WriteMemCardSlotPayload(card, 1, "BASLUS-00422BOF301", block_payload));
    const auto read_back = psx::ReadMemCardSlotPayload(card, 1);
    CHECK_EXPR(read_back.has_value());
    if (read_back.has_value())
    {
        CHECK_EXPR(*read_back == block_payload);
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
    CHECK_EXPR(save_res.has_value());
    const auto loaded = store.LoadSlot("slot-wasm-1");
    CHECK_EXPR(loaded.has_value());
    if (loaded.has_value())
    {
        CHECK_EXPR(loaded->meta.preview.area == "McNeil Village");
        CHECK_EXPR(loaded->meta.preview.currency == 1234);
        CHECK_EXPR(loaded->retail_payload == block_payload);
        CHECK_EXPR(loaded->sections.size() == 1U);
    }
    const auto slots = store.ListSlots();
    CHECK_EXPR(slots.has_value() && slots->size() == 1U);
}

} // namespace

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    const std::filesystem::path temp_dir =
        std::filesystem::temp_directory_path() / "bof3-wasm-smoke-test";
    std::error_code ec;
    std::filesystem::remove_all(temp_dir, ec);
    std::filesystem::create_directories(temp_dir, ec);
    CHECK_EXPR(!ec);

    TestCoreArenasAndLoop();
    TestFileAndMapIO(temp_dir);
    TestMemCardAndSaveStore(temp_dir);

    std::filesystem::remove_all(temp_dir, ec);
    if (g_failures != 0)
    {
        std::fprintf(stderr, "wasm_smoke_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("wasm_smoke_test: ok\n");
    return 0;
}

const test_suite::Entry kEntry{"wasm_smoke_test", RunTest};

} // namespace
