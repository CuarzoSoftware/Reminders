# Reminders

Reminders for the [Cuarzo](https://github.com/CuarzoSoftware/Cuarzo) desktop, modeled after macOS
Ventura's Reminders. Made with Kay and Marco. Its [Taskd](https://github.com/CuarzoSoftware/Taskd)
task shows the alerts, and keeps the reminders of Internet accounts in sync, even while it's closed.

## What it does

- **Reminders**: written in place, one after another (Return adds the next one, Escape finishes).
  Each has notes, a date and time, a repetition, tags (`#home`, typed in the title too), a flag, a
  priority, a web page and **subtasks** (Ctrl + ] and [, or dragging).
- **Today** (by morning, afternoon and tonight), **Scheduled**, **All**, **Flagged** and
  **Completed**, with how many there are. A tag shows all its reminders.
- **Lists**, with a color and an icon. They can be pinned above, next to Today. Reminders are dragged
  to reorder them, to other lists, or to Today, Flagged and Completed.
- **Alerts** at the time of each reminder (the ones with only a date, at 9:00 unless changed in the
  settings), to be completed or put off an hour from the notification.
- **Internet accounts** (CalDAV: Fastmail, Nextcloud...), added in System Settings › Internet
  Accounts: their lists are shown under each account, and kept in sync both ways. Lists can be
  added, renamed, recolored and deleted there, and reminders dragged between accounts.
- **Search** (Ctrl + F), and everything but deleting a list can be undone (Ctrl + Z).

Its menus (File, Edit, View, Window, Help) are in the global menu bar (Heaven), with Reminders'
shortcuts (⌘ is Ctrl): Ctrl + N for a new reminder, Ctrl + Shift + N for a new list, Ctrl + I for its
details, Ctrl + Shift + C to complete it, Ctrl + Shift + F to flag it, Ctrl + T for today.

## Files

In `$XDG_DATA_HOME/cz-reminders/` (`CZ_REMINDERS_DIR` names another directory):

- `reminders.conf`: the lists on this computer, with their reminders (each as iCalendar).
- `settings.conf`: the icons of the lists, the pinned ones, how each is sorted, and the settings.
- `accounts/`: the Internet accounts' ones.

## Internet accounts

The first time there's an account with Reminders on, Reminders asks to use the accounts (System
Settings shows the question, and can change the answer later). Once allowed, the task
`cz-reminders-task.so`, run by `cz-taskd`, syncs them every five minutes, right after something
changes in Reminders, and when asked (View > Refresh, Ctrl + R).

Reminders itself never uses the network: it reads what the task keeps in `accounts/`, and leaves its
changes there to be sent. So everything can be seen and changed offline. Things to know:

- If a reminder was also changed in the server meanwhile, the server's version is kept, and
  Reminders tells it. What the server doesn't accept as new is kept on this computer.
- What Reminders has no fields for stays as it was in the reminder.
- CalDAV has no flags nor icons: flags are kept in a property of their own, that other apps ignore,
  and the icons of the lists are only on this computer.
- iCloud stopped sharing over CalDAV the lists upgraded by iOS 13 and later: they don't appear.

The code: `src/Model/ICal.h` (iCalendar's VTODO), `src/Model/Reminder.h` (what they say),
`src/Model/Remote.h` (what's kept here, and the changes to send), `src/Task/RemindersTask.cpp` (the
alerts) and `src/Task/Syncer.h` (the sync).

## Building

Reminders is built with the Cuarzo tree (`subprojects/cz-reminders`, option `with_reminders`, which
also builds Taskd). The app can be left out (option `app`: the task alone).

```bash
$ cz-reminders
$ cz-reminders --show ID        # Shows a reminder
$ cz-reminders --complete ID    # Completes it, without opening the window
```

Only one instance runs: launching it again shows the window of the one running.

For tests, `REMINDERS_COMMANDS="new-reminder,info"` runs commands (by id, see
`RemindersWindow::addCommands()`) a second apart, and `meson test` checks the dates, the iCalendar
files and the changes (`tests/model-tests.cpp`).
