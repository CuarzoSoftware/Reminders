#include <Model/Reminder.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

namespace RM
{

const char *PriorityName(Priority p) noexcept
{
    static constexpr const char *names[] { "None", "Low", "Medium", "High" };
    return names[int(p)];
}

const char *PriorityMarks(Priority p) noexcept
{
    static constexpr const char *marks[] { "", "!", "!!", "!!!" };
    return marks[int(p)];
}

bool Reminder::overdue() const noexcept
{
    if (!due || completed)
        return false;

    return allDay ? DayNumber(DayOf(*due)) < DayNumber(Today()) : *due < Now();
}

std::string Fold(const std::string &text) noexcept
{
    std::string out;

    for (size_t i = 0; i < text.size(); i++)
    {
        const uint8_t c { uint8_t(text[i]) };

        // Latin letters with accents (U+00C0 - U+00FF)
        if (c == 0xC3 && i + 1 < text.size())
        {
            static constexpr const char *plain { "aaaaaaaceeeeiiiidnooooo*ouuuuyts" };
            const uint8_t next { uint8_t(text[++i]) };

            if (next >= 0x80 && next < 0xC0)
                out += plain[(next - 0x80) & 0x1F];
            continue;
        }

        out += c >= 'A' && c <= 'Z' ? char(c + 32) : char(c);
    }

    return out;
}

std::string Trim(const std::string &text) noexcept
{
    const size_t first { text.find_first_not_of(" \t\r\n") };
    return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

bool Matches(const Reminder &r, const std::string &folded) noexcept
{
    std::string all { r.title + "\n" + r.notes + "\n" + r.url };

    for (const std::string &tag : r.tags)
        all += "\n#" + tag;

    all = Fold(all);

    for (size_t i = 0; i < folded.size(); )
    {
        const size_t end { std::min(folded.find(' ', i), folded.size()) };

        if (all.find(folded.substr(i, end - i)) == std::string::npos)
            return false;

        i = end + 1;
    }

    return true;
}

std::vector<std::string> TakeTags(std::string &title) noexcept
{
    std::vector<std::string> tags;
    std::string out;

    for (size_t i = 0; i <= title.size(); )
    {
        const size_t end { std::min(title.find(' ', i), title.size()) };
        const std::string word { title.substr(i, end - i) };

        // Not numbers ("#1")
        if (word.size() > 1 && word[0] == '#' && word.find_first_not_of("0123456789#", 1) != std::string::npos)
        {
            const std::string tag { word.substr(1) };

            if (std::find(tags.begin(), tags.end(), tag) == tags.end())
                tags.push_back(tag);
        }
        else
            out += (out.empty() ? "" : " ") + word;

        i = end + 1;
    }

    if (!tags.empty())
        title = Trim(out);

    return tags;
}

std::string DueText(Time due, bool allDay) noexcept
{
    const Day day { DayOf(due) };
    const int64_t days { DayNumber(day) - DayNumber(Today()) };
    std::string out;

    if (days == 0)       out = "Today";
    else if (days == 1)  out = "Tomorrow";
    else if (days == -1) out = "Yesterday";
    else if (days > 1 && days < 7)
        out = WeekDayName(WeekDay(day));
    else
        out = day.y == Today().y ? std::string(WeekDayShort(WeekDay(day))) + ", " + MonthShort(day.m) + " " + std::to_string(day.d) : FormatDate(day);

    return allDay ? out : out + ", " + FormatTime(due);
}

std::optional<Time> AlertTime(const Reminder &r, int allDayMinutes) noexcept
{
    if (!r.due || r.completed)
        return std::nullopt;

    return r.allDay ? LocalTime(DayOf(*r.due), allDayMinutes) : *r.due;
}

/* ------------------------------------------- Repeat ------------------------------------------- */

namespace Repeat
{

static constexpr const char *WeekDays[7] { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };

using Parts = std::map<std::string, std::string>;

static std::vector<std::string> Split(const std::string &s, char by) noexcept
{
    std::vector<std::string> out { "" };

    for (const char c : s)
        if (c == by)
            out.emplace_back();
        else
            out.back() += c >= 'a' && c <= 'z' ? char(c - 32) : c;

    return out;
}

static Parts Read(const std::string &rule) noexcept
{
    Parts parts;

    for (const std::string &part : Split(rule, ';'))
        if (const size_t eq { part.find('=') }; eq != std::string::npos)
            parts[part.substr(0, eq)] = part.substr(eq + 1);

    return parts;
}

/// @p rule without @p name, and with it as @p value if it isn't empty.
static std::string With(const std::string &rule, const std::string &name, const std::string &value) noexcept
{
    std::string out;

    for (const std::string &part : Split(rule, ';'))
        if (!part.empty() && !part.starts_with(name + "="))
            out += (out.empty() ? "" : ";") + part;

    return value.empty() || out.empty() ? out : out + ";" + name + "=" + value;
}

const std::vector<Choice> &Choices() noexcept
{
    static const std::vector<Choice> choices {
        { "FREQ=HOURLY", "Hourly" },
        { "FREQ=DAILY", "Daily" },
        { "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR", "Weekdays" },
        { "FREQ=WEEKLY;BYDAY=SU,SA", "Weekends" },
        { "FREQ=WEEKLY", "Weekly" },
        { "FREQ=WEEKLY;INTERVAL=2", "Biweekly" },
        { "FREQ=MONTHLY", "Monthly" },
        { "FREQ=MONTHLY;INTERVAL=3", "Every 3 Months" },
        { "FREQ=MONTHLY;INTERVAL=6", "Every 6 Months" },
        { "FREQ=YEARLY", "Yearly" } };
    return choices;
}

int ChoiceOf(const std::string &rule, Time due) noexcept
{
    const Day day { DayOf(due) };

    // What says nothing (the same as not being there)
    const auto plain { [&day](Parts p){
        for (const char *name : { "UNTIL", "COUNT", "WKST" })
            p.erase(name);

        if (p["INTERVAL"] == "1" || p["INTERVAL"].empty()) p.erase("INTERVAL");
        if (p["FREQ"] == "WEEKLY" && p["BYDAY"] == WeekDays[WeekDay(day)]) p.erase("BYDAY");
        if (p["FREQ"] == "YEARLY" && p["BYMONTH"] == std::to_string(day.m)) p.erase("BYMONTH");
        if (p["BYMONTHDAY"] == std::to_string(day.d)) p.erase("BYMONTHDAY");

        std::erase_if(p, [](const auto &x){ return x.second.empty(); });

        // In any order
        if (p.contains("BYDAY"))
        {
            auto days { Split(p["BYDAY"], ',') };
            std::sort(days.begin(), days.end());
            p["BYDAY"].clear();

            for (const std::string &d : days)
                p["BYDAY"] += d + ",";
        }

        return p;
    } };

    const Parts parts { plain(Read(rule)) };

    if (!parts.empty())
        for (size_t i = 0; i < Choices().size(); i++)
            if (plain(Read(Choices()[i].rule)) == parts)
                return int(i);

    return -1;
}

std::string Name(const std::string &rule, Time due) noexcept
{
    const int choice { ChoiceOf(rule, due) };
    return rule.empty() ? "" : choice < 0 ? "Custom" : Choices()[size_t(choice)].title;
}

std::optional<Day> Until(const std::string &rule) noexcept
{
    const std::string until { Read(rule)["UNTIL"] };
    Day day;

    if (sscanf(until.c_str(), "%4d%2d%2d", &day.y, &day.m, &day.d) != 3 || day.m < 1 || day.m > 12 || day.d < 1 || day.d > 31)
        return std::nullopt;

    int h, m, s;

    // In UTC: the day here
    if (sscanf(until.c_str(), "%*8dT%2d%2d%2dZ", &h, &m, &s) == 3)
        return DayOf(DayNumber(day) * 86400 + h * 3600 + m * 60 + s);

    return day;
}

std::string WithUntil(const std::string &rule, const std::optional<Day> &until, bool allDay) noexcept
{
    const std::string open { With(With(rule, "UNTIL", ""), "COUNT", "") };

    if (!until)
        return open;

    char text[24];

    if (allDay)
        snprintf(text, sizeof(text), "%04d%02d%02d", until->y, until->m, until->d);
    else
    {
        // The end of that day here, in UTC
        const Time end { LocalTime(*until, 24 * 60) - 1 };
        const Day day { FromDayNumber(end / 86400) };
        const int second { int(end % 86400) };
        snprintf(text, sizeof(text), "%04d%02d%02dT%02d%02d%02dZ", day.y, day.m, day.d, second / 3600, second / 60 % 60, second % 60);
    }

    return With(open, "UNTIL", text);
}

/// The days of the month @p y @p m that @p parts ask for, in order.
static std::set<int> DaysOf(Parts &parts, int y, int m, int day) noexcept
{
    std::set<int> out;
    const int last { DaysInMonth(y, m) };

    if (const std::string &by { parts["BYDAY"] }; !by.empty())
    {
        for (const std::string &item : Split(by, ','))
        {
            if (item.size() < 2)
                continue;

            std::vector<int> days;

            for (int d = 1; d <= last; d++)
                if (item.compare(item.size() - 2, 2, WeekDays[WeekDay({ y, m, d })]) == 0)
                    days.push_back(d);

            const int nth { item.size() > 2 ? atoi(item.c_str()) : 0 };

            if (nth == 0)
                out.insert(days.begin(), days.end());
            else if (size_t(std::abs(nth)) <= days.size())
                out.insert(nth > 0 ? days[size_t(nth) - 1] : days[days.size() - size_t(-nth)]);
        }

        if (const int nth { atoi(parts["BYSETPOS"].c_str()) }; nth != 0)
        {
            const std::vector<int> days { out.begin(), out.end() };
            out.clear();

            if (size_t(std::abs(nth)) <= days.size())
                out.insert(nth > 0 ? days[size_t(nth) - 1] : days[days.size() - size_t(-nth)]);
        }

        return out;
    }

    for (const std::string &item : Split(parts["BYMONTHDAY"], ','))
        if (int d { item.empty() ? day : atoi(item.c_str()) }; d != 0)
            if (d = d < 0 ? last + 1 + d : d; d >= 1 && d <= last)
                out.insert(d);

    return out;
}

std::optional<Time> Next(std::string &rule, Time due, bool allDay, Time now) noexcept
{
    Parts parts { Read(rule) };
    const std::string freq { parts["FREQ"] };
    const int every { std::clamp(atoi(parts["INTERVAL"].c_str()), 1, 1000) };
    const std::optional<Day> until { Until(rule) };
    const bool counted { !parts["COUNT"].empty() };
    int left { atoi(parts["COUNT"].c_str()) };
    const Day first { DayOf(due) };
    const int minute { allDay ? 0 : MinuteOf(due) };
    const Time seconds { allDay ? 0 : ((due % 60) + 60) % 60 };
    const Time from { allDay ? LocalTime(DayOf(now)) : now + 1 };
    std::optional<Time> found;

    // One more time it's due. True: that's it (or there are no more)
    const auto take { [&](Time t){
        if (t <= due)
            return false;

        if ((until && DayNumber(DayOf(t)) > DayNumber(*until)) || (counted && --left < 1))
            return true;

        if (t < from)
            return false;

        found = t;
        return true;
    } };
    const auto takeDay { [&](const Day &day){ return take(LocalTime(day, minute) + seconds); } };

    if (freq == "HOURLY")
    {
        for (Time t { due + every * 3600 }; !take(t); )
        {
            // Not one by one through years
            if (const Time behind { (from - t) / (every * 3600) }; behind > 2 && !counted)
                t += (behind - 1) * every * 3600;
            else
                t += every * 3600;
        }
    }
    else if (freq == "DAILY")
    {
        const auto days { Split(parts["BYDAY"], ',') };
        int64_t n { DayNumber(first) + every };

        for (int guard = 0; guard < 100000; guard++, n += every)
            if (const Day day { FromDayNumber(n) }; days.front().empty() || std::find(days.begin(), days.end(), WeekDays[WeekDay(day)]) != days.end())
                if (takeDay(day))
                    break;
    }
    else if (freq == "WEEKLY")
    {
        const auto days { Split(parts["BYDAY"].empty() ? WeekDays[WeekDay(first)] : parts["BYDAY"], ',') };
        const int weekStart { parts["WKST"] == "SU" ? 0 : 1 };
        const int64_t week { DayNumber(WeekStart(first, weekStart)) };

        for (int64_t n { DayNumber(first) + 1 }; n < DayNumber(first) + 366 * 200; n++)
            if (const Day day { FromDayNumber(n) }; (DayNumber(WeekStart(day, weekStart)) - week) / 7 % every == 0 &&
                std::find(days.begin(), days.end(), WeekDays[WeekDay(day)]) != days.end())
                if (takeDay(day))
                    break;
    }
    else if (freq == "MONTHLY" || freq == "YEARLY")
    {
        const int step { freq == "YEARLY" ? every * 12 : every };
        bool done { false };

        for (int k = 0; k < 2400 && !done; k++)
        {
            const Day month { AddMonths({ first.y, first.m, 1 }, k * step) };

            for (const int d : DaysOf(parts, month.y, month.m, first.d))
                if ((done = takeDay({ month.y, month.m, d })))
                    break;
        }
    }

    if (found && counted)
        rule = With(rule, "COUNT", std::to_string(left));

    return found;
}

}

}
