/*
 * cz-reminders-task: the alerts of the reminders, shown even while Reminders isn't running.
 *
 * A task of cz-taskd (installed in its tasks directory): it reads what Reminders saves, sets a wall
 * clock alarm (TDAlarm) to the next reminder due, and shows each one as a desktop notification
 * (Gazette) with buttons to complete it or be told again later. What's done with them is done by
 * Reminders itself (cz-reminders --complete, --show), the only one that writes its files.
 *
 * Alerts missed while the computer was off or asleep are shown once it's back. What was last shown is
 * kept in its state directory, so restarting cz-taskd doesn't show them again.
 *
 * It also keeps the reminders of the Internet accounts up to date (Syncer).
 */

#include <algorithm>
#include <Model/Remote.h>
#include <Task/Syncer.h>
#include <CZ/Taskd/TDTask.h>
#include <CZ/Taskd/TDAlarm.h>
#include <CZ/Taskd/TDFileMonitor.h>
#include <CZ/Services/SVNotificationsClient.h>
#include <CZ/Core/Utils/CZProcess.h>
#include <CZ/Core/CZTimer.h>
#include <chrono>
#include <fstream>
#include <map>

using namespace CZ;
using namespace RM;

static constexpr Time SnoozeSeconds { 60 * 60 };
static constexpr size_t MaxAtOnce { 10 }; // Of the ones missed

class RemindersTask final : public CZObject
{
public:
    explicit RemindersTask(TDTask &task) noexcept : m_task(task)
    {
        m_alarm.setCallback([this](TDAlarm*){ fire(); });
        m_alarm.onClockChanged = [this](TDAlarm*){ fire(); }; // Set ahead: alerts passed meanwhile show now
        m_reload.setCallback([this](CZTimer*){ reload(); });

        m_notifications->onActionInvoked.subscribe(this, [this](UInt32 id, const std::string &action){ actionInvoked(id, action); });
        m_notifications->onClosed.subscribe(this, [this](UInt32 id, SVNotification::CloseReason){ m_shown.erase(id); m_tokens.erase(id); });
        m_notifications->onActivationToken.subscribe(this, [this](UInt32 id, const std::string &token){ m_tokens[id] = token; });

        readState();
        reload();
    }

    ~RemindersTask() noexcept
    {
        writeState();
    }

    std::weak_ptr<RemindersTask> m_self;

private:
    /* Reminders */

    void reload() noexcept
    {
        Store store;
        store.load();
        LoadRemote(store);
        m_store = std::move(store);

        // Done (or deleted) meanwhile: nothing to be reminded of
        std::vector<UInt32> done;

        for (const auto &[id, reminder] : m_shown)
            if (const Reminder *r { m_store.reminder(reminder) }; !r || r->completed || !r->due || *r->due > Now())
                done.push_back(id);

        for (const UInt32 id : done)
        {
            m_shown.erase(id);
            m_notifications->close(id);
        }

        std::erase_if(m_snoozes, [this](const auto &s){
            const Reminder *r { m_store.reminder(s.first) };
            return !r || r->completed || !s.second->running();
        });

        fire();
    }

    /// Shows the ones due since the last ones, then sets the alarm to the next one.
    void fire() noexcept
    {
        const Time now { Now() };

        // First run: nothing older than now is shown (only what's ahead)
        if (m_fired == 0)
            m_fired = now;

        std::vector<std::pair<Time, const Reminder*>> due;
        std::optional<Time> next;

        for (const Reminder &r : m_store.reminders)
            if (const auto at { AlertTime(r, m_store.settings.allDayMinutes) }; at && *at > m_fired)
            {
                if (*at <= now)
                    due.emplace_back(*at, &r);
                else if (!next || *at < *next)
                    next = at;
            }

        if (now > m_fired)
        {
            std::sort(due.begin(), due.end());

            for (size_t i = due.size() > MaxAtOnce ? due.size() - MaxAtOnce : 0; i < due.size(); i++)
                notify(*due[i].second);

            m_fired = now;
            writeState();
        }

        if (next == m_next && m_alarm.running())
            return;

        m_next = next;

        if (!next)
        {
            m_alarm.stop();
            m_task.log()(CZInfo, "No alerts ahead");
            return;
        }

        m_alarm.start(std::chrono::system_clock::time_point(std::chrono::seconds(*next)));
        m_task.log()(CZInfo, "Next alert: {} {}", FormatDate(DayOf(*next)), FormatTime(*next));
    }

    /* Notifications */

