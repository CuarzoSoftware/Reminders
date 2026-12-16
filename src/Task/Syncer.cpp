#include <Task/Syncer.h>
#include <Model/Remote.h>
#include <Model/ICal.h>
#include <CZ/Services/SVCalDAV.h>
#include <algorithm>
#include <set>

using namespace CZ;
using namespace RM;

using Result = SVAccountSync::Result;

/* ---------------------------------------- In the worker ---------------------------------------- */

static bool Contains(const std::vector<std::string> &list, const std::string &value) noexcept
{
    return std::find(list.begin(), list.end(), value) != list.end();
}

/// Has the list @p url read again.
static void Forget(RemoteCache &cache, const std::string &url) noexcept
{
    if (auto *entry { cache.list(url) })
        entry->ctag.clear();
}

/// The name of the reminder @p ics, for the user.
static std::string NameIn(const std::string &ics) noexcept
{
    const auto r { ICal::Parse(ics, "", "") };
    return r && !r->title.empty() ? "“" + r->title + "”" : "a reminder";
}

enum class Sent { Done, Refused, Later };

/// Without what servers change in the text they're given.
static std::string Plain(const std::string &ics) noexcept
{
    std::string plain;

    for (const char c : ics)
        if (c != '\r')
            plain += c;

    while (plain.ends_with('\n'))
        plain.pop_back();

    return plain;
}

/// Creates, changes or deletes a list.
static Sent SendList(const std::string &account, const RemoteChange &change, SVCalDAV &dav, RemoteCache &cache, Result &result) noexcept
{
    RemoteCache::Entry *entry { cache.list(change.href) };
    const std::string name { "“" + (entry ? entry->name : change.name.value_or("List")) + "”" };

    if (change.remove)
    {
        if (!entry)
            return Sent::Done; // Never sent, or already gone

        const auto r { dav.deleteEvent(change.href, "") };

        if (r.ok() || r.gone())
        {
            std::erase_if(cache.resources, [&change](const auto &x){ return x.second.list == change.href; });
            std::erase_if(cache.lists, [&change](const auto &l){ return l.id == change.href; });
        }
        else if (r.temporary())
        {
            result.fail(r);
            return Sent::Later;
        }
        else
            SetProblem(account, "The server didn’t let the list " + name + " be deleted.");

        return Sent::Done;
    }

    if (!entry && change.create)
    {
        const auto r { dav.makeCalendar(change.href, change.name.value_or("List"), ColorText(change.color.value_or(List {}.color)), "VTODO") };

        if (r.temporary())
        {
            result.fail(r);
            return Sent::Later;
        }

        if (!r.ok())
        {
            result.log.push_back("The list " + name + " couldn't be created: the server answered " + std::to_string(r.status));
            return Sent::Refused;
        }

        RemoteCache::Entry &made { cache.lists.emplace_back() };
        made.id = change.href;
        made.account = account;
        made.name = change.name.value_or("List");
        made.color = change.color.value_or(List {}.color);
        return Sent::Done;
    }

    if (!entry)
        return Sent::Done; // Gone

    // One by one: some servers only have names
    for (const bool naming : { true, false })
    {
        if (naming ? !change.name || *change.name == entry->name : !change.color || *change.color == entry->color)
            continue;

        const auto r { dav.updateCalendar(change.href, naming ? *change.name : "", naming ? "" : ColorText(*change.color)) };

        if (r.ok())
        {
            if (naming)
                entry->name = *change.name;
            else
                entry->color = *change.color;
        }
        else if (r.temporary())
        {
            result.fail(r);
            return Sent::Later;
        }
        else
            SetProblem(account, std::string("The server didn’t let the ") + (naming ? "name" : "color") + " of the list " + name + " be changed.");
    }

    return Sent::Done;
}

