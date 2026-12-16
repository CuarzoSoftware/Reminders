#ifndef RM_REMINDERSWINDOW_H
#define RM_REMINDERSWINDOW_H

#include <App/InfoPopover.h>
#include <App/ListDialog.h>
#include <App/ReminderRow.h>
#include <CZ/AK/Effects/AKEdgeShadow.h>
#include <CZ/AK/Nodes/AKActivityIndicator.h>
#include <CZ/AK/Nodes/AKSearchField.h>
#include <CZ/AK/Nodes/AKSidebarList.h>
#include <CZ/AK/Nodes/AKToolbarButton.h>
#include <CZ/AK/Nodes/AKWindowButtonGroup.h>
#include <CZ/Marco/Nodes/MSidebar.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <CZ/Marco/Roles/MMenu.h>
#include <CZ/Marco/Roles/MToplevel.h>
#include <CZ/Core/CZTimer.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace CZ::HNClientAPI { class HNTopbar; class HNObject; class HNAction; class HNToggle; }

namespace RM
{

/**
 * @brief Reminders' window, like macOS Ventura's: Today, Scheduled, All, Flagged and Completed, the
 *        lists (by account) and the tags in the sidebar, and the reminders of the one selected.
 *
 * Reminders are edited in place: one at a time (see Draft), saved when that ends. Its commands are
 * in the menu bar (Heaven) with Reminders' shortcuts (⌘ as ⌃).
 *
 * What's shown is told by a key: "today", "scheduled", "all", "flagged", "completed",
 * "list:" and a List::id, "tag:" and a tag. The settings of a view are kept by it.
 */
class RemindersWindow final : public CZ::MToplevel
{
public:
    RemindersWindow() noexcept;
    ~RemindersWindow() noexcept;

    /// Brought forward (another launch).
    void present() noexcept;

    /// Shows the reminder @p id, wherever it is.
    void show(const std::string &id) noexcept;

    /// Completes it (or not). It's still shown for a moment.
    void toggle(const std::string &id, bool completed) noexcept;

    /// Runs a command by its id (menus, shortcuts; tests: REMINDERS_COMMANDS).
    void command(const std::string &id) noexcept;

protected:
    void keyboardKeyEvent(const CZ::CZKeyboardKeyEvent &e) override;
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void layoutEvent(const CZ::CZLayoutEvent &e) override;

private:
    struct Command
    {
        std::string title, shortcut;
        bool ctrl { false }, shift { false }, alt { false };
        uint32_t key { 0 };
        std::function<void()> run;
        std::function<bool()> enabled;
        std::function<bool()> checked;
    };

    /// The reminder being edited: saved once it ends, as one change.
    struct Draft
    {
        Reminder r, original;
        bool isNew { false };
        std::string after;              ///< A new one: the reminder it's below (none: the last one)
        const std::string &key() const noexcept { return isNew ? New : r.id; }
        static const std::string New;
    };

    /// What's in the page, from top to bottom.
    struct Entry
    {
        std::string header;             ///< The title of a group. Else, a reminder:
        CZ::CZAdaptiveColor color { 0 };
        bool large { false };
        const Reminder *r { nullptr };  ///< nullptr: the new one
        int indent { 0 };
    };

    /* What's shown */

    void buildLayout() noexcept;
    void reload() noexcept;
    void reloadSidebar() noexcept;
    void reloadPage() noexcept;
    void updateWidths() noexcept;
    std::vector<Entry> entries() noexcept;
    void go(const std::string &view) noexcept;
    void setSidebarShown(bool shown) noexcept;
    bool inView(const Reminder &r, const std::string &view) const noexcept;     // Completed or not
    size_t count(const std::string &view) const noexcept;
    const List *shownList() const noexcept;                                     // The view is a list
    std::string viewTitle(const std::string &view) const noexcept;
    CZ::CZAdaptiveColor viewColor(const std::string &view) const noexcept;
    Sort sortOf(const std::string &view) const noexcept;
    bool showsCompleted() const noexcept;
    bool sortable() const noexcept { return m_view != "today" && m_view != "scheduled" && m_view != "completed"; }

