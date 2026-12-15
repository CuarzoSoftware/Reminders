#ifndef RM_REMINDER_H
#define RM_REMINDER_H

#include <Model/Date.h>
#include <optional>
#include <string>
#include <vector>

namespace RM
{

enum class Priority { None, Low, Medium, High };

const char *PriorityName(Priority p) noexcept;      ///< "High"
const char *PriorityMarks(Priority p) noexcept;     ///< "!!!"

struct Reminder
{
    std::string id;                     ///< The URL of its resource in the server, or "local:" and its UID
    std::string list;                   ///< List::id
    std::string uid;
    std::string title;
    std::string notes;
    std::string url;

    std::optional<Time> due;            ///< All-day ones: the local midnight of their day
    bool allDay { true };
    std::string rule;                   ///< How it repeats: an RRULE (RFC 5545), empty: it doesn't. See Repeat below

    Priority priority { Priority::None };
    bool flagged { false };
    std::optional<Time> completed;      ///< When
    std::string parent;                 ///< The UID of the reminder it's a subtask of
    std::vector<std::string> tags;      ///< Without #
    int64_t order { 0 };                ///< Its place in the list (lower: before)
    Time created { 0 };

    bool overdue() const noexcept;      ///< And not completed
    bool operator==(const Reminder &) const noexcept = default;
};

/// @p text lower case and without accents, to search and sort.
std::string Fold(const std::string &text) noexcept;
std::string Trim(const std::string &text) noexcept;

/// All the words of @p folded (see Fold()) are in @p r.
bool Matches(const Reminder &r, const std::string &folded) noexcept;

/// Takes the "#tag" words out of @p title. Returns the tags.
std::vector<std::string> TakeTags(std::string &title) noexcept;

/// "Today, 5:00 PM", "Tomorrow", "Wed, Dec 16", "Dec 20, 2027".
std::string DueText(Time due, bool allDay) noexcept;

/// When its alert shows: at its time, or @p allDayMinutes past midnight if it has none.
std::optional<Time> AlertTime(const Reminder &r, int allDayMinutes) noexcept;

/* ------------------------------------------- Repeat ------------------------------------------- */

namespace Repeat
{

struct Choice { const char *rule, *title; };
const std::vector<Choice> &Choices() noexcept;      ///< Daily, Weekdays... (without "Never")

/// Which of Choices() @p rule is for a reminder due at @p due, whatever it ends on. -1: none (another app made it), or empty.
int ChoiceOf(const std::string &rule, Time due) noexcept;
std::string Name(const std::string &rule, Time due) noexcept;       ///< "Every Week", "Custom", empty if it doesn't repeat

/// The last day it's due on, if it ends.
std::optional<Day> Until(const std::string &rule) noexcept;
std::string WithUntil(const std::string &rule, const std::optional<Day> &until, bool allDay) noexcept;

/**
 * When a reminder due at @p due is due again, once completed at @p now: the first time from @p now
 * on (of today, if all-day) after @p due. None: that was the last one.
 *
 * @p rule: turned into the one from then on (the times passed are taken from its COUNT).
 */
std::optional<Time> Next(std::string &rule, Time due, bool allDay, Time now) noexcept;

}

}

#endif // RM_REMINDER_H
