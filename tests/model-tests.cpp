// Checks what's written in the reminders' texts, how they repeat, and the changes to send.

#include <Model/ICal.h>
#include <Model/Remote.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

using namespace RM;

static int s_failed { 0 };
#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); s_failed++; } } while (0)

static bool Has(const std::string &text, const std::string &what) { return text.find(what) != std::string::npos; }
static Time At(int y, int m, int d, int h = 0, int mi = 0) { return LocalTime({ y, m, d }, h * 60 + mi); }

static void TestText()
{
    const std::string ics {
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Other//EN\r\nX-TOP:keep\r\nBEGIN:VTODO\r\nUID:abc\r\nCREATED:20260101T120000Z\r\n"
        "SUMMARY:Buy milk\\, bread\r\nDESCRIPTION:Two\\nlines\r\nDTSTART;VALUE=DATE:20260310\r\nDUE;VALUE=DATE:20260312\r\nPRIORITY:2\r\n"
        "CATEGORIES:shop,with\\,comma\r\nCATEGORIES:home\r\nRELATED-TO;RELTYPE=SIBLING:zzz\r\nRELATED-TO:parent1\r\nX-STRANGE;A=b:keep me\r\n"
        "BEGIN:VALARM\r\nACTION:DISPLAY\r\nTRIGGER:-PT1H\r\nEND:VALARM\r\nEND:VTODO\r\nEND:VCALENDAR\r\n" };

    auto r { ICal::Parse(ics, "id", "list") };
    CHECK(r);
    CHECK(r->title == "Buy milk, bread");
    CHECK(r->notes == "Two\nlines");
    CHECK(r->allDay && *r->due == At(2026, 3, 12));
    CHECK(r->priority == Priority::High);
    CHECK((r->tags == std::vector<std::string> { "shop", "with,comma", "home" }));
    CHECK(r->parent == "parent1");
    CHECK(!r->completed && !r->flagged);

    // Nothing changed: nothing of it does, but its stamps
    const std::string same { ICal::Update(ics, *r) };
    CHECK(ICal::Parse(same, "id", "list") == r);
    CHECK(Has(same, "X-STRANGE;A=b:keep me") && Has(same, "PRIORITY:2") && Has(same, "X-TOP:keep") && Has(same, "SEQUENCE:1"));

    // Everything
    Reminder c { *r };
    c.title = "Other; title";
    c.due = At(2026, 4, 1, 17, 30);
    c.allDay = false;
    c.rule = "FREQ=WEEKLY";
    c.flagged = true;
    c.priority = Priority::None;
    c.tags = { "a,b" };
    c.parent.clear();
    c.completed = At(2026, 3, 1, 10);
    c.order = 77;
    const std::string text { ICal::Update(ics, c) };
    CHECK(ICal::Parse(text, "id", "list") == c);
    CHECK(Has(text, "RELTYPE=SIBLING") && Has(text, "TRIGGER:-PT1H") && Has(text, "TRIGGER;RELATED=END:PT0S") && !Has(text, "PRIORITY"));
    CHECK(Has(text, "STATUS:COMPLETED"));

    // DTSTART stays as long before it
    CHECK(Has(text, "\nDTSTART;TZID=") && text.find("\nDUE;TZID=") != std::string::npos);

    // Without a date
    c.due.reset();
    c.allDay = true;
    c.rule.clear();
    c.completed.reset();
    std::string none { ICal::Update(text, c) };
    CHECK(ICal::Parse(none, "id", "list") == c);
    none.erase(0, none.find("BEGIN:VTODO")); // Not its time zone
    CHECK(!Has(none, "DUE") && !Has(none, "DTSTART") && !Has(none, "RRULE") && !Has(none, "VALARM"));

    // New, and copied
    Reminder n;
    n.uid = "new";
    n.title = "Ñandú 🎉 " + std::string(100, 'x');
    n.created = At(2026, 1, 2, 3);
    n.due = At(2026, 7, 1, 9);
    n.allDay = false;
    n.rule = "FREQ=DAILY";
    const std::string made { ICal::Update("", n) };
    auto back { ICal::Parse(made, "", "") };
    CHECK(back && back->title == n.title && back->due == n.due && back->uid == "new" && back->rule == n.rule);
    CHECK(Has(made, "DTSTART"));
    CHECK(ICal::Parse(ICal::Copy(made, "u2"), "", "")->uid == "u2");

    CHECK(!ICal::Parse("BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:1\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n", "", ""));
    CHECK(!ICal::Parse("garbage", "", ""));
}

