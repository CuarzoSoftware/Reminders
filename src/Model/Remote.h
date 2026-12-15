#ifndef RM_REMOTE_H
#define RM_REMOTE_H

#include <Model/Store.h>

/**
 * The reminders of Internet accounts (CalDAV), kept on this computer so they're there offline.
 *
 * In `accounts/`, each account (SVAccount::id) has:
 *
 * - `<id>.conf`: its lists and reminders as the server last had them. Only the task writes it
 *   (Task/Syncer.h, in cz-taskd, so it's up to date even while Reminders isn't running).
 * - `<id>.outbox`: the changes made in Reminders not in the server yet. The app adds them, the task
 *   sends them and takes them out.
 *
 * What Reminders shows is the first with the second applied over it (LoadRemote()). A reminder
 * changed in both places: the server's wins (the change made here is dropped). Something new that
 * the server refuses isn't lost: it's moved to this computer (RescueRefused()).
 */
namespace RM
{

/// Where they're kept.
std::filesystem::path AccountsDir() noexcept;

/// An account's lists and reminders, as its server has them.
struct RemoteCache
{
    struct Entry : List
    {
        std::string ctag;                   ///< Changes whenever something in it does
    };

    struct Item : Resource
    {
        std::vector<std::string> replaced;  ///< ETags it had before changes sent from here ("": none, it was new)
    };

    std::string home;                       ///< Where its lists are
    std::vector<Entry> lists;
    std::map<std::string, Item> resources;  ///< By URL

    bool load(const std::string &account) noexcept;
    bool save(const std::string &account) const noexcept;
    static void Remove(const std::string &account) noexcept;

    /// The accounts with one.
    static std::vector<std::string> Accounts() noexcept;

    const Entry *list(const std::string &url) const noexcept;
    Entry *list(const std::string &url) noexcept;
};

/// A change made here, to be sent.
struct RemoteChange
{
    std::string id;                         ///< Unique
    std::string href;                       ///< Of a reminder or a list
    bool remove { false };                  ///< Deletes it
    bool refused { false };                 ///< Something new that the server didn't want: for RescueRefused()

    /* Of a reminder */

    std::string list;                       ///< List::id, empty: it's a change of a list
    std::string etag;                       ///< The version it changes, empty: it's new
    std::string ics;                        ///< What it becomes

    /* Of a list */

    bool create { false };
    std::optional<std::string> name;
    std::optional<uint32_t> color;

    bool ofList() const noexcept { return list.empty(); }
};

/// Something the server refused, to be told once (the app takes it). Empty: nothing.
void SetProblem(const std::string &account, const std::string &text) noexcept;
std::string TakeProblem(const std::string &account) noexcept;

/// The changes of @p account to be sent, in order.
std::vector<RemoteChange> ReadOutbox(const std::string &account) noexcept;

/// Changes them: @p edit runs on them while no one else (the app, the task) can.
bool EditOutbox(const std::string &account, const std::function<void(std::vector<RemoteChange> &changes)> &edit) noexcept;

/// Adds @p changes to them (together with earlier ones of the same things, if they're still there).
bool QueueChanges(const std::string &account, std::vector<RemoteChange> changes) noexcept;

/// Puts the accounts' lists and reminders in @p store (instead of the ones it has).
void LoadRemote(Store &store) noexcept;

/// Adds to be sent what changed in @p store (see Store::write()).
bool QueueChanged(const Store &store, const Store::Changes &changed) noexcept;

/**
 * Takes what the servers refused to create, and puts it in lists of this computer. Returns the
 * names of what was moved (save @p store if there's some: see Store::saveLocal()).
 */
std::vector<std::string> RescueRefused(Store &store) noexcept;

/**
 * The accounts being synced right now, told by the task in a file for each in SyncingDir() (in
 * `$XDG_RUNTIME_DIR`: it doesn't outlive the session). None if the task is gone.
 */
std::filesystem::path SyncingDir() noexcept;
void SetSyncing(const std::string &account, bool syncing) noexcept;
std::vector<std::string> Syncing() noexcept;

/// The file the app touches to ask the task to sync now.
std::filesystem::path SyncRequestPath() noexcept;

}

#endif // RM_REMOTE_H
