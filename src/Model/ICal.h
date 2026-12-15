#ifndef RM_ICAL_H
#define RM_ICAL_H

#include <Model/Reminder.h>

/**
 * Reminders as iCalendar text (VTODO, RFC 5545), what CalDAV servers keep: one resource for each.
 *
 * Reminders knows less than the format has: Update() changes only the properties of what changed,
 * and leaves the rest of the text as it was.
 */
namespace RM::ICal
{

/// The reminder in @p ics, with the id @p id, of the list @p list. None: it has no VTODO.
std::optional<Reminder> Parse(const std::string &ics, const std::string &id, const std::string &list) noexcept;

/// The text @p ics with its reminder being @p r. Empty: a new one.
std::string Update(const std::string &ics, const Reminder &r) noexcept;

/// The reminder of @p ics as another one (its UID: @p uid). Without its people: servers would invite them.
std::string Copy(const std::string &ics, const std::string &uid) noexcept;

}

#endif // RM_ICAL_H
