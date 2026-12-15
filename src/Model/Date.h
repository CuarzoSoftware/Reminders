#ifndef RM_DATE_H
#define RM_DATE_H

#include <cstdint>
#include <optional>
#include <string>

/**
 * Dates and times as Reminders uses them.
 *
 * - Time: an instant, in seconds since the epoch (UTC), what reminders are due at.
 * - Day: a date of the local calendar (year, month 1-12, day 1-31).
 * - DayNumber(): a Day as a count of days (since 1970-01-01), to step and compare days.
 *
 * Local dates and times follow the system's time zone (localtime_r(), mktime()).
 */
namespace RM
{

using Time = int64_t;

struct Day
{
    int y { 1970 }, m { 1 }, d { 1 };
    bool operator==(const Day &) const noexcept = default;
};

/// Days since 1970-01-01 (negative before).
int64_t DayNumber(const Day &day) noexcept;
Day FromDayNumber(int64_t number) noexcept;
inline Day AddDays(const Day &day, int64_t days) noexcept { return FromDayNumber(DayNumber(day) + days); }

/// Months added, the day clamped to the month's last one (Jan 31 + 1 month: Feb 28).
Day AddMonths(const Day &day, int months) noexcept;

bool IsLeapYear(int y) noexcept;
int DaysInMonth(int y, int m) noexcept;

/// 0: Sunday ... 6: Saturday.
int WeekDay(const Day &day) noexcept;

/// The local time of @p day at @p minutes past midnight (may be 24 × 60 or more: the next days).
Time LocalTime(const Day &day, int minutes = 0) noexcept;

/// The local date of @p time.
Day DayOf(Time time) noexcept;

/// Minutes past local midnight of @p time.
int MinuteOf(Time time) noexcept;

/// Now.
Time Now() noexcept;
Day Today() noexcept;

/// The first day of the week holding @p day (weeks start on @p firstWeekDay, 0: Sunday).
Day WeekStart(const Day &day, int firstWeekDay = 0) noexcept;

/* Names (English, like the rest of the app) */

const char *MonthName(int m) noexcept;         ///< "December"
const char *MonthShort(int m) noexcept;        ///< "Dec"
const char *WeekDayName(int w) noexcept;       ///< "Tuesday"
const char *WeekDayShort(int w) noexcept;      ///< "Tue"
const char *WeekDayLetter(int w) noexcept;     ///< "T"

/* Formatting and parsing */

std::string FormatTime(int minutes) noexcept;              ///< "9:41 AM", "12:00 PM"
inline std::string FormatTime(Time time) noexcept { return FormatTime(MinuteOf(time)); }
std::string FormatShortTime(int minutes) noexcept;         ///< "10 AM", "10:30 AM" (month view)
inline std::string FormatShortTime(Time time) noexcept { return FormatShortTime(MinuteOf(time)); }
std::string FormatHour(int hour) noexcept;                 ///< "9 AM", "Noon"
std::string FormatDate(const Day &day) noexcept;           ///< "Dec 15, 2026"
std::string FormatLongDate(const Day &day) noexcept;       ///< "Tuesday, December 15, 2026"
std::string FormatNumericDate(const Day &day) noexcept;    ///< "15-12-2026" (DD-MM-YYYY, the editor's fields)

/// "15-12-2026", "15/12/26", "15.12.2026" (the day first), "2026-12-15".
std::optional<Day> ParseDate(const std::string &text) noexcept;

/// Minutes past midnight of "9:41 AM", "9:41pm", "21:41", "9 AM", "noon".
std::optional<int> ParseTime(const std::string &text) noexcept;

}

#endif // RM_DATE_H
