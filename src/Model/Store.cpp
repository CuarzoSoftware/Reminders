#include <Model/Store.h>
#include <Model/ICal.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>
#include <fcntl.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace RM
{

/* ------------------------------------------- Helpers ------------------------------------------- */

std::string NewUid() noexcept
{
    // A random UUID
    std::random_device random;
    unsigned char b[16];

    for (size_t i = 0; i < sizeof(b); i += 4)
    {
        const uint32_t v { random() };
        std::copy_n(reinterpret_cast<const unsigned char*>(&v), 4, b + i);
    }

    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    char out[40];
    snprintf(out, sizeof(out), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return out;
}

bool WriteFile(const fs::path &path, const std::string &data) noexcept
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);

    // Written aside, then renamed over it: never seen half written
    const fs::path temp { path.parent_path() / ("." + path.filename().string() + "." + std::to_string(getpid())) };
    const int fd { open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) };

    if (fd < 0)
        return false;

    bool ok { true };

    for (size_t done = 0; ok && done < data.size(); )
    {
        const ssize_t n { ::write(fd, data.data() + done, data.size() - done) };

        if (n > 0)
            done += size_t(n);
        else if (n == 0 || errno != EINTR)
            ok = false;
    }

    ok = fsync(fd) == 0 && ok;
    close(fd);
    ok = ok && ::rename(temp.c_str(), path.c_str()) == 0;

    if (!ok)
        ::unlink(temp.c_str());

    return ok;
}

