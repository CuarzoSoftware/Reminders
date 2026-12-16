#ifndef RM_INFOPOPOVER_H
#define RM_INFOPOPOVER_H

#include <App/Widgets.h>
#include <Model/Store.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/Nodes/AKCheckBox.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/AK/Nodes/AKTextInput.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>
#include <CZ/Marco/Roles/MPopover.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace RM
{

/**
 * @brief Everything a reminder has (macOS Reminders' ⓘ): its title, notes, tags, when it's due, how
 *        it repeats, its priority, list and web page.
 *
 * What's edited is given once, when it closes (see commit()).
 */
class InfoPopover final : public CZ::MPopover
{
public:
    explicit InfoPopover(const Reminder &reminder) noexcept;
    ~InfoPopover() noexcept;

    /// Beside @p rect (window coordinates).
    void open(CZ::MToplevel &window, const SkIRect &rect) noexcept;

    const std::string &id() const noexcept { return m_original.id; }

    /// As edited, if it was.
    std::optional<Reminder> commit() noexcept;

private:
    void onUpdate() noexcept override;
    void updateRows() noexcept;
    CZ::AKContainer &fieldRow(const std::string &label) noexcept;

    template <class T, class... Args>
    T &make(Args&&... args) noexcept
    {
        auto node { std::make_unique<T>(std::forward<Args>(args)...) };
        T &ref { *node };
        m_nodes.emplace_back(std::move(node));
        return ref;
    }

    Reminder m_original;
    bool m_committed { false }, m_readOnly { false };
    std::vector<std::unique_ptr<CZ::AKNode>> m_nodes;
    std::vector<std::string> m_lists;               // Of list's items
    std::vector<std::string> m_rules;               // Of repeat's

    // Everything scrolls if it's taller than the screen
    CZ::AKScroll m_scroll { &content };
    CZ::AKContainer m_body { YGFlexDirectionColumn, false, &m_scroll };
    CZ::AKContainer m_titleRow { YGFlexDirectionRow, false, &m_body };
    Field m_title { "New Reminder", 15.f, &m_titleRow };
    CZ::AKIconButton m_flag { "outlined_flag", 22, &m_titleRow };
    Field m_notes { "Notes", 13.f, &m_body };
    Field m_tags { "Add Tags", 13.f, &m_body };
    CZ::AKSolidColor m_line1 { 0, &m_body };
    CZ::AKCheckBox m_onDay { "On a Day" };
    CZ::AKTextInput m_day { "dd-mm-yyyy" };
    CZ::AKCheckBox m_atTime { "At a Time" };
    CZ::AKTextInput m_time { "9:00 AM" };
    CZ::MPopUpButton m_repeat, m_end;
    CZ::AKTextInput m_endDay { "dd-mm-yyyy" };
    CZ::MPopUpButton m_priority, m_list;
    CZ::AKTextInput m_url { "None" };
    CZ::AKContainer *m_timeRow { nullptr }, *m_repeatRow { nullptr }, *m_endRow { nullptr };
    bool m_flagged { false };
};

}

#endif // RM_INFOPOPOVER_H