static Sent SendReminder(const std::string &account, const RemoteChange &change, SVCalDAV &dav, RemoteCache &cache, Result &result) noexcept
{
    const auto it { cache.resources.find(change.href) };
    const bool exists { it != cache.resources.end() };

    // Over the version it's known to have here, or one only changes sent from here replaced
    const bool current { exists ? it->second.etag == change.etag || Contains(it->second.replaced, change.etag) : change.etag.empty() };
    std::string dropped;
    bool refused { false };

    if (change.remove && !exists)
        return Sent::Done; // Never sent, or already gone

    if (!current)
        dropped = "it changed in the server too";
    else
    {
        const auto r { change.remove ? dav.deleteEvent(change.href, it->second.etag)
                                     : dav.putEvent(change.href, change.ics, exists ? it->second.etag : "") };

        if (change.remove && (r.ok() || r.gone()))
            cache.resources.erase(it);
        else if (r.ok())
        {
            RemoteCache::Item &item { cache.resources[change.href] };

            for (const std::string &etag : { change.etag, item.etag })
                if (!Contains(item.replaced, etag))
                    item.replaced.push_back(etag);

            item.account = account;
            item.list = change.list;
            item.ics = std::make_shared<const std::string>(change.ics);
            item.etag = r.etag;

            // Servers that change what they're given don't tell its ETag
            if (item.etag.empty())
            {
                for (auto &resource : dav.fetchEvents(change.list, { change.href }))
                    if (resource.href == change.href)
                    {
                        item.etag = resource.etag;
                        item.ics = std::make_shared<const std::string>(std::move(resource.data));
                    }

                if (item.etag.empty())
                    Forget(cache, change.list);
            }
        }
        else if (r.temporary())
        {
            result.fail(r);
            return Sent::Later;
        }
        else if (r.status == 412)
        {
            // Maybe by this same change: it arrived, but its answer was lost
            if (!change.remove)
                for (auto &resource : dav.fetchEvents(change.list, { change.href }))
                    if (resource.href == change.href && !resource.etag.empty() && Plain(resource.data) == Plain(change.ics))
                    {
                        RemoteCache::Item &item { cache.resources[change.href] };

                        for (const std::string &etag : { change.etag, item.etag })
                            if (!Contains(item.replaced, etag))
                                item.replaced.push_back(etag);

                        item.account = account;
                        item.list = change.list;
                        item.etag = std::move(resource.etag);
                        item.ics = std::make_shared<const std::string>(std::move(resource.data));
                        return Sent::Done;
                    }

            dropped = "it changed in the server too";
        }
        else if (!exists)
        {
            result.log.push_back(change.href + " couldn't be created: the server answered " + std::to_string(r.status));
            return Sent::Refused;
        }
        else
        {
            dropped = "the server answered " + std::to_string(r.status);
            refused = true;
        }
    }

    if (!dropped.empty())
    {
        result.log.push_back("A change of " + change.href + " was dropped: " + dropped);
        const std::string name { NameIn(exists && it->second.ics ? *it->second.ics : change.ics) };
        SetProblem(account, refused ? "The server didn’t let " + name + " be changed."
                                    : "The change of " + name + " wasn’t kept: it was changed in another device too.");

        // As the server has it
        if (exists)
            it->second.etag.clear();

        Forget(cache, change.list);
    }

    return Sent::Done;
}

/// Sends the changes made here. False: the server can't be used now.
static bool Send(const std::string &account, SVCalDAV &dav, RemoteCache &cache, Result &result) noexcept
{
    std::set<std::string> refusedLists;

    for (const RemoteChange &change : ReadOutbox(account))
    {
        // For Reminders to move here
        if (change.refused || refusedLists.contains(change.list))
        {
            if (change.ofList())
                refusedLists.insert(change.href);
            continue;
        }

        const Sent sent { change.ofList() ? SendList(account, change, dav, cache, result) : SendReminder(account, change, dav, cache, result) };

        if (sent == Sent::Later)
            return false;

        // Kept in the cache first: in between, what Reminders shows is the same
        if (sent == Sent::Done && !cache.save(account))
            return result.fail("Can't write the reminders' files");

        if (sent == Sent::Refused && change.ofList())
            refusedLists.insert(change.href);

        EditOutbox(account, [&change, sent](std::vector<RemoteChange> &changes){
            // Changed again meanwhile: that one has another id
            if (sent == Sent::Done)
                std::erase_if(changes, [&change](const RemoteChange &c){ return c.id == change.id; });
            else
                for (RemoteChange &c : changes)
                    if (c.id == change.id)
                        c.refused = true;
        });

        // So Reminders sees it
        if (sent == Sent::Refused)
            cache.save(account);
    }

    return true;
}

