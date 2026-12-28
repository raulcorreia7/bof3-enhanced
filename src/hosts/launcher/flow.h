#pragma once

#include "engine/updater/content.h"
#include "engine/updater/update.h"
#include "hosts/launcher/config.h"
#include "hosts/launcher/state.h"

#include <cstddef>
#include <memory>
#include <string>
#include <thread>

namespace runtime
{

struct SessionSnapshot
{
    Phase phase = Phase::Checking;
    std::string error;
    std::string technical_detail;
    runtime::UpdateCheck check;
    bool self_update_available = false;
    bool content_update_available = false;
    std::size_t content_update_count = 0U;
    std::string content_summary;
    float progress = 0.0F;
    bool indeterminate = false;
    bool helper_started = false;
    bool forced = false;
    bool staged_for_next_launch = false;
    std::string pending_version;
};

class UpdateSession final
{
public:
    explicit UpdateSession(Invocation invocation);
    ~UpdateSession();

    UpdateSession(const UpdateSession&) = delete;
    UpdateSession& operator=(const UpdateSession&) = delete;

    void StartCheck();
    void StartUpdate();
    void ApplyOnNextLaunch();
    void SkipVersion();
    void Retry();
    void Later();

    [[nodiscard]] SessionSnapshot Snapshot() const;
    [[nodiscard]] bool Busy() const;

    [[nodiscard]] const Invocation& Context() const noexcept { return m_invocation; }

private:
    struct Shared;
    void StartUpdateWithMode(bool defer_apply);
    void SpawnCheck();
    void SpawnUpdate(runtime::UpdateCheck check, bool self_update,
                     runtime::ContentPlan content_plan,
                     runtime::ResolvedContentSource content_source, bool defer_apply = false,
                     bool force_update = false);

    Invocation m_invocation;
    std::shared_ptr<Shared> m_shared;
    std::jthread m_check_thread;
    std::jthread m_update_thread;
};

} // namespace launcher
