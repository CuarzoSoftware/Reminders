#ifndef RM_REMINDERROW_H
#define RM_REMINDERROW_H

#include <App/Widgets.h>
#include <Model/Store.h>
#include <CZ/AK/Nodes/AKTextInput.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <functional>
#include <memory>
#include <string>

namespace RM
{

/// A reminder in the window: shown, or being edited in place.
class ReminderRow final : public CZ::AKContainer
{
public:
    static constexpr float TextX { 30.f };      ///< Where its title starts (after the circle)

    ReminderRow(const std::string &key, CZ::AKNode *parent) noexcept;

    const std::string key;                      ///< Reminder::id, or "new"

    struct Look
    {
        CZ::CZAdaptiveColor color { 0 };        ///< Of its list
        std::string list;                       ///< Its name, if it has to be told
        bool done { false };                    ///< Shown as completed
        bool editable { true };
        bool selected { false };
        int indent { 0 };                       ///< Of a subtask: 1
    };

    void show(const Reminder &r, const Look &look) noexcept;
    void setWidth(float width) noexcept;        ///< There is for it (with its indentation)

    /* Editing */

    bool editing() const noexcept { return m_edit != nullptr; }
    void edit(const Reminder &r) noexcept;      ///< Shows the fields, with what @p r has
    void endEdit() noexcept;
    void updateChips(const Reminder &r) noexcept;
    bool focused() const noexcept;
    void focusTitle(bool all = false, std::optional<SkPoint> at = {}) noexcept; ///< @p at: the caret where it was clicked
    void focusNext() noexcept;                  ///< The title, the notes
    void typeTag() noexcept;                    ///< Leaves a "#" to be followed
    std::string title() const noexcept;
    std::string notes() const noexcept;

    /* What's done with it */

    enum class Part { Blank, Text, Control };
    Part partUnderPointer() const noexcept;
    const CZ::AKNode &infoButton() const noexcept { return m_info; }

    std::function<void()> onToggle;
    std::function<void()> onInfo;
    std::function<void(const CZ::CZPointerButtonEvent &e)> onButton;
    std::function<void()> onMove;
    std::function<void()> onSubmit;             ///< Return in the title
    std::function<void()> onCancel;             ///< Escape
    std::function<void()> onFocusLost;
    std::function<void(const std::string &what, const CZ::CZPointerButtonEvent *e)> onChip; ///< "date", "time", "flag", "no-date", "no-time"

protected:
    void pointerEnterEvent(const CZ::CZPointerEnterEvent &e) override;
    void pointerLeaveEvent(const CZ::CZPointerLeaveEvent &e) override;
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void pointerMoveEvent(const CZ::CZPointerMoveEvent &e) override;
    void colorSchemeEvent(const CZ::CZColorSchemeEvent &e) override;
    void windowStateEvent(const CZ::CZWindowStateEvent &e) override;

private:
    struct Editor
    {
        explicit Editor(ReminderRow &row) noexcept;
        CZ::AKTextInput title, notes;
        CZ::AKContainer chips;
        Chip date, time, tag, flag;
    };

    void updateColors() noexcept;
    void updateParts() noexcept;
    void updateWidth() noexcept;

    CZ::AKRoundSolidColor m_fill { 0, CZ::CZBorderRadius::Make(6), this };
    Check m_check { this };
    CZ::AKContainer m_column { YGFlexDirectionColumn, false, this };
    CZ::AKContainer m_line { YGFlexDirectionRow, false, &m_column };
    CZ::AKText m_marks { "", &m_line };
    CZ::AKText m_title { "", &m_line };
    CZ::AKText m_notes { "", &m_column };
    CZ::AKContainer m_meta { YGFlexDirectionRow, false, &m_column };
    CZ::AKText m_list { "", &m_meta };
    CZ::AKText m_due { "", &m_meta };
    CZ::AKFontIcon m_repeat { "repeat", 13, &m_meta };
    CZ::AKText m_rule { "", &m_meta };
    Link m_url { "", "", CZ::CZAdaptiveColor(0), &m_column };
    CZ::AKText m_tags { "", &m_column };
    CZ::AKFontIcon m_flag { "flag", 16, this };
    CZ::AKIconTile m_info { "info_outline", CZ::CZAdaptiveColor(0), 22, this };
    CZ::AKSolidColor m_separator { 0, this };
    std::unique_ptr<Editor> m_edit;

    Reminder m_shown;
    Look m_look;
    float m_width { 0.f };
    bool m_hover { false };
};

/// The title of a group ("Morning", a list's name), with a line below.
class GroupHeader final : public CZ::AKContainer
{
public:
    GroupHeader(const std::string &key, CZ::AKNode *parent) noexcept;
    const std::string key;
    void set(const std::string &text, CZ::CZAdaptiveColor color, bool large) noexcept;

private:
    CZ::AKText m_text { "", this };
    CZ::AKSolidColor m_line { 0, this };
};

}

#endif // RM_REMINDERROW_H
