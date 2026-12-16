#include <App/RemindersWindow.h>
#include <App/App.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKClipboard.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/Nodes/AKFormRow.h>
#include <CZ/AK/Nodes/AKFormSection.h>
#include <CZ/Heaven/Client/HNAction.h>
#include <CZ/Heaven/Client/HNClient.h>
#include <CZ/Heaven/Client/HNDivider.h>
#include <CZ/Heaven/Client/HNMenu.h>
#include <CZ/Heaven/Client/HNToggle.h>
#include <CZ/Heaven/Client/HNTopbar.h>
#include <CZ/Marco/Nodes/MMenuAction.h>
#include <CZ/Core/CZCore.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/CZTime.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <CZ/Core/Events/CZLayoutEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Utils/CZProcess.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-names.h>
#include <xkbcommon/xkbcommon.h>
#include <algorithm>

using namespace CZ;
using namespace CZ::HNClientAPI;

namespace RM
{

static constexpr float HeaderHeight { 44.f };
static constexpr float SidebarWidth { 262.f }, SidebarMin { 200.f }, SidebarMax { 400.f };
static constexpr float MainMin { 340.f };
static constexpr float Margin { 20.f };                 // Of the page
static constexpr size_t PageSize { 300 };               // Reminders shown before "Show More"
static constexpr UInt64 LingerMs { 2500 };
static constexpr const char *AppIcon { "format_list_bulleted" };
static constexpr CZAdaptiveColor CompletedColor { 0xFF7B8B95, 0xFF82929C };
static constexpr CZAdaptiveColor AllColor { 0xFF5B626A, 0xFF6B737B };

const std::string RemindersWindow::Draft::New { "new" };

static const SkRegion NoInput;

// What a shortcut's last part is ("N", "1", "←"...)
static uint32_t KeyOf(const std::string &key) noexcept
{
    static const uint32_t letters[] { KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
                                      KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z };

    if (key.size() == 1)
    {
        const char c { key[0] };

        if (c >= 'A' && c <= 'Z')
            return letters[c - 'A'];

        if (c >= '1' && c <= '9')
            return KEY_1 + uint32_t(c - '1');

        if (c == '0')
            return KEY_0;
    }

    static const std::pair<const char*, uint32_t> named[] {
        { "⌫", KEY_BACKSPACE }, { "[", KEY_LEFTBRACE }, { "]", KEY_RIGHTBRACE }, { "\\", KEY_BACKSLASH }, { ",", KEY_COMMA }, { "←", KEY_LEFT }, { "→", KEY_RIGHT }, { "↑", KEY_UP }, { "↓", KEY_DOWN }, { "Esc", KEY_ESC } };

    for (const auto &[name, code] : named)
        if (key == name)
            return code;

    return 0;
}

static std::string TitleOf(const std::string &id) noexcept
{
    const Reminder *r { App::Data().reminder(id) };
    return r ? r->title : std::string();
}

/// "Saturday": the next one (today's, if it's one)
static Day Weekend() noexcept
{
    const int w { WeekDay(Today()) };
    return w == 0 ? Today() : AddDays(Today(), 6 - w);
}

static Day NextWeek() noexcept
{
    const int w { WeekDay(Today()) };
    return AddDays(Today(), w == 0 ? 1 : 8 - w); // Monday
}

/* ------------------------------------------- Window ------------------------------------------- */

RemindersWindow::RemindersWindow() noexcept
{
    setTitle("Reminders");
    setColor(CZAdaptiveColor(0)); // Transparent: the sidebar shows the background blur
    layout().setFlexDirection(YGFlexDirectionRow);
    layout().setWidth(880.f);
    layout().setHeight(600.f);
    setMinSize(SkISize::Make(int(SidebarMin + MainMin), 360));
    setKeyboardFocusable(true);
    m_limit = PageSize;
    m_today = DayNumber(Today());

    m_laterTimer.setCallback([this](CZTimer*){
        for (auto &fn : std::exchange(m_later, {}))
            fn();
    });

    // The ones just completed go
    m_lingerTimer.setCallback([this](CZTimer*){
        const UInt64 now { CZTime::Ms() };
        std::erase_if(m_lingering, [now](const auto &l){ return l.second <= now; });

        if (!m_lingering.empty())
            m_lingerTimer.start(200);

        reload();
    });

    // What's overdue, and the day
    m_minuteTimer.setCallback([this](CZTimer*){
        m_minuteTimer.start(60000 - UInt32(CZTime::Ms() % 1000));

        if (mapped())
            reload();
    });
    m_minuteTimer.start(60000);

    buildLayout();

    App::OnChanged().subscribe(this, [this]{ reload(); });
    App::OnSyncingChanged().subscribe(this, [this]{
        for (auto &[account, spinner] : m_spinners)
        {
            const bool syncing { App::Syncing(account) };
            spinner->setVisible(syncing);
            syncing ? spinner->start() : spinner->stop();
        }
    });
    App::OnProblem().subscribe(this, [this](const std::string &title, const std::string &text){
        later([=, this]{ tell(title, text); });
    });

    // The menu bar's: shown while it's the active window
    onStatesChanged.subscribe(this, [this](const auto &){
        if (states().has(CZWinActivated) && m_topbar)
            if (auto heaven { App::Heaven() })
            {
                updateMenuBar();
                heaven->setActiveTopbar(m_topbar.get());
                heaven->commit();
            }
    });

    onMappedChanged.subscribe(this, [this]{
        if (mapped() && !scene().keyboardFocus())
            setKeyboardFocus(true);
    });

    // Back to what was being edited
    m_menu.onMappedChanged.subscribe(this, [this]{
        if (!m_menu.mapped())
            later([this]{
                if (ReminderRow *row { draftRow() }; row && !row->focused() && !m_menu.mapped() && !m_menuComing)
                    row->focusTitle();
            });
    });

    addCommands();
    buildMenuBar();
    reload();
    setKeyboardFocus(true);
}

RemindersWindow::~RemindersWindow() noexcept
{
    if (m_info)
        if (const auto r { m_info->commit() })
            App::Edit("Edit Reminder", [&r](Store &store){
                if (Reminder *now { store.reminder(r->id) })
                    *now = *r;
            });

    finish();
    m_info.reset();
    m_dialog.reset();
    m_spinners.clear();
}

void RemindersWindow::buildLayout() noexcept
{
    /* Sidebar */

    sidebar.setWidthRange(SidebarMin, SidebarMax);
    sidebar.setWidth(SidebarWidth);
    sidebar.layout().setFlexShrink(1.f);
    sidebar.header.layout().setHeight(HeaderHeight);
    sidebar.header.layout().setPadding(YGEdgeLeft, 16.f);
    sidebar.content.layout().setFlex(1.f);
    m_search.layout().setMargin(YGEdgeHorizontal, 10.f);
    m_search.layout().setMargin(YGEdgeBottom, 12.f);
    m_search.layout().setFlexShrink(0.f);
    m_search.onTextChanged.subscribe(this, [this](const std::string &){
        later([this]{
            finish();
            m_limit = PageSize;
            m_scroll.setOffsetY(0);
            reload();
        });
    });

    m_lists.layout().setFlex(1.f);
    m_lists.onSelectionChanged.subscribe(this, [this](AKSidebarItem *item){
        if (item && !m_reloading)
            later([this, view { item->id }]{
                setKeyboardFocus(true);
                go(view);
            });
    });
    m_tiles.layout().setGap(YGGutterRow, 8.f);
    m_tiles.layout().setFlexShrink(0.f);
    m_tiles.layout().setMargin(YGEdgeBottom, 8.f);
    m_tags.layout().setFlexShrink(0.f);
    m_tagsTitle.setInputRegion(&NoInput);
    m_tagsTitle.setFontSize(11.f);
    m_tagsTitle.setFontStyle(Bold);
    m_tagsTitle.setTextColor(AKTheme::TertiaryLabel);
    m_tagsTitle.layout().setMargin(YGEdgeLeft, 8.f);
    m_tagsTitle.layout().setMargin(YGEdgeTop, 14.f);
    m_tagsTitle.layout().setMargin(YGEdgeBottom, 6.f);
    m_tagsBox.layout().setFlexWrap(YGWrapWrap);
    m_tagsBox.layout().setGap(YGGutterAll, 6.f);

    m_addList.layout().setHeight(34.f);
    m_addList.layout().setFlexShrink(0.f);
    m_addList.layout().setPadding(YGEdgeLeft, 12.f);
    m_addList.setCursor(CZCursorShape::Default);
    m_addList.onClick = [this](const CZPointerButtonEvent &){ command("new-list"); };

    /* Main */

    m_main.layout().setFlex(1.f);
    m_main.layout().setMinWidth(MainMin);
    m_main.layout().setHeightPercent(100.f);
    m_main.layout().setFlexDirection(YGFlexDirectionColumn);
    m_main.setColor(AKTheme::WindowBackground);
    m_main.enableChildrenClipping(false); // The sidebar's shadow is drawn just outside its left edge
    m_sidebarShadow.enableDiminishOpacityOnInactive(true);

    m_header.layout().setHeight(HeaderHeight);
    m_header.layout().setFlexShrink(0.f);
    m_header.layout().setAlignItems(YGAlignCenter);
    m_header.layout().setPadding(YGEdgeLeft, 16.f);
    m_header.layout().setPadding(YGEdgeRight, 12.f);
    m_buttonsBox.setVisible(false);
    m_add.layout().setMarginAuto(YGEdgeLeft);
    m_add.onClick.subscribe(this, [this](const auto &){ command("new-reminder"); });

    // The window is dragged by what's above and around the title
    for (AKNode *node : std::initializer_list<AKNode*>{ &m_main, &m_header, &m_scroll, m_scroll.slot(), &m_page, &m_titleRow })
        node->userCaps.add(UCWindowMove);

    m_empty.setInputRegion(&NoInput);
    m_empty.setFontSize(20.f);
    m_empty.setTextColor(AKTheme::TertiaryLabel);
    m_empty.layout().setPositionType(YGPositionTypeAbsolute);
    m_empty.layout().positionPercent(YGEdgeTop, 50.f);
    m_empty.layout().setAlignSelf(YGAlignCenter);

    m_scroll.layout().setFlex(1.f);
    m_scroll.verticalBar().setRailVisible(false);
    m_page.layout().setWidthPercent(100.f);
    m_page.layout().setFlexShrink(0.f);
    m_page.layout().setPadding(YGEdgeHorizontal, Margin);
    m_page.layout().setPadding(YGEdgeBottom, 40.f);

    m_titleRow.layout().setJustifyContent(YGJustifySpaceBetween);
    m_titleRow.layout().setMargin(YGEdgeBottom, 8.f);
    m_titleRow.layout().setGap(YGGutterColumn, 12.f);

    for (AKText *text : { &m_title, &m_titleCount })
    {
        text->setInputRegion(&NoInput);
        text->setFontSize(28.f);
    }

    m_title.setFontStyle(Bold);
    m_title.setTruncates(true);
    m_title.layout().setFlexShrink(1.f);

    m_completedRow.layout().setGap(YGGutterColumn, 5.f);
    m_completedRow.layout().setAlignItems(YGAlignCenter);
    m_completedRow.layout().setMargin(YGEdgeBottom, 6.f);
    m_completedText.setInputRegion(&NoInput);
    m_completedText.setFontSize(13.f);
    m_completedText.setTextColor(AKTheme::SecondaryLabel);
    m_completedSpace.layout().setFlexGrow(1.f);
    m_completedSpace.setInputRegion(&NoInput);

    for (Link *link : { &m_clear, &m_showCompleted })
        link->layout().setAlignSelf(YGAlignCenter);

    m_clear.onClick = [this](const CZPointerButtonEvent &e){
        menuFor(e, [this]{
            m_menu.addAction("Older Than 1 Month", [this]{ later([this]{ clearCompleted(30); }); });
            m_menu.addAction("Older Than 6 Months", [this]{ later([this]{ clearCompleted(182); }); });
            m_menu.addAction("Older Than 1 Year", [this]{ later([this]{ clearCompleted(365); }); });
            m_menu.addAction("All Completed", [this]{ later([this]{ clearCompleted(0); }); });
        });
    };
    m_showCompleted.onClick = [this](const CZPointerButtonEvent &){ command("show-completed"); };
    m_items.setInputRegion(&NoInput);
    m_items.layout().setFlexShrink(0.f);
    m_more.layout().setMargin(YGEdgeTop, 12.f);
    m_more.onClick = [this](const CZPointerButtonEvent &){ later([this]{ m_limit += PageSize; reloadPage(); }); };

    m_dropLine.setInputRegion(&NoInput);
    m_dropLine.layout().setPositionType(YGPositionTypeAbsolute);
    m_dropLine.layout().setPosition(YGEdgeLeft, Margin);
    m_dropLine.layout().setPosition(YGEdgeRight, Margin);
    m_dropLine.layout().setHeight(2.f);
    m_dropLine.setBackgroundColor(AKTheme::ControlAccent.resolve(colorScheme()));
    m_dropLine.setVisible(false);

    m_drag.setInputRegion(&NoInput);
    m_drag.layout().setPositionType(YGPositionTypeAbsolute);
    m_drag.layout().setHeight(20.f);
    m_drag.layout().setPadding(YGEdgeHorizontal, 8.f);
    m_drag.layout().setAlignItems(YGAlignCenter);
    m_drag.setBackgroundColor(AKTheme::ControlAccent.resolve(colorScheme()));
    m_drag.setVisible(false);
    m_dragText.setFontSize(12.f);
    m_dragText.setTextColor(AKTheme::White);
}

void RemindersWindow::present() noexcept
{
    if (!mapped())
        setMapped(true);

    activate();
}

/* ---------------------------------------- What's shown ---------------------------------------- */

void RemindersWindow::setSidebarShown(bool shown) noexcept
{
    m_sidebarShown = shown;
    sidebar.setVisible(shown);
    m_sidebarShadow.setVisible(shown);
    m_buttonsBox.setVisible(!shown);
}

const List *RemindersWindow::shownList() const noexcept
{
    return m_view.starts_with("list:") && m_search.text().empty() ? App::Data().list(m_view.substr(5)) : nullptr;
}

std::string RemindersWindow::viewTitle(const std::string &view) const noexcept
{
    if (view.starts_with("tag:"))
        return "#" + view.substr(4);

    if (view.starts_with("list:"))
    {
        const List *l { App::Data().list(view.substr(5)) };
        return l ? l->name : std::string();
    }

    std::string title { view };
    title[0] = char(title[0] - 32);
    return title;
}

CZAdaptiveColor RemindersWindow::viewColor(const std::string &view) const noexcept
{
    const List *l { view.starts_with("list:") ? App::Data().list(view.substr(5)) : nullptr };

    return l ? CZAdaptiveColor(l->color) : view == "today" ? AKTheme::SystemBlue : view == "scheduled" ? AKTheme::SystemRed :
           view == "flagged" ? AKTheme::SystemOrange : view == "completed" ? CompletedColor : AllColor;
}

bool RemindersWindow::inView(const Reminder &r, const std::string &view) const noexcept
{
    if (view == "all")
        return true;

    if (view == "completed")
        return r.completed.has_value();

    if (view == "flagged")
        return r.flagged;

    if (view.starts_with("list:"))
        return view.compare(5, std::string::npos, r.list) == 0;

    if (view.starts_with("tag:"))
        return std::find(r.tags.begin(), r.tags.end(), view.substr(4)) != r.tags.end();

    if (!r.due)
        return false;

    // Today's also has what's late
    const int64_t day { DayNumber(DayOf(*r.due)) }, today { DayNumber(Today()) };
    return view == "scheduled" || day == today || (day < today && (!r.completed || m_lingering.contains(r.id)));
}

size_t RemindersWindow::count(const std::string &view) const noexcept
{
    const auto &all { App::Data().reminders };
    return size_t(std::count_if(all.begin(), all.end(), [&](const Reminder &r){ return !r.completed && inView(r, view); }));
}

Sort RemindersWindow::sortOf(const std::string &view) const noexcept
{
    const auto &sort { App::Data().settings.sort };
    const auto it { sort.find(view) };
    return it == sort.end() ? Sort::Manual : it->second;
}

bool RemindersWindow::showsCompleted() const noexcept
{
    return App::Data().settings.showCompleted.contains(m_search.text().empty() ? m_view : "search");
}

void RemindersWindow::reload() noexcept
{
    // What's shown went
    if ((m_view.starts_with("list:") && !App::Data().list(m_view.substr(5))) ||
        (m_view.starts_with("tag:") && std::none_of(App::Data().reminders.begin(), App::Data().reminders.end(), [this](const Reminder &r){ return inView(r, m_view); })))
        m_view = "today";

    reloadSidebar();
    reloadPage();
    updateMenuBar();
}

void RemindersWindow::reloadSidebar() noexcept
{
    const Store &store { App::Data() };
    m_reloading = true;

    /* What there is */

    std::vector<std::string> tiles { "today", "scheduled", "all", "flagged", "completed" };
    const auto &pinned { store.settings.pinned };
    const auto isPinned { [&pinned](const List &l){ return std::find(pinned.begin(), pinned.end(), l.id) != pinned.end(); } };

    for (const std::string &id : pinned)
        if (store.list(id))
            tiles.push_back("list:" + id);

    const auto places { App::Places() };
    std::set<std::string> tags;

    for (const Reminder &r : store.reminders)
        if (!r.completed)
            tags.insert(r.tags.begin(), r.tags.end());

    if (m_view.starts_with("tag:"))
        tags.insert(m_view.substr(4)); // Until another one is shown

    const auto iconOf { [&store](const List &l) -> std::string {
        const auto it { store.settings.icons.find(l.id) };
        return it == store.settings.icons.end() ? ListDialog::DefaultIcon : it->second;
    } };

    // Made again only if it changed
    std::string now;

    for (const std::string &t : tiles)
        now += t + '\1';

    for (const auto &[account, name] : places)
        now += account + '\1' + name + '\2';

    for (const List &l : store.lists)
        now += l.id + '\1' + l.name + '\1' + ColorText(l.color) + iconOf(l) + '\2';

    for (const std::string &tag : tags)
        now += tag + '\1';

    if (now != m_sidebarWas)
    {
        m_sidebarWas = now;
        m_spinners.clear();
        m_counts.clear();
        m_lists.clear();
        m_tagNodes.clear();
        m_tileNodes.clear();
        m_tileRows.clear();

        // Two in each row
        for (size_t i = 0; i < tiles.size(); i++)
        {
            if (i % 2 == 0)
            {
                auto &row { m_tileRows.emplace_back(std::make_unique<AKContainer>(YGFlexDirectionRow, false, &m_tiles)) };
                row->layout().setGap(YGGutterColumn, 8.f);
            }

            auto &tile { m_tileNodes.emplace_back(std::make_unique<Tile>(tiles[i], m_tileRows.back().get())) };
            tile->onClick = [this, view { tiles[i] }]{ later([this, view]{ setKeyboardFocus(true); go(view); }); };
            tile->onContextMenu = [this, view { tiles[i] }](const CZPointerButtonEvent &e){ showListMenu(view, e); };
        }

        // As wide as the others
        if (tiles.size() % 2 == 1)
        {
            auto &space { m_tileRows.emplace_back(std::make_unique<AKContainer>(YGFlexDirectionRow, false, m_tileRows.back().get())) };
            space->layout().setFlex(1.f);
            space->layout().setPadding(YGEdgeHorizontal, 8.f); // The tiles'
        }

        for (const auto &[account, name] : places)
        {
            std::vector<const List*> lists;

            for (const List &l : store.lists)
                if (l.account == account && !isPinned(l))
                    lists.push_back(&l);

            if (lists.empty() && account.empty())
                continue;

            AKSidebarSection &section { m_lists.addSection(places.size() > 1 ? name : "My Lists") };

            for (const List *l : lists)
            {
                const std::string view { "list:" + l->id };
                AKSidebarItem &item { section.addItem(l->name, iconOf(*l), CZAdaptiveColor(l->color), view) };
                item.layout().setHeight(32.f);
                item.setEmphasizesSelection(false);
                item.tile.setSize(22);
                item.tile.setBorderRadius(CZBorderRadius::Make(11));
                item.tile.icon.setSize(15);
                item.onContextMenu.subscribe(this, [this, view](const CZPointerButtonEvent &e){ showListMenu(view, e); });
                item.onDoubleClicked.subscribe(this, [this, id { l->id }]{ later([this, id]{ editList(id); }); });

                auto &text { m_counts[view] = std::make_unique<AKText>("", &item) };
                text->setInputRegion(&NoInput);
                text->setFontSize(13.f);
                text->setTextColor(AKTheme::SecondaryLabel);
                text->layout().setMarginAuto(YGEdgeLeft);
                text->layout().setFlexShrink(0.f);
            }

            if (!account.empty())
            {
                auto &spinner { m_spinners[account] = std::make_unique<AKActivityIndicator>(12, &section) };
                spinner->layout().setPositionType(YGPositionTypeAbsolute);
                spinner->layout().setPosition(YGEdgeRight, 6.f);
                spinner->layout().setPosition(YGEdgeTop, 7.f);
                spinner->setVisible(App::Syncing(account));

                if (App::Syncing(account))
                    spinner->start();
            }
        }

        // After the lists
        m_tags.setParent(nullptr);
        m_tags.setParent(&m_lists);
        m_tags.setVisible(!tags.empty());

        for (const std::string &tag : tags)
        {
            auto &chip { m_tagNodes["tag:" + tag] = std::make_unique<TagChip>("#" + tag, &m_tagsBox) };
            chip->onClick = [this, tag]{ later([this, tag]{ setKeyboardFocus(true); go("tag:" + tag); }); };
        }
    }

    /* How many, and which one is shown */

    const std::string view { m_search.text().empty() ? m_view : "" };

    for (const auto &tile : m_tileNodes)
    {
        const std::string &key { tile->key };
        const List *l { key.starts_with("list:") ? store.list(key.substr(5)) : nullptr };
        tile->set(viewTitle(key), l ? iconOf(*l) : key == "today" ? "calendar_today" : key == "scheduled" ? "calendar_month" : key == "all" ? "inbox" :
                  key == "flagged" ? "flag" : "check", viewColor(key), key == "completed" ? "" : std::to_string(count(key)));
        tile->setDay(key == "today" ? std::to_string(Today().d) : "");
        tile->setSelected(key == view);
    }

    for (const auto &[key, text] : m_counts)
        text->setText(std::to_string(count(key)));

    for (const auto &[key, chip] : m_tagNodes)
        chip->setSelected(key == view);

    m_lists.setSelectedItem(m_lists.item(view));
    m_reloading = false;
}

std::vector<RemindersWindow::Entry> RemindersWindow::entries() noexcept
{
    const Store &store { App::Data() };
    const std::string query { Trim(Fold(m_search.text())) };
    const bool searching { !query.empty() };
    const std::string view { searching ? "search" : m_view };
    const bool completedToo { showsCompleted() || view == "completed" };
    const Sort sort { searching || sortable() ? sortOf(view) : Sort::DueDate };
    const bool tree { view == "all" || view.starts_with("list:") };
    const auto done { [this](const Reminder *r){ return r->completed && !m_lingering.contains(r->id); } };

    std::vector<const Reminder*> all;

    for (const Reminder &r : store.reminders)
    {
        const bool editing { m_draft && !m_draft->isNew && m_draft->r.id == r.id };

        if (editing || ((searching ? Matches(r, query) : inView(r, m_view)) && (completedToo || !done(&r))))
            all.push_back(&r);
    }

    std::sort(all.begin(), all.end(), [&](const Reminder *a, const Reminder *b){
        if (view == "completed")
            return a->completed.value_or(0) != b->completed.value_or(0) ? a->completed.value_or(0) > b->completed.value_or(0) : a->id < b->id;

        if (done(a) != done(b))
            return done(b);

        switch (sort)
        {
        case Sort::DueDate:
            if (a->due.has_value() != b->due.has_value()) return a->due.has_value();
            if (a->due && DayOf(*a->due) == DayOf(*b->due) && a->allDay != b->allDay) return a->allDay;
            if (a->due && *a->due != *b->due) return *a->due < *b->due;
            break;
        case Sort::Created:
            if (a->created != b->created) return a->created < b->created;
            break;
        case Sort::Priority:
            if (a->priority != b->priority) return a->priority > b->priority;
            break;
        case Sort::Title:
            if (const std::string x { Fold(a->title) }, y { Fold(b->title) }; x != y) return x < y;
            break;
        case Sort::Manual: break;
        }

        return a->order != b->order ? a->order < b->order : a->id < b->id;
    });

    std::vector<Entry> out;
    const auto header { [&out](const std::string &text, CZAdaptiveColor color = AKTheme::SecondaryLabel, bool large = false){
        Entry e;
        e.header = text;
        e.color = color;
        e.large = large;
        out.push_back(std::move(e));
    } };
    const auto reminder { [&out](const Reminder *r, int indent = 0){
        Entry e;
        e.r = r;
        e.indent = indent;
        out.push_back(std::move(e));
    } };

    /// @p some with their subtasks below them
    const auto put { [&](const std::vector<const Reminder*> &some){
        std::map<std::string, std::vector<const Reminder*>> children; // By the parent's
        std::set<std::string> uids;

        for (const Reminder *r : some)
            uids.insert(r->uid);

        const auto isChild { [&](const Reminder *r){ return tree && !r->parent.empty() && r->parent != r->uid && uids.contains(r->parent); } };

        for (const Reminder *r : some)
            if (isChild(r))
                children[r->parent].push_back(r);

        // One level, as macOS's (deeper ones, or in a circle, are at the first one)
        std::set<const Reminder*> placed;

        for (const Reminder *r : some)
            if (!isChild(r))
            {
                reminder(r);
                placed.insert(r);

                for (const Reminder *child : children[r->uid])
                {
                    reminder(child, 1);
                    placed.insert(child);
                }
            }

        for (const Reminder *r : some)
            if (!placed.contains(r))
                reminder(r);
    } };

    const auto groups { [&](const std::function<std::string(const Reminder &r)> &nameOf, const std::vector<std::string> &always = {}){
        // In the order they come, after the ones always there
        std::vector<std::pair<std::string, std::vector<const Reminder*>>> found;

        for (const std::string &name : always)
            found.push_back({ name, {} });

        for (const Reminder *r : all)
        {
            const std::string name { nameOf(*r) };
            auto it { std::find_if(found.begin(), found.end(), [&name](const auto &g){ return g.first == name; }) };

            if (it == found.end())
                it = found.insert(found.end(), { name, {} });

            it->second.push_back(r);
        }

        for (const auto &[name, some] : found)
        {
            if (!name.empty())
                header(name);

            put(some);
        }
    } };

    const int64_t today { DayNumber(Today()) };

    if (searching || view == "all")
    {
        // In the sidebar's order
        std::vector<const List*> lists;

        for (const auto &[account, name] : App::Places())
            for (const List &l : store.lists)
                if (l.account == account)
                    lists.push_back(&l);

        for (const List *list : lists)
        {
            const List &l { *list };
            std::vector<const Reminder*> some;
            std::copy_if(all.begin(), all.end(), std::back_inserter(some), [&l](const Reminder *r){ return r->list == l.id; });

            if (some.empty() && !(m_draft && m_draft->isNew && m_draft->r.list == l.id))
                continue;

            header(l.name, CZAdaptiveColor(l.color), true);
            put(some);
        }
    }
    else if (view == "today")
        groups([today](const Reminder &r) -> std::string {
            if (r.allDay || !r.due || DayNumber(DayOf(*r.due)) < today)
                return "";

            const int minute { MinuteOf(*r.due) };
            return minute < 12 * 60 ? "Morning" : minute < 18 * 60 ? "Afternoon" : "Tonight";
        }, { "", "Morning", "Afternoon", "Tonight" });
    else if (view == "scheduled")
        groups([today](const Reminder &r) -> std::string {
            if (!r.due)
                return "";

            const Day day { DayOf(*r.due) };
            const int64_t days { DayNumber(day) - today };

            if (days < 0)
                return "Past Due";

            if (days < 2)
                return days == 0 ? "Today" : "Tomorrow";

            if (days < 8)
                return std::string(WeekDayName(WeekDay(day))) + ", " + MonthName(day.m) + " " + std::to_string(day.d);

            const Day now { Today() };
            return (day.y == now.y && day.m == now.m ? "Rest of " : "") + std::string(MonthName(day.m)) + (day.y == now.y ? "" : " " + std::to_string(day.y));
        });
    else if (view == "completed")
        groups([today](const Reminder &r) -> std::string {
            const Day day { DayOf(r.completed.value_or(Now())) };
            const int64_t ago { today - DayNumber(day) };

            return ago <= 0 ? "Today" : ago == 1 ? "Yesterday" : ago <= 7 ? "Previous 7 Days" : ago <= 30 ? "Previous 30 Days" :
                   day.y == Today().y ? MonthName(day.m) : std::to_string(day.y);
        });
    else
        put(all);

    // The one being made
    if (m_draft && m_draft->isNew)
    {
        Entry e;
        auto at { out.end() };
        const auto after { std::find_if(out.begin(), out.end(), [this](const Entry &o){ return o.r && o.r->id == m_draft->after; }) };

        if (after != out.end())
        {
            at = after + 1;

            // After its subtasks, or among them
            e.indent = tree && !m_draft->r.parent.empty() ? 1 : 0;

            while (e.indent == 0 && at != out.end() && at->r && at->indent > 0)
                ++at;
        }
        else if (view == "all")
        {
            // The last one of its list
            const List *l { store.list(m_draft->r.list) };
            at = std::find_if(out.begin(), out.end(), [l](const Entry &o){ return l && o.large && o.header == l->name; });

            if (at != out.end())
                for (++at; at != out.end() && at->header.empty(); ++at);
        }
        else if (view == "today")
            at = std::find_if(out.begin(), out.end(), [](const Entry &o){ return !o.header.empty(); });
        else if (view.starts_with("list:"))
            at = std::find_if(out.begin(), out.end(), [&done](const Entry &o){ return o.r && o.indent == 0 && done(o.r); });

        out.insert(at, e);
    }

    return out;
}

void RemindersWindow::reloadPage() noexcept
{
    const Store &store { App::Data() };
    const bool searching { !m_search.text().empty() };
    const std::string view { searching ? "search" : m_view };
    const List *list { shownList() };
    auto items { entries() };

    /* Above them */

    m_title.setText(searching ? "Results for “" + m_search.text() + "”" : viewTitle(m_view));
    m_title.setTextColor(searching ? AKTheme::Label : m_view.starts_with("tag:") ? AKTheme::Label : viewColor(m_view));
    m_titleCount.setText(list ? std::to_string(count(m_view)) : "");
    m_titleCount.setTextColor(viewColor(m_view));
    m_titleCount.setVisible(list);

    const std::string query { Trim(Fold(m_search.text())) };
    const auto completed { std::count_if(store.reminders.begin(), store.reminders.end(), [&](const Reminder &r){
        return r.completed && (searching ? Matches(r, query) : inView(r, m_view)); }) };
    m_completedText.setText(std::to_string(completed) + " Completed" + (searching || m_view == "today" || completed == 0 ? "" : "  •"));
    m_completedRow.setVisible(completed > 0 || (sortable() && !searching)); // Where most complete them it's always there: the rows don't jump
    m_clear.setVisible(!searching && m_view != "today" && completed > 0);
    m_showCompleted.setVisible(m_view != "completed" || searching);
    m_showCompleted.setText(showsCompleted() ? "Hide" : "Show");

    /* The reminders */

    size_t reminders { 0 }, total { 0 };
    const size_t limit { m_limit };
    const bool listShown { !searching && (m_view == "today" || m_view == "scheduled" || m_view == "flagged" || m_view == "completed" || m_view.starts_with("tag:")) };

    for (const Entry &e : items)
        total += e.header.empty();

    std::vector<AKNode*> nodes;
    std::set<std::string> rows, headers;
    m_order.clear();

    for (const Entry &e : items)
    {
        if (!e.header.empty())
        {
            if (reminders >= limit)
                break;

            auto &node { m_headers[e.header] };

            if (!node)
                node = std::make_unique<GroupHeader>(e.header, nullptr);

            node->set(e.header, e.color, e.large);
            headers.insert(e.header);
            nodes.push_back(node.get());
            continue;
        }

        if (reminders++ >= limit && e.r && !(m_draft && m_draft->r.id == e.r->id))
            continue;

        const bool editing { m_draft && (!e.r || (!m_draft->isNew && m_draft->r.id == e.r->id)) };
        const Reminder &r { editing ? m_draft->r : *e.r };
        const std::string key { e.r ? e.r->id : Draft::New };
        auto &row { m_rows[key] };

        if (!row)
        {
            row = std::make_unique<ReminderRow>(key, nullptr);
            row->onToggle = [this, key]{ later([this, key]{
                // Being edited: saved first
                const bool draft { m_draft && m_draft->key() == key };
                const std::string id { draft ? finish() : key };

                if (const Reminder *r { App::Data().reminder(id) })
                    toggle(id, !r->completed);
            }); };
            row->onInfo = [this, key]{ later([this, key]{ openInfo(key); }); };
            row->onButton = [this, key](const CZPointerButtonEvent &e){ rowButton(key, e); };
            row->onMove = [this]{ rowMoved(); };
            row->onSubmit = [this]{ later([this]{ submit(); }); };
            row->onCancel = [this]{ later([this]{
                const std::string id { finish() };
                setKeyboardFocus(true);

                if (!id.empty())
                    select({ id });
            }); };
            row->onChip = [this](const std::string &what, const CZPointerButtonEvent *e){ chip(what, e); };
        }

        const List *l { store.list(r.list) };
        ReminderRow::Look look;
        look.color = l ? CZAdaptiveColor(l->color) : AKTheme::SystemBlue;
        look.list = listShown && l ? l->name : std::string();
        look.done = r.completed.has_value();
        look.editable = l && !l->readOnly;
        look.selected = m_selected.contains(key);
        look.indent = e.indent;
        row->show(r, look);

        if (editing && !row->editing())
        {
            row->edit(r);
            row->onFocusLost = [this]{ later([this]{ maybeFinish(); }); };
        }
        else if (!editing && row->editing())
            row->endEdit();

        rows.insert(key);
        nodes.push_back(row.get());
        m_order.push_back(key);
    }

    std::erase_if(m_rows, [&rows](const auto &r){ return !rows.contains(r.first); });
    std::erase_if(m_headers, [&headers](const auto &h){ return !headers.contains(h.first); });
    std::erase_if(m_selected, [&rows](const std::string &id){ return !rows.contains(id); });

    // Only what isn't in its place is moved (the one being edited keeps the keyboard)
    for (size_t i = 0; i < nodes.size(); i++)
    {
        const auto &now { m_items.children() };

        if (i >= now.size())
            nodes[i]->setParent(&m_items);
        else if (now[i] != nodes[i])
            nodes[i]->insertBefore(now[i]);
    }

    m_more.setVisible(reminders > limit);

    // Nothing: told in the middle
    m_empty.setVisible(total == 0);

    if (total == 0)
        m_empty.setText(searching ? "No Results" : completed > 0 && m_view != "completed" ? "All Reminders Completed" : m_view == "completed" ? "No Completed Reminders" : "No Reminders");

    m_add.setEnabled(!store.defaultList().empty());
    updateWidths();
}

void RemindersWindow::updateWidths() noexcept
{
    const float width { float(m_main.worldRect().width()) - 2.f * Margin };

    for (const auto &[key, row] : m_rows)
        row->setWidth(width);
}

void RemindersWindow::layoutEvent(const CZLayoutEvent &e)
{
    MToplevel::layoutEvent(e);
    updateWidths();
}

void RemindersWindow::go(const std::string &view) noexcept
{
    const bool searching { !m_search.text().empty() };

    if (view == m_view && !searching)
        return;

    finish();
    m_selected.clear();
    m_lingering.clear();
    m_view = view;
    m_limit = PageSize;
    m_scroll.setOffsetY(0);

    if (searching)
        m_search.clear();

    reload();
}

void RemindersWindow::show(const std::string &id) noexcept
{
    finish();
    const Reminder *r { App::Data().reminder(id) };

    if (!r)
        return;

    const std::string view { "list:" + r->list };
    go(r->completed && !App::Data().settings.showCompleted.contains(view) ? "completed" : view);
    select({ id });
    reveal(id);
}

void RemindersWindow::toggle(const std::string &id, bool completed) noexcept
{
    const Reminder *r { App::Data().reminder(id) };

    if (!r || !App::Data().editable(id) || r->completed.has_value() == completed)
        return;

    if (completed)
    {
        // Still there for a moment: it can be taken back
        m_lingering[id] = CZTime::Ms() + LingerMs;

        for (const Reminder *child : App::Data().subtasks(*r))
            if (!child->completed)
                m_lingering[child->id] = m_lingering[id];

        m_lingerTimer.start(LingerMs);
    }
    else
        m_lingering.erase(id);

    App::Edit(completed ? "Mark as Completed" : "Mark as Incomplete", [&](Store &store){ store.complete(id, completed); });
}

/* ------------------------------------------ Selection ------------------------------------------ */

std::vector<std::string> RemindersWindow::selection() const noexcept
{
    std::vector<std::string> out;

    for (const std::string &key : m_order)
        if (m_selected.contains(key))
            out.push_back(key);

    return out;
}

std::vector<std::string> RemindersWindow::editableSelection() const noexcept
{
    auto ids { selection() };
    std::erase_if(ids, [](const std::string &id){ return !App::Data().editable(id); });
    return ids;
}

void RemindersWindow::select(const std::set<std::string> &ids) noexcept
{
    m_selected = ids;

    if (ids.size() == 1)
        m_anchor = m_cursor = *ids.begin();

    reloadPage();
    updateMenuBar();
}

void RemindersWindow::moveSelection(int by, bool extend) noexcept
{
    if (m_order.empty())
        return;

    const auto index { [this](const std::string &key){ return std::find(m_order.begin(), m_order.end(), key) - m_order.begin(); } };
    const auto size { std::ptrdiff_t(m_order.size()) };
    const auto from { index(m_cursor) };
    const auto to { m_selected.empty() || from == size ? (by > 0 ? 0 : size - 1) : std::clamp<std::ptrdiff_t>(from + by, 0, size - 1) };
    m_cursor = m_order[size_t(to)];

    if (!extend || index(m_anchor) == size)
        m_anchor = m_cursor;

    const auto [first, last] { std::minmax({ index(m_anchor), to }) }; // By value (the braces)
    m_selected = { m_order.begin() + first, m_order.begin() + last + 1 };
    reloadPage();
    updateMenuBar();
    reveal(m_cursor);
}

void RemindersWindow::reveal(const std::string &key) noexcept
{
    // Once it's placed
    later([this, key]{ later([this, key]{
        const auto it { m_rows.find(key) };

        if (it == m_rows.end())
            return;

        const SkIRect view { m_scroll.worldRect() }, rect { it->second->worldRect() };

        if (rect.fBottom > view.fBottom - 8)
            m_scroll.setOffsetY(int(m_scroll.offsetY()) - (rect.fBottom - view.fBottom + 8));
        else if (rect.fTop < view.fTop)
            m_scroll.setOffsetY(key == m_order.front() ? 0 : int(m_scroll.offsetY()) + (view.fTop - rect.fTop));
    }); });
}

/* ------------------------------------------- Editing ------------------------------------------- */

ReminderRow *RemindersWindow::draftRow() const noexcept
{
    const auto it { m_draft ? m_rows.find(m_draft->key()) : m_rows.end() };
    return it == m_rows.end() ? nullptr : it->second.get();
}

void RemindersWindow::newReminder(const std::string &afterId) noexcept
{
    finish();
    const Store &store { App::Data() };

    // Not where they couldn't be
    if (m_view == "completed" || !m_search.text().empty())
        go("list:" + store.defaultList());

    const Reminder *after { store.reminder(afterId) };
    const List *list { shownList() };

    Draft d;
    d.isNew = true;
    d.r.list = list && !list->readOnly ? list->id : after && store.editable(afterId) ? after->list : store.defaultList();

    if (d.r.list.empty() || (list && list->readOnly))
        return tell(list ? "“" + list->name + "” can’t be changed." : "There’s no list to add reminders to.", list ? "" : "Add a list first.");

    if (after)
    {
        d.after = afterId;

        if (after->list == d.r.list && store.parentOf(*after))
            d.r.parent = after->parent;
    }

    // As what's shown
    if (m_view == "today" || m_view == "scheduled")
    {
        d.r.due = LocalTime(m_view == "scheduled" && after && after->due ? DayOf(*after->due) : Today());
        d.r.allDay = true;
    }
    else if (m_view == "flagged")
        d.r.flagged = true;
    else if (m_view.starts_with("tag:"))
        d.r.tags.push_back(m_view.substr(4));

    d.original = d.r;
    m_draft = std::move(d);
    m_selected.clear();
    reloadPage();

    if (ReminderRow *row { draftRow() })
        row->focusTitle();

    reveal(Draft::New);
    updateMenuBar();
}

void RemindersWindow::edit(const std::string &id, std::optional<SkPoint> at) noexcept
{
    if (m_draft && m_draft->key() == id)
        return;

    finish();
    const Reminder *r { App::Data().reminder(id) };

    if (!r || !App::Data().editable(id))
        return;

    Draft d;
    d.r = d.original = *r;
    m_draft = std::move(d);
    m_selected.clear();
    reloadPage();

    if (ReminderRow *row { draftRow() })
        row->focusTitle(false, at);

    reveal(id);
    updateMenuBar();
}

std::string RemindersWindow::finish(bool keepEmpty) noexcept
{
    if (!m_draft)
        return {};

    ReminderRow *row { draftRow() };
    Draft d { std::move(*m_draft) };
    m_draft.reset();
    Reminder &r { d.r };
    const bool focused { row && row->focused() };

    if (row)
    {
        row->onFocusLost = {};
        std::string title { Trim(row->title()) };

        for (const std::string &tag : TakeTags(title))
            if (std::find(r.tags.begin(), r.tags.end(), tag) == r.tags.end())
                r.tags.push_back(tag);

        r.title = title;
        r.notes = Trim(row->notes());
    }

    if (focused)
        setKeyboardFocus(true);

    if (!r.due)
        r.rule.clear();

    if (d.isNew)
    {
        if (r.title.empty() && r.notes.empty() && !keepEmpty)
        {
            reloadPage();
            return {};
        }

        if (r.title.empty())
            r.title = "New Reminder";

        std::string id;
        App::Edit("New Reminder", [&](Store &store){
            if (!store.list(r.list))
                return;

            id = store.add(r.list, r).id;
            const Reminder *after { store.reminder(d.after) };

            if (!after || after->list != r.list)
                return;

            // Before what came after it
            const Reminder *next { nullptr };

            for (const Reminder &o : store.reminders)
                if (o.list == r.list && o.id != id && o.id != after->id && o.parent == r.parent &&
                    (o.order != after->order ? o.order > after->order : o.id > after->id) && (!next || o.order < next->order))
                    next = &o;

            if (next)
                store.place({ id }, std::string(next->id));
        });
        return id;
    }

    const Reminder &was { d.original };

    if (r.title.empty())
        r.title = was.title; // It has to have one

    if (r == was || !App::Data().reminder(r.id))
    {
        reloadPage();
        return r.id;
    }

    // Only what was edited: the rest may have changed meanwhile
    App::Edit("Edit Reminder", [&](Store &store){
        Reminder *now { store.reminder(r.id) };

        if (r.title != was.title)     now->title = r.title;
        if (r.notes != was.notes)     now->notes = r.notes;
        if (r.flagged != was.flagged) now->flagged = r.flagged;
        if (r.tags != was.tags)       now->tags = r.tags;
        if (r.due != was.due || r.allDay != was.allDay)
        {
            now->due = r.due;
            now->allDay = r.allDay;
            now->rule = r.rule;
        }
    });
    return r.id;
}

void RemindersWindow::maybeFinish() noexcept
{
    const ReminderRow *row { draftRow() };

    // Not if another window has the keyboard: it comes back
    if (!m_draft || (row && row->focused()) || m_menuComing || m_menu.mapped() || !states().has(CZWinActivated))
        return;

    finish();
}

void RemindersWindow::submit() noexcept
{
    const ReminderRow *row { draftRow() };

    if (!row)
        return;

    const bool empty { Trim(row->title()).empty() };
    const std::string id { finish() };

    if (!empty && !id.empty())
        newReminder(id);
}

void RemindersWindow::chip(const std::string &what, const CZPointerButtonEvent *e) noexcept
{
    if (!m_draft)
        return;

    const auto set { [this](const std::function<void(Reminder &r)> &change){
        later([this, change]{
            if (!m_draft)
                return;

            change(m_draft->r);

            if (ReminderRow *row { draftRow() })
                row->updateChips(m_draft->r);
        });
    } };

    const auto custom { [this]{ later([this]{
        if (m_draft)
            openInfo(m_draft->key());
    }); } };

    if (what == "flag")
        set([](Reminder &r){ r.flagged = !r.flagged; });
    else if (what == "no-date")
        set([](Reminder &r){ r.due.reset(); r.allDay = true; });
    else if (what == "no-time")
        set([](Reminder &r){ r.due = LocalTime(DayOf(r.due.value_or(Now()))); r.allDay = true; });
    else if (what == "date" && e)
        menuFor(*e, [=, this]{
            fillDates(m_menu, [set](std::optional<Day> day){
                set([day](Reminder &r){
                    if (day)
                        r.due = LocalTime(*day, r.due && !r.allDay ? MinuteOf(*r.due) : 0);
                });
            }, custom);
        });
    else if (what == "time" && e)
        menuFor(*e, [=, this]{
            for (const int hour : { 9, 12, 15, 18, 21 })
                m_menu.addAction(FormatTime(hour * 60), [set, hour]{ set([hour](Reminder &r){
                    r.due = LocalTime(DayOf(r.due.value_or(Now())), hour * 60);
                    r.allDay = false;
                }); });

            m_menu.addDivider();
            m_menu.addAction("Custom…", custom);
        });
}

void RemindersWindow::openInfo(const std::string &key) noexcept
{
    // What's being edited is saved first
    const std::string id { m_draft && m_draft->key() == key ? finish(true) : key };
    finish();
    const Reminder *r { App::Data().reminder(id) };

    if (!r)
        return;

    select({ id });

    // Once it's placed
    later([this, id]{ later([this, id]{
        const Reminder *r { App::Data().reminder(id) };
        const auto row { m_rows.find(id) };

        if (!r || row == m_rows.end())
            return;

        m_info = std::make_unique<InfoPopover>(*r);
        InfoPopover *info { m_info.get() };
        info->onMappedChanged.subscribe(this, [this, info]{
            if (info->mapped())
                return;

            later([this, info]{
                if (m_info.get() != info || info->mapped())
                    return;

                const auto r { info->commit() };
                m_info.reset();

                if (!r)
                    return;

                App::Edit("Edit Reminder", [this, &r](Store &store){
                    const std::string list { r->list };
                    Reminder *now { store.reminder(r->id) };

                    if (!now)
                        return;

                    const std::string was { now->list };
                    const int64_t order { now->order };
                    *now = *r;
                    now->list = was;
                    now->order = order;

                    if (list != was)
                        m_selected = { store.move(r->id, list) };
                });
            });
        });

        // Only the part of it in view
        SkIRect rect { row->second->infoButton().worldRect() };

        if (rect.isEmpty() || !rect.intersect(m_scroll.worldRect()))
            rect = m_scroll.worldRect();

        rect.offset(-worldRect().x(), -worldRect().y());
        info->open(*this, rect);
    }); });
}

void RemindersWindow::change(const std::string &name, const std::function<void(Reminder &r)> &change) noexcept
{
    const auto ids { editableSelection() };

    if (!ids.empty())
        App::Edit(name, [&](Store &store){
            for (const std::string &id : ids)
                if (Reminder *r { store.reminder(id) })
                    change(*r);
        });
}

void RemindersWindow::removeReminders(const std::vector<std::string> &ids) noexcept
{
    if (ids.empty())
        return;

    const auto remove { [this, ids]{
        // The one after them is selected
        std::string next;
        bool passed { false };

        for (const std::string &key : m_order)
            if (std::find(ids.begin(), ids.end(), key) != ids.end())
                passed = true;
            else if (next.empty() || passed)
            {
                next = key;

                if (passed)
                    break;
            }

        App::Edit(ids.size() == 1 ? "Delete Reminder" : "Delete Reminders", [&ids](Store &store){
            for (const std::string &id : ids)
                store.remove(id);
        });

        if (m_rows.contains(next))
            select({ next });
    } };

    // With more than what's seen
    size_t subtasks { 0 };

    for (const std::string &id : ids)
        if (const Reminder *r { App::Data().reminder(id) })
            for (const Reminder *child : App::Data().subtasks(*r))
                subtasks += std::find(ids.begin(), ids.end(), child->id) == ids.end();

    if (subtasks == 0)
        return remove();

    ask(ids.size() == 1 ? "Delete “" + TitleOf(ids.front()) + "”?" : "Delete " + Count(ids.size(), "reminder", "reminders") + "?",
        "This will also delete " + Count(subtasks, "subtask", "subtasks") + ".", { "Cancel", "Delete" }, [remove](size_t button){
            if (button == 1)
                remove();
        });
}

void RemindersWindow::indent(bool in) noexcept
{
    const bool tree { m_search.text().empty() && (m_view == "all" || m_view.starts_with("list:")) };

    if (!tree)
        return;

    // The one being edited: goes on being so
    if (m_draft)
    {
        if (const std::string id { finish() }; !id.empty())
        {
            select({ id });
            indent(in);
            edit(id);
        }
        return;
    }

    const auto ids { editableSelection() };
    const Store &data { App::Data() };
    std::map<std::string, std::string> parents; // By id: the uid of their new one

    for (const std::string &id : ids)
    {
        const Reminder *r { data.reminder(id) };
        const bool isChild { data.parentOf(*r) != nullptr };

        if (!in && isChild)
            parents[id] = "";

        if (!in || isChild || !data.subtasks(*r).empty())
            continue;

        // The first one above that isn't a subtask, nor becomes one
        for (auto at { std::find(m_order.begin(), m_order.end(), id) }; at != m_order.begin(); )
        {
            const Reminder *above { data.reminder(*--at) };

            if (!above || above->list != r->list)
                break;

            if (!data.parentOf(*above) && !parents.contains(above->id))
            {
                parents[id] = above->uid;
                break;
            }
        }
    }

    if (parents.empty())
        return;

    App::Edit(in ? "Indent Reminder" : "Outdent Reminder", [&](Store &store){
        for (const std::string &id : ids)
        {
            const auto it { parents.find(id) };

            if (it == parents.end())
                continue;

            Reminder *r { store.reminder(id) };
            const Reminder *was { store.parentOf(*r) };

            // Out: right after the one it was in
            std::string before;

            if (!in && was)
            {
                const Reminder *next { nullptr };

                for (const Reminder &o : store.reminders)
                    if (o.list == r->list && o.parent.empty() && o.id != was->id && o.order > was->order && (!next || o.order < next->order))
                        next = &o;

                before = next ? next->id : "";
            }

            r->parent = it->second;
            store.place({ id }, before); // In: the last one
        }
    });
}

void RemindersWindow::moveTo(const std::vector<std::string> &ids, const std::string &list) noexcept
{
    const List *to { App::Data().list(list) };

    if (!to || to->readOnly)
        return;

    std::set<std::string> now;
    App::Edit(ids.size() == 1 ? "Move Reminder" : "Move Reminders", [&](Store &store){
        for (const std::string &id : ids)
            if (const Reminder *r { store.reminder(id) }; r && store.editable(id) && r->list != list) // Not a subtask moved already
                now.insert(store.move(id, list));
    });

    if (!now.empty())
        select(now);
}

std::string RemindersWindow::textOf(const std::vector<std::string> &ids) const noexcept
{
    std::string out;

    for (const std::string &id : ids)
        if (const Reminder *r { App::Data().reminder(id) })
            out += (out.empty() ? "" : "\n") + r->title;

    return out;
}

void RemindersWindow::pasteText(const std::string &text) noexcept
{
    const List *shown { shownList() };
    const std::string list { shown ? shown->id : App::Data().defaultList() };

    if (list.empty() || (shown && shown->readOnly))
        return;

    std::set<std::string> ids;
    std::vector<std::string> lines;

    for (size_t i = 0; i <= text.size(); )
    {
        const size_t end { std::min(text.find('\n', i), text.size()) };

        if (std::string line { Trim(text.substr(i, end - i)) }; !line.empty())
            lines.push_back(line);

        i = end + 1;
    }

    if (lines.empty() || lines.size() > 500)
        return;

    App::Edit(lines.size() == 1 ? "Paste Reminder" : "Paste Reminders", [&](Store &store){
        for (const std::string &line : lines)
        {
            Reminder r;
            r.title = line;
            r.flagged = m_view == "flagged";

            if (m_view == "today" || m_view == "scheduled")
                r.due = LocalTime(Today());

            if (m_view.starts_with("tag:"))
                r.tags.push_back(m_view.substr(4));

            ids.insert(store.add(list, r).id);
        }
    });
    select(ids);
}

/* ------------------------------------------ Dragging ------------------------------------------ */

void RemindersWindow::rowButton(const std::string &key, const CZPointerButtonEvent &e) noexcept
{
    const auto it { m_rows.find(key) };

    if (it == m_rows.end())
        return;

    const bool draft { m_draft && m_draft->key() == key };

    if (e.button == BTN_RIGHT && e.pressed && !draft)
    {
        if (!m_selected.contains(key))
            select({ key });

        return showReminderMenu(e);
    }

    if (e.button != BTN_LEFT)
        return;

    if (!e.pressed)
    {
        const std::string pressed { std::exchange(m_pressed, {}) };

        if (m_dragging)
            return endDrag(true);

        if (pressed != key)
            return;

        if (m_pressEdits)
            later([this, key, pos { AKApp::Get()->pointer().pos() }]{ edit(key, pos); });
        else if (m_pressSelects)
            select({ key });

        return;
    }

    const auto part { it->second->partUnderPointer() };

    if (draft || part == ReminderRow::Part::Control)
        return;

    if (AKCanvas::Ctrl())
    {
        auto ids { m_selected };

        if (!ids.erase(key))
            ids.insert(key);

        m_anchor = m_cursor = key;
        return select(ids);
    }

    const auto anchor { std::find(m_order.begin(), m_order.end(), m_anchor) };

    if (AKCanvas::Shift() && anchor != m_order.end() && !m_selected.empty())
    {
        const auto [first, last] { std::minmax({ anchor, std::find(m_order.begin(), m_order.end(), key) }) };
        m_cursor = key;
        return select({ first, last + 1 });
    }

    m_pressed = key;
    m_pressPos = AKApp::Get()->pointer().pos();
    m_pressEdits = part == ReminderRow::Part::Text && App::Data().editable(key);
    m_pressSelects = !m_pressEdits && m_selected.contains(key) && m_selected.size() > 1;

    if (!m_pressEdits && !m_pressSelects)
        select({ key });
}

void RemindersWindow::rowMoved() noexcept
{
    if (m_pressed.empty())
        return;

    const SkPoint pos { AKApp::Get()->pointer().pos() };

    if (!m_dragging)
    {
        if (SkPoint::Distance(pos, m_pressPos) < 6.f)
            return;

        m_dragged = m_selected.contains(m_pressed) ? editableSelection() : std::vector<std::string>();

        if (m_dragged.empty() && App::Data().editable(m_pressed))
            m_dragged = { m_pressed };

        const auto row { m_rows.find(m_pressed) };

        if (m_dragged.empty() || row == m_rows.end())
        {
            m_pressed.clear();
            return;
        }

        // Moves keep coming outside of it
        m_dragging = true;
        scene().setPointerGrab(row->second.get());
        m_dragText.setText(m_dragged.size() == 1 ? TitleOf(m_dragged.front()) : Count(m_dragged.size(), "reminder", "reminders"));
        m_drag.setVisible(true);
    }

    m_drag.layout().setPosition(YGEdgeLeft, pos.x() - float(worldRect().x()) + 12.f);
    m_drag.layout().setPosition(YGEdgeTop, pos.y() - float(worldRect().y()) + 8.f);
    m_dropView.clear();
    m_dropKey.clear();
    m_dropInPage = false;

    const auto over { [&pos](const AKNode &node){ return SkRect::Make(node.worldRect()).contains(pos.x(), pos.y()); } };

    for (const auto &tile : m_tileNodes)
    {
        const std::string &view { tile->key };
        const List *l { view.starts_with("list:") ? App::Data().list(view.substr(5)) : nullptr };
        const bool here { m_sidebarShown && over(*tile) && (l ? !l->readOnly : view == "today" || view == "flagged" || view == "completed") };
        tile->setDropTarget(here);

        if (here)
            m_dropView = view;
    }

    for (AKSidebarItem *item : m_lists.items())
    {
        const List *l { App::Data().list(item->id.substr(5)) };
        const bool here { m_sidebarShown && over(*item) && l && !l->readOnly };
        item->setDropTarget(here);

        if (here)
            m_dropView = item->id;
    }

    // Between the ones of the list
    if (const List *l { shownList() }; l && !l->readOnly && sortOf(m_view) == Sort::Manual && over(m_scroll) && !m_order.empty())
    {
        m_dropInPage = true;
        const SkIRect page { m_page.worldRect() };
        float y { float(m_rows[m_order.back()]->worldRect().bottom()) };

        for (const std::string &key : m_order)
            if (const SkIRect rect { m_rows[key]->worldRect() }; pos.y() < float(rect.top() + rect.bottom()) / 2.f)
            {
                m_dropKey = key;
                y = float(rect.y());
                break;
            }

        m_dropLine.layout().setPosition(YGEdgeTop, y - float(page.y()) - 1.f);
    }

    m_dropLine.setVisible(m_dropInPage);
}

void RemindersWindow::endDrag(bool done) noexcept
{
    m_pressed.clear();

    if (!std::exchange(m_dragging, false))
        return;

    scene().setPointerGrab(nullptr);
    m_drag.setVisible(false);
    m_dropLine.setVisible(false);

    for (const auto &tile : m_tileNodes)
        tile->setDropTarget(false);

    for (AKSidebarItem *item : m_lists.items())
        item->setDropTarget(false);

    const auto ids { std::exchange(m_dragged, {}) };

    if (!done)
        return;

    if (!m_dropView.empty())
        later([this, ids, view { m_dropView }]{ dropOn(view, ids); });
    else if (m_dropInPage)
        later([this, ids, key { m_dropKey }]{ dropBefore(key, ids); });
}

void RemindersWindow::dropOn(const std::string &view, const std::vector<std::string> &ids) noexcept
{
    if (view.starts_with("list:"))
        return moveTo(ids, view.substr(5));

    if (view == "completed")
    {
        for (const std::string &id : ids)
            toggle(id, true);
        return;
    }

    App::Edit(view == "flagged" ? "Flag" : "Change Due Date", [&](Store &store){
        for (const std::string &id : ids)
            if (Reminder *r { store.reminder(id) })
            {
                if (view == "flagged")
                    r->flagged = true;
                else
                    r->due = LocalTime(Today(), r->due && !r->allDay ? MinuteOf(*r->due) : 0);
            }
    });
}

void RemindersWindow::dropBefore(const std::string &key, const std::vector<std::string> &ids) noexcept
{
    const Store &data { App::Data() };

    // Not on itself
    if (std::find(ids.begin(), ids.end(), key) != ids.end())
        return;

    // Among the subtasks of another: one of them, unless it has its own
    const Reminder *before { data.reminder(key) };
    const Reminder *parent { before ? data.parentOf(*before) : nullptr };
    const bool canBeChild { std::none_of(ids.begin(), ids.end(), [&](const std::string &id){
        const Reminder *r { data.reminder(id) };
        return !r || !data.subtasks(*r).empty() || (parent && r->id == parent->id); }) };
    std::string at { key };

    if (parent && !canBeChild)
    {
        parent = nullptr;
        auto next { std::find(m_order.begin(), m_order.end(), key) };

        while (next != m_order.end() && data.reminder(*next) && data.parentOf(*data.reminder(*next)))
            ++next;

        at = next == m_order.end() ? "" : *next;
    }

    const std::string uid { parent ? parent->uid : "" };
    App::Edit(ids.size() == 1 ? "Move Reminder" : "Move Reminders", [&](Store &store){
        std::vector<std::string> moved;

        for (const std::string &id : ids)
            if (Reminder *r { store.reminder(id) })
            {
                // With the one it's a subtask of: still so
                const Reminder *of { store.parentOf(*r) };

                if (of && std::find(ids.begin(), ids.end(), of->id) != ids.end())
                    continue;

                r->parent = uid;
                moved.push_back(id);
            }

        store.place(moved, at);
    });
}

/* -------------------------------------------- Lists -------------------------------------------- */

void RemindersWindow::newList() noexcept
{
    finish();
    const Store &store { App::Data() };
    const List *near { shownList() };

    if (!near)
        near = store.list(store.defaultList());

    ListDialog::Choice choice;
    choice.color = ListDialog::UnusedColor(store.lists);
    choice.account = near && store.homes.contains(near->account) ? near->account : std::string();

    auto d { std::make_unique<ListDialog>("New List", choice, App::Places(), [this](const ListDialog::Choice &c){
        later([this, c]{
            std::string id;
            App::Edit("New List", [&](Store &store){
                id = store.addList(c.account, c.name, c.color).id;

                if (c.icon != ListDialog::DefaultIcon)
                    store.settings.icons[id] = c.icon;
            });
            setSidebarShown(true);
            go("list:" + id);
        });
    }) };
    ListDialog *shown { d.get() };
    dialog(std::move(d));
    shown->name.focus();
}

void RemindersWindow::editList(const std::string &id) noexcept
{
    finish();
    const Store &store { App::Data() };
    const List *l { store.list(id) };

    if (!l)
        return;

    const auto icon { store.settings.icons.find(id) };
    ListDialog::Choice choice { l->name, l->color, icon == store.settings.icons.end() ? ListDialog::DefaultIcon : icon->second, l->account };
    auto d { std::make_unique<ListDialog>("“" + l->name + "” Info", choice, std::vector<std::pair<std::string, std::string>>(), [this, id](const ListDialog::Choice &c){
        later([id, c]{
            App::Edit("Edit List", [&](Store &store){
                List *l { store.list(id) };

                if (!l)
                    return;

                if (!l->readOnly)
                {
                    l->name = c.name;
                    l->color = c.color;
                }

                if (c.icon == ListDialog::DefaultIcon)
                    store.settings.icons.erase(id);
                else
                    store.settings.icons[id] = c.icon;
            });
        });
    }) };
    ListDialog *shown { d.get() };
    dialog(std::move(d));
    shown->name.focus();
    shown->name.editor.selectAll();
}

void RemindersWindow::deleteList(const std::string &id) noexcept
{
    finish();
    const Store &store { App::Data() };
    const List *l { store.list(id) };

    if (!l || l->readOnly)
        return;

    if (std::count_if(store.lists.begin(), store.lists.end(), [](const List &o){ return !o.readOnly; }) < 2)
        return tell("“" + l->name + "” can’t be deleted.", "It’s the only list there is for your reminders. Add another one first.");

    std::string message { "This will delete all the reminders in this list." };

    if (!l->account.empty())
        message = "This will delete all the reminders in this list, also from “" + App::PlaceName(l->account) + "” and your other devices. You can’t undo this.";

    ask("Delete the list “" + l->name + "”?", message, { "Cancel", "Delete" }, [id](size_t button){
        if (button == 1)
            App::Edit("Delete List", [&id](Store &store){
                store.removeList(id);
                store.settings.icons.erase(id);
                std::erase(store.settings.pinned, id);
            });
    });
}

void RemindersWindow::clearCompleted(int days) noexcept
{
    finish();
    std::vector<std::string> ids;
    const Time limit { days == 0 ? Now() + 1 : LocalTime(AddDays(Today(), -days)) };

    for (const Reminder &r : App::Data().reminders)
        if (r.completed && *r.completed < limit && inView(r, m_view) && App::Data().editable(r.id))
            ids.push_back(r.id);

    if (ids.empty())
        return tell("There are no completed reminders that old.", "");

    ask("Delete " + Count(ids.size(), "completed reminder", "completed reminders") + "?", "", { "Cancel", "Delete" }, [ids](size_t button){
        if (button == 1)
            App::Edit("Clear Completed", [&ids](Store &store){
                for (const std::string &id : ids)
                {
                    // What's in it that isn't done stays
                    if (const Reminder *r { store.reminder(id) })
                    {
                        std::vector<std::string> left;

                        for (const Reminder *child : store.subtasks(*r))
                            if (!child->completed)
                                left.push_back(child->id);

                        for (const std::string &child : left)
                            store.reminder(child)->parent.clear();
                    }

                    store.remove(id);
                }
            });
    });
}

/* ------------------------------------------ Settings ------------------------------------------ */

void RemindersWindow::openSettings() noexcept
{
    finish();
    auto dialog { std::make_unique<MDialog>("Settings") };
    MDialog *d { dialog.get() };
    d->content.layout().setMinWidth(400.f);
    const Store &store { App::Data() };
    auto &section { d->own(std::make_unique<AKFormSection>("", &d->content)) };

    const auto row { [&](const std::string &title, const std::vector<std::string> &items, size_t selected, std::function<void(size_t)> chosen){
        auto &r { d->own(std::make_unique<AKFormRow>(title, &section.card)) };
        auto &button { d->own(std::make_unique<MPopUpButton>(items, &r.trailing)) };
        button.setSelectedIndex(selected);
        button.onSelected.subscribe(d, [this, chosen](size_t index){ later([chosen, index]{ chosen(index); }); });
    } };

    std::vector<std::string> names, ids;
    size_t chosen { 0 };

    for (const List &l : store.lists)
        if (!l.readOnly)
        {
            if (l.id == store.defaultList())
                chosen = ids.size();

            ids.push_back(l.id);
            names.push_back(l.name);
        }

    row("Default List", names, chosen, [ids](size_t i){ App::EditSettings([&](Settings &s){ s.defaultList = ids[i]; }); });

    std::vector<int> times;
    names.clear();

    for (int hour = 6; hour <= 22; hour++)
        times.push_back(hour * 60);

    if (std::find(times.begin(), times.end(), store.settings.allDayMinutes) == times.end())
        times.push_back(store.settings.allDayMinutes);

    for (const int minutes : times)
        names.push_back(FormatTime(minutes));

    row("Alert for All-Day Reminders", names, size_t(std::find(times.begin(), times.end(), store.settings.allDayMinutes) - times.begin()),
        [times](size_t i){ App::EditSettings([&](Settings &s){ s.allDayMinutes = times[i]; }); });
    section.updateSeparators();

    d->addButton("Internet Accounts…", MDialog::Role::Normal, []{
        CZProcess::SpawnDetached({ "cz-settings", "accounts" });
        return true;
    });
    d->addButton("Done", MDialog::Role::Default);
    this->dialog(std::move(dialog));
}

/* -------------------------------------------- Menus -------------------------------------------- */

void RemindersWindow::menuFor(const CZPointerButtonEvent &e, std::function<void()> fill) noexcept
{
    // After the press reached the window (it unmaps its popups on press)
    std::shared_ptr<CZInputEvent> press { std::static_pointer_cast<CZInputEvent>(e.copy()) };
    m_menuComing = true;
    later([this, fill, press, p { AKApp::Get()->pointer().pos() }]{
        m_menu.setMapped(false);
        m_menu.clear();
        fill();
        m_menu.setParent(this);
        m_menu.layout().setWidthAuto();
        m_menu.layout().setHeightAuto();
        m_menu.setAnchorRect(SkIRect::MakeXYWH(int(p.x()) - worldRect().x(), int(p.y()) - worldRect().y(), 1, 1));
        m_menu.setAnchor(MPopup::Anchor::BottomRight);
        m_menu.setGravity(MPopup::Gravity::BottomRight);
        m_menu.setConstraintAdjustment(MPopup::SlideX | MPopup::SlideY | MPopup::FlipX | MPopup::FlipY | MPopup::ResizeY);
        m_menu.setOffset(0, 0);
        m_menu.setGrab(press.get());
        m_menu.setMapped(true);
        m_menuComing = false;
    });
}

void RemindersWindow::fillDates(MMenu &menu, std::function<void(std::optional<Day>)> chosen, std::function<void()> custom) noexcept
{
    menu.addAction("Today", [chosen]{ chosen(Today()); });
    menu.addAction("Tomorrow", [chosen]{ chosen(AddDays(Today(), 1)); });
    menu.addAction("This Weekend", [chosen]{ chosen(Weekend()); });
    menu.addAction("Next Week", [chosen]{ chosen(NextWeek()); });
    menu.addDivider();
    menu.addAction("Custom…", custom);
}

void RemindersWindow::showListMenu(const std::string &view, const CZPointerButtonEvent &e) noexcept
{
    menuFor(e, [this, view]{
        const std::string id { view.starts_with("list:") ? view.substr(5) : "" };
        const List *l { App::Data().list(id) };

        if (l)
        {
            const auto &pinned { App::Data().settings.pinned };
            const bool isPinned { std::find(pinned.begin(), pinned.end(), id) != pinned.end() };
            m_menu.addAction("Show List Info", [this, id]{ later([this, id]{ editList(id); }); });
            m_menu.addAction(isPinned ? "Unpin List" : "Pin List", [this, id, isPinned]{ later([id, isPinned]{
                App::EditSettings([&](Settings &s){
                    if (isPinned)
                        std::erase(s.pinned, id);
                    else
                        s.pinned.push_back(id);
                }); }); });
            m_menu.addAction("Delete List", [this, id]{ later([this, id]{ deleteList(id); }); }, !l->readOnly);
            m_menu.addDivider();
        }

        m_menu.addAction("New List…", [this]{ command("new-list"); });
        m_menu.addAction("Refresh", []{ App::Refresh(); }, App::Places().size() > 1);
    });
}

void RemindersWindow::showReminderMenu(const CZPointerButtonEvent &e) noexcept
{
    menuFor(e, [this]{
        const auto item { [this](const std::string &command, const std::string &title = {}){
            const Command &c { m_commands[command] };
            m_menu.addAction(title.empty() ? c.title : title, [this, command]{ later([this, command]{ this->command(command); }); }, !c.enabled || c.enabled());
        } };

        const auto ids { editableSelection() };
        const Reminder *first { ids.empty() ? nullptr : App::Data().reminder(ids.front()) };
        item("info");
        m_menu.addDivider();
        item("complete", first && first->completed ? "Mark as Incomplete" : "Mark as Completed");
        item("flag", first && first->flagged ? "Remove Flag" : "Flag");

        MMenu &dates { m_menu.addMenu("Due Date", first) };
        fillDates(dates, [this](std::optional<Day> day){
            later([this, day]{ change("Change Due Date", [&day](Reminder &r){
                r.due = LocalTime(*day, r.due && !r.allDay ? MinuteOf(*r.due) : 0); }); });
        }, [this]{ command("info"); });
        dates.addAction("None", [this]{ later([this]{ change("Remove Due Date", [](Reminder &r){
            r.due.reset();
            r.allDay = true;
            r.rule.clear(); }); }); });

        MMenu &priorities { m_menu.addMenu("Priority", first) };

        for (const Priority p : { Priority::None, Priority::Low, Priority::Medium, Priority::High })
            priorities.addAction(PriorityName(p), [this, p]{ later([this, p]{ change("Change Priority", [p](Reminder &r){ r.priority = p; }); }); })
                .setChecked(first && first->priority == p);

        MMenu &lists { m_menu.addMenu("Move to List", first) };

        for (const List &l : App::Data().lists)
            if (!l.readOnly)
                lists.addAction(l.name, [this, ids, id { l.id }]{ later([this, ids, id]{ moveTo(ids, id); }); }).setChecked(first && first->list == l.id);

        m_menu.addDivider();
        item("indent");
        item("outdent");
        m_menu.addDivider();
        item("cut");
        item("copy");
        item("paste");
        item("delete");
    });
}

void RemindersWindow::tell(const std::string &title, const std::string &message) noexcept
{
    auto d { std::make_unique<MDialog>(title, message) };
    d->setIcon(AppIcon, AKTheme::SystemBlue);
    d->addButton("OK", MDialog::Role::Default);
    dialog(std::move(d));
}

void RemindersWindow::ask(const std::string &title, const std::string &message, const std::vector<std::string> &buttons,
                         std::function<void(size_t)> then) noexcept
{
    auto d { std::make_unique<MDialog>(title, message) };
    d->setIcon(AppIcon, AKTheme::SystemBlue);

    for (size_t i = 0; i < buttons.size(); i++)
    {
        const MDialog::Role role { i == 0 ? MDialog::Role::Cancel : i + 1 == buttons.size() ? MDialog::Role::Default : MDialog::Role::Normal };
        d->addButton(buttons[i], role, [this, then, i]{
            later([then, i]{ then(i); });
            return true;
        });
    }

    dialog(std::move(d));
}

void RemindersWindow::dialog(std::unique_ptr<MDialog> d) noexcept
{
    if (m_dialog)
        m_dialog->setMapped(false);

    m_dialog = std::move(d);
    m_dialog->open(*this);
}

void RemindersWindow::later(std::function<void()> fn) noexcept
{
    m_later.emplace_back(std::move(fn));
    m_laterTimer.start(0); // Also from one of them (the timer is running then)
}

/* ------------------------------------------ Commands ------------------------------------------ */

void RemindersWindow::addCommands() noexcept
{
    const auto some { [this]{ return !m_selected.empty(); } };
    const auto editables { [this]{ return !editableSelection().empty(); } };
    const auto first { [this]() -> const Reminder* {
        const auto ids { editableSelection() };
        return ids.empty() ? nullptr : App::Data().reminder(ids.front());
    } };
    const auto tree { [this]{ return m_search.text().empty() && (m_view == "all" || m_view.starts_with("list:")); } };
    const auto isList { [this]{ return shownList() != nullptr; } };

    add("new-reminder", "New Reminder", "⌃N", [this]{ later([this]{
        // Below the one selected
        const auto ids { selection() };
        newReminder(m_draft ? m_draft->key() == Draft::New ? "" : m_draft->key() : ids.empty() ? "" : ids.back());
    }); }, []{ return !App::Data().defaultList().empty(); });
    add("new-list", "New List", "⌃⇧N", [this]{ later([this]{ newList(); }); });
    add("close", "Close", "⌃W", [this]{ later([this]{ finish(); setMapped(false); }); });

    add("undo", "Undo", "⌃Z", [this]{ later([this]{ finish(); App::Undo(); }); }, []{ return App::CanUndo(); });
    add("redo", "Redo", "⌃⇧Z", [this]{ later([this]{ finish(); App::Redo(); }); }, []{ return App::CanRedo(); });
    add("cut", "Cut", "⌃X", [this]{ later([this]{
        App::Copy(textOf(editableSelection()));
        removeReminders(editableSelection()); }); }, editables);
    add("copy", "Copy", "⌃C", [this]{ App::Copy(textOf(selection())); }, some);
    add("paste", "Paste", "⌃V", [this]{
        if (auto clipboard { AKApp::Get()->clipboard() })
            clipboard->requestText([this](std::optional<std::string> text){
                if (text)
                    later([this, text { *text }]{ pasteText(text); });
            });
    });
    add("delete", "Delete", "⌫", [this]{ later([this]{ removeReminders(editableSelection()); }); }, editables);
    add("select-all", "Select All", "⌃A", [this]{ select({ m_order.begin(), m_order.end() }); });
    add("find", "Find", "⌃F", [this]{
        setSidebarShown(true);
        m_search.editor.setKeyboardFocus(true);
        m_search.editor.selectAll(); });

    add("info", "Show Info", "⌃I", [this]{ later([this]{
        if (const auto ids { selection() }; m_draft || ids.size() == 1)
            openInfo(m_draft ? m_draft->key() : ids.front()); }); }, [this]{ return m_draft || m_selected.size() == 1; });
    add("complete", "Mark as Completed", "⌃⇧C", [this, first]{ later([this, first]{
        if (const Reminder *r { first() })
        {
            const bool done { !r->completed };

            for (const std::string &id : editableSelection())
                toggle(id, done);
        } }); }, editables);
    add("flag", "Flag", "⌃⇧F", [this, first]{ later([this, first]{
        if (m_draft)
            return chip("flag", nullptr);

        if (const Reminder *r { first() })
            change(r->flagged ? "Remove Flag" : "Flag", [flagged { !r->flagged }](Reminder &r){ r.flagged = flagged; }); }); },
        [this, editables]{ return m_draft || editables(); });
    add("due-today", "Due Today", "⌃T", [this]{ later([this]{ change("Change Due Date", [](Reminder &r){
        r.due = LocalTime(Today(), r.due && !r.allDay ? MinuteOf(*r.due) : 0); }); }); }, editables);
    add("due-tomorrow", "Due Tomorrow", "⌃⌥T", [this]{ later([this]{ change("Change Due Date", [](Reminder &r){
        r.due = LocalTime(AddDays(Today(), 1), r.due && !r.allDay ? MinuteOf(*r.due) : 0); }); }); }, editables);
    add("indent", "Indent Reminder", "⌃]", [this]{ later([this]{ indent(true); }); }, [this, tree, editables]{ return tree() && (m_draft || editables()); });
    add("outdent", "Outdent Reminder", "⌃[", [this]{ later([this]{ indent(false); }); }, [this, tree, editables]{ return tree() && (m_draft || editables()); });

    add("list-info", "Show List Info", "", [this]{ later([this]{ editList(m_view.substr(5)); }); }, isList);
    add("delete-list", "Delete List…", "", [this]{ later([this]{ deleteList(m_view.substr(5)); }); },
        [this]{ const List *l { shownList() }; return l && !l->readOnly; });
    // Not in the menus: the bar has its own, in the menu with the app's name (see App::Heaven())
    add("settings", "Settings…", "⌃,", [this]{ later([this]{ openSettings(); }); });
    add("about", "About Reminders…", "", [this]{ later([]{ App::About(); }); });

    add("sidebar", "Show Sidebar", "⌃⌥S", [this]{ setSidebarShown(!m_sidebarShown); }, {}, [this]{ return m_sidebarShown; });
    add("show-completed", "Show Completed", "⌃⇧H", [this]{ later([this]{
        finish();
        App::EditSettings([view { m_search.text().empty() ? m_view : std::string("search") }](Settings &s){
            if (!s.showCompleted.erase(view))
                s.showCompleted.insert(view); }); }); }, [this]{ return m_view != "completed"; }, [this]{ return showsCompleted() || m_view == "completed"; });

    int n { 1 };

    for (const char *view : { "today", "scheduled", "all", "flagged", "completed" })
        add(view, std::string("Go to ") + viewTitle(view), "⌃" + std::to_string(n++), [this, view]{ later([this, view]{ go(view); }); });

    for (const Sort sort : { Sort::Manual, Sort::DueDate, Sort::Created, Sort::Priority, Sort::Title })
        add("sort-" + std::to_string(int(sort)), SortName(sort), "", [this, sort]{ later([this, sort]{
            finish();
            App::EditSettings([&](Settings &s){ s.sort[m_view] = sort; }); }); },
            [this]{ return sortable(); }, [this, sort]{ return sortable() && sortOf(m_view) == sort; });

    add("refresh", "Refresh", "⌃R", []{ App::Refresh(); });
    add("minimize", "Minimize", "⌃M", [this]{ setMinimized(); });
    add("zoom-window", "Zoom", "", [this]{ setMaximized(!maximized()); });
    add("help", "Reminders Help", "", [this]{ later([this]{
        tell("Reminders", "Write down what you have to do, and be reminded of it. Press Return to add another reminder, and type #tags in their titles. "
                          "The Internet accounts with Reminders turned on in System Settings are shown here and kept up to date."); }); });
}

void RemindersWindow::add(const std::string &id, const std::string &title, const std::string &shortcut, std::function<void()> run,
                         std::function<bool()> enabled, std::function<bool()> checked) noexcept
{
    Command c;
    c.title = title;
    c.shortcut = shortcut;
    c.run = std::move(run);
    c.enabled = std::move(enabled);
    c.checked = std::move(checked);

    // "⌃⇧Z": modifiers, then the key
    std::string rest { shortcut };
    const auto strip { [&rest](const std::string &prefix){
        if (rest.starts_with(prefix) && rest.size() > prefix.size())
        {
            rest.erase(0, prefix.size());
            return true;
        }
        return false;
    } };

    for (bool any { true }; any; )
    {
        any = false;
        if (strip("⌃")) { c.ctrl = true; any = true; }
        if (strip("⇧")) { c.shift = true; any = true; }
        if (strip("⌥")) { c.alt = true; any = true; }
    }

    c.key = shortcut.empty() ? 0 : KeyOf(rest);
    m_commands[id] = std::move(c);
    m_commandOrder.push_back(id);
}

void RemindersWindow::command(const std::string &id) noexcept
{
    const auto it { m_commands.find(id) };

    if (it == m_commands.end() || (it->second.enabled && !it->second.enabled()))
        return;

    it->second.run();
    updateMenuBar();
}

void RemindersWindow::buildMenuBar() noexcept
{
    auto heaven { App::Heaven() };

    if (!heaven)
        return;

    m_topbar = HNTopbar::Make();

    if (!m_topbar)
        return;

    // ">" and a title: a submenu with the ones up to "<"
    const std::vector<std::pair<std::string, std::vector<std::string>>> menus {
        { "File", { "new-reminder", "new-list", "-", "close", "-", "list-info", "delete-list" } },
        { "Edit", { "undo", "redo", "-", "cut", "copy", "paste", "delete", "-", "select-all", "find", "-", "info", "complete", "flag", "-",
                    "due-today", "due-tomorrow", "-", "indent", "outdent" } },
        { "View", { "sidebar", "-", ">Sort By", "sort-0", "sort-1", "sort-2", "sort-3", "sort-4", "<", "show-completed", "-",
                    "today", "scheduled", "all", "flagged", "completed", "-", "refresh" } },
        { "Window", { "minimize", "zoom-window" } },
        { "Help", { "help" } } };

    for (const auto &[menuTitle, ids] : menus)
    {
        auto menu { HNMenu::Make(menuTitle, "", true, m_topbar.get()) };

        if (!menu)
            continue;

        m_menuObjects.emplace_back(menu);
        menu->onAboutToShow.subscribe(this, [this](HNMenu*){ updateMenuBar(); });
        HNObject *parent { menu.get() };

        for (const auto &id : ids)
        {
            if (id[0] == '>')
            {
                if (auto sub { HNMenu::Make(id.substr(1), "", true, menu.get()) })
                {
                    m_menuObjects.emplace_back(sub);
                    parent = sub.get();
                }
                continue;
            }

            if (id == "<")
            {
                parent = menu.get();
                continue;
            }

            if (id == "-")
            {
                m_menuObjects.emplace_back(HNDivider::Make("", parent));
                continue;
            }

            const Command &c { m_commands[id] };

            if (c.checked)
            {
                if (auto toggle { HNToggle::Make(c.title, "", c.shortcut, c.checked(), true, parent) })
                {
                    toggle->onClicked.subscribe(this, [this, id](HNObject*){ command(id); });
                    m_menuToggles.emplace_back(id, toggle);
                }
                continue;
            }

            if (auto action { HNAction::Make(c.title, "", c.shortcut, true, parent) })
            {
                action->onClicked.subscribe(this, [this, id](HNObject*){ command(id); });
                m_menuActions.emplace_back(id, action);
            }
        }
    }
}

void RemindersWindow::updateMenuBar() noexcept
{
    auto heaven { App::Heaven() };

    if (!heaven || !m_topbar)
        return;

    for (auto &[id, action] : m_menuActions)
    {
        const Command &c { m_commands[id] };
        action->setEnabled(!c.enabled || c.enabled());

        if (id == "undo")
            action->setTitle(App::UndoName());
        else if (id == "redo")
            action->setTitle(App::RedoName());
    }

    for (auto &[id, toggle] : m_menuToggles)
        toggle->setChecked(m_commands[id].checked());

    heaven->commit();
}

bool RemindersWindow::shortcut(const CZKeyboardKeyEvent &e) noexcept
{
    const uint32_t code { e.code == KEY_DELETE ? uint32_t(KEY_BACKSPACE) : e.code };
    const bool typing { dynamic_cast<AKCoreTextEditor*>(scene().keyboardFocus()) != nullptr };
    auto keymap { CZCore::Get()->keymap() };
    const auto held { [&keymap](const char *mod){
        return keymap && xkb_state_mod_name_is_active(keymap->state(), mod, XKB_STATE_MODS_DEPRESSED) > 0;
    }};
    const bool ctrl { held(XKB_MOD_NAME_CTRL) }, shift { held(XKB_MOD_NAME_SHIFT) }, alt { held(XKB_MOD_NAME_ALT) };

    if (m_dragging && code == KEY_ESC)
    {
        endDrag(false);
        return true;
    }

    if (code == KEY_TAB && !ctrl && !alt)
    {
        ReminderRow *row { draftRow() };

        if (row && row->focused())
            row->focusNext();

        return row != nullptr;
    }

    // Typing in a field: those keys are its own
    if (typing && (!ctrl || ((code == KEY_A || code == KEY_C || code == KEY_X || code == KEY_V || code == KEY_Z) && !shift) || code == KEY_BACKSPACE ||
                   (code == KEY_Z && shift)))
        return false;

    for (const auto &id : m_commandOrder)
        if (const Command &c { m_commands[id] }; c.key != 0 && c.key == code && c.ctrl == ctrl && c.shift == shift && c.alt == alt)
        {
            command(id);
            return true;
        }

    if (ctrl || alt || typing)
        return false;

    if (code == KEY_UP || code == KEY_DOWN)
        moveSelection(code == KEY_UP ? -1 : 1, shift);
    else if ((code == KEY_ENTER || code == KEY_KPENTER) && m_selected.size() == 1)
        later([this, id { *m_selected.begin() }]{ edit(id); });
    else if (code == KEY_ESC && !m_selected.empty())
        select({});
    else
        return false;

    return true;
}

void RemindersWindow::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    MToplevel::pointerButtonEvent(e);

    if (!e.pressed)
        return;

    // A click out of a field leaves the keyboard to no one: then the shortcuts wouldn't come
    if (!scene().keyboardFocus())
        setKeyboardFocus(true);

    // Below the reminders: another one (what was being edited ends, or what was selected isn't anymore)
    const AKNode *under { scene().pointerFocus() };
    const bool empty { under == &m_page || under == &m_scroll || under == m_scroll.slot() };

    if (!empty || e.button != BTN_LEFT || AKApp::Get()->pointer().pos().y() < float(m_items.worldRect().bottom()))
        return;

    if (m_draft)
        return;

    if (!m_selected.empty())
        return select({});

    if (const List *l { shownList() }; m_view != "completed" && m_search.text().empty() && !(l && l->readOnly))
        later([this]{ newReminder(m_order.empty() || m_view == "today" || m_view == "all" ? "" : m_order.back()); });
}

void RemindersWindow::keyboardKeyEvent(const CZKeyboardKeyEvent &e)
{
    MToplevel::keyboardKeyEvent(e);

    if (e.isPressed)
        shortcut(e);
}

}
