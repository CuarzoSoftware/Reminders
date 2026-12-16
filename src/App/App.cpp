#include <App/App.h>
#include <App/RemindersWindow.h>
#include <Model/Remote.h>
#include <CZ/Services/SVAccounts.h>
#include <CZ/AK/AKApp.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Core/CZTimer.h>
#include <CZ/AK/AKClipboard.h>
#include <CZ/Core/Utils/CZProcess.h>
#include <CZ/Marco/MApp.h>
#include <CZ/Heaven/Client/HNClient.h>
#include <algorithm>
#include <cstdio>
#include <deque>
#include <map>
#include <optional>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <unistd.h>

using namespace CZ;

namespace RM::App
{

static constexpr const char *AppId { "org.cuarzo.Reminders" };   // For the Internet accounts
static constexpr size_t MaxUndo { 100 };

/// A change that can be undone: what it changed, before and after (none: there wasn't one).
struct Step
{
    struct Change { std::optional<Resource> before, after; };
    struct ListChange { std::optional<List> before, after; };

    std::string name;
    std::map<std::string, Change> reminders;
    std::map<std::string, ListChange> lists;
};

static Store s_store;
static std::deque<Step> s_undo, s_redo;
static std::unique_ptr<RemindersWindow> s_window;
static std::shared_ptr<SVAccounts> s_accounts;
static std::shared_ptr<CZEventSource> s_watch;
static std::unique_ptr<CZTimer> s_reload, s_syncingCheck;
static std::vector<std::string> s_syncing;

Store &Data() noexcept
{
    return s_store;
}

CZSignal<> &OnChanged() noexcept
{
    static CZSignal<> signal;
    return signal;
}

CZSignal<> &OnSyncingChanged() noexcept
{
    static CZSignal<> signal;
    return signal;
}

CZSignal<const std::string &, const std::string &> &OnProblem() noexcept
{
    static CZSignal<const std::string &, const std::string &> signal;
    return signal;
}

/* -------------------------------------- Internet accounts -------------------------------------- */

static void ReadSyncing() noexcept
{
    auto now { RM::Syncing() };

    // In case the task is gone without telling
    if (!now.empty())
        s_syncingCheck->start(5000);

    if (now == s_syncing)
        return;

    s_syncing = std::move(now);
    OnSyncingChanged().notify();
}

/// Keeps here what the servers didn't want.
static void Rescue() noexcept
{
    const auto moved { RescueRefused(s_store) };

    if (moved.empty())
        return;

    s_store.saveLocal();
    s_undo.clear(); // They have other ids
    s_redo.clear();
    std::string names;

    for (size_t i = 0; i < moved.size(); i++)
        names += (i == 0 ? "" : i + 1 == moved.size() ? " and " : ", ") + moved[i];

    OnProblem().notify("The server didn’t accept " + names + ".", "It’s been kept on this computer instead.");
}

/// The Internet accounts' reminders changed (the task wrote them): reads them again.
static void WatchRemote() noexcept
{
    std::error_code ec;
    std::filesystem::create_directories(AccountsDir(), ec);

    s_reload = std::make_unique<CZTimer>([](CZTimer*){
        Rescue();
        LoadRemote(s_store);
        OnChanged().notify();
        CheckProblems();
    });

    s_syncingCheck = std::make_unique<CZTimer>([](CZTimer*){ ReadSyncing(); });
    const int fd { inotify_init1(IN_NONBLOCK | IN_CLOEXEC) };

    if (fd < 0)
        return;

    inotify_add_watch(fd, AccountsDir().c_str(), IN_MOVED_TO | IN_DELETE);

    if (const auto dir { SyncingDir() }; !dir.empty())
    {
        std::filesystem::create_directories(dir, ec);
        inotify_add_watch(fd, dir.c_str(), IN_MOVED_TO | IN_DELETE);
    }

    s_watch = CZEventSource::Make(fd, EPOLLIN, CZOwn::Own, [](int fd, UInt32, CZEventSource*){
        alignas(inotify_event) char buffer[4096];
        bool changed { false }, syncing { false };

        for (ssize_t n; (n = read(fd, buffer, sizeof(buffer))) > 0; )
            for (ssize_t i = 0; i < n; )
            {
                const auto *event { reinterpret_cast<const inotify_event*>(buffer + i) };
                const std::string_view name { event->len ? event->name : "" };
                syncing |= name.ends_with(".syncing");
                changed |= name.ends_with(".conf") || name.ends_with(".problem"); // Not the changes to send: those are from here
                i += ssize_t(sizeof(inotify_event) + event->len);
            }

        if (changed)
            s_reload->start(100);

        if (syncing)
            ReadSyncing();
    });

    ReadSyncing();
}

void Load() noexcept
{
    std::error_code ec;
    s_store.load();

    // The first time: the list it starts with has to be the same one the next time
    if (!std::filesystem::exists(Store::LocalPath(), ec))
        s_store.saveLocal();

    s_accounts = SVAccounts::GetOrMake();
    s_accounts->onChanged.subscribe(s_accounts.get(), []{
        AskForAccounts();
        OnChanged().notify(); // Their names
    });

    WatchRemote();
    LoadRemote(s_store);
    Refresh();
    s_reload->start(500); // What was refused while it was closed
}

void Unload() noexcept
{
    s_window.reset(); // Saves what's being edited
    s_watch.reset();
    s_reload.reset();
    s_syncingCheck.reset();
    s_accounts.reset();
}

void AskForAccounts() noexcept
{
    static bool asked { false };

    if (asked || !s_accounts || s_accounts->access(AppId) != SVAccounts::Access::Undecided)
        return;

    const auto &accounts { s_accounts->accounts() };

    if (std::none_of(accounts.begin(), accounts.end(), [](const SVAccount &a){ return a.uses(SVAccount::Reminders); }))
        return;

    asked = true;
    s_accounts->requestAccess(AppId, {}); // The task syncs them once allowed
}

std::string PlaceName(const std::string &account) noexcept
{
    if (account.empty())
        return "On This Computer";

    const SVAccount *a { s_accounts ? s_accounts->find(account) : nullptr };
    return !a ? "Internet Account" : a->description.empty() ? a->username : a->description;
}

std::vector<std::pair<std::string, std::string>> Places() noexcept
{
    std::vector<std::pair<std::string, std::string>> out;

    // In the order System Settings has them
    if (s_accounts)
        for (const SVAccount &a : s_accounts->accounts())
            if (s_store.homes.contains(a.id))
                out.emplace_back(a.id, PlaceName(a.id));

    out.emplace_back("", PlaceName(""));
    return out;
}

bool Syncing(const std::string &account) noexcept
{
    return std::find(s_syncing.begin(), s_syncing.end(), account) != s_syncing.end();
}

void CheckProblems() noexcept
{
    if (!s_accounts)
        return;

    for (const SVAccount &a : s_accounts->accounts())
        if (const std::string text { TakeProblem(a.id) }; !text.empty())
            OnProblem().notify("“" + PlaceName(a.id) + "” couldn’t be updated.", text);
}

void Refresh() noexcept
{
    if (s_accounts && !s_accounts->accounts().empty())
        WriteFile(SyncRequestPath(), "");
}

/* ------------------------------------------- Changes ------------------------------------------- */

/// Saves what changed, here or to be sent.
static void Save(const Store::Changes &changed) noexcept
{
    if (!QueueChanged(s_store, changed))
        fprintf(stderr, "cz-reminders: can't save a change in %s\n", AccountsDir().c_str());

    const auto local { [](const auto &c){ return c.first.starts_with("local"); } };

    if ((std::any_of(changed.reminders.begin(), changed.reminders.end(), local) || std::any_of(changed.lists.begin(), changed.lists.end(), local)) &&
        !s_store.saveLocal())
        fprintf(stderr, "cz-reminders: can't save %s\n", Store::LocalPath().c_str());
}

static std::optional<Resource> Now(const std::string &id) noexcept
{
    const auto it { s_store.resources.find(id) };
    return it == s_store.resources.end() ? std::nullopt : std::optional(it->second);
}

static std::optional<List> NowList(const std::string &id) noexcept
{
    const List *l { s_store.list(id) };
    return l ? std::optional(*l) : std::nullopt;
}

void Edit(const std::string &name, const std::function<void(Store&)> &change) noexcept
{
    const Store before { s_store };
    change(s_store);
    const auto changed { s_store.write(before) };
    Save(changed);

    if (!(before.settings == s_store.settings))
        s_store.saveSettings();

    Step step;
    step.name = name;
    bool lasting { false }; // Lists made or deleted in a server: that can't be taken back as it was

    for (const auto &[id, was] : changed.reminders)
        step.reminders[id] = { was, Now(id) };

    for (const auto &[id, was] : changed.lists)
    {
        step.lists[id] = { was, NowList(id) };
        lasting |= !id.starts_with("local") && (!was || !s_store.list(id));
    }

    if (lasting)
        s_undo.clear();
    else if (!changed.empty())
    {
        s_undo.push_back(std::move(step));

        if (s_undo.size() > MaxUndo)
            s_undo.pop_front();
    }

    if (!changed.empty())
        s_redo.clear();

    OnChanged().notify();
}

void EditSettings(const std::function<void(Settings&)> &change) noexcept
{
    change(s_store.settings);

    if (!s_store.saveSettings())
        fprintf(stderr, "cz-reminders: can't save %s\n", (Store::Dir() / "settings.conf").c_str());

    OnChanged().notify();
}

/// Does @p step again, or (@p back) undoes it.
static void Apply(const Step &step, bool back) noexcept
{
    Store::Changes changed;

    for (const auto &[id, list] : step.lists)
    {
        const auto &target { back ? list.before : list.after };
        changed.lists[id] = NowList(id);

        if (List *l { s_store.list(id) })
        {
            if (target)
                *l = *target;
            else
                std::erase_if(s_store.lists, [&id](const List &l){ return l.id == id; });
        }
        else if (target)
            s_store.lists.push_back(*target);
    }

    for (const auto &[id, reminder] : step.reminders)
    {
        const auto was { Now(id) };
        std::optional<Resource> target { back ? reminder.before : reminder.after };

        if (!was && !target)
            continue;

        // Over the version there is now
        if (target)
            target->etag = was ? was->etag : std::string();

        // Its list went meanwhile
        if (target && !s_store.list(target->list))
            continue;

        changed.reminders[id] = was;
        s_store.set(id, target.value_or(Resource {}));
    }

    Save(changed);
    OnChanged().notify();
}

bool CanUndo() noexcept { return !s_undo.empty(); }
bool CanRedo() noexcept { return !s_redo.empty(); }
std::string UndoName() noexcept { return s_undo.empty() ? "Undo" : "Undo " + s_undo.back().name; }
std::string RedoName() noexcept { return s_redo.empty() ? "Redo" : "Redo " + s_redo.back().name; }

void Undo() noexcept
{
    if (!CanUndo())
        return;

    s_redo.push_back(std::move(s_undo.back()));
    s_undo.pop_back();
    Apply(s_redo.back(), true);
}

void Redo() noexcept
{
    if (!CanRedo())
        return;

    s_undo.push_back(std::move(s_redo.back()));
    s_redo.pop_back();
    Apply(s_undo.back(), false);
}

/* ------------------------------------------- Others ------------------------------------------- */

void Open(const std::string &uri) noexcept
{
    CZProcess::SpawnDetached({ "xdg-open", uri });
}

void Copy(const std::string &text) noexcept
{
    auto app { AKApp::Get() };

    if (!app || !app->clipboard())
        return;

    app->clipboard()->setText(text, app->latestInput());
}

RemindersWindow &Window() noexcept
{
    if (!s_window)
    {
        s_window = std::make_unique<RemindersWindow>();
        s_window->onMappedChanged.subscribe(s_window.get(), []{
            // Closed: quits (the accounts are still synced, by cz-taskd)
            if (!s_window->mapped())
                CZTimer::OneShot(0, [](CZTimer*){ MApp::Get()->exit(); });
        });
    }

    return *s_window;
}

void InitMenuBar() noexcept
{
    auto app { MApp::Get() };
    app->setAbout(MAboutWindow::Info {
            .name = "Reminders",
            .version = APP_VERSION,
            .description = "Keep track of what you have to do: lists with dates, subtasks and tags, alerts at the right time, and everything in sync with your Internet accounts.",
            .details = {
                { "Developer", "Eduardo Hopperdietzel" },
                { "Contact", "ehopperdietzel@gmail.com", "mailto:ehopperdietzel@gmail.com" },
                { "Source Code", "github.com/CuarzoSoftware/Reminders", "https://github.com/CuarzoSoftware/Reminders" },
                { "Report a Bug", "Issues on GitHub", "https://github.com/CuarzoSoftware/Reminders/issues" },
                { "License", "GNU LGPL 2.1", "https://github.com/CuarzoSoftware/Reminders/blob/main/LICENSE" },
                { "Part of", "Cuarzo Desktop", "https://github.com/CuarzoSoftware/Cuarzo" } },
            .copyright = "Copyright © 2026 Eduardo Hopperdietzel",
            .icon = "basket" });

    // The bar's own "Settings…" item, in the menu with the app's name ("About" is MApp's)
    if (auto heaven { app->heaven() })
        heaven->onSettings.subscribe(app.get(), [heaven = heaven.get()]{ // Not its owner: the listener would outlive it
            Window().activate(heaven->activationToken());
            Window().command("settings");
        });
}

/* ---------------------------------------- Asked for ---------------------------------------- */

void Handle(const MAppRequest &request) noexcept
{
    if (request.action == "complete")
        return Window().toggle(request.parameter(), true);

    Window().present(request.activationToken);

    if (request.action == "show")
        Window().show(request.parameter());
}

bool CompleteAlone(const std::string &id) noexcept
{
    s_store.load();
    LoadRemote(s_store);

    if (!s_store.editable(id))
        return false;

    const Store before { s_store };
    s_store.complete(id, true);
    Save(s_store.write(before));
    return true;
}

}