    /* Selection */

    std::vector<std::string> selection() const noexcept;                        // In the order they're shown
    std::vector<std::string> editableSelection() const noexcept;
    void select(const std::set<std::string> &ids) noexcept;
    void moveSelection(int by, bool extend) noexcept;
    void reveal(const std::string &key) noexcept;

    /* Editing */

    void newReminder(const std::string &after = {}) noexcept;
    void edit(const std::string &id, std::optional<SkPoint> at = {}) noexcept;
    std::string finish(bool keepEmpty = false) noexcept;                        // Returns the id of what was edited
    void maybeFinish() noexcept;
    void submit() noexcept;
    void chip(const std::string &what, const CZ::CZPointerButtonEvent *e) noexcept;
    ReminderRow *draftRow() const noexcept;
    void openInfo(const std::string &key) noexcept;
    void change(const std::string &name, const std::function<void(Reminder &r)> &change) noexcept; // Of the ones selected
    void removeReminders(const std::vector<std::string> &ids) noexcept;
    void indent(bool in) noexcept;
    void moveTo(const std::vector<std::string> &ids, const std::string &list) noexcept;
    void pasteText(const std::string &text) noexcept;
    std::string textOf(const std::vector<std::string> &ids) const noexcept;

    /* Dragging */

    void rowButton(const std::string &key, const CZ::CZPointerButtonEvent &e) noexcept;
    void rowMoved() noexcept;
    void endDrag(bool done) noexcept;
    void dropOn(const std::string &view, const std::vector<std::string> &ids) noexcept;
    void dropBefore(const std::string &key, const std::vector<std::string> &ids) noexcept;

    /* Lists */

    void newList() noexcept;
    void editList(const std::string &id) noexcept;
    void deleteList(const std::string &id) noexcept;
    void clearCompleted(int days) noexcept;

    /* Commands */

    void addCommands() noexcept;
    void add(const std::string &id, const std::string &title, const std::string &shortcut, std::function<void()> run,
             std::function<bool()> enabled = {}, std::function<bool()> checked = {}) noexcept;
    void buildMenuBar() noexcept;
    void updateMenuBar() noexcept;
    bool shortcut(const CZ::CZKeyboardKeyEvent &e) noexcept;
    void openSettings() noexcept;

    /* Surfaces */

    void showListMenu(const std::string &view, const CZ::CZPointerButtonEvent &e) noexcept;
    void showReminderMenu(const CZ::CZPointerButtonEvent &e) noexcept;
    void fillDates(CZ::MMenu &menu, std::function<void(std::optional<Day> day)> chosen, std::function<void()> custom) noexcept;
    void menuFor(const CZ::CZPointerButtonEvent &e, std::function<void()> fill) noexcept;
    void ask(const std::string &title, const std::string &message, const std::vector<std::string> &buttons,
             std::function<void(size_t button)> then) noexcept;
    void dialog(std::unique_ptr<CZ::MDialog> dialog) noexcept;
    void tell(const std::string &title, const std::string &message) noexcept;
    void later(std::function<void()> fn) noexcept;

    std::string m_view { "today" };
    std::set<std::string> m_selected;
    std::string m_anchor, m_cursor;             // Where a selection of several starts, and ends
    std::optional<Draft> m_draft;
    bool m_menuComing { false };                // For the one being edited: it doesn't end
    std::map<std::string, CZ::UInt64> m_lingering; // Just completed: until when they're still shown
    size_t m_limit { 0 };
    int64_t m_today { 0 };
    std::string m_sidebarWas;                   // What it was made from
    bool m_sidebarShown { true }, m_reloading { false };

    std::string m_pressed;                      // The row pressed
    bool m_pressSelects { false }, m_pressEdits { false }, m_dragging { false };
    SkPoint m_pressPos {};
    std::vector<std::string> m_dragged;
    std::string m_dropView, m_dropKey;          // Where they'd go: the sidebar's, or above a row
    bool m_dropInPage { false };

    /* Layout */

