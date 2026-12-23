#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define ANDROID_DISC_MAX_SCAN_DEPTH 3
#define ANDROID_DISC_PATH_MAX 1024
#define ANDROID_DISC_NAME_MAX 256
#define ANDROID_DISC_FORMAT_MAX 32
#define ANDROID_DISC_MSG_MAX 512

#define ANDROID_DISC_OK 0
#define ANDROID_DISC_ERR (-1)
#define ANDROID_DISC_CANCELLED (-2)

    typedef struct AndroidDiscStatus
    {
        int32_t installed;
        int32_t redump_exact;
        int32_t present_tracks;
        int32_t total_tracks;
        int64_t installed_bytes;
        int64_t expected_bytes;
        int32_t save_count;
        int32_t mod_count;
        char format_label[ANDROID_DISC_FORMAT_MAX];
        char primary_name[ANDROID_DISC_NAME_MAX];
        char summary[ANDROID_DISC_MSG_MAX];
    } AndroidDiscStatus;

    typedef struct AndroidDiscFdEntry
    {
        const char* name;
        const char* parent_id;
        int32_t depth;
        int fd;
        int32_t take_ownership;
    } AndroidDiscFdEntry;

    typedef void (*AndroidDiscProgressFn)(int32_t track_index, int32_t track_count,
                                          const char* track_name, int64_t bytes_done,
                                          int64_t total_bytes, void* user);

    typedef int32_t (*AndroidDiscCancelFn)(void* user);

    int32_t bof3_android_disc_inspect(const char* files_dir, AndroidDiscStatus* out_status);

    int32_t bof3_android_disc_verify(const char* files_dir, AndroidDiscProgressFn on_progress,
                                     AndroidDiscCancelFn is_cancelled, void* user,
                                     AndroidDiscStatus* out_status, char* err_buf, size_t err_cap);

    int32_t bof3_android_disc_primary_path(const char* files_dir, char* out_path, size_t out_cap);

    int32_t bof3_android_disc_import_fds(const char* files_dir, const AndroidDiscFdEntry* entries,
                                         size_t entry_count, AndroidDiscProgressFn on_progress,
                                         AndroidDiscCancelFn is_cancelled, void* user,
                                         AndroidDiscStatus* out_status, char* err_buf,
                                         size_t err_cap);

    int32_t bof3_android_disc_clear(const char* files_dir, char* err_buf, size_t err_cap);

    const char* bof3_android_disc_sanitize_renderer(const char* mode);

    const char* bof3_android_disc_default_renderer(int32_t has_vulkan);

    int32_t bof3_android_disc_is_candidate(const char* name);

    int32_t bof3_android_disc_track_count(void);

    void bof3_android_disc_format_size(int64_t bytes, char* out_buf, size_t out_cap);

#ifdef __cplusplus
}
#endif