/// Reads what changed in the server.
static bool Receive(const std::string &account, SVCalDAV &dav, RemoteCache &cache, Result &result) noexcept
{
    std::string error;
    const std::vector<SVCalDAVCalendar> calendars { dav.calendars(cache.home, &error) };

    if (!error.empty())
    {
        result.unauthorized = error.ends_with(" 401");
        return result.fail(error);
    }

    std::vector<RemoteCache::Entry> entries;
    std::vector<std::string> tags;

    for (const SVCalDAVCalendar &c : calendars)
    {
        if (!c.todos)
            continue;

        RemoteCache::Entry entry;
        entry.id = c.url.ends_with('/') ? c.url : c.url + "/";
        entry.account = account;
        entry.name = c.name;
        entry.color = ColorOf(c.color);
        entry.readOnly = c.readOnly;

        if (const auto *old { cache.list(entry.id) })
            entry.ctag = old->ctag;

        entries.push_back(std::move(entry));
        tags.push_back(c.ctag.empty() ? c.syncToken : c.ctag);
    }

    const bool same { std::equal(entries.begin(), entries.end(), cache.lists.begin(), cache.lists.end(),
        [](const auto &a, const auto &b){ return static_cast<const List&>(a) == static_cast<const List&>(b); }) };

    cache.lists = std::move(entries);
    const bool gone { std::erase_if(cache.resources, [&cache](const auto &r){ return !cache.list(r.second.list); }) > 0 };

    if ((!same || gone) && !cache.save(account))
        return result.fail("Can't write the reminders' files");

    // Their reminders, of the ones where something changed
    for (size_t i = 0; i < cache.lists.size(); i++)
    {
        RemoteCache::Entry &entry { cache.lists[i] };

        if (!tags[i].empty() && entry.ctag == tags[i])
            continue;

        const std::vector<SVCalDAVResource> there { dav.eventTags(entry.id, &error, "VTODO") };

        if (!error.empty())
            return result.fail(error, entry.name);

        std::set<std::string> hrefs;
        std::vector<std::string> wanted;

        for (const SVCalDAVResource &r : there)
        {
            hrefs.insert(r.href);
            const auto it { cache.resources.find(r.href) };

            if (it == cache.resources.end() || it->second.etag != r.etag)
                wanted.push_back(r.href);
        }

        const size_t removed { std::erase_if(cache.resources, [&](const auto &r){ return r.second.list == entry.id && !hrefs.contains(r.first); }) };
        size_t read { 0 };

        for (SVCalDAVResource &r : dav.fetchEvents(entry.id, wanted, &error))
        {
            cache.resources[r.href] = { { account, entry.id, std::move(r.etag), std::make_shared<const std::string>(std::move(r.data)) }, {} };
            read++;
        }

        // What came is kept, the rest is asked for again
        if (error.empty())
            entry.ctag = tags[i];

        if ((removed || read || !tags[i].empty()) && !cache.save(account))
            error = "Can't write the reminders' files";

        if (removed || read)
            result.log.push_back(entry.name + ": " + std::to_string(read) + " reminders read, " + std::to_string(removed) + " removed");

        if (!error.empty())
            return result.fail(error, entry.name);
    }

    return true;
}

/// Syncs @p account (in a worker thread).
static void Sync(const SVAccount &account, const std::string &password, const std::atomic<bool> &cancel, Result &result) noexcept
{
    const std::string &id { account.id };
    SVCalDAV dav { account.username, password };
    dav.setCancelFlag(&cancel);

    RemoteCache cache;
    cache.load(id);
    cache.home = account.calendarHome;
    SetSyncing(id, true);
    result.ok = Send(id, dav, cache, result) && Receive(id, dav, cache, result);
    SetSyncing(id, false);
}

/* -------------------------------------- In the main thread -------------------------------------- */

/// Whether there's something to send. What the server refused isn't: it waits for Reminders to take it.
static bool Pending(const std::string &account) noexcept
{
    std::set<std::string> refusedLists;

    for (const RemoteChange &change : ReadOutbox(account))
    {
        if (!change.refused && !refusedLists.contains(change.list))
            return true;

        if (change.ofList())
            refusedLists.insert(change.href);
    }

    return false;
}

static SVAccountSync::Client Client(TDTask &task) noexcept
{
    // Before anything looks for them
    std::error_code ec;
    std::filesystem::create_directories(AccountsDir(), ec);

    return {
        .appId = Syncer::AppId,
        .content = "Reminders",
        .service = SVAccount::Reminders,
        .stored = []{ return RemoteCache::Accounts(); },
        .remove = [](const std::string &id){ RemoteCache::Remove(id); },
        .pending = Pending,
        .idle = [](const std::string &id){ SetSyncing(id, false); },
        .sync = Sync,
        .log = [&task](CZLogLevel level, const std::string &text){ task.log()(level, "{}", text); }
    };
}

Syncer::Syncer(TDTask &task, std::function<void()> onChanged) noexcept :
    m_onChanged(std::move(onChanged)), m_sync(Client(task)), m_monitor(AccountsDir(), [this](TDFileMonitor*){ filesChanged(); })
{}

void Syncer::filesChanged() noexcept
{
    if (m_onChanged)
        m_onChanged();

    // Reminders asks for it, or it changed something
    std::error_code ec;
    m_sync.filesChanged(std::filesystem::remove(SyncRequestPath(), ec));
}
