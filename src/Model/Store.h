#ifndef RM_STORE_H
#define RM_STORE_H

#include <Model/Reminder.h>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

/**
 * All the reminders and their lists, shared by the app (cz-reminders, which edits them) and its
 * task (cz-reminders-task, loaded by cz-taskd, which shows their alerts and syncs the Internet
 * accounts' ones).
 *
 * In `$XDG_DATA_HOME/cz-reminders/`:
 *
 * - `reminders.conf`: the lists on this computer, with their reminders as iCalendar text.
 * - `settings.conf`: how lists are shown.
 * - `accounts/`: the Internet accounts' ones (see Model/Remote.h).
 */
namespace RM
{

/// The text of a reminder. Shared by the copies of the store.
using Text = std::shared_ptr<const std::string>;

/// A reminder as it's kept.
struct Resource
{
    std::string account;                    ///< SVAccount::id, empty: on this computer
    std::string list;                       ///< List::id
    std::string etag;                       ///< Its version in the server, empty: not there yet
    Text ics;

    bool sameText(const Resource &o) const noexcept { return list == o.list && (ics == o.ics || (ics && o.ics && *ics == *o.ics)); }
};

struct List
{
    std::string id;                         ///< Its URL in the server (ends in /), or "local-list:" and a UID
    std::string account;                    ///< SVAccount::id, empty: on this computer
    std::string name;
    uint32_t color { 0xFF0088FF };          ///< ARGB
    bool readOnly { false };

    bool operator==(const List &) const noexcept = default;
};

enum class Sort { Manual, DueDate, Created, Priority, Title };
const char *SortName(Sort sort) noexcept;

struct Settings
{
    std::map<std::string, std::string> icons;   ///< Of the lists, if chosen (only on this computer)
    std::vector<std::string> pinned;            ///< Lists shown beside Today, Scheduled...
    std::set<std::string> showCompleted;        ///< By what's shown (a list, a smart one)
    std::map<std::string, Sort> sort;           ///< The same
    std::optional<std::string> defaultList;     ///< Where new ones go if nothing else says it
    int allDayMinutes { 9 * 60 };               ///< When the alerts of the ones without a time are shown

    bool operator==(const Settings &) const noexcept = default;
};

struct Store
{
    std::map<std::string, Resource> resources;  ///< By Reminder::id
    std::vector<Reminder> reminders;
    std::vector<List> lists;
    std::map<std::string, std::string> homes;   ///< Where each account's lists are, by SVAccount::id
    Settings settings;

    /* Files */

    static std::filesystem::path Dir() noexcept;    ///< CZ_REMINDERS_DIR, or $XDG_DATA_HOME/cz-reminders
    static std::filesystem::path LocalPath() noexcept { return Dir() / "reminders.conf"; }
    void load() noexcept;                           ///< Without the Internet accounts' ones: see LoadRemote()
    bool saveLocal() const noexcept;
    bool saveSettings() const noexcept;

    /* Contents */

    const Reminder *reminder(const std::string &id) const noexcept;
    Reminder *reminder(const std::string &id) noexcept;
    const List *list(const std::string &id) const noexcept;
    List *list(const std::string &id) noexcept;

    bool editable(const std::string &id) const noexcept;                ///< The reminder can be changed
    std::vector<const Reminder*> subtasks(const Reminder &of) const noexcept;
    const Reminder *parentOf(const Reminder &r) const noexcept;
    std::string defaultList() const noexcept;                           ///< List::id, empty: there's none that can be written

    Reminder &add(const std::string &list, Reminder r) noexcept;        ///< As a new one (its id, uid and place are made), after the others
    List &addList(const std::string &account, const std::string &name, uint32_t color) noexcept;
    void remove(const std::string &id) noexcept;                        ///< With its subtasks
    void removeList(const std::string &id) noexcept;                    ///< With its reminders

    /// Completes it, with its subtasks. One that repeats stays, due the next time, and what's completed is a copy.
    void complete(const std::string &id, bool completed) noexcept;

    /// To another list (as other ones, with their subtasks). Returns its new id.
    std::string move(const std::string &id, const std::string &list) noexcept;

    /// Puts @p ids (of a list) right before the reminder @p before (empty: at the end).
    void place(const std::vector<std::string> &ids, const std::string &before) noexcept;

    /// Reads @p resource as a reminder (instead of what it was). Without text: removes it.
    void set(const std::string &id, Resource resource) noexcept;

    /// What changed, with how it was (none: there wasn't one).
    struct Changes
    {
        std::map<std::string, std::optional<Resource>> reminders;
        std::map<std::string, std::optional<List>> lists;
        bool empty() const noexcept { return reminders.empty() && lists.empty(); }
    };

    /// Writes the reminders that aren't as their texts say, and tells what changed since @p before.
    Changes write(const Store &before) noexcept;
};

/* ------------------------------------------- Helpers ------------------------------------------- */

std::string NewUid() noexcept;
bool WriteFile(const std::filesystem::path &path, const std::string &data) noexcept;
std::string ReadFile(const std::filesystem::path &path) noexcept;

/// `[section]` lines then `key=value` ones. Values are in one line (EscapeLine()).
bool ReadSections(const std::filesystem::path &path, const std::function<void(const std::string &section)> &begin,
                  const std::function<void(const std::string &key, const std::string &value)> &value) noexcept;
std::string EscapeLine(std::string_view value) noexcept;
std::string UnescapeLine(std::string_view value) noexcept;

std::string ColorText(uint32_t color) noexcept;         ///< "#RRGGBB"
uint32_t ColorOf(const std::string &text) noexcept;

/// "1 reminder", "2 reminders"
std::string Count(size_t n, const std::string &one, const std::string &several) noexcept;

}

#endif // RM_STORE_H