std::string ReadFile(const fs::path &path) noexcept
{
    std::ifstream in { path, std::ios::binary };
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string EscapeLine(std::string_view s) noexcept
{
    std::string out;
    out.reserve(s.size());

    for (const char c : s)
        if (c == '\\')      out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else                out += c;

    return out;
}

std::string UnescapeLine(std::string_view s) noexcept
{
    std::string out;
    out.reserve(s.size());

    for (size_t i = 0; i < s.size(); i++)
        if (s[i] == '\\' && i + 1 < s.size())
        {
            const char c { s[++i] };
            out += c == 'n' ? '\n' : c == 'r' ? '\r' : c;
        }
        else
            out += s[i];

    return out;
}

bool ReadSections(const fs::path &path, const std::function<void(const std::string&)> &begin,
                  const std::function<void(const std::string&, const std::string&)> &value) noexcept
{
    std::ifstream in { path };

    if (!in)
        return false;

    for (std::string line; std::getline(in, line); )
    {
        if (line.empty() || line[0] == '#')
            continue;

        if (line[0] == '[' && line.back() == ']')
            begin(line.substr(1, line.size() - 2));
        else if (const size_t eq { line.find('=') }; eq != std::string::npos)
            value(line.substr(0, eq), UnescapeLine(std::string_view(line).substr(eq + 1)));
    }

    return true;
}

std::string Count(size_t n, const std::string &one, const std::string &several) noexcept
{
    return std::to_string(n) + " " + (n == 1 ? one : several);
}

std::string ColorText(uint32_t color) noexcept
{
    char out[8];
    snprintf(out, sizeof(out), "#%06X", color & 0xFFFFFF);
    return out;
}

uint32_t ColorOf(const std::string &text) noexcept
{
    return text.size() >= 7 && text[0] == '#' ? 0xFF000000 | uint32_t(strtoul(text.substr(1, 6).c_str(), nullptr, 16)) : List {}.color;
}

const char *SortName(Sort sort) noexcept
{
    static constexpr const char *names[] { "Manual", "Due Date", "Creation Date", "Priority", "Title" };
    return names[int(sort)];
}

/* -------------------------------------------- Files -------------------------------------------- */

fs::path Store::Dir() noexcept
{
    if (const char *dir { getenv("CZ_REMINDERS_DIR") }; dir && dir[0] == '/')
        return dir;

    if (const char *data { getenv("XDG_DATA_HOME") }; data && data[0] == '/')
        return fs::path(data) / "cz-reminders";

    const char *home { getenv("HOME") };
    return fs::path(home ? home : "/") / ".local" / "share" / "cz-reminders";
}

void Store::load() noexcept
{
    std::erase_if(resources, [](const auto &r){ return r.second.account.empty(); });
    std::erase_if(reminders, [this](const Reminder &r){ return !resources.contains(r.id); });
    std::erase_if(lists, [](const List &l){ return l.account.empty(); });

    std::vector<List> local;
    std::string section, id;
    Resource resource;
    const auto flush { [&]{
        if (!id.empty())
            set(id, std::move(resource));

        id.clear();
        resource = {};
    } };

    const bool there { ReadSections(LocalPath(), [&](const std::string &name){
        flush();
        section = name;

        if (section == "list")
            local.emplace_back();
    }, [&](const std::string &key, const std::string &value){
        if (section == "list")
        {
            List &l { local.back() };

            if (key == "id")         l.id = value;
            else if (key == "name")  l.name = value;
            else if (key == "color") l.color = ColorOf(value);
        }
        else if (section == "reminder")
        {
            if (key == "id")         id = value;
            else if (key == "list")  resource.list = value;
            else if (key == "ics")   resource.ics = std::make_shared<const std::string>(value);
        }
    }) };

    flush();
    std::erase_if(local, [](const List &l){ return l.id.empty(); });

    // The first time
    if (!there)
        local.push_back({ "local-list:" + NewUid(), "", "Reminders", List {}.color, false });

    lists.insert(lists.begin(), local.begin(), local.end());

    settings = {};
    ReadSections(Dir() / "settings.conf", [](const std::string &){}, [&](const std::string &key, const std::string &value){
        const size_t space { value.find(' ') };
        const std::string first { value.substr(0, space) }, rest { space == std::string::npos ? "" : value.substr(space + 1) };

        if (key == "icon")                settings.icons[rest] = first;
        else if (key == "pinned")         settings.pinned.push_back(value);
        else if (key == "show-completed") settings.showCompleted.insert(value);
        else if (key == "sort")           settings.sort[rest] = Sort(std::clamp(atoi(first.c_str()), 0, int(Sort::Title)));
        else if (key == "default-list")   settings.defaultList = value;
        else if (key == "all-day-alerts") settings.allDayMinutes = std::clamp(atoi(value.c_str()), 0, 24 * 60 - 1);
    });
}

bool Store::saveLocal() const noexcept
{
    std::string out { "# Cuarzo Reminders: the lists on this computer\n" };

    for (const List &l : lists)
        if (l.account.empty())
            out += "\n[list]\nid=" + EscapeLine(l.id) + "\nname=" + EscapeLine(l.name) + "\ncolor=" + ColorText(l.color) + "\n";

    for (const auto &[id, r] : resources)
        if (r.account.empty() && r.ics)
            out += "\n[reminder]\nid=" + EscapeLine(id) + "\nlist=" + EscapeLine(r.list) + "\nics=" + EscapeLine(*r.ics) + "\n";

    return WriteFile(LocalPath(), out);
}

bool Store::saveSettings() const noexcept
{
    std::string out { "# Cuarzo Reminders\n[settings]\nall-day-alerts=" + std::to_string(settings.allDayMinutes) + "\n" };

    if (settings.defaultList)
        out += "default-list=" + EscapeLine(*settings.defaultList) + "\n";

    for (const auto &[id, icon] : settings.icons)
        out += "icon=" + icon + " " + EscapeLine(id) + "\n";

    for (const std::string &id : settings.pinned)
        out += "pinned=" + EscapeLine(id) + "\n";

    for (const std::string &key : settings.showCompleted)
        out += "show-completed=" + EscapeLine(key) + "\n";

    for (const auto &[key, sort] : settings.sort)
        out += "sort=" + std::to_string(int(sort)) + " " + EscapeLine(key) + "\n";

    return WriteFile(Dir() / "settings.conf", out);
}

/* ------------------------------------------- Contents ------------------------------------------- */

template <class T>
static T *Find(std::vector<T> &all, const std::string &id) noexcept
{
    const auto it { std::find_if(all.begin(), all.end(), [&id](const T &x){ return x.id == id; }) };
    return it == all.end() ? nullptr : &*it;
}

Reminder *Store::reminder(const std::string &id) noexcept { return Find(reminders, id); }
List *Store::list(const std::string &id) noexcept { return Find(lists, id); }
const Reminder *Store::reminder(const std::string &id) const noexcept { return Find(const_cast<Store*>(this)->reminders, id); }
const List *Store::list(const std::string &id) const noexcept { return Find(const_cast<Store*>(this)->lists, id); }

bool Store::editable(const std::string &id) const noexcept
{
    const Reminder *r { reminder(id) };
    const List *l { r ? list(r->list) : nullptr };
    return l && !l->readOnly;
}

std::vector<const Reminder*> Store::subtasks(const Reminder &of) const noexcept
{
    std::vector<const Reminder*> out;

    for (const Reminder &r : reminders)
        if (!r.parent.empty() && r.parent == of.uid && r.list == of.list && r.id != of.id)
            out.push_back(&r);

    return out;
}

const Reminder *Store::parentOf(const Reminder &r) const noexcept
{
    if (!r.parent.empty())
        for (const Reminder &o : reminders)
            if (o.uid == r.parent && o.list == r.list && o.id != r.id)
                return &o;

    return nullptr;
}

std::string Store::defaultList() const noexcept
{
    if (const List *l { settings.defaultList ? list(*settings.defaultList) : nullptr }; l && !l->readOnly)
        return l->id;

    for (const List &l : lists)
        if (!l.readOnly)
            return l.id;

    return {};
}

Reminder &Store::add(const std::string &listId, Reminder r) noexcept
{
    const List *l { list(listId) };
    r.list = listId;
    r.uid = NewUid();
    r.id = l && !l->account.empty() ? l->id + r.uid + ".ics" : "local:" + r.uid;
    r.created = Now();
    r.order = r.created - 978307200; // What others take for ones without a place

    for (const Reminder &o : reminders)
        if (o.list == listId)
            r.order = std::max(r.order, o.order + 1);

    resources[r.id] = { l ? l->account : std::string(), listId, {}, {} };
    reminders.push_back(std::move(r));
    return reminders.back();
}

List &Store::addList(const std::string &account, const std::string &name, uint32_t color) noexcept
{
    const auto home { homes.find(account) };
    const bool remote { !account.empty() && home != homes.end() && !home->second.empty() };
    List l;
    l.account = remote ? account : std::string();
    l.id = remote ? home->second + (home->second.ends_with('/') ? "" : "/") + NewUid() + "/" : "local-list:" + NewUid();
    l.name = name;
    l.color = color;
    lists.push_back(std::move(l));
    return lists.back();
}

void Store::remove(const std::string &id) noexcept
{
    std::set<std::string> gone { id };

    if (const Reminder *r { reminder(id) })
        for (const Reminder *child : subtasks(*r))
            gone.insert(child->id);

    std::erase_if(reminders, [&gone](const Reminder &r){ return gone.contains(r.id); });
    std::erase_if(resources, [&gone](const auto &r){ return gone.contains(r.first); });
}

void Store::removeList(const std::string &id) noexcept
{
    std::erase_if(reminders, [&id](const Reminder &r){ return r.list == id; });
    std::erase_if(resources, [&id](const auto &r){ return r.second.list == id; });
    std::erase_if(lists, [&id](const List &l){ return l.id == id; });
}

void Store::complete(const std::string &id, bool completed) noexcept
{
    Reminder *r { reminder(id) };

    if (!r || bool(r->completed) == completed)
        return;

    if (!completed)
    {
        r->completed.reset();
        return;
    }

    const Time now { Now() };

    if (!r->rule.empty() && r->due)
    {
        std::string rule { r->rule };

        if (const auto next { Repeat::Next(rule, *r->due, r->allDay, now) })
        {
            // What was done, kept as another one
            Reminder done { *r };
            r->due = next;
            r->rule = rule;
            done.rule.clear();
            done.completed = now;
            const auto resource { resources.find(id) };
            const Text ics { resource == resources.end() ? nullptr : resource->second.ics };
            const int64_t order { done.order };
            Reminder &copy { add(done.list, std::move(done)) }; // r isn't valid from here on
            copy.order = order;

            if (ics)
                if (std::string text { ICal::Copy(*ics, copy.uid) }; !text.empty())
                    resources[copy.id].ics = std::make_shared<const std::string>(std::move(text)); // What write() starts from

            return;
        }
    }

    r->completed = now;

    // Their ids: completing one that repeats adds another
    std::vector<std::string> children;

    for (const Reminder *child : subtasks(*r))
        children.push_back(child->id);

    for (const std::string &child : children)
        complete(child, true);
}

std::string Store::move(const std::string &id, const std::string &to) noexcept
{
    const Reminder *found { reminder(id) };

    if (!found || found->list == to || !list(to))
        return id;

    std::vector<Reminder> all { *found };

    for (const Reminder *child : subtasks(*found))
        all.push_back(*child);

    all.front().parent.clear();
    std::string parent, newId;

    for (const Reminder &was : all)
    {
        const auto resource { resources.find(was.id) };
        const Text ics { resource == resources.end() ? nullptr : resource->second.ics };
        Reminder &r { add(to, was) };
        r.created = was.created;
        r.parent = parent;

        if (ics)
            if (std::string text { ICal::Copy(*ics, r.uid) }; !text.empty())
                resources[r.id].ics = std::make_shared<const std::string>(std::move(text));

        if (newId.empty())
        {
            newId = r.id;
            parent = r.uid;
        }
    }

    remove(id);
    return newId;
}

void Store::place(const std::vector<std::string> &ids, const std::string &before) noexcept
{
    const Reminder *first { ids.empty() ? nullptr : reminder(ids.front()) };

    if (!first)
        return;

    std::vector<Reminder*> moved, others;

    for (const std::string &id : ids)
        if (Reminder *r { reminder(id) }; r && r->list == first->list)
            moved.push_back(r);

    for (Reminder &r : reminders)
        if (r.list == first->list && std::find(moved.begin(), moved.end(), &r) == moved.end())
            others.push_back(&r);

    std::sort(others.begin(), others.end(), [](const Reminder *a, const Reminder *b){ return a->order != b->order ? a->order < b->order : a->id < b->id; });
    const auto at { std::find_if(others.begin(), others.end(), [&before](const Reminder *r){ return r->id == before; }) };
    const size_t index { size_t(at - others.begin()) };
    const int64_t n { int64_t(moved.size()) };

    // In the room there is between the ones around, so only these change
    if (index == others.size())
    {
        const int64_t last { others.empty() ? 0 : others.back()->order };

        for (int64_t i = 0; i < n; i++)
            moved[size_t(i)]->order = last + i + 1;
        return;
    }

    const int64_t next { others[index]->order };
    const int64_t previous { index == 0 ? next - n * 16 - 1 : others[index - 1]->order };

    if (next - previous > n)
    {
        for (int64_t i = 0; i < n; i++)
            moved[size_t(i)]->order = previous + (next - previous) * (i + 1) / (n + 1);
        return;
    }

    // There's none: the ones after them go further, until there is
    int64_t order { previous };

    for (Reminder *r : moved)
        r->order = ++order;

    for (size_t i = index; i < others.size() && others[i]->order <= order; i++)
        others[i]->order = ++order;
}

void Store::set(const std::string &id, Resource resource) noexcept
{
    if (resources.contains(id))
        std::erase_if(reminders, [&id](const Reminder &r){ return r.id == id; });

    auto r { resource.ics ? ICal::Parse(*resource.ics, id, resource.list) : std::nullopt };

    if (!r)
    {
        resources.erase(id);
        return;
    }

    reminders.push_back(std::move(*r));
    resources[id] = std::move(resource);
}

Store::Changes Store::write(const Store &before) noexcept
{
    Changes changed;
    std::map<std::string, const Reminder*> old; // Not to look through all of them for each

    for (const Reminder &r : before.reminders)
        old[r.id] = &r;

    const auto was { [&before](const std::string &id) -> std::optional<Resource> {
        const auto it { before.resources.find(id) };
        return it == before.resources.end() ? std::nullopt : std::optional(it->second);
    } };

    for (Reminder &r : reminders)
        if (const auto it { old.find(r.id) }; it == old.end() || !(*it->second == r))
        {
            Resource &resource { resources[r.id] };
            resource.ics = std::make_shared<const std::string>(ICal::Update(resource.ics ? *resource.ics : std::string(), r));
            changed.reminders[r.id] = was(r.id);
        }

    for (const auto &[id, r] : before.resources)
        if (!resources.contains(id))
            changed.reminders[id] = r;

    for (const List &l : lists)
        if (const List *o { before.list(l.id) }; !o || !(*o == l))
            changed.lists[l.id] = o ? std::optional(*o) : std::nullopt;

    for (const List &l : before.lists)
        if (!list(l.id))
            changed.lists[l.id] = l;

    return changed;
}

}