    CZ::MSidebar sidebar { this };
    CZ::AKSearchField m_search { "Search", &sidebar.content };
    CZ::AKSidebarList m_lists { &sidebar.content };
    CZ::AKContainer m_tiles { YGFlexDirectionColumn, false, &m_lists };
    std::vector<std::unique_ptr<CZ::AKContainer>> m_tileRows;
    std::vector<std::unique_ptr<Tile>> m_tileNodes;
    std::map<std::string, std::unique_ptr<CZ::AKText>> m_counts;    // By view
    std::map<std::string, std::unique_ptr<CZ::AKActivityIndicator>> m_spinners; // By account
    CZ::AKContainer m_tags { YGFlexDirectionColumn, false, &m_lists };
    CZ::AKText m_tagsTitle { "Tags", &m_tags };
    CZ::AKContainer m_tagsBox { YGFlexDirectionRow, false, &m_tags };
    std::map<std::string, std::unique_ptr<TagChip>> m_tagNodes;     // By view
    Link m_addList { "Add List", "add_circle_outline", CZ::AKTheme::SecondaryLabel, &sidebar.content };

    CZ::AKSolidColor m_main { 0xFFFFFFFF, this };
    CZ::AKEdgeShadow m_sidebarShadow { CZ::CZEdgeLeft, &m_main };
    CZ::AKContainer m_header { YGFlexDirectionRow, false, &m_main };
    CZ::AKContainer m_buttonsBox { YGFlexDirectionRow, false, &m_header }; // With the sidebar hidden
    CZ::AKWindowButtonGroup m_buttons { &m_buttonsBox };
    CZ::AKToolbarButton m_add { "add", &m_header };
    CZ::AKText m_empty { "", &m_main };
    CZ::AKScroll m_scroll { &m_main };
    CZ::AKContainer m_page { YGFlexDirectionColumn, false, &m_scroll };
    CZ::AKContainer m_titleRow { YGFlexDirectionRow, false, &m_page };
    CZ::AKText m_title { "", &m_titleRow };
    CZ::AKText m_titleCount { "", &m_titleRow };
    CZ::AKContainer m_completedRow { YGFlexDirectionRow, false, &m_page };
    CZ::AKText m_completedText { "", &m_completedRow };
    Link m_clear { "Clear", "", CZ::AKTheme::ControlAccent, &m_completedRow };
    CZ::AKContainer m_completedSpace { YGFlexDirectionRow, false, &m_completedRow };
    Link m_showCompleted { "Show", "", CZ::AKTheme::ControlAccent, &m_completedRow };
    CZ::AKContainer m_items { YGFlexDirectionColumn, false, &m_page };
    std::map<std::string, std::unique_ptr<ReminderRow>> m_rows;
    std::map<std::string, std::unique_ptr<GroupHeader>> m_headers;
    std::vector<std::string> m_order;           // The rows, as shown
    Link m_more { "Show More", "", CZ::AKTheme::ControlAccent, &m_page };
    CZ::AKRoundSolidColor m_dropLine { 0, CZ::CZBorderRadius::Make(1), &m_page };

    CZ::AKRoundSolidColor m_drag { 0, CZ::CZBorderRadius::Make(9), this }; // What's dragged, beside the pointer
    CZ::AKText m_dragText { "", &m_drag };

    /* Commands and menus */

    std::map<std::string, Command> m_commands;
    std::vector<std::string> m_commandOrder;
    std::shared_ptr<CZ::HNClientAPI::HNTopbar> m_topbar;
    std::vector<std::shared_ptr<CZ::HNClientAPI::HNObject>> m_menuObjects;
    std::vector<std::pair<std::string, std::shared_ptr<CZ::HNClientAPI::HNAction>>> m_menuActions;
    std::vector<std::pair<std::string, std::shared_ptr<CZ::HNClientAPI::HNToggle>>> m_menuToggles;

    CZ::MMenu m_menu;
    std::unique_ptr<CZ::MDialog> m_dialog;
    std::unique_ptr<InfoPopover> m_info;

    CZ::CZTimer m_laterTimer, m_lingerTimer, m_minuteTimer;
    std::vector<std::function<void()>> m_later;
};

}

#endif // RM_REMINDERSWINDOW_H