static void TestRepeat()
{
    const auto next { [](std::string rule, Time due, bool allDay, Time now){ return Repeat::Next(rule, due, allDay, now); } };
    const Time wed { At(2026, 12, 16) };

    CHECK(next("FREQ=DAILY", wed, true, wed + 3600) == At(2026, 12, 17));
    CHECK(next("FREQ=DAILY", wed, true, At(2026, 12, 20, 12)) == At(2026, 12, 20)); // Late: today's
    CHECK(next("FREQ=DAILY", At(2026, 12, 16, 9), false, At(2026, 12, 20, 12)) == At(2026, 12, 21, 9));
    CHECK(next("FREQ=DAILY", wed, true, At(2026, 12, 1)) == At(2026, 12, 17)); // Early
    CHECK(next("FREQ=WEEKLY", wed, true, wed) == At(2026, 12, 23));
    CHECK(next("FREQ=WEEKLY;INTERVAL=2", wed, true, wed) == At(2026, 12, 30));
    CHECK(next("FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR", At(2026, 12, 18), true, wed) == At(2026, 12, 21));
    CHECK(next("FREQ=WEEKLY;BYDAY=SU,SA", At(2026, 12, 19), true, wed) == At(2026, 12, 20));
    CHECK(next("FREQ=MONTHLY", At(2026, 1, 31), true, At(2026, 1, 31)) == At(2026, 3, 31));
    CHECK(next("FREQ=MONTHLY;BYDAY=-1FR", At(2026, 11, 27), true, At(2026, 11, 27)) == At(2026, 12, 25));
    CHECK(next("FREQ=MONTHLY;BYMONTHDAY=-1", At(2026, 1, 31), true, At(2026, 1, 31)) == At(2026, 2, 28));
    CHECK(next("FREQ=MONTHLY;BYDAY=MO,TU,WE,TH,FR;BYSETPOS=-1", At(2026, 12, 31), true, wed) == At(2027, 1, 29));
    CHECK(next("FREQ=YEARLY", At(2024, 2, 29), true, At(2024, 3, 1)) == At(2028, 2, 29));
    CHECK(next("FREQ=HOURLY", At(2026, 12, 16, 9), false, At(2026, 12, 16, 11, 30)) == At(2026, 12, 16, 12));
    CHECK(next("FREQ=DAILY;UNTIL=20261217", wed, true, wed) == At(2026, 12, 17));
    CHECK(!next("FREQ=DAILY;UNTIL=20261216", wed, true, wed));
    CHECK(!next("FREQ=DAILY;COUNT=1", wed, true, wed));
    CHECK(!next("FREQ=NEVER", wed, true, wed));

    std::string rule { "FREQ=DAILY;COUNT=3" };
    CHECK(Repeat::Next(rule, wed, true, wed) == At(2026, 12, 17) && rule == "FREQ=DAILY;COUNT=2");
    CHECK(Repeat::Next(rule, At(2026, 12, 17), true, wed) == At(2026, 12, 18) && rule == "FREQ=DAILY;COUNT=1");
    CHECK(!Repeat::Next(rule, At(2026, 12, 18), true, wed));

    CHECK(Repeat::Name("FREQ=WEEKLY;INTERVAL=1;BYDAY=WE;WKST=MO", wed) == "Weekly");
    CHECK(Repeat::Name("BYDAY=FR,MO,TU,WE,TH;FREQ=WEEKLY;UNTIL=20270101", wed) == "Weekdays");
    CHECK(Repeat::Name("FREQ=WEEKLY;BYDAY=MO", wed) == "Custom");
    CHECK(Repeat::Name("", wed).empty());

    for (const bool allDay : { true, false })
    {
        const std::string until { Repeat::WithUntil("FREQ=DAILY;COUNT=5", Day { 2027, 1, 5 }, allDay) };
        CHECK(!Has(until, "COUNT"));
        CHECK((Repeat::Until(until) == Day { 2027, 1, 5 }));
        CHECK(Repeat::WithUntil(until, {}, allDay) == "FREQ=DAILY");
    }
}

static void TestStore()
{
    Store s;
    s.load();
    CHECK(s.lists.size() == 1);
    const std::string list { s.lists.front().id };
    const std::string a { s.add(list, [] { Reminder r; r.title = "A"; return r; }()).id };
    const std::string b { s.add(list, [] { Reminder r; r.title = "B"; return r; }()).id };
    const std::string c { s.add(list, [] { Reminder r; r.title = "C"; return r; }()).id };
    const auto order { [&]{
        auto all { s.reminders };
        std::sort(all.begin(), all.end(), [](const auto &x, const auto &y){ return x.order < y.order; });
        std::string out;
        for (const Reminder &r : all) out += r.title;
        return out;
    } };
    CHECK(order() == "ABC");
    s.place({ c }, a);
    CHECK(order() == "CAB");
    s.place({ c }, b);
    CHECK(order() == "ACB");
    s.place({ a }, "");
    CHECK(order() == "CBA");
    s.place({ c, b }, a);
    s.place({ a, b }, c);
    CHECK(order() == "ABC");

    for (int i = 0; i < 40; i++) // With no room between them
    {
        s.place({ c }, b);
        CHECK(order() == "ACB");
        s.place({ b }, c);
        CHECK(order() == "ABC");
    }

    // Subtasks go with it
    s.reminder(b)->parent = s.reminder(a)->uid;
    s.reminder(b)->title = "B#tag";
    const Store before { };
    CHECK(s.write(before).reminders.size() == 3);
    CHECK(s.saveLocal());
    Store again;
    again.load();
    CHECK(again.reminders.size() == 3 && again.lists == s.lists);
    CHECK(*again.reminder(b) == *s.reminder(b));
    CHECK(again.subtasks(*again.reminder(a)).size() == 1);

    again.complete(a, true);
    CHECK(again.reminder(a)->completed && again.reminder(b)->completed && !again.reminder(c)->completed);

    // Moved with it
    const std::string other { again.addList("", "Other", 0xFF112233).id };
    const std::string moved { again.move(a, other) };
    CHECK(moved != a && !again.reminder(a) && !again.reminder(b) && again.reminders.size() == 3);
    CHECK(again.subtasks(*again.reminder(moved)).size() == 1);
    again.remove(moved);
    CHECK(again.reminders.size() == 1);

    // One that repeats
    Reminder *r { again.reminder(c) };
    r->due = LocalTime(Today());
    r->rule = "FREQ=DAILY";
    again.complete(c, true);
    CHECK(again.reminders.size() == 2);
    CHECK(!again.reminder(c)->completed && *again.reminder(c)->due == LocalTime(AddDays(Today(), 1)));

    std::string title { "Buy #shop milk #1 #home" };
    CHECK((TakeTags(title) == std::vector<std::string> { "shop", "home" }) && title == "Buy milk #1");
    CHECK(Fold("ÁÉñÜ") == "aenu");
}

