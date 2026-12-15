#ifndef RM_SYNCER_H
#define RM_SYNCER_H

#include <CZ/Core/CZBusWorker.h>
#include <CZ/Core/CZTimer.h>
#include <CZ/Services/SVAccounts.h>
#include <CZ/Taskd/TDFileMonitor.h>
#include <CZ/Taskd/TDTask.h>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>

/**
 * Keeps the reminders of the Internet accounts (CalDAV) up to date, both ways (see
 * Model/Remote.h): sends the changes made in Reminders, then reads what changed in the servers.
 *
 * It syncs every few minutes, when Reminders changes something or asks for it, and when the
 * accounts change. Only with accounts that have Reminders on, and only if the user lets Reminders
 * use them (Reminders asks: it never does).
 */
class Syncer final : public CZ::CZObject
{
public:
    /// @p onChanged: the accounts' files changed (synced, or Reminders changed something).
    Syncer(CZ::TDTask &task, std::function<void()> onChanged) noexcept;
    ~Syncer() noexcept;

    /// The app accounts are used as (SVAccounts::access()).
    static constexpr const char *AppId { "org.cuarzo.Reminders" };

    struct Result;

private:
    /// @p now: also accounts that failed for their password.
    void sync(bool now) noexcept;
    void syncAccount(const CZ::SVAccount &account, const std::string &password) noexcept;
    void done(const std::string &account, const Result &result) noexcept;
    void filesChanged() noexcept;
    bool used(const CZ::SVAccount &account) const noexcept;

    CZ::TDTask &m_task;
    std::function<void()> m_onChanged;
    std::shared_ptr<CZ::SVAccounts> m_accounts { CZ::SVAccounts::GetOrMake() };
    std::map<std::string, std::string> m_passwords;     // Of accounts already synced, by id
    std::map<std::string, bool> m_stopped;              // Accounts whose password failed, or couldn't be read
    std::map<std::string, bool> m_busy;                 // Syncing (true: once more after it)
    std::shared_ptr<int> m_alive { std::make_shared<int>(0) };
    std::atomic<bool> m_quit { false };
    CZ::CZTimer m_timer;
    std::unique_ptr<CZ::TDFileMonitor> m_monitor;
    std::unique_ptr<CZ::CZBusWorker> m_worker;
};

#endif // RM_SYNCER_H
