#include "platform/android/disc_import_abi.h"
#include "platform/android/disc_import_internal.h"

#include "doctest.h"
#include "zip.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <unistd.h>
#include <zipconf.h>

namespace fs = std::filesystem;

namespace
{

struct TempDir
{
    fs::path path;

    explicit TempDir(std::string_view tag)
    {
        std::error_code ec;
        path = fs::temp_directory_path(ec) /
               (std::string("bof3_android_disc_") + std::string(tag) + "_" +
                std::to_string(::getpid()));
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
        CHECK(!ec);
    }

    ~TempDir() noexcept
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

void WriteBytes(const fs::path& file, std::string_view data)
{
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    CHECK(out.is_open());
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    CHECK(out.good());
}

int OpenReadFd(const fs::path& file)
{
    const int fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    return fd;
}

void BuildZipFile(const fs::path& zip_path,
                  const std::vector<std::pair<std::string, std::string>>& entries)
{
    int err = 0;
    zip_t* archive = zip_open(zip_path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    CHECK(archive != nullptr);
    if (archive == nullptr)
    {
        return;
    }
    for (const auto& [name, content] : entries)
    {
        zip_source_t* src = zip_source_buffer(archive, content.data(), content.size(), 0);
        CHECK(src != nullptr);
        if (src == nullptr)
        {
            continue;
        }
        const zip_int64_t idx = zip_file_add(archive, name.c_str(), src, ZIP_FL_OVERWRITE);
        CHECK(idx >= 0);
    }
    CHECK(zip_close(archive) == 0);
}

constexpr std::string_view kAbcSha1 = "a9993e364706816aba3e25717850c26c9cd0d89d";
constexpr std::array<platform::RedumpTrackSpec, 3> kFixtureTracks = {{
    {"sample.cue", 3ULL, kAbcSha1},
    {"first.bin", 3ULL, kAbcSha1},
    {"second.bin", 3ULL, kAbcSha1},
}};

struct ProgressLog
{
    std::atomic<int32_t> callbacks{0};
    int32_t last_track = 0;
    int64_t last_bytes = -1;
    bool monotonic = true;
    int32_t cancel_at_track = 0;
    bool cancelled = false;
};

void RecordProgress(int32_t track_idx, int32_t /*track_count*/, const char* /*track_name*/,
                    int64_t bytes_done, int64_t /*total_bytes*/, void* user)
{
    auto* log = static_cast<ProgressLog*>(user);
    if (track_idx < log->last_track || bytes_done < log->last_bytes)
    {
        log->monotonic = false;
    }
    log->last_track = track_idx;
    log->last_bytes = bytes_done;
    log->callbacks.fetch_add(1);
    if (log->cancel_at_track > 0 && track_idx >= log->cancel_at_track)
    {
        log->cancelled = true;
    }
}

int32_t CheckCancel(void* user)
{
    auto* log = static_cast<ProgressLog*>(user);
    return log->cancelled ? 1 : 0;
}

} // namespace

TEST_CASE("android_disc: default Redump US table and size-damaged CUE guard")
{
    const auto defaults = platform::DefaultRedumpTracks();
    CHECK(defaults.size() == 3UZ);
    CHECK(bof3_android_disc_track_count() == 3);
    CHECK(defaults[0].name == "Breath of Fire III (USA).cue");
    CHECK(defaults[0].size == 218ULL);

    const TempDir root("redump_guard");
    AndroidDiscStatus status{};
    CHECK(bof3_android_disc_inspect(root.path.c_str(), &status) == ANDROID_DISC_OK);
    CHECK(status.installed == 0);
    CHECK(status.redump_exact == 0);
    CHECK(status.present_tracks == 0);
    CHECK(status.total_tracks == 3);
    CHECK(status.expected_bytes == static_cast<int64_t>(218ULL + 442938048ULL + 37396800ULL));

    // Even if the Redump CUE holds valid FILE lines, size-mismatched tracks must stay invalid.
    const fs::path disc_dir = root.path / "disc";
    WriteBytes(disc_dir / defaults[0].name,
               "FILE \"Breath of Fire III (USA) (Track 1).bin\" BINARY\n"
               "FILE \"Breath of Fire III (USA) (Track 2).bin\" BINARY\n");
    WriteBytes(disc_dir / defaults[1].name, "bad1");
    WriteBytes(disc_dir / defaults[2].name, "bad2");

    CHECK(bof3_android_disc_inspect(root.path.c_str(), &status) == ANDROID_DISC_OK);
    CHECK(status.installed == 0);
    CHECK(status.redump_exact == 0);
    CHECK(std::string_view(status.format_label) == "Redump US");
    CHECK(status.present_tracks == 3);

    std::array<char, ANDROID_DISC_MSG_MAX> err{};
    CHECK(bof3_android_disc_verify(root.path.c_str(), nullptr, nullptr, nullptr, &status,
                                   err.data(), err.size()) == ANDROID_DISC_ERR);
    CHECK(std::string(err.data()).find("Wrong size") != std::string::npos);
}

TEST_CASE("android_disc: Redump US valid import, progress, cancel, and corruption")
{
    const platform::ScopedRedumpTracksForTest scoped(kFixtureTracks);
    const TempDir root("redump_flow");
    const fs::path src = root.path / "src";
    const fs::path app = root.path / "app";
    fs::create_directories(app);

    WriteBytes(src / "sample.cue", "abc");
    WriteBytes(src / "first.bin", "abc");
    WriteBytes(src / "second.bin", "abc");
    WriteBytes(src / "bad_short.bin", "ab");
    WriteBytes(src / "bad_hash.bin", "xyz");

    // Invalid checksum leaves no partial staging or disc dir.
    {
        const std::array<AndroidDiscFdEntry, 3> bad_entries = {{
            {"sample.cue", "", 0, OpenReadFd(src / "sample.cue"), 1},
            {"first.bin", "", 0, OpenReadFd(src / "first.bin"), 1},
            {"second.bin", "", 0, OpenReadFd(src / "bad_hash.bin"), 1},
        }};
        std::array<char, ANDROID_DISC_MSG_MAX> err{};
        AndroidDiscStatus status{};
        CHECK(bof3_android_disc_import_fds(app.c_str(), bad_entries.data(), bad_entries.size(),
                                           nullptr, nullptr, nullptr, &status, err.data(),
                                           err.size()) == ANDROID_DISC_ERR);
        CHECK(status.installed == 0);
        CHECK(!fs::exists(app / "disc"));
        CHECK(!fs::exists(app / "disc-import"));
        CHECK(!fs::exists(app / "disc-backup"));
    }

    // Valid import reports monotonic progress through all 3 tracks.
    ProgressLog log;
    AndroidDiscStatus ready{};
    std::array<char, ANDROID_DISC_MSG_MAX> err{};
    {
        const std::array<AndroidDiscFdEntry, 3> good_entries = {{
            {"sample.cue", "", 0, OpenReadFd(src / "sample.cue"), 1},
            {"first.bin", "", 0, OpenReadFd(src / "first.bin"), 1},
            {"second.bin", "", 0, OpenReadFd(src / "second.bin"), 1},
        }};
        CHECK(bof3_android_disc_import_fds(app.c_str(), good_entries.data(), good_entries.size(),
                                             &RecordProgress, &CheckCancel, &log, &ready,
                                             err.data(), err.size()) == ANDROID_DISC_OK);
    }
    CHECK(log.callbacks.load() > 0);
    CHECK(log.monotonic);
    CHECK(log.last_track == 3);
    CHECK(log.last_bytes == 9);
    CHECK(ready.installed == 1);
    CHECK(ready.redump_exact == 1);
    CHECK(ready.present_tracks == 3);
    CHECK(ready.installed_bytes == 9);

    std::array<char, ANDROID_DISC_PATH_MAX> primary{};
    CHECK(bof3_android_disc_primary_path(app.c_str(), primary.data(), primary.size()) ==
            ANDROID_DISC_OK);
    CHECK(fs::path(primary.data()).filename() == "sample.cue");

    CHECK(bof3_android_disc_verify(app.c_str(), nullptr, nullptr, nullptr, &ready, err.data(),
                                     err.size()) == ANDROID_DISC_OK);

    // Cancelled replacement preserves existing valid disc and cleans up staging.
    ProgressLog cancel_log;
    cancel_log.cancel_at_track = 2;
    {
        const std::array<AndroidDiscFdEntry, 3> good_entries = {{
            {"sample.cue", "", 0, OpenReadFd(src / "sample.cue"), 1},
            {"first.bin", "", 0, OpenReadFd(src / "first.bin"), 1},
            {"second.bin", "", 0, OpenReadFd(src / "second.bin"), 1},
        }};
        CHECK(bof3_android_disc_import_fds(app.c_str(), good_entries.data(), good_entries.size(),
                                           &RecordProgress, &CheckCancel, &cancel_log, &ready,
                                           err.data(), err.size()) == ANDROID_DISC_CANCELLED);
    }
    CHECK(!fs::exists(app / "disc-import"));
    CHECK(!fs::exists(app / "disc-backup"));
    CHECK(bof3_android_disc_verify(app.c_str(), nullptr, nullptr, nullptr, &ready, err.data(),
                                   err.size()) == ANDROID_DISC_OK);
    CHECK(ready.redump_exact == 1);

    // Corrupting a track on disk is caught by verify.
    WriteBytes(app / "disc/second.bin", "xyz");
    CHECK(bof3_android_disc_verify(app.c_str(), nullptr, nullptr, nullptr, &ready, err.data(),
                                   err.size()) == ANDROID_DISC_ERR);
    CHECK(std::string(err.data()).find("Checksum") != std::string::npos);

    // Truncating a track fails inspect and verify.
    WriteBytes(app / "disc/second.bin", "ab");
    CHECK(bof3_android_disc_inspect(app.c_str(), &ready) == ANDROID_DISC_OK);
    CHECK(ready.installed == 0);
    CHECK(bof3_android_disc_verify(app.c_str(), nullptr, nullptr, nullptr, &ready, err.data(),
                                   err.size()) == ANDROID_DISC_ERR);
    CHECK(std::string(err.data()).find("second.bin") != std::string::npos);
}

TEST_CASE("android_disc: custom cue case mismatch, iso, bfs, saves/mods, and clear")
{
    const TempDir root("custom_formats");
    const fs::path src = root.path / "src";
    const fs::path app = root.path / "app";
    fs::create_directories(app);

    WriteBytes(app / "saves/slot1.mcr", "save1");
    WriteBytes(app / "saves/slot2.sav", "save2");
    WriteBytes(app / "saves/readme.txt", "ignore");
    WriteBytes(app / "mods/hd.pk4", "mod1");
    WriteBytes(app / "mods/notes.md", "ignore");

    // Custom .cue + .bin with mismatched casing preserves CUE casing on disk.
    WriteBytes(src / "my_bof3.cue",
               "\xEF\xBB\xBF"
               "file \"Custom Track.BIN\" BINARY\r\n  TRACK 01 MODE2/2352\r\n");
    WriteBytes(src / "custom track.bin", "0123456789abcdef");

    AndroidDiscStatus status{};
    std::array<char, ANDROID_DISC_MSG_MAX> err{};
    {
        const std::array<AndroidDiscFdEntry, 2> entries = {{
            {"my_bof3.cue", "sub", 1, OpenReadFd(src / "my_bof3.cue"), 1},
            {"custom track.bin", "sub", 1, OpenReadFd(src / "custom track.bin"), 1},
        }};
        CHECK(bof3_android_disc_import_fds(app.c_str(), entries.data(), entries.size(), nullptr,
                                             nullptr, nullptr, &status, err.data(),
                                             err.size()) == ANDROID_DISC_OK);
    }
    CHECK(status.installed == 1);
    CHECK(status.redump_exact == 0);
    CHECK(std::string_view(status.format_label) == "CUE + BIN");
    CHECK(std::string_view(status.primary_name) == "my_bof3.cue");
    CHECK(status.save_count == 2);
    CHECK(status.mod_count == 1);
    CHECK(fs::is_regular_file(app / "disc/Custom Track.BIN"));
    CHECK(bof3_android_disc_verify(app.c_str(), nullptr, nullptr, nullptr, &status, err.data(),
                                     err.size()) == ANDROID_DISC_OK);

    // Incomplete CUE fails without clobbering existing install.
    WriteBytes(src / "broken.cue", "FILE \"missing.bin\" BINARY\n");
    {
        const AndroidDiscFdEntry broken{"broken.cue", "", 0, OpenReadFd(src / "broken.cue"), 1};
        CHECK(bof3_android_disc_import_fds(app.c_str(), &broken, 1, nullptr, nullptr, nullptr,
                                           &status, err.data(),
                                           err.size()) == ANDROID_DISC_ERR);
    }
    std::array<char, ANDROID_DISC_PATH_MAX> primary{};
    CHECK(bof3_android_disc_primary_path(app.c_str(), primary.data(), primary.size()) ==
            ANDROID_DISC_OK);
    CHECK(fs::path(primary.data()).filename() == "my_bof3.cue");

    // Standalone .iso image.
    WriteBytes(src / "bof3.iso", "ISOIMAGE");
    {
        const AndroidDiscFdEntry iso{"bof3.iso", "", 0, OpenReadFd(src / "bof3.iso"), 1};
        CHECK(bof3_android_disc_import_fds(app.c_str(), &iso, 1, nullptr, nullptr, nullptr,
                                             &status, err.data(),
                                             err.size()) == ANDROID_DISC_OK);
    }
    CHECK(status.installed == 1);
    CHECK(std::string_view(status.format_label) == "ISO");
    CHECK(std::string_view(status.primary_name) == "bof3.iso");

    // Standalone .bfs image.
    WriteBytes(src / "bof3.bfs", "BFSIMAGE");
    {
        const AndroidDiscFdEntry bfs{"bof3.bfs", "", 0, OpenReadFd(src / "bof3.bfs"), 1};
        CHECK(bof3_android_disc_import_fds(app.c_str(), &bfs, 1, nullptr, nullptr, nullptr,
                                             &status, err.data(),
                                             err.size()) == ANDROID_DISC_OK);
    }
    CHECK(status.installed == 1);
    CHECK(std::string_view(status.format_label) == "BFS");
    CHECK(std::string_view(status.primary_name) == "bof3.bfs");

    CHECK(bof3_android_disc_clear(app.c_str(), err.data(), err.size()) == ANDROID_DISC_OK);
    CHECK(bof3_android_disc_inspect(app.c_str(), &status) == ANDROID_DISC_OK);
    CHECK(status.installed == 0);
    CHECK(status.save_count == 2);
    CHECK(status.mod_count == 1);
}

TEST_CASE("android_disc: libzip custom cue, redump zip, and zip-slip rejection")
{
    const platform::ScopedRedumpTracksForTest scoped(kFixtureTracks);
    const TempDir root("zip_flow");
    const fs::path src = root.path / "src";
    const fs::path app = root.path / "app";
    fs::create_directories(src);
    fs::create_directories(app);

    // Custom nested .cue + .bin inside a ZIP (plus __MACOSX junk ignored).
    const fs::path custom_zip = src / "custom.zip";
    BuildZipFile(custom_zip, {
                                 {"__MACOSX/._game.cue", "junk"},
                                 {"ROMS/BoF3/game.cue", "FILE \"disc.bin\" BINARY\n"},
                                 {"ROMS/BoF3/disc.bin", "BINARYDATA"},
                             });
    AndroidDiscStatus status{};
    std::array<char, ANDROID_DISC_MSG_MAX> err{};
    {
        const AndroidDiscFdEntry entry{"custom.zip", "", 0, OpenReadFd(custom_zip), 1};
        CHECK(bof3_android_disc_import_fds(app.c_str(), &entry, 1, nullptr, nullptr, nullptr,
                                             &status, err.data(),
                                             err.size()) == ANDROID_DISC_OK);
    }
    CHECK(status.installed == 1);
    CHECK(std::string_view(status.format_label) == "CUE + BIN");
    CHECK(std::string_view(status.primary_name) == "game.cue");
    CHECK(!fs::exists(app / "disc-zip-tmp"));

    // Valid Redump US tracks inside a ZIP must pass exact SHA-1 check.
    const fs::path redump_zip = src / "redump.zip";
    BuildZipFile(redump_zip, {
                                 {"sample.cue", "abc"},
                                 {"first.bin", "abc"},
                                 {"second.bin", "abc"},
                             });
    {
        const AndroidDiscFdEntry entry{"redump.zip", "", 0, OpenReadFd(redump_zip), 1};
        CHECK(bof3_android_disc_import_fds(app.c_str(), &entry, 1, nullptr, nullptr, nullptr,
                                             &status, err.data(),
                                             err.size()) == ANDROID_DISC_OK);
    }
    CHECK(status.installed == 1);
    CHECK(status.redump_exact == 1);
    CHECK(!fs::exists(app / "disc-zip-tmp"));

    // Zip-slip payloads must be rejected cleanly.
    const std::array<std::string, 4> evil_paths = {
        "../evil.bin",
        "sub/../../evil.bin",
        "/abs/evil.bin",
        "C:\\win\\evil.bin",
    };
    for (std::size_t i = 0; i < evil_paths.size(); ++i)
    {
        const fs::path bad_zip = src / ("evil_" + std::to_string(i) + ".zip");
        BuildZipFile(bad_zip, {{evil_paths[i], "pwn"}});
        const AndroidDiscFdEntry entry{"evil.zip", "", 0, OpenReadFd(bad_zip), 1};
        CHECK(bof3_android_disc_import_fds(app.c_str(), &entry, 1, nullptr, nullptr, nullptr,
                                           &status, err.data(),
                                           err.size()) == ANDROID_DISC_ERR);
        CHECK(std::string(err.data()).find("unsafe") != std::string::npos);
        CHECK(!fs::exists(app.parent_path() / "evil.bin"));
        CHECK(!fs::exists(app / "disc-zip-tmp"));
    }

    // Entry count cap (> 256) rejected cleanly.
    std::vector<std::pair<std::string, std::string>> many_entries;
    many_entries.reserve(257);
    for (int i = 0; i < 257; ++i)
    {
        many_entries.emplace_back("f" + std::to_string(i) + ".txt", "x");
    }
    const fs::path bomb_zip = src / "many.zip";
    BuildZipFile(bomb_zip, many_entries);
    {
        const AndroidDiscFdEntry entry{"many.zip", "", 0, OpenReadFd(bomb_zip), 1};
        CHECK(bof3_android_disc_import_fds(app.c_str(), &entry, 1, nullptr, nullptr, nullptr,
                                           &status, err.data(),
                                           err.size()) == ANDROID_DISC_ERR);
        CHECK(std::string(err.data()).find("too many entries") != std::string::npos);
    }
}

TEST_CASE("android_disc: Vulkan-first renderer sanitization, candidate check, and format size")
{
    CHECK(std::string_view(bof3_android_disc_default_renderer(1)) == "vulkan");
    CHECK(std::string_view(bof3_android_disc_default_renderer(0)) == "auto");

    CHECK(std::string_view(bof3_android_disc_sanitize_renderer(nullptr)) == "vulkan");
    CHECK(std::string_view(bof3_android_disc_sanitize_renderer("bogus")) == "vulkan");
    CHECK(std::string_view(bof3_android_disc_sanitize_renderer(" Vulkan ")) == "vulkan");
    CHECK(std::string_view(bof3_android_disc_sanitize_renderer("opengles")) == "vulkan");
    CHECK(std::string_view(bof3_android_disc_sanitize_renderer("gles")) == "vulkan");
    CHECK(std::string_view(bof3_android_disc_sanitize_renderer("OpenGL")) == "vulkan");
    CHECK(std::string_view(bof3_android_disc_sanitize_renderer(" AUTO ")) == "auto");
    CHECK(std::string_view(bof3_android_disc_sanitize_renderer("SOFTWARE")) == "software");

    CHECK(bof3_android_disc_is_candidate("game.cue") == 1);
    CHECK(bof3_android_disc_is_candidate("disc.ISO") == 1);
    CHECK(bof3_android_disc_is_candidate("pack.zip") == 1);
    CHECK(bof3_android_disc_is_candidate("image.bfs") == 1);
    CHECK(bof3_android_disc_is_candidate("Breath of Fire III (USA) (Track 1).bin") == 1);
    CHECK(bof3_android_disc_is_candidate("readme.txt") == 0);
    CHECK(bof3_android_disc_is_candidate(nullptr) == 0);

    std::array<char, 64> buf{};
    bof3_android_disc_format_size(512, buf.data(), buf.size());
    CHECK(std::string_view(buf.data()) == "512 B");
    bof3_android_disc_format_size(static_cast<int64_t>(4) * 1024 * 1024, buf.data(), buf.size());
    CHECK(std::string_view(buf.data()) == "4 MB");
    bof3_android_disc_format_size(-10, buf.data(), buf.size());
    CHECK(std::string_view(buf.data()) == "0 B");
}
