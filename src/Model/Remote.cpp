#include <Model/Remote.h>
#include <Model/ICal.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <set>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace RM
{

fs::path AccountsDir() noexcept
{
    return Store::Dir() / "accounts";
}

fs::path SyncRequestPath() noexcept
{
    return AccountsDir() / "sync-now";
}

/* ------------------------------------------- Cache ------------------------------------------- */

bool RemoteCache::load(const std::string &account) noexcept
{
    RemoteCache loaded;
    std::string section;
    Item *item { nullptr };
    const bool read { ReadSections(AccountsDir() / (account + ".conf"), [&](const std::string &name){
        section = name;
        item = nullptr;

        if (section == "list")
        {
            loaded.lists.emplace_back();
            loaded.lists.back().account = account;
        }
    }, [&](const std::string &key, const std::string &value){
        if (section == "account")
        {
            if (key == "home")           loaded.home = value;
        }
        else if (section == "list")
        {
            Entry &e { loaded.lists.back() };

            if (key == "url")            e.id = value;
            else if (key == "name")      e.name = value;
            else if (key == "color")     e.color = ColorOf(value);
            else if (key == "readonly")  e.readOnly = value == "1";
            else if (key == "ctag")      e.ctag = value;
        }
        else if (section == "resource")
        {
            if (key == "href")
            {
                item = &loaded.resources[value];
                item->account = account;
            }
            else if (!item)
                return;
            else if (key == "list")      item->list = value;
            else if (key == "etag")      item->etag = value;
            else if (key == "replaced")  item->replaced.push_back(value);
            else if (key == "ics")       item->ics = std::make_shared<const std::string>(value);
        }
    }) };

    if (read)
        *this = std::move(loaded);

    return read;
}

bool RemoteCache::save(const std::string &account) const noexcept
{
    std::string out { "# Cuarzo Reminders: the lists of an Internet account, as its server has them\n[account]\nhome=" + EscapeLine(home) + "\n" };

    for (const Entry &e : lists)
        out += "\n[list]\nurl=" + EscapeLine(e.id) + "\nname=" + EscapeLine(e.name) + "\ncolor=" + ColorText(e.color) +
               "\nreadonly=" + (e.readOnly ? "1" : "0") + "\nctag=" + EscapeLine(e.ctag) + "\n";

    for (const auto &[href, r] : resources)
    {
        out += "\n[resource]\nhref=" + EscapeLine(href) + "\nlist=" + EscapeLine(r.list) + "\netag=" + EscapeLine(r.etag) + "\n";

        for (const std::string &etag : r.replaced)
            out += "replaced=" + EscapeLine(etag) + "\n";

        if (r.ics)
            out += "ics=" + EscapeLine(*r.ics) + "\n";
    }

    return WriteFile(AccountsDir() / (account + ".conf"), out);
}

void RemoteCache::Remove(const std::string &account) noexcept
{
    std::error_code ec;

    for (const char *suffix : { ".conf", ".outbox", ".lock", ".problem" })
        fs::remove(AccountsDir() / (account + suffix), ec);
}

std::vector<std::string> RemoteCache::Accounts() noexcept
{
    std::vector<std::string> out;
    std::error_code ec;

    for (fs::directory_iterator it { AccountsDir(), ec }, end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".conf" && it->path().filename().string()[0] != '.')
            out.push_back(it->path().stem().string());

    std::sort(out.begin(), out.end());
    return out;
}

RemoteCache::Entry *RemoteCache::list(const std::string &url) noexcept
{
    for (Entry &e : lists)
        if (e.id == url)
            return &e;

    return nullptr;
}

const RemoteCache::Entry *RemoteCache::list(const std::string &url) const noexcept
{
    return const_cast<RemoteCache*>(this)->list(url);
}

void SetProblem(const std::string &account, const std::string &text) noexcept
{
    WriteFile(AccountsDir() / (account + ".problem"), text);
}

std::string TakeProblem(const std::string &account) noexcept
{
    const fs::path path { AccountsDir() / (account + ".problem") };
    const std::string text { ReadFile(path) };
    std::error_code ec;

    if (!text.empty())
        fs::remove(path, ec);

    return text;
}

/* ------------------------------------------ Syncing ------------------------------------------ */

fs::path SyncingDir() noexcept
{
    const char *runtime { getenv("XDG_RUNTIME_DIR") };
    return runtime && runtime[0] == '/' ? fs::path(runtime) / "cz-reminders" : fs::path();
}

void SetSyncing(const std::string &account, bool syncing) noexcept
{
    const fs::path dir { SyncingDir() };
    std::error_code ec;

    if (dir.empty())
        return;

    if (syncing)
        WriteFile(dir / (account + ".syncing"), "pid=" + std::to_string(getpid()) + "\n");
    else
        fs::remove(dir / (account + ".syncing"), ec);
}

std::vector<std::string> Syncing() noexcept
{
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path dir { SyncingDir() };

    if (dir.empty())
        return out;

    for (fs::directory_iterator it { dir, ec }, end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".syncing")
            ReadSections(it->path(), [](const std::string &){}, [&](const std::string &key, const std::string &value){
                const pid_t pid { pid_t(strtol(value.c_str(), nullptr, 10)) };

                if (key == "pid" && pid > 0 && (kill(pid, 0) == 0 || errno == EPERM))
                    out.push_back(it->path().stem().string());
            });

    std::sort(out.begin(), out.end());
    return out;
}

/* ------------------------------------------- Outbox ------------------------------------------- */

std::vector<RemoteChange> ReadOutbox(const std::string &account) noexcept
{
    std::vector<RemoteChange> out;

    ReadSections(AccountsDir() / (account + ".outbox"), [&](const std::string &){
        out.emplace_back();
    }, [&](const std::string &key, const std::string &value){
        if (out.empty())
            return;

        RemoteChange &c { out.back() };

        if (key == "id")           c.id = value;
        else if (key == "href")    c.href = value;
        else if (key == "remove")  c.remove = value == "1";
        else if (key == "refused") c.refused = value == "1";
        else if (key == "list")    c.list = value;
        else if (key == "etag")    c.etag = value;
        else if (key == "ics")     c.ics = value;
        else if (key == "create")  c.create = value == "1";
        else if (key == "name")    c.name = value;
        else if (key == "color")   c.color = ColorOf(value);
    });

    std::erase_if(out, [](const RemoteChange &c){ return c.id.empty() || c.href.empty(); });
    return out;
}

static std::string OutboxText(const RemoteChange &c) noexcept
{
    std::string out { "\n[change]\nid=" + EscapeLine(c.id) + "\nhref=" + EscapeLine(c.href) + "\n" };

    if (c.remove)  out += "remove=1\n";
    if (c.refused) out += "refused=1\n";

    if (!c.ofList())
    {
        out += "list=" + EscapeLine(c.list) + "\netag=" + EscapeLine(c.etag) + "\n";

        if (!c.remove)
            out += "ics=" + EscapeLine(c.ics) + "\n";

        return out;
    }

    if (c.create) out += "create=1\n";
    if (c.name)   out += "name=" + EscapeLine(*c.name) + "\n";
    if (c.color)  out += "color=" + ColorText(*c.color) + "\n";
    return out;
}

bool EditOutbox(const std::string &account, const std::function<void(std::vector<RemoteChange>&)> &edit) noexcept
{
    std::error_code ec;
    fs::create_directories(AccountsDir(), ec);

    const int lock { open((AccountsDir() / (account + ".lock")).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600) };

    if (lock < 0)
        return false;

    flock(lock, LOCK_EX);

    std::vector<RemoteChange> changes { ReadOutbox(account) };
    edit(changes);

    const fs::path path { AccountsDir() / (account + ".outbox") };
    bool done { true };

    if (changes.empty())
        fs::remove(path, ec);
    else
    {
        std::string out { "# Cuarzo Reminders: changes to be sent to the account's server\n" };

        for (const RemoteChange &c : changes)
            out += OutboxText(c);

        done = WriteFile(path, out);
    }

    close(lock); // Unlocks it
    return done;
}

bool QueueChanges(const std::string &account, std::vector<RemoteChange> added) noexcept
{
    return EditOutbox(account, [&added](std::vector<RemoteChange> &changes){
        for (RemoteChange &change : added)
        {
            const auto earlier { std::find_if(changes.begin(), changes.end(), [&change](const RemoteChange &c){ return c.href == change.href; }) };

            if (change.ofList())
            {
                // Nothing of what's in it matters any more
                if (change.remove)
                    std::erase_if(changes, [&change](const RemoteChange &c){ return c.href == change.href || c.list == change.href; });
                else if (earlier != changes.end() && !earlier->remove)
                {
                    // In its place: before its reminders
                    earlier->id = change.id; // If it's being sent right now, this one is too
                    if (change.name)  earlier->name = change.name;
                    if (change.color) earlier->color = change.color;
                    continue;
                }

                changes.push_back(std::move(change));
                continue;
            }

            if (earlier != changes.end())
            {
                change.etag = earlier->etag; // Over the version the earlier one changed
                changes.erase(earlier);
            }

            changes.push_back(std::move(change));
        }
    });
}

bool QueueChanged(const Store &store, const Store::Changes &changed) noexcept
{
    std::map<std::string, std::vector<RemoteChange>> changes; // By account
    std::set<std::string> gone;

    // The lists first: their reminders go in them
    for (const auto &[id, was] : changed.lists)
    {
        const List *now { store.list(id) };

        if (const List *l { now ? now : was ? &*was : nullptr }; !l || l->account.empty())
            continue;

        RemoteChange c;
        c.id = NewUid();
        c.href = id;
        c.create = !was;
        c.remove = !now;

        if (!now)
            gone.insert(id);
        else
        {
            if (!was || was->name != now->name)   c.name = now->name;
            if (!was || was->color != now->color) c.color = now->color;
        }

        changes[now ? now->account : was->account].push_back(std::move(c));
    }

    // What's new before what's deleted: moving one never leaves it nowhere
    for (const bool removing : { false, true })
        for (const auto &[id, was] : changed.reminders)
        {
            const auto it { store.resources.find(id) };
            const Resource *now { it == store.resources.end() ? nullptr : &it->second };
            const Resource *r { now ? now : was ? &*was : nullptr };

            if (!r || r->account.empty() || removing != !now || gone.contains(r->list))
                continue;

            RemoteChange c;
            c.id = NewUid();
            c.href = id;
            c.list = r->list;
            c.etag = was ? was->etag : std::string();
            c.remove = !now;
            c.ics = now && now->ics ? *now->ics : std::string();
            changes[r->account].push_back(std::move(c));
        }

    bool ok { true };

    for (auto &[account, all] : changes)
        ok = QueueChanges(account, std::move(all)) && ok;

    return ok;
}

std::vector<std::string> RescueRefused(Store &store) noexcept
{
    std::vector<std::string> moved;

    for (const std::string &account : RemoteCache::Accounts())
    {
        const auto outbox { ReadOutbox(account) };

        if (std::none_of(outbox.begin(), outbox.end(), [](const RemoteChange &c){ return c.refused; }))
            continue;

        std::vector<RemoteChange> taken;
        EditOutbox(account, [&taken](std::vector<RemoteChange> &changes){
            std::set<std::string> lists;

            for (const RemoteChange &c : changes)
                if (c.refused && c.ofList())
                    lists.insert(c.href);

            const auto refused { [&lists](const RemoteChange &c){ return c.refused || lists.contains(c.list); } };
            std::copy_if(changes.begin(), changes.end(), std::back_inserter(taken), refused);
            std::erase_if(changes, refused);
        });

        std::map<std::string, std::string> lists; // Here, by the ones there

        for (const RemoteChange &c : taken)
            if (c.ofList())
            {
                const std::string name { c.name.value_or("List") };
                lists[c.href] = store.addList("", name, c.color.value_or(List {}.color)).id;
                moved.push_back("the list “" + name + "”");
            }

        for (const RemoteChange &c : taken)
        {
            if (c.ofList() || c.remove)
                continue;

            std::string &to { lists[c.list] };
            const bool alone { to.empty() };

            if (alone)
            {
                const auto local { std::find_if(store.lists.begin(), store.lists.end(), [](const List &l){ return l.account.empty(); }) };
                to = local != store.lists.end() ? local->id : store.addList("", "Reminders", List {}.color).id;
            }

            if (const auto r { ICal::Parse(c.ics, c.href, to) })
            {
                store.set("local:" + r->uid, { {}, to, {}, std::make_shared<const std::string>(c.ics) });

                if (alone)
                    moved.push_back("“" + r->title + "”");
            }
        }
    }

    return moved;
}

/* -------------------------------------------- Store -------------------------------------------- */

void LoadRemote(Store &store) noexcept
{
    std::map<std::string, RemoteCache::Item> now;
    std::erase_if(store.lists, [](const List &l){ return !l.account.empty(); });
    store.homes.clear();

    for (const std::string &account : RemoteCache::Accounts())
    {
        RemoteCache cache;

        if (!cache.load(account))
            continue;

        for (const RemoteChange &c : ReadOutbox(account))
        {
            if (c.ofList())
            {
                if (c.remove)
                {
                    std::erase_if(cache.lists, [&c](const auto &l){ return l.id == c.href; });
                    continue;
                }

                RemoteCache::Entry *e { cache.list(c.href) };

                if (!e && c.create)
                {
                    e = &cache.lists.emplace_back();
                    e->id = c.href;
                    e->account = account;
                }

                if (e && c.name)  e->name = *c.name;
                if (e && c.color) e->color = *c.color;
                continue;
            }

            if (c.remove)
            {
                cache.resources.erase(c.href);
                continue;
            }

            RemoteCache::Item &item { cache.resources[c.href] };
            item.account = account;
            item.list = c.list;
            item.ics = std::make_shared<const std::string>(c.ics);
        }

        store.homes[account] = cache.home;

        for (const RemoteCache::Entry &e : cache.lists)
            store.lists.push_back(e);

        for (auto &[href, item] : cache.resources)
            if (cache.list(item.list))
                now[href] = std::move(item);
    }

    // Gone
    std::set<std::string> gone;

    for (const auto &[id, r] : store.resources)
        if (!r.account.empty() && !now.contains(id))
            gone.insert(id);

    std::erase_if(store.reminders, [&gone](const Reminder &r){ return gone.contains(r.id); });
    std::erase_if(store.resources, [&gone](const auto &r){ return gone.contains(r.first); });

    // Only what changed is read again
    for (auto &[href, item] : now)
        if (const auto it { store.resources.find(href) }; it != store.resources.end() && it->second.sameText(item))
            it->second.etag = item.etag;
        else
            store.set(href, std::move(static_cast<Resource&>(item)));
}

}
