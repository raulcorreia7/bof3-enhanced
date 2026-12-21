#pragma once

#include "launcher/config.h"
#include "launcher/state.h"
#include "updater/update.h"

#include <filesystem>
#include <memory>
#include <string>

namespace launcher
{

struct SessionSnapshot
{
    Phase phase = Phase::Checking;
    std::string error;
    std::string technical_detail;
    engine::UpdateCheck check;
    float progress = 0.0F;
    bool indeterminate = false;
    bool helper_started = false;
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
    void Retry();
    void Later();

    [[nodiscard]] SessionSnapshot Snapshot() const;
    [[nodiscard]] bool Busy() const;

    [[nodiscard]] const Invocation& Context() const noexcept { return m_invocation; }

private:
    struct Shared;
    void SpawnCheck();
    void SpawnUpdate(engine::UpdateCheck check);

    Invocation m_invocation;
    std::shared_ptr<Shared> m_shared;
};

} // namespace launcher
