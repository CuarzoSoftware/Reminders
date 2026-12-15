#include <Model/Date.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>

namespace RM
{

// Howard Hinnant's days_from_civil / civil_from_days
int64_t DayNumber(const Day &day) noexcept
{
    const int64_t y { int64_t(day.y) - (day.m <= 2 ? 1 : 0) };
    const int64_t era { (y >= 0 ? y : y - 399) / 400 };
    const int64_t yoe { y - era * 400 };
    const int64_t mp { (day.m + 9) % 12 };
    const int64_t doy { (153 * mp + 2) / 5 + day.d - 1 };
    const int64_t doe { yoe * 365 + yoe / 4 - yoe / 100 + doy };
    return era * 146097 + doe - 719468;
}

Day FromDayNumber(int64_t z) noexcept
{
    z += 719468;
    const int64_t era { (z >= 0 ? z : z - 146096) / 146097 };
    const int64_t doe { z - era * 146097 };
    const int64_t yoe { (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365 };
    const int64_t y { yoe + era * 400 };
    const int64_t doy { doe - (365 * yoe + yoe / 4 - yoe / 100) };
    const int64_t mp { (5 * doy + 2) / 153 };
    const int64_t d { doy - (153 * mp + 2) / 5 + 1 };
    const int64_t m { mp < 10 ? mp + 3 : mp - 9 };
    return { int(y + (m <= 2 ? 1 : 0)), int(m), int(d) };
}

bool IsLeapYear(int y) noexcept
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

int DaysInMonth(int y, int m) noexcept
{
    static constexpr int days[] { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2 && IsLeapYear(y) ? 29 : days[std::clamp(m, 1, 12) - 1];
}

Day AddMonths(const Day &day, int months) noexcept
{
    int total { day.y * 12 + (day.m - 1) + months };
    Day out;
    out.y = total >= 0 ? total / 12 : (total - 11) / 12;
    out.m = total - out.y * 12 + 1;
    out.d = std::min(day.d, DaysInMonth(out.y, out.m));
    return out;
}

int WeekDay(const Day &day) noexcept
{
    const int64_t n { DayNumber(day) };
    return int(((n + 4) % 7 + 7) % 7); // 1970-01-01 was a Thursday
}

Time LocalTime(const Day &day, int minutes) noexcept
{
    // Whole days first (minutes may span several), then the time of that day
    const Day d { AddDays(day, minutes >= 0 ? minutes / 1440 : -((-minutes + 1439) / 1440)) };
    const int rest { minutes - int(DayNumber(d) - DayNumber(day)) * 1440 };
    tm t {};
    t.tm_year = d.y - 1900;
    t.tm_mon = d.m - 1;
    t.tm_mday = d.d;
    t.tm_hour = rest / 60;
    t.tm_min = rest % 60;
    t.tm_isdst = -1;
    return Time(mktime(&t));
}

Day DayOf(Time time) noexcept
{
    const time_t t { time_t(time) };
    tm local {};
    localtime_r(&t, &local);
    return { local.tm_year + 1900, local.tm_mon + 1, local.tm_mday };
}

int MinuteOf(Time time) noexcept
{
    const time_t t { time_t(time) };
    tm local {};
    localtime_r(&t, &local);
    return local.tm_hour * 60 + local.tm_min;
}

Time Now() noexcept
{
    return Time(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

Day Today() noexcept
{
    return DayOf(Now());
}

Day WeekStart(const Day &day, int firstWeekDay) noexcept
{
    return AddDays(day, -((WeekDay(day) - firstWeekDay + 7) % 7));
}

const char *MonthName(int m) noexcept
{
    static const char *names[] { "January", "February", "March", "April", "May", "June", "July",
                                 "August", "September", "October", "November", "December" };
    return names[std::clamp(m, 1, 12) - 1];
}

const char *MonthShort(int m) noexcept
{
    static const char *names[] { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    return names[std::clamp(m, 1, 12) - 1];
}

const char *WeekDayName(int w) noexcept
{
    static const char *names[] { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    return names[((w % 7) + 7) % 7];
}

const char *WeekDayShort(int w) noexcept
{
    static const char *names[] { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    return names[((w % 7) + 7) % 7];
}

const char *WeekDayLetter(int w) noexcept
{
    static const char *names[] { "S", "M", "T", "W", "T", "F", "S" };
    return names[((w % 7) + 7) % 7];
}

std::string FormatTime(int minutes) noexcept
{
    minutes = ((minutes % 1440) + 1440) % 1440;
    const int h { minutes / 60 }, m { minutes % 60 };
    char text[16];
    snprintf(text, sizeof(text), "%d:%02d %s", h % 12 == 0 ? 12 : h % 12, m, h < 12 ? "AM" : "PM");
    return text;
}

std::string FormatShortTime(int minutes) noexcept
{
    minutes = ((minutes % 1440) + 1440) % 1440;
    const int h { minutes / 60 }, m { minutes % 60 };
    char text[16];

    if (m == 0)
        snprintf(text, sizeof(text), "%d %s", h % 12 == 0 ? 12 : h % 12, h < 12 ? "AM" : "PM");
    else
        snprintf(text, sizeof(text), "%d:%02d %s", h % 12 == 0 ? 12 : h % 12, m, h < 12 ? "AM" : "PM");

    return text;
}

std::string FormatHour(int hour) noexcept
{
    hour = ((hour % 24) + 24) % 24;

    if (hour == 12)
        return "Noon";

    return std::to_string(hour % 12 == 0 ? 12 : hour % 12) + (hour < 12 ? " AM" : " PM");
}

std::string FormatDate(const Day &day) noexcept
{
    return std::string(MonthShort(day.m)) + " " + std::to_string(day.d) + ", " + std::to_string(day.y);
}

std::string FormatLongDate(const Day &day) noexcept
{
    return std::string(WeekDayName(WeekDay(day))) + ", " + MonthName(day.m) + " " + std::to_string(day.d) + ", " + std::to_string(day.y);
}

std::string FormatNumericDate(const Day &day) noexcept
{
    char text[24];
    snprintf(text, sizeof(text), "%02d-%02d-%04d", day.d, day.m, day.y);
    return text;
}

std::optional<Day> ParseDate(const std::string &text) noexcept
{
    int a { 0 }, b { 0 }, c { 0 };
    char s1 { 0 }, s2 { 0 };

    if (sscanf(text.c_str(), " %d %c %d %c %d", &a, &s1, &b, &s2, &c) != 5 || s1 != s2 || (s1 != '/' && s1 != '-' && s1 != '.'))
        return std::nullopt;

    Day day;

    if (a > 31) // 2026-12-15
        day = { a, b, c };
    else        // 15-12-2026, 15/12/2026, 15.12.26: the day first
        day = { c < 100 ? 2000 + c : c, b, a };

    if (day.m < 1 || day.m > 12 || day.d < 1 || day.d > DaysInMonth(day.y, day.m) || day.y < 1 || day.y > 9999)
        return std::nullopt;

    return day;
}

std::optional<int> ParseTime(const std::string &input) noexcept
{
    std::string text;

    for (char c : input)
        if (!isspace(static_cast<unsigned char>(c)))
            text += char(tolower(static_cast<unsigned char>(c)));

    if (text == "noon")
        return 12 * 60;

    if (text == "midnight")
        return 0;

    int h { -1 }, m { 0 };
    size_t i { 0 };

    while (i < text.size() && isdigit(static_cast<unsigned char>(text[i])))
        i++;

    if (i == 0)
        return std::nullopt;

    // "941pm", "0941": hours and minutes together
    if (i > 2 && (i == text.size() || text[i] != ':'))
    {
        const int all { std::stoi(text.substr(0, i)) };
        h = all / 100;
        m = all % 100;
    }
    else
    {
        h = std::stoi(text.substr(0, i));

        if (i < text.size() && (text[i] == ':' || text[i] == '.'))
        {
            const size_t start { ++i };

            while (i < text.size() && isdigit(static_cast<unsigned char>(text[i])))
                i++;

            if (i == start)
                return std::nullopt;

            m = std::stoi(text.substr(start, i - start));
        }
    }

    const std::string suffix { text.substr(i) };

    if (suffix == "am" || suffix == "a")
    {
        if (h < 1 || h > 12)
            return std::nullopt;

        h %= 12;
    }
    else if (suffix == "pm" || suffix == "p")
    {
        if (h < 1 || h > 12)
            return std::nullopt;

        h = h % 12 + 12;
    }
    else if (!suffix.empty())
        return std::nullopt;

    if (h < 0 || h > 23 || m < 0 || m > 59)
        return std::nullopt;

    return h * 60 + m;
}

}