static void TestRemote()
{
    std::filesystem::remove_all(Store::Dir());
    const std::string account { "acc" };
    RemoteCache cache;
    cache.home = "https://x/cal/";
    cache.lists.push_back({});
    cache.lists[0].id = "https://x/cal/one/";
    cache.lists[0].name = "One";
    Reminder r;
    r.uid = "u1";
    r.title = "There";
    cache.resources["https://x/cal/one/u1.ics"] = { { account, "https://x/cal/one/", "e1", std::make_shared<const std::string>(ICal::Update("", r)) }, {} };
    CHECK(cache.save(account));

    Store s;
    s.load();
    LoadRemote(s);
    const std::string id { "https://x/cal/one/u1.ics" };
    CHECK(s.reminder(id) && s.reminder(id)->title == "There" && s.homes[account] == cache.home);

    const auto edit { [&s](const std::function<void()> &change){
        const Store before { s };
        change();
        CHECK(QueueChanged(s, s.write(before)));
    } };

    // A new list, with a reminder moved to it
    std::string list, moved;
    edit([&]{ list = s.addList(account, "Two", 0xFFFF0000).id; });
    CHECK(list.starts_with("https://x/cal/") && list.ends_with("/"));
    edit([&]{ moved = s.move(id, list); });
    edit([&]{ s.list(list)->name = "Renamed"; });
    auto outbox { ReadOutbox(account) };
    CHECK(outbox.size() == 3);
    CHECK(outbox[0].create && outbox[0].href == list && *outbox[0].name == "Renamed" && *outbox[0].color == 0xFFFF0000);
    CHECK(outbox[1].href == moved && !outbox[1].remove && outbox[1].etag.empty());
    CHECK(outbox[2].href == id && outbox[2].remove && outbox[2].etag == "e1");

    // Seen the same when read again
    Store t;
    t.load();
    LoadRemote(t);
    CHECK(t.lists.size() == 3 && t.reminders.size() == 1 && t.reminder(moved)->title == "There" && t.list(list)->name == "Renamed");

    // Refused: kept here
    EditOutbox(account, [](auto &changes){ changes[0].refused = true; });
    const auto rescued { RescueRefused(t) };
    CHECK(rescued.size() == 1);
    CHECK(ReadOutbox(account).size() == 1); // What was deleted there still is
    LoadRemote(t);
    CHECK(t.reminders.size() == 1 && t.resources[t.reminders[0].id].account.empty());
    CHECK(t.list(t.reminders[0].list)->name == "Renamed" && t.list(t.reminders[0].list)->account.empty());

    // A list deleted: only that
    Store u;
    u.load();
    LoadRemote(u);
    const Store before { u };
    u.addList(account, "x", 1);
    u.removeList("https://x/cal/one/");
    CHECK(QueueChanged(u, u.write(before)));
    outbox = ReadOutbox(account);
    CHECK(std::count_if(outbox.begin(), outbox.end(), [](const auto &c){ return c.remove && c.ofList(); }) == 1);
    CHECK(std::none_of(outbox.begin(), outbox.end(), [](const auto &c){ return c.list == "https://x/cal/one/"; }));
}

int main()
{
    char dir[] { "/tmp/cz-reminders-test-XXXXXX" };

    if (!mkdtemp(dir))
        return 1;

    setenv("CZ_REMINDERS_DIR", dir, 1);
    TestText();
    TestRepeat();
    TestStore();
    TestRemote();
    std::filesystem::remove_all(dir);
    printf(s_failed ? "%d failed\n" : "All passed\n", s_failed);
    return s_failed != 0;
}
