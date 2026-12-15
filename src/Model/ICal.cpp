#include <Model/ICal.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace RM::ICal
{

/* ------------------------------------------- Text ------------------------------------------- */

struct Line
{
    std::string name;       ///< Upper case
    std::string params;     ///< As written, e.g. "TZID=America/Santiago;X=1"
    std::string value;

    /// The value of the parameter @p key (upper case), without quotes.
    std::string param(const std::string &key) const noexcept;
};

struct Component
{
    std::string name;       ///< Upper case
    std::vector<Line> lines;
    std::vector<Component> children;

    const Line *line(const char *lineName) const noexcept
    {
        for (const Line &l : lines)
            if (l.name == lineName)
                return &l;
        return nullptr;
    }

    std::string value(const char *lineName) const noexcept
    {
        const Line *l { line(lineName) };
        return l ? l->value : std::string();
    }

    void remove(const char *lineName) noexcept
    {
        std::erase_if(lines, [lineName](const Line &l){ return l.name == lineName; });
    }

    /// Replaces the first one in its place (and removes others), or adds it.
    void set(const char *lineName, const std::string &value, const std::string &params = "") noexcept
    {
        for (size_t i = 0; i < lines.size(); i++)
            if (lines[i].name == lineName)
            {
                lines[i].value = value;
                lines[i].params = params;

                for (size_t j = lines.size() - 1; j > i; j--)
                    if (lines[j].name == lineName)
                        lines.erase(lines.begin() + long(j));
                return;
            }

        lines.push_back({ lineName, params, value });
    }
};

static std::string Upper(std::string s) noexcept
{
    for (char &c : s)
        if (c >= 'a' && c <= 'z')
            c = char(c - 32);
    return s;
}

/// Splits @p s by @p by, not inside quotes.
static std::vector<std::string> Split(const std::string &s, char by) noexcept
{
    std::vector<std::string> out { "" };
    bool quoted { false };

    for (char c : s)
    {
        if (c == '"')
            quoted = !quoted;

        if (c == by && !quoted)
            out.emplace_back();
        else
            out.back() += c;
    }

    return out;
}

std::string Line::param(const std::string &key) const noexcept
{
    for (const std::string &p : Split(params, ';'))
    {
        const size_t eq { p.find('=') };

        if (eq == std::string::npos || Upper(p.substr(0, eq)) != key)
            continue;

        std::string v { p.substr(eq + 1) };
        std::erase(v, '"');
        return v;
    }

    return {};
}

static std::string UnescapeText(const std::string &s) noexcept
{
    std::string out;

    for (size_t i = 0; i < s.size(); i++)
    {
        if (s[i] != '\\' || i + 1 == s.size())
        {
            out += s[i];
            continue;
        }

        i++;
        out += s[i] == 'n' || s[i] == 'N' ? '\n' : s[i];
    }

    return out;
}

static std::string EscapeText(const std::string &s) noexcept
{
    std::string out;

    for (char c : s)
    {
        if (c == '\n')
            out += "\\n";
        else if (c == '\\' || c == ';' || c == ',')
            (out += '\\') += c;
        else if (c != '\r')
            out += c;
    }

    return out;
}

/// The top component (VCALENDAR) of @p ics, named "" if it isn't one.
static Component ReadComponents(const std::string &ics) noexcept
{
    // Lines, unfolded (one starting with a space continues the previous one)
    std::vector<std::string> lines;

    for (size_t i = 0; i < ics.size();)
    {
        size_t end { ics.find('\n', i) };

        if (end == std::string::npos)
            end = ics.size();

        std::string line { ics.substr(i, end - i) };
        i = end + 1;

        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        if (!line.empty() && (line[0] == ' ' || line[0] == '\t') && !lines.empty())
            lines.back() += line.substr(1);
        else if (!line.empty())
            lines.push_back(std::move(line));
    }

    std::vector<Component> open;

    for (const std::string &text : lines)
    {
        // name[;params]:value (a : in a quoted parameter isn't the one)
        size_t colon { std::string::npos };
        bool quoted { false };

        for (size_t i = 0; i < text.size(); i++)
        {
            if (text[i] == '"')
                quoted = !quoted;
            else if (text[i] == ':' && !quoted)
            {
                colon = i;
                break;
            }
        }

        if (colon == std::string::npos)
            continue;

        const std::string head { text.substr(0, colon) };
        const size_t semi { head.find(';') };
        Line line { Upper(head.substr(0, semi)), semi == std::string::npos ? "" : head.substr(semi + 1), text.substr(colon + 1) };

        if (line.name == "BEGIN")
        {
            if (open.size() > 16)
                return {};

            open.push_back({ Upper(line.value), {}, {} });
        }
        else if (line.name == "END")
        {
            if (open.empty() || open.back().name != Upper(line.value))
                return {};

            Component done { std::move(open.back()) };
            open.pop_back();

            if (open.empty())
                return done.name == "VCALENDAR" ? done : Component {};

            open.back().children.push_back(std::move(done));
        }
        else if (!open.empty())
            open.back().lines.push_back(std::move(line));
    }

    return {};
}

static void Write(const Component &c, std::string &out) noexcept
{
    // Lines of up to 75 bytes (never splitting an UTF-8 character)
    const auto fold { [&out](const std::string &line){
        size_t i { 0 }, width { 75 };

        while (line.size() - i > width)
        {
            size_t end { i + width };

            while (end > i + 1 && (uint8_t(line[end]) & 0xC0) == 0x80)
                end--;

            out.append(line, i, end - i);
            out += "\r\n ";
            i = end;
            width = 74;
        }

        out.append(line, i);
        out += "\r\n";
    } };

    fold("BEGIN:" + c.name);

    for (const Line &l : c.lines)
        fold(l.name + (l.params.empty() ? "" : ";" + l.params) + ":" + l.value);

    for (const Component &child : c.children)
        Write(child, out);

    fold("END:" + c.name);
}

/* ------------------------------------------- Times ------------------------------------------- */

using namespace std::chrono;

/// How a time is written.
struct Style
{
    enum Kind { Date, UTC, Zoned, Floating } kind { UTC };
    std::string tzid {};
};

/// The time zone @p tzid names ("America/Santiago", or ending in it as some apps write), nullptr: unknown.
static const time_zone *Zone(std::string tzid) noexcept
{
    try
    {
        const tzdb &db { get_tzdb() };

        while (!tzid.empty())
        {
            const auto known { [&tzid](const auto &z){ return z.name() == tzid; } };

            if (std::any_of(db.zones.begin(), db.zones.end(), known) || std::any_of(db.links.begin(), db.links.end(), known))
                return db.locate_zone(tzid);

            const size_t slash { tzid.find('/') };

            if (slash == std::string::npos)
                return nullptr;

            tzid = tzid.substr(slash + 1);
        }
    }
    catch (...) {}

    return nullptr;
}

/// The same, remembering the last one (events of a calendar are mostly in one).
static const time_zone *CachedZone(const std::string &tzid) noexcept
{
    static thread_local std::string lastId;
    static thread_local const time_zone *last { nullptr };

    if (tzid != lastId)
    {
        last = Zone(tzid);
        lastId = tzid;
    }

    return last;
}

static std::string LocalZoneName() noexcept
{
    try { return std::string(current_zone()->name()); }
    catch (...) { return {}; }
}

static bool ReadNumbers(const std::string &v, int &y, int &mo, int &d, int &h, int &mi, int &s) noexcept
{
    h = mi = s = 0;
    const int n { sscanf(v.c_str(), "%4d%2d%2dT%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) };
    return (n == 3 || n == 5 || n == 6) && mo >= 1 && mo <= 12 && d >= 1 && d <= DaysInMonth(y, mo) &&
           h >= 0 && h < 24 && mi >= 0 && mi < 60 && s >= 0 && s <= 60;
}

/// The time @p value (of a property with the parameters of @p line): dates are their local midnight.
static std::optional<Time> ReadTime(const std::string &value, const Line &line, Style *style = nullptr) noexcept
{
    int y, mo, d, h, mi, s;

    if (!ReadNumbers(value, y, mo, d, h, mi, s))
        return std::nullopt;

    const Day day { y, mo, d };

    if (value.find('T') == std::string::npos)
    {
        if (style)
            *style = { Style::Date };
        return LocalTime(day);
    }

    const Time wall { DayNumber(day) * 86400 + h * 3600 + mi * 60 + s };

    if (value.back() == 'Z')
    {
        if (style)
            *style = { Style::UTC };
        return wall;
    }

    const std::string tzid { line.param("TZID") };

    if (const time_zone *zone { tzid.empty() ? nullptr : CachedZone(tzid) })
    {
        if (style)
            *style = { Style::Zoned, tzid };

        try { return Time(zone->to_sys(local_seconds { seconds { wall } }, choose::earliest).time_since_epoch().count()); }
        catch (...) {}
    }

    if (style)
        *style = { Style::Floating };
    return LocalTime(day, h * 60 + mi) + s;
}

static std::string DateText(const Day &day) noexcept
{
    char out[24];
    snprintf(out, sizeof(out), "%04d%02d%02d", day.y, day.m, day.d);
    return out;
}

/// Seconds since the epoch, taken as a wall clock time.
static std::string WallText(Time wall) noexcept
{
    const int64_t number { wall >= 0 ? wall / 86400 : -((-wall + 86399) / 86400) };
    const int second { int(wall - number * 86400) };
    char out[16];
    snprintf(out, sizeof(out), "T%02d%02d%02d", second / 3600, second / 60 % 60, second % 60);
    return DateText(FromDayNumber(number)) + out;
}

static std::string TimeText(Time time, const Style &style) noexcept
{
    switch (style.kind)
    {
    case Style::Date:
        return DateText(DayOf(time));
    case Style::Zoned:
        if (const time_zone *zone { CachedZone(style.tzid) })
            return WallText(zone->to_local(sys_seconds { seconds { time } }).time_since_epoch().count());
        break;
    case Style::Floating:
    {
        const Day day { DayOf(time) };
        return WallText(DayNumber(day) * 86400 + MinuteOf(time) * 60);
    }
    default:
        break;
    }

    return WallText(time) + "Z";
}

static std::string TimeParams(const Style &style) noexcept
{
    if (style.kind == Style::Date)
        return "VALUE=DATE";

    if (style.kind == Style::Zoned)
        return "TZID=" + (style.tzid.find_first_of(":;,") == std::string::npos ? style.tzid : "\"" + style.tzid + "\"");

    return {};
}

/// Seconds of "-P1DT2H30M".
static std::optional<Time> ReadDuration(const std::string &v) noexcept
{
    size_t i { 0 };
    Time sign { 1 }, total { 0 };

    if (i < v.size() && (v[i] == '-' || v[i] == '+'))
        sign = v[i++] == '-' ? -1 : 1;

    if (i >= v.size() || v[i++] != 'P')
        return std::nullopt;

    while (i < v.size())
    {
        if (v[i] == 'T')
        {
            i++;
            continue;
        }

        Time n { 0 };
        const size_t digits { i };

        while (i < v.size() && v[i] >= '0' && v[i] <= '9' && n < 100000000)
            n = n * 10 + (v[i++] - '0');

        if (i == digits || i >= v.size())
            return std::nullopt;

        switch (v[i++])
        {
        case 'W': total += n * 7 * 86400; break;
        case 'D': total += n * 86400; break;
        case 'H': total += n * 3600; break;
        case 'M': total += n * 60; break;
        case 'S': total += n; break;
        default: return std::nullopt;
        }
    }

    return sign * total;
}

static std::string OffsetText(seconds offset) noexcept
{
    const long n { std::labs(long(offset.count())) };
    char out[16];
    snprintf(out, sizeof(out), "%c%02ld%02ld", offset.count() < 0 ? '-' : '+', n / 3600 % 100, n / 60 % 60);
    return out;
}

/// The definition of @p tzid for events from @p from: its changes from then on (apps know the zone by its name anyway).
static Component TimeZone(const std::string &tzid, Time from) noexcept
{
    Component out { "VTIMEZONE", { { "TZID", "", tzid } }, {} };
    const time_zone *zone { CachedZone(tzid) };

    if (!zone)
        return out;

    const sys_seconds begin { seconds { from - 366 * 86400 } };
    const sys_seconds end { begin + days { 3660 } };
    sys_info info { zone->get_info(begin) };
    seconds before { info.offset };
    std::string start { "19700101T000000" };

    for (int guard = 0; guard < 64; guard++)
    {
        out.children.push_back({ info.save != minutes { 0 } ? "DAYLIGHT" : "STANDARD", {
            { "DTSTART", "", start },
            { "TZOFFSETFROM", "", OffsetText(before) },
            { "TZOFFSETTO", "", OffsetText(info.offset) },
            { "TZNAME", "", info.abbrev } }, {} });

        if (info.end >= end)
            break;

        // Local times of changes are told in the offset before them
        before = info.offset;
        start = WallText((info.end + before).time_since_epoch().count());
        info = zone->get_info(info.end);
    }

    return out;
}


/* ------------------------------------------ Reminders ------------------------------------------ */

// No property says it: other apps keep it, but don't show it
static constexpr const char *FlagProperty { "X-CUARZO-FLAGGED" };
static constexpr const char *OrderProperty { "X-APPLE-SORT-ORDER" }; // Apple's and Nextcloud's

// Without it, reminders are in the order they were created: seconds since 2001, as Apple's
static constexpr Time OrderEpoch { 978307200 };

/// The one of @p top: the first VTODO that isn't a changed occurrence.
static Component *Find(Component &top) noexcept
{
    for (Component &c : top.children)
        if (c.name == "VTODO" && !c.line("RECURRENCE-ID"))
            return &c;

    return nullptr;
}

struct Read
{
    Reminder reminder;
    Style style;                        ///< Of its due date
    std::optional<Time> start;          ///< DTSTART
};

static std::vector<std::string> ReadTags(const Component &c) noexcept
{
    std::vector<std::string> out;

    for (const Line &l : c.lines)
    {
        if (l.name != "CATEGORIES")
            continue;

        // By commas, not escaped ones
        std::string tag;
        const auto add { [&]{
            tag = UnescapeText(tag);

            if (!tag.empty() && std::find(out.begin(), out.end(), tag) == out.end())
                out.push_back(tag);

            tag.clear();
        } };

        for (size_t i = 0; i < l.value.size(); i++)
            if (l.value[i] == '\\' && i + 1 < l.value.size())
            {
                tag += l.value[i];
                tag += l.value[++i];
            }
            else if (l.value[i] == ',')
                add();
            else
                tag += l.value[i];

        add();
    }

    return out;
}

/// The reminder this one is a subtask of.
static bool IsParent(const Line &l) noexcept
{
    const std::string type { Upper(l.param("RELTYPE")) };
    return l.name == "RELATED-TO" && (type.empty() || type == "PARENT");
}

static Read ReadTodo(const Component &c) noexcept
{
    Read out;
    Reminder &r { out.reminder };
    r.uid = c.value("UID");
    r.title = UnescapeText(c.value("SUMMARY"));
    r.notes = UnescapeText(c.value("DESCRIPTION"));
    r.url = c.value("URL");
    r.rule = c.value("RRULE");
    r.tags = ReadTags(c);
    r.flagged = c.value(FlagProperty) == "1";

    if (const Line *l { c.line("DTSTART") })
        out.start = ReadTime(l->value, *l, &out.style);

    if (const Line *l { c.line("DUE") })
        r.due = ReadTime(l->value, *l, &out.style);
    else if (const auto duration { ReadDuration(c.value("DURATION")) }; duration && out.start)
        r.due = *out.start + *duration;

    r.allDay = !r.due || out.style.kind == Style::Date;

    if (!r.due)
        r.rule.clear(); // Nothing to repeat from

    const int priority { atoi(c.value("PRIORITY").c_str()) };
    r.priority = priority <= 0 ? Priority::None : priority < 5 ? Priority::High : priority == 5 ? Priority::Medium : Priority::Low;

    for (const Line &l : c.lines)
        if (IsParent(l))
        {
            r.parent = UnescapeText(l.value);
            break;
        }

    const auto time { [&c](const char *name) -> std::optional<Time> {
        const Line *l { c.line(name) };
        return l ? ReadTime(l->value, *l) : std::nullopt;
    } };

    r.created = time("CREATED").value_or(time("DTSTAMP").value_or(0));

    if (Upper(c.value("STATUS")) == "COMPLETED" || c.line("COMPLETED") || c.value("PERCENT-COMPLETE") == "100")
        r.completed = time("COMPLETED").value_or(time("LAST-MODIFIED").value_or(r.created));

    const std::string order { c.value(OrderProperty) };
    r.order = order.empty() ? r.created - OrderEpoch : strtoll(order.c_str(), nullptr, 10);
    return out;
}

std::optional<Reminder> Parse(const std::string &ics, const std::string &id, const std::string &list) noexcept
{
    Component top { ReadComponents(ics) };
    const Component *todo { Find(top) };

    if (!todo)
        return std::nullopt;

    Reminder r { ReadTodo(*todo).reminder };
    r.id = id;
    r.list = list;
    return r;
}

static void AddZone(Component &top, const Style &style, Time from) noexcept
{
    if (style.kind != Style::Zoned)
        return;

    for (const Component &c : top.children)
        if (c.name == "VTIMEZONE" && c.value("TZID") == style.tzid)
            return;

    top.children.insert(top.children.begin(), TimeZone(style.tzid, from));
}

/// Writes when it's due: @p old is how it was.
static void WriteDue(Component &c, const Reminder &r, const Read &old, Style &style) noexcept
{
    // Alarms at a date and the ones at its time follow it. Others (an hour before...) stay
    std::erase_if(c.children, [](const Component &a){
        const Line *trigger { a.name == "VALARM" ? a.line("TRIGGER") : nullptr };

        if (!trigger)
            return false;

        const auto offset { ReadDuration(trigger->value) };
        return !offset || *offset == 0;
    });

    for (const char *name : { "DUE", "DTSTART", "DURATION" })
        c.remove(name);

    if (!r.due)
    {
        std::erase_if(c.children, [](const Component &a){ return a.name == "VALARM"; }); // Nothing to be before of
        return;
    }

    // In the zone it was
    if (r.allDay)
        style = { Style::Date };
    else if (style.kind == Style::Date || !old.reminder.due)
    {
        const std::string zone { LocalZoneName() };
        style = !zone.empty() && CachedZone(zone) ? Style { Style::Zoned, zone } : Style { Style::UTC };
    }

    c.set("DUE", TimeText(*r.due, style), TimeParams(style));

    // As long before as it was. Repeating ones need one
    if (old.start && old.reminder.due && *old.start < *old.reminder.due)
        c.set("DTSTART", TimeText(*r.due - (*old.reminder.due - *old.start), style), TimeParams(style));
    else if (old.start || !r.rule.empty())
        c.set("DTSTART", TimeText(*r.due, style), TimeParams(style));

    if (!r.allDay)
        c.children.push_back({ "VALARM", {
            { "ACTION", "", "DISPLAY" },
            { "DESCRIPTION", "", "Reminder" },
            { "TRIGGER", "RELATED=END", "PT0S" } }, {} });
}

std::string Update(const std::string &ics, const Reminder &r) noexcept
{
    Component top { ReadComponents(ics) };

    if (top.name.empty() || !Find(top))
        top = { "VCALENDAR", { { "VERSION", "", "2.0" }, { "PRODID", "", "-//Cuarzo//Reminders//EN" }, { "CALSCALE", "", "GREGORIAN" } },
                { { "VTODO", { { "UID", "", r.uid }, { "CREATED", "", TimeText(r.created ? r.created : Now(), { Style::UTC }) } }, {} } } };

    Component &c { *Find(top) };
    const Read old { ReadTodo(c) };
    const Reminder &o { old.reminder };
    const std::string now { TimeText(Now(), { Style::UTC }) };
    Style style { old.style };

    const auto set { [&c](const char *name, const std::string &value){
        if (value.empty())
            c.remove(name);
        else
            c.set(name, value);
    } };

    if (r.title != o.title)  set("SUMMARY", EscapeText(r.title));
    if (r.notes != o.notes)  set("DESCRIPTION", EscapeText(r.notes));
    if (r.url != o.url)      set("URL", r.url);

    if (r.due != o.due || (r.due && r.allDay != o.allDay))
        WriteDue(c, r, old, style);
    else if (!r.rule.empty() && !c.line("DTSTART"))
        if (const Line *due { c.line("DUE") })
            c.set("DTSTART", std::string(due->value), std::string(due->params));

    if (r.rule != o.rule)
        set("RRULE", r.rule);

    if (r.priority != o.priority)
        set("PRIORITY", r.priority == Priority::None ? "" : r.priority == Priority::High ? "1" : r.priority == Priority::Medium ? "5" : "9");

    if (r.flagged != o.flagged)
        set(FlagProperty, r.flagged ? "1" : "");

    if (r.order != o.order)
        c.set(OrderProperty, std::to_string(r.order));

    if (r.tags != o.tags)
    {
        std::string tags;

        for (const std::string &tag : r.tags)
            tags += (tags.empty() ? "" : ",") + EscapeText(tag);

        set("CATEGORIES", tags);
    }

    if (r.parent != o.parent)
    {
        std::erase_if(c.lines, IsParent);

        if (!r.parent.empty())
            c.lines.push_back({ "RELATED-TO", "", EscapeText(r.parent) });
    }

    if (r.completed != o.completed)
    {
        if (r.completed)
        {
            c.set("STATUS", "COMPLETED");
            c.set("COMPLETED", TimeText(*r.completed, { Style::UTC }));
            c.set("PERCENT-COMPLETE", "100");
        }
        else
        {
            c.set("STATUS", "NEEDS-ACTION");
            c.remove("COMPLETED");
            c.remove("PERCENT-COMPLETE");
        }
    }

    c.set("DTSTAMP", now);
    c.set("LAST-MODIFIED", now);

    if (!ics.empty())
        c.set("SEQUENCE", std::to_string(atoi(c.value("SEQUENCE").c_str()) + 1));

    if (r.due)
        AddZone(top, style, *r.due);

    std::string out;
    Write(top, out);
    return out;
}

std::string Copy(const std::string &ics, const std::string &uid) noexcept
{
    Component top { ReadComponents(ics) };
    Component *found { Find(top) };

    if (!found)
        return {};

    Component c { *found };
    std::erase_if(top.children, [](const Component &o){ return o.name == "VTODO"; });

    for (const char *name : { "SEQUENCE", "ORGANIZER", "ATTENDEE" })
        c.remove(name);

    c.set("UID", uid);
    top.children.push_back(std::move(c));

    std::string out;
    Write(top, out);
    return out;
}

}
