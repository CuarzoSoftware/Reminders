#include <App/ReminderRow.h>
#include <App/App.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/Events/CZColorSchemeEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Events/CZPointerEnterEvent.h>
#include <CZ/Core/Events/CZPointerLeaveEvent.h>
#include <CZ/Core/Events/CZPointerMoveEvent.h>
#include <CZ/Core/Events/CZWindowStateEvent.h>
#include <linux/input-event-codes.h>

using namespace CZ;

namespace RM
{

static constexpr float FontSize { 13.f }, SmallSize { 12.f };
static constexpr float TrailingWidth { 56.f };      // For the flag and the information button
static constexpr float SubtaskIndent { 26.f };

static const SkRegion NoInput;

/* ------------------------------------------- Editor ------------------------------------------- */

ReminderRow::Editor::Editor(ReminderRow &row) noexcept :
    title("New Reminder", FontSize, &row.m_column),
    notes("Notes", SmallSize, &row.m_column),
    chips(YGFlexDirectionRow, false, &row.m_column),
    date("calendar_today", &chips), time("schedule", &chips), tag("tag", &chips), flag("outlined_flag", &chips)
{
    // In place of what it's shown with
    title.insertBefore(&row.m_line);
    notes.insertAfter(&title);

    for (Field *field : { &title, &notes })
    {
        field->editor.setFocusArea(&row);
        field->editor.onCancel.subscribe(&row, [&row]{ if (row.onCancel) row.onCancel(); });
        field->editor.onEditingFinished.subscribe(&row, [&row]{ if (row.onFocusLost) row.onFocusLost(); });
    }

    title.editor.onSubmit.subscribe(&row, [&row]{ if (row.onSubmit) row.onSubmit(); });
    notes.editor.setMultiline(true);
    notes.editor.setTextColor(AKTheme::SecondaryLabel);
    notes.editor.onSubmit.subscribe(&row, [&row]{ if (row.onSubmit) row.onSubmit(); });

    chips.layout().setGap(YGGutterColumn, 6.f);
    chips.layout().setGap(YGGutterRow, 6.f);
    chips.layout().setFlexWrap(YGWrapWrap);
    chips.layout().setMargin(YGEdgeTop, 4.f);
    chips.layout().setMargin(YGEdgeBottom, 2.f);

    const auto chip { [&row](const char *what){
        return [&row, what](const CZPointerButtonEvent &e){ if (row.onChip) row.onChip(what, &e); };
    } };

    date.onClick = chip("date");
    time.onClick = chip("time");
    tag.onClick = [&row](const CZPointerButtonEvent &){ row.typeTag(); };
    flag.onClick = chip("flag");
    date.onClear = [&row]{ if (row.onChip) row.onChip("no-date", nullptr); };
    time.onClear = [&row]{ if (row.onChip) row.onChip("no-time", nullptr); };
}

/* ----------------------------------------- ReminderRow ----------------------------------------- */

ReminderRow::ReminderRow(const std::string &key, AKNode *parent) noexcept : AKContainer(YGFlexDirectionRow, false, parent), key(key)
{
    layout().setFlexShrink(0.f);
    layout().setMinHeight(31.f);
    layout().setPadding(YGEdgeVertical, 6.f);

    m_fill.setInputRegion(&NoInput);
    m_fill.layout().setPositionType(YGPositionTypeAbsolute);
    m_fill.layout().setPosition(YGEdgeVertical, 1.f);
    m_fill.layout().setPosition(YGEdgeLeft, -6.f);
    m_fill.layout().setPosition(YGEdgeRight, -6.f);

    m_check.layout().setMargin(YGEdgeTop, -2.f);
    m_check.layout().setMargin(YGEdgeRight, TextX - 22.f);
    m_check.onClick = [this]{ if (onToggle) onToggle(); };

    m_column.setInputRegion(&NoInput);
    m_column.layout().setFlex(1.f);
    m_column.layout().setMinWidth(0.f);
    m_column.layout().setGap(YGGutterRow, 2.f);

    for (AKContainer *line : { &m_line, &m_meta })
        line->setInputRegion(&NoInput);

    m_line.layout().setGap(YGGutterColumn, 4.f);
    m_meta.layout().setGap(YGGutterColumn, 4.f);
    m_meta.layout().setAlignItems(YGAlignCenter);

    for (AKText *text : { &m_marks, &m_title, &m_notes, &m_list, &m_due, &m_rule, &m_tags })
    {
        text->setInputRegion(&NoInput);
        text->setFontSize(text == &m_marks || text == &m_title ? FontSize : SmallSize);
        text->setTextColor(AKTheme::SecondaryLabel);
    }

    m_repeat.setInputRegion(&NoInput);
    m_title.setWraps(true);
    m_title.layout().setFlexShrink(1.f);
    m_notes.setWraps(true);
    m_tags.setWraps(true);
    m_tags.setTextColor(AKTheme::Link);
    m_list.setTruncates(true);
    m_list.layout().setFlexShrink(1.f);
    m_url.setColor(AKTheme::Link);
    m_url.text().setFontSize(SmallSize);
    m_url.onClick = [this](const CZPointerButtonEvent &){ App::Open(m_shown.url); };

    m_flag.setInputRegion(&NoInput);
    m_flag.layout().setPositionType(YGPositionTypeAbsolute);
    m_flag.layout().setPosition(YGEdgeRight, 28.f);
    m_flag.layout().setPosition(YGEdgeTop, 7.f);
    m_info.layout().setPositionType(YGPositionTypeAbsolute);
    m_info.layout().setPosition(YGEdgeRight, 0.f);
    m_info.layout().setPosition(YGEdgeTop, 4.f);
    m_info.setInputRegion(nullptr);
    m_info.setCursor(CZCursorShape::Default);
    m_info.icon.setSize(17);

    m_separator.setInputRegion(&NoInput);
    m_separator.setColor(AKTheme::Separator);
    m_separator.layout().setPositionType(YGPositionTypeAbsolute);
    m_separator.layout().setPosition(YGEdgeLeft, TextX);
    m_separator.layout().setPosition(YGEdgeRight, 0.f);
    m_separator.layout().setPosition(YGEdgeBottom, 0.f);
    m_separator.layout().setHeight(1.f);
}

void ReminderRow::show(const Reminder &r, const Look &look) noexcept
{
    m_shown = r;
    m_look = look;

    m_marks.setText(PriorityMarks(r.priority));
    m_title.setText(r.title.empty() ? "New Reminder" : r.title);
    m_notes.setText(r.notes);
    m_list.setText(look.list + (!look.list.empty() && r.due ? " –" : ""));
    m_due.setText(r.due ? DueText(*r.due, r.allDay) : "");
    m_rule.setText(r.due ? Repeat::Name(r.rule, *r.due) : "");
    m_url.setText(r.url);
    std::string tags;

    for (const std::string &tag : r.tags)
        tags += (tags.empty() ? "#" : "  #") + tag;

    m_tags.setText(tags);
    m_check.set(look.color, look.done, look.editable);
    layout().setMargin(YGEdgeLeft, float(look.indent) * SubtaskIndent);
    updateParts();
    updateColors();
    updateWidth();
}

void ReminderRow::updateParts() noexcept
{
    // The title, the notes and the date are in the fields meanwhile
    const bool shown { !m_edit };
    m_line.setVisible(shown);
    m_marks.setVisible(!m_marks.text().empty());
    m_notes.setVisible(shown && !m_notes.text().empty());
    m_list.setVisible(!m_look.list.empty());
    m_due.setVisible(!m_due.text().empty());
    m_rule.setVisible(!m_rule.text().empty());
    m_repeat.setVisible(!m_rule.text().empty());
    m_meta.setVisible(shown && (m_list.visible() || m_due.visible()));
    m_url.setVisible(shown && !m_shown.url.empty());
    m_tags.setVisible(!m_tags.text().empty());
    m_flag.setVisible(shown && m_shown.flagged);
    m_info.setVisible(key != "new" && (m_edit || m_hover || m_look.selected));
}

void ReminderRow::updateColors() noexcept
{
    const auto scheme { colorScheme() };
    const SkColor accent { AKTheme::ControlAccent.resolve(scheme) };
    m_fill.setBackgroundColor(!m_look.selected || m_edit ? SK_ColorTRANSPARENT :
        activated() ? SkColorSetA(accent, 0x38) : AKTheme::ControlFill.resolve(scheme));
    m_marks.setTextColor(m_look.done ? AKTheme::SecondaryLabel : m_look.color);
    m_title.setTextColor(m_shown.title.empty() ? AKTheme::TertiaryLabel : m_look.done ? AKTheme::SecondaryLabel : AKTheme::Label);
    m_due.setTextColor(m_shown.overdue() && !m_look.done ? AKTheme::SystemRed : AKTheme::SecondaryLabel);
    m_repeat.setColor(AKTheme::SecondaryLabel.resolve(scheme));
    m_flag.setColor(AKTheme::SystemOrange.resolve(scheme));
    m_info.setIconColor(AKTheme::ControlAccent);
}

void ReminderRow::setWidth(float width) noexcept
{
    m_width = width;
    updateWidth();
}

void ReminderRow::updateWidth() noexcept
{
    const float width { m_width - float(m_look.indent) * SubtaskIndent - TextX - TrailingWidth };
    m_column.layout().setMargin(YGEdgeRight, TrailingWidth);

    if (m_edit && width > 10.f)
        for (Field *field : { &m_edit->title, &m_edit->notes })
            field->editor.setWrapWidth(width);
}

void ReminderRow::edit(const Reminder &r) noexcept
{
    if (!m_edit)
        m_edit = std::make_unique<Editor>(*this);

    m_edit->title.setText(r.title);
    m_edit->notes.setText(r.notes);
    updateChips(r);
    updateParts();
    updateColors();
    updateWidth();
}

void ReminderRow::endEdit() noexcept
{
    onFocusLost = {};
    m_edit.reset();
    updateParts();
    updateColors();
}

void ReminderRow::updateChips(const Reminder &r) noexcept
{
    if (!m_edit)
        return;

    m_edit->date.set(r.due ? DueText(*r.due, true) : "Add Date", r.due.has_value());
    m_edit->time.setVisible(r.due.has_value());
    m_edit->time.set(r.due && !r.allDay ? FormatTime(*r.due) : "Add Time", r.due && !r.allDay);
    m_edit->flag.setIcon(r.flagged ? "flag" : "outlined_flag", r.flagged ? AKTheme::SystemOrange : AKTheme::SecondaryLabel);
}

bool ReminderRow::focused() const noexcept
{
    return m_edit && (m_edit->title.editor.editing() || m_edit->notes.editor.editing());
}

void ReminderRow::focusTitle(bool all, std::optional<SkPoint> at) noexcept
{
    if (!m_edit)
        return;

    auto &editor { m_edit->title.editor };
    editor.setKeyboardFocus(true);

    if (all)
        editor.selectAll();
    else if (at)
        editor.setCaret(editor.positionAt(*at - SkPoint::Make(float(editor.worldRect().x()), float(editor.worldRect().y()))));
    else
        editor.setCaret(editor.text().size());
}

void ReminderRow::focusNext() noexcept
{
    if (!m_edit)
        return;

    auto &to { m_edit->title.editor.editing() ? m_edit->notes.editor : m_edit->title.editor };
    to.setKeyboardFocus(true);
    to.setCaret(to.text().size());
}

void ReminderRow::typeTag() noexcept
{
    if (!m_edit)
        return;

    auto &editor { m_edit->title.editor };
    const std::string &text { editor.text() };
    focusTitle();
    editor.insert(text.empty() || text.back() == ' ' ? "#" : " #");
}

std::string ReminderRow::title() const noexcept
{
    return m_edit ? m_edit->title.text() : m_shown.title;
}

std::string ReminderRow::notes() const noexcept
{
    return m_edit ? m_edit->notes.text() : m_shown.notes;
}

ReminderRow::Part ReminderRow::partUnderPointer() const noexcept
{
    if (PointerOver(m_check) || PointerOver(m_info) || (m_url.visible() && PointerOver(m_url)))
        return Part::Control;

    if (m_edit)
        return PointerOver(m_column) ? Part::Control : Part::Blank;

    return PointerOver(m_title) || (m_notes.visible() && PointerOver(m_notes)) ? Part::Text : Part::Blank;
}

void ReminderRow::pointerEnterEvent(const CZPointerEnterEvent &e)
{
    AKContainer::pointerEnterEvent(e);
    m_hover = true;
    updateParts();
}

void ReminderRow::pointerLeaveEvent(const CZPointerLeaveEvent &e)
{
    AKContainer::pointerLeaveEvent(e);
    m_hover = isPointerOver();
    updateParts();
}

void ReminderRow::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKContainer::pointerButtonEvent(e);