    void notify(const Reminder &r) noexcept
    {
        const List *list { m_store.list(r.list) };
        SVNotification n;
        n.appName = "Reminders";
        n.appIcon = "basket";
        n.desktopEntry = "org.cuarzo.Reminders";
        n.summary = r.title.empty() ? "New Reminder" : r.title;
        n.body = r.notes.empty() ? DueText(*r.due, r.allDay) : r.notes;

        if (list && r.notes.empty())
            n.body += " – " + list->name;

        n.actions = { { "default", "Show" } };

        if (!list || !list->readOnly)
            n.actions.emplace_back("complete", "Complete");

        n.actions.emplace_back("snooze", "In an Hour");
        n.timeoutMs = 0; // Stays until closed (an alert, not a banner)
        m_task.log()(CZInfo, "Alert: {}", n.summary);

        auto self { m_self }; // The task may be unloaded before the reply
        m_notifications->send(n, [self, id { r.id }](UInt32 notificationId){
            auto task { self.lock() };

            if (!task)
                return;

            if (notificationId == 0)
                task->m_task.log()(CZWarning, "No notifications daemon: an alert wasn't shown");
            else
                task->m_shown[notificationId] = id;
        });
    }

    // The activation token Gazette sent for a notification's action (the app's window comes forward)
    std::vector<std::string> tokenEnv(UInt32 notificationId) noexcept
    {
        std::vector<std::string> env;

        if (const auto it { m_tokens.find(notificationId) }; it != m_tokens.end())
        {
            env.emplace_back("XDG_ACTIVATION_TOKEN=" + it->second);
            m_tokens.erase(it);
        }

        return env;
    }

    void actionInvoked(UInt32 notificationId, const std::string &action) noexcept
    {
        const auto it { m_shown.find(notificationId) };

        if (it == m_shown.end())
            return;

        const std::string id { it->second };
        m_shown.erase(it);

        if (action == "default")
            CZProcess::SpawnDetached({ "cz-reminders", "--show", id }, tokenEnv(notificationId));
        else if (action == "complete")
            CZProcess::SpawnDetached({ "cz-reminders", "--complete", id });
        else if (action == "snooze")
        {
            // While it isn't done
            auto &snooze { m_snoozes[id] = std::make_unique<TDAlarm>() };
            snooze->setCallback([this, id](TDAlarm*){
                if (const Reminder *r { m_store.reminder(id) }; r && r->due && !r->completed)
                    notify(*r);
            });
            snooze->start(std::chrono::system_clock::now() + std::chrono::seconds(SnoozeSeconds));
        }
    }

    /* State */

    void readState() noexcept
    {
        std::ifstream in { m_task.stateDir() / "state" };
        std::string line;

        while (std::getline(in, line))
            if (line.starts_with("fired="))
                m_fired = strtoll(line.c_str() + 6, nullptr, 10);
    }

    void writeState() const noexcept
    {
        std::ofstream out { m_task.stateDir() / "state", std::ios::trunc };
        out << "fired=" << m_fired << '\n';
    }

    TDTask &m_task;
    Store m_store;
    Time m_fired { 0 };                                         // Alerts up to this time were shown
    std::optional<Time> m_next;                                 // What the alarm is set to
    TDAlarm m_alarm;
    CZTimer m_reload;                                           // Files change several times in a row
    std::shared_ptr<SVNotificationsClient> m_notifications { SVNotificationsClient::GetOrMake() };
    std::map<UInt32, std::string> m_shown;                      // Reminder::id, by the id of its notification
    std::map<UInt32, std::string> m_tokens;                     // Activation tokens for their next action (Gazette)
    std::map<std::string, std::unique_ptr<TDAlarm>> m_snoozes;  // By Reminder::id

    // Reminders saved
    TDFileMonitor m_monitor { Store::LocalPath(), [this](TDFileMonitor*){ m_reload.start(50); } };
    TDFileMonitor m_settings { Store::Dir() / "settings.conf", [this](TDFileMonitor*){ m_reload.start(50); } };

    // The Internet accounts' ones
    Syncer m_syncer { m_task, [this]{ m_reload.start(50); } };
};

static bool Load(TDTask &task)
{
    if (!SVNotificationsClient::GetOrMake())
    {
        task.log()(CZError, "No session bus: alerts can't be shown");
        return false;
    }

    auto reminders { std::make_shared<RemindersTask>(task) };
    reminders->m_self = reminders;
    task.setData(reminders);
    return true;
}

static void Unload(TDTask &)
{
    // RemindersTask saves its state when destroyed (right after this)
}

CZ_TASKD_TASK("org.cuarzo.Reminders", "Shows the alerts of the reminders and syncs the Internet accounts' ones", Load, Unload);
