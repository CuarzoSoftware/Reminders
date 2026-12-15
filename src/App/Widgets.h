#ifndef RM_WIDGETS_H
#define RM_WIDGETS_H

#include <CZ/AK/Nodes/AKCanvas.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/AK/Nodes/AKCoreTextEditor.h>
#include <CZ/AK/Nodes/AKFontIcon.h>
#include <CZ/AK/Nodes/AKIconTile.h>
#include <CZ/AK/Nodes/AKRoundSolidColor.h>
#include <CZ/AK/Nodes/AKScroll.h>
#include <CZ/AK/Nodes/AKText.h>
#include <functional>
#include <string>

/// What Reminders draws that Kay has nothing for.
namespace RM
{

extern const SkFontStyle Medium, Bold;

/// The pointer is over @p node.
bool PointerOver(const CZ::AKNode &node) noexcept;

/// The circle that completes a reminder: filled once it is.
class Check final : public CZ::AKCanvas
{
public:
    explicit Check(CZ::AKNode *parent) noexcept;
    void set(CZ::CZAdaptiveColor color, bool done, bool enabled) noexcept;
    std::function<void()> onClick;

protected:
    void draw(SkCanvas &canvas, const SkSize &size) override;
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;

private:
    CZ::CZAdaptiveColor m_color { 0 };
    bool m_done { false }, m_enabled { true }, m_pressed { false };
};

/// A text that's clicked ("Show", "Clear", a web page, "Add List" with its icon).
class Link final : public CZ::AKContainer
{
public:
    Link(const std::string &text, const std::string &icon, CZ::CZAdaptiveColor color, CZ::AKNode *parent) noexcept;
    void setText(const std::string &text) noexcept { m_text.setText(text); }
    void setColor(CZ::CZAdaptiveColor color) noexcept;
    std::function<void(const CZ::CZPointerButtonEvent &e)> onClick; ///< On press (a menu may be opened with it)
    CZ::AKText &text() noexcept { return m_text; }

protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void colorSchemeEvent(const CZ::CZColorSchemeEvent &e) override;

private:
    CZ::AKFontIcon m_icon;
    CZ::AKText m_text { "", this };
    CZ::CZAdaptiveColor m_color;
};

/// A small button below the reminder being edited ("Add Date", a flag, "#work"): with something set, it can be cleared.
class Chip final : public CZ::AKRoundSolidColor
{
public:
    Chip(const std::string &icon, CZ::AKNode *parent) noexcept;
    void set(const std::string &text, bool isSet) noexcept;
    void setIcon(const std::string &icon, CZ::CZAdaptiveColor color) noexcept;
    std::function<void(const CZ::CZPointerButtonEvent &e)> onClick; ///< On press
    std::function<void()> onClear;

protected:
    void pointerEnterEvent(const CZ::CZPointerEnterEvent &e) override;
    void pointerLeaveEvent(const CZ::CZPointerLeaveEvent &e) override;
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void colorSchemeEvent(const CZ::CZColorSchemeEvent &e) override;

private:
    void updateColors() noexcept;
    CZ::AKFontIcon m_icon;
    CZ::AKText m_text { "", this };
    CZ::AKFontIcon m_clear;
    CZ::CZAdaptiveColor m_iconColor;
    bool m_hover { false };
};

/// "Today 3" and the others, and the lists pinned: at the top of the sidebar.
class Tile final : public CZ::AKRoundSolidColor
{
public:
    static constexpr float Height { 55.f };

    Tile(const std::string &key, CZ::AKNode *parent) noexcept;
    const std::string key;                                          ///< What it shows: see RemindersWindow::go()
    void set(const std::string &title, const std::string &icon, CZ::CZAdaptiveColor color, const std::string &count) noexcept;
    void setDay(const std::string &day) noexcept;                   ///< Over its icon (a calendar's page)
    void setSelected(bool selected) noexcept;
    void setDropTarget(bool target) noexcept;
    std::function<void()> onClick;
    std::function<void(const CZ::CZPointerButtonEvent &e)> onContextMenu;

protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void colorSchemeEvent(const CZ::CZColorSchemeEvent &e) override;
    void windowStateEvent(const CZ::CZWindowStateEvent &e) override;

private:
    void updateColors() noexcept;
    CZ::AKContainer m_top { YGFlexDirectionRow, false, this };
    CZ::AKIconTile m_icon { "", CZ::CZAdaptiveColor(0), 26, &m_top };
    CZ::AKText m_day { "", &m_icon };
    CZ::AKText m_count { "", &m_top };
    CZ::AKText m_title { "", this };
    CZ::CZAdaptiveColor m_color { 0 };
    bool m_selected { false }, m_dropTarget { false };
};

/// A tag, in the sidebar.
class TagChip final : public CZ::AKRoundSolidColor
{
public:
    TagChip(const std::string &text, CZ::AKNode *parent) noexcept;
    void setSelected(bool selected) noexcept;
    std::function<void()> onClick;

protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void colorSchemeEvent(const CZ::CZColorSchemeEvent &e) override;
    void windowStateEvent(const CZ::CZWindowStateEvent &e) override;

private:
    void updateColors() noexcept;
    CZ::AKText m_text;
    bool m_selected { false };
};

/// A borderless field with a placeholder, as tall as its text.
class Field final : public CZ::AKContainer
{
public:
    Field(const std::string &placeholder, float fontSize, CZ::AKNode *parent) noexcept;
    void setText(const std::string &text) noexcept;
    const std::string &text() const noexcept { return editor.text(); }
    CZ::AKCoreTextEditor editor { "", this };
    CZ::AKText placeholder { "", this };

protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
};

/// A scroll view that leaves the keys alone (AKScroll scrolls with the arrows, which the fields and the list use).
class PlainScroll final : public CZ::AKScroll
{
public:
    using AKScroll::AKScroll;

protected:
    bool eventFilter(const CZ::CZEvent &event, CZ::CZObject &target) noexcept override;
};

}

#endif // RM_WIDGETS_H