    if (e.pressed && e.button == BTN_LEFT && PointerOver(m_info))
    {
        if (onInfo)
            onInfo();
        return;
    }

    if (onButton)
        onButton(e);
}

void ReminderRow::pointerMoveEvent(const CZPointerMoveEvent &e)
{
    AKContainer::pointerMoveEvent(e);

    if (onMove)
        onMove();
}

void ReminderRow::colorSchemeEvent(const CZColorSchemeEvent &e)
{
    AKContainer::colorSchemeEvent(e);
    updateColors();
}

void ReminderRow::windowStateEvent(const CZWindowStateEvent &e)
{
    AKContainer::windowStateEvent(e);
    updateColors();
}

/* ----------------------------------------- GroupHeader ----------------------------------------- */

GroupHeader::GroupHeader(const std::string &key, AKNode *parent) noexcept : AKContainer(YGFlexDirectionColumn, false, parent), key(key)
{
    setInputRegion(&NoInput);
    layout().setFlexShrink(0.f);
    m_text.setInputRegion(&NoInput);
    m_text.setFontStyle(Bold);
    m_text.setTruncates(true);
    m_line.setInputRegion(&NoInput);
    m_line.setColor(AKTheme::Separator);
    m_line.layout().setHeight(1.f);
    m_line.layout().setMargin(YGEdgeTop, 5.f);
    m_line.layout().setMargin(YGEdgeRight, 0.f);
}

void GroupHeader::set(const std::string &text, CZAdaptiveColor color, bool large) noexcept
{
    m_text.setText(text);
    m_text.setFontSize(large ? 17.f : 13.f);
    m_text.setTextColor(color);
    layout().setPadding(YGEdgeTop, large ? 14.f : 10.f);
    m_line.setVisible(!large);
}

}
