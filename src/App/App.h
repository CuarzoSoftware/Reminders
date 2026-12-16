#ifndef RM_APP_H
#define RM_APP_H

#include <Model/Store.h>
#include <CZ/Core/CZSignal.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace CZ::HNClientAPI { class HNClient; }

namespace RM
{

class RemindersWindow;

/// The app: its reminders (saved on each change, with undo), and its window.
namespace App
{
    /// The reminders and their lists.
    Store &Data() noexcept;

    /// Reads them, and follows the Internet accounts' ones.
    void Load() noexcept;

    /// Frees the window and what follows the files, before the app (MApp) is.
    void Unload() noexcept;

    /* Internet accounts */

    /// Asks the user to let Reminders use them, if there's any with Reminders on (once: see SVAccounts).
    void AskForAccounts() noexcept;

    /// Where lists can be: each account with them (its id and name, as System Settings shows it), and this computer (an empty id).
    std::vector<std::pair<std::string, std::string>> Places() noexcept;
    std::string PlaceName(const std::string &account) noexcept;

    /// The account is being synced (by the task).
    bool Syncing(const std::string &account) noexcept;
    CZ::CZSignal<> &OnSyncingChanged() noexcept;

    /// Something didn't get to an account's server: told to the user (a title and the details).
    CZ::CZSignal<const std::string &, const std::string &> &OnProblem() noexcept;
    void CheckProblems() noexcept;

    /// Asks for them to be synced now (by the task, in cz-taskd).
    void Refresh() noexcept;

    /* Changes */

    /**
     * @brief Changes the reminders: @p change runs on the data, then it's saved and the views
     *        follow (OnChanged()). Undoable as @p name ("Undo Delete Reminder"). Changes of the Internet
     *        accounts' ones are left to be sent to their servers (see Model/Remote.h).
     */
    void Edit(const std::string &name, const std::function<void(Store &store)> &change) noexcept;

    /// A change of the settings: saved, not undoable.
    void EditSettings(const std::function<void(Settings &settings)> &change) noexcept;

    bool CanUndo() noexcept;
    bool CanRedo() noexcept;
    std::string UndoName() noexcept;
    std::string RedoName() noexcept;
    void Undo() noexcept;
    void Redo() noexcept;

    /// The data changed (edited, undone, synced): views show it again.
    CZ::CZSignal<> &OnChanged() noexcept;

    /* Others */

    void Open(const std::string &uri) noexcept;
    void Copy(const std::string &text) noexcept;

    /// The window (made on first use).
    RemindersWindow &Window() noexcept;

    /// The menu bar's connection (Heaven), nullptr: no menu bar.
    std::shared_ptr<CZ::HNClientAPI::HNClient> Heaven() noexcept;

    /// Shows what the app is (the bar's "About" item).
    void About(const std::string &activationToken = {}) noexcept;

    /// Owns `org.cuarzo.Reminders` on the session bus, so launching it again shows this one (see main()).
    void InitBus() noexcept;

    /// What another launch can ask for.
    enum class Request { Open, Show, Complete };

    /// Asks the instance already running to do it (@p id: Reminder::id, if it's about one). False: none runs.
    bool AskRunning(Request request, const std::string &id = {}) noexcept;

    /// Completes the reminder @p id without showing anything (there's no instance running).
    bool CompleteAlone(const std::string &id) noexcept;
}

}

#endif // RM_APP_H
