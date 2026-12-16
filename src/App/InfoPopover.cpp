#include <App/InfoPopover.h>
#include <App/App.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKScene.h>
#include <CZ/AK/Input/AKKeyboard.h>
#include <CZ/AK/Input/AKPointer.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Marco/Roles/MToplevel.h>
#include <algorithm>

using namespace CZ;

namespace RM
{

static constexpr float Width { 310.f };
static constexpr float Inset { 14.f };
static constexpr float LabelWidth { 86.f };

InfoPopover::InfoPopover(const Reminder &r) noexcept : m_original(r), m_flagged(r.flagged)
{
    const Store &store { App::Data() };
    m_readOnly = !store.editable(r.id);

    // As Calendar's: the rows in a scroll view as tall as they are (see onUpdate()), that may shrink
    content.layout().setWidth(Width);
    content.layout().setPadding(YGEdgeAll, 0.f);
    content.layout().setFlexShrink(1.f);
    content.layout().setMinHeight(0.f);
    m_scroll.setKeyboardScrolling(false); // The arrow keys move the fields' caret
    m_scroll.layout().setFlexGrow(0.f);
    m_scroll.layout().setFlexShrink(1.f);
    m_scroll.layout().setMinHeight(0.f);
    m_body.layout().setWidthPercent(100.f);
    m_body.layout().setFlexShrink(0.f);
    m_body.layout().setGap(YGGutterRow, 7.f);
    m_body.layout().setPadding(YGEdgeHorizontal, Inset);
    m_body.layout().setPadding(YGEdgeVertical, 12.f);

    m_titleRow.layout().setGap(YGGutterColumn, 8.f);
    m_title.layout().setFlex(1.f);
    m_title.editor.setFontStyle(Medium);
    m_title.editor.setWrapWidth(Width - 2.f * Inset - 32.f);
    m_notes.editor.setMultiline(true);
    m_notes.editor.setWrapWidth(Width - 2.f * Inset);
    m_notes.editor.setMaxLines(8);
    m_tags.editor.setTextColor(AKTheme::Link);
    m_line1.setColor(AKTheme::Separator);
    m_line1.layout().setHeight(1.f);
    m_line1.layout().setMargin(YGEdgeHorizontal, -Inset);

    const auto showFlag { [this]{
        m_flag.icon.setIconFromName(m_flagged ? "flag" : "outlined_flag");
        m_flag.setIconColor(m_flagged ? AKTheme::SystemOrange : AKTheme::SecondaryLabel);
    } };
    showFlag();
    m_flag.onClick.subscribe(this, [this, showFlag](const auto &){ m_flagged = !m_flagged; showFlag(); });

    auto &dayRow { fieldRow("remind me:") };
    m_onDay.setParent(&dayRow);
    m_day.setParent(&dayRow);
    m_timeRow = &fieldRow("");
    m_atTime.setParent(m_timeRow);
    m_time.setParent(m_timeRow);
    m_onDay.layout().setWidth(82.f);
    m_atTime.layout().setWidth(82.f);
    m_repeatRow = &fieldRow("repeat:");
    m_repeat.setParent(m_repeatRow);
    m_endRow = &fieldRow("end repeat:");
    m_end.setParent(m_endRow);
    m_endDay.setParent(m_endRow);
    m_priority.setParent(&fieldRow("priority:"));
    auto &listRow { fieldRow("list:") };
    m_list.setParent(&listRow);
    m_list.layout().setMaxWidth(Width - LabelWidth - 2.f * Inset - 12.f);
    auto &urlRow { fieldRow("URL:") };
    m_url.setParent(&urlRow);
    m_url.layout().setFlex(1.f);

    for (AKTextInput *input : { &m_day, &m_time, &m_endDay })
        input->layout().setWidth(96.f);

    /* What it has */

    m_title.setText(r.title);
    m_notes.setText(r.notes);
    m_url.setText(r.url);
    std::string tags;

    for (const std::string &tag : r.tags)
        tags += (tags.empty() ? "#" : " #") + tag;

    m_tags.setText(tags);
    m_onDay.setChecked(r.due.has_value());
    m_atTime.setChecked(r.due && !r.allDay);

    if (r.due)
        m_day.setText(FormatNumericDate(DayOf(*r.due)));

    if (r.due && !r.allDay)
        m_time.setText(FormatTime(*r.due));

    const Time due { r.due.value_or(LocalTime(Today())) };
    std::vector<std::string> names { "Never" };
    m_rules.push_back("");
    size_t chosen { 0 };

    for (const Repeat::Choice &c : Repeat::Choices())
    {
        names.emplace_back(c.title);
        m_rules.emplace_back(c.rule);
    }

    if (!r.rule.empty())
    {
        chosen = size_t(Repeat::ChoiceOf(r.rule, due) + 1);

        // Made by another app: kept as it is
        if (chosen == 0)
        {
            chosen = names.size();
            names.emplace_back(Repeat::Name(r.rule, due));
            m_rules.push_back(r.rule);
        }
    }

    m_repeat.setItems(names, chosen);
    const auto until { Repeat::Until(r.rule) };
    m_end.setItems({ "Never", "On Date" }, until ? 1 : 0);

    if (until)
        m_endDay.setText(FormatNumericDate(*until));

    m_priority.setItems({ "None", "Low", "Medium", "High" }, size_t(r.priority));
    names.clear();
    chosen = 0;

    for (const List &l : store.lists)
    {
        // The ones it can go to
        if (l.id != r.list && (l.readOnly || m_readOnly))
            continue;

        if (l.id == r.list)
            chosen = names.size();

        names.push_back(l.name);
        m_lists.push_back(l.id);
    }

    m_list.setItems(names, chosen);

    /* Changes */

    m_onDay.onToggled.subscribe(this, [this](bool on){
        if (on && m_day.text().empty())
            m_day.setText(FormatNumericDate(Today()));

        updateRows();
    });

    m_atTime.onToggled.subscribe(this, [this](bool on){
        // The next hour
        if (on && m_time.text().empty())
            m_time.setText(FormatTime(std::min((MinuteOf(Now()) / 60 + 1) * 60, 23 * 60)));

        updateRows();
    });

    m_repeat.onSelected.subscribe(this, [this](size_t){ updateRows(); });
    m_end.onSelected.subscribe(this, [this](size_t index){
        if (index == 1 && m_endDay.text().empty())
            m_endDay.setText(FormatNumericDate(AddMonths(ParseDate(m_day.text()).value_or(Today()), 1)));

        updateRows();
    });

    const std::function<void()> close { [this]{ CZTimer::OneShot(0, [ref = CZWeak<InfoPopover>(this)](CZTimer*){ if (ref) ref->setMapped(false); }); } };
    m_title.editor.onSubmit.subscribe(this, [close]{ close(); });
    m_tags.editor.onSubmit.subscribe(this, [close]{ close(); });

    for (AKTextInput *input : { &m_day, &m_time, &m_endDay, &m_url })
        input->onSubmit.subscribe(this, [close](const std::string &){ close(); });

    updateRows();

    // Shown only
    if (m_readOnly)
    {
        for (Field *field : { &m_title, &m_notes, &m_tags })
        {
            field->setPassive();
            field->editor.setPassive();
        }

        for (AKTextInput *input : { &m_day, &m_time, &m_endDay, &m_url })
        {
            input->setPassive();
            input->editor.setPassive();
        }

        for (AKPopUpButton *button : std::initializer_list<AKPopUpButton*>{ &m_repeat, &m_end, &m_priority, &m_list })
            button->setEnabled(false);

        m_onDay.setEnabled(false);
        m_atTime.setEnabled(false);
        m_flag.setEnabled(false);
    }
}

InfoPopover::~InfoPopover() noexcept
{
    m_nodes.clear();
}

AKContainer &InfoPopover::fieldRow(const std::string &label) noexcept
{
    auto &row { make<AKContainer>(YGFlexDirectionRow, false, &m_body) };
    row.layout().setAlignItems(YGAlignCenter);
    row.layout().setGap(YGGutterColumn, 6.f);
    row.layout().setMinHeight(24.f);

    // Right aligned labels
    auto &box { make<AKContainer>(YGFlexDirectionRow, false, &row) };
    box.layout().setWidth(LabelWidth);
    box.layout().setFlexShrink(0.f);
    box.layout().setJustifyContent(YGJustifyFlexEnd);
    auto &text { make<AKText>(label, &box) };
    text.setFontSize(13.f);
    text.setTextColor(AKTheme::SecondaryLabel);
    return row;
}

void InfoPopover::updateRows() noexcept
{
    const bool due { m_onDay.checked() }, repeats { due && m_repeat.selectedIndex() > 0 };
    m_day.setVisible(due);
    m_timeRow->setVisible(due);
    m_time.setVisible(m_atTime.checked());
    m_repeatRow->setVisible(due);
    m_endRow->setVisible(repeats);
    m_endDay.setVisible(m_end.selectedIndex() == 1);

    // Sized by its content again (Marco keeps a popup at the size it was given)
    layout().setWidthAuto();
    layout().setHeightAuto();
}

void InfoPopover::onUpdate() noexcept
{
    // The scroll view doesn't take its content's size by itself
    scene().root()->layout().calculate();
    const SkScalar height { m_body.layout().calculatedHeight() };

    if (m_scroll.layout().height().unit != YGUnitPoint || m_scroll.layout().height().value != height)
        m_scroll.layout().setHeight(height);

    MPopover::onUpdate();
}

void InfoPopover::open(MToplevel &window, const SkIRect &rect) noexcept
{
    setParent(&window);
    setAnchorRect(rect);
    setAnchor(Anchor::Left);
    setGravity(Gravity::Left);
    setConstraintAdjustment(SlideY | FlipX | SlideX | ResizeY);
    setOffset(SkIPoint::Make(-6, 0));

    // Grabbing with the latest input event: without a grab a popup never gets the keyboard
    auto app { AKApp::Get() };
    const CZInputEvent &button = app->pointer().history().button;
    const CZInputEvent &key = app->keyboard().history().key;
    setGrab(Int32(key.ms - button.ms) > 0 ? &key : &button);
    setMapped(true);
}

std::optional<Reminder> InfoPopover::commit() noexcept
{
    if (std::exchange(m_committed, true) || m_readOnly)
        return std::nullopt;

    Reminder r { m_original };
    r.title = Trim(m_title.text());
    r.notes = m_notes.text();
    r.url = Trim(m_url.text());
    r.flagged = m_flagged;
    r.priority = Priority(std::min<size_t>(m_priority.selectedIndex(), 3));

    if (m_list.selectedIndex() < m_lists.size())
        r.list = m_lists[m_list.selectedIndex()];

    if (r.title.empty())
        r.title = m_original.title;

    // "#home work, shop": with # or not
    r.tags.clear();
    std::string tag;

    for (const char c : m_tags.text() + " ")
        if (c != ' ' && c != ',' && c != '#')
            tag += c;
        else if (!tag.empty())
        {
            if (std::find(r.tags.begin(), r.tags.end(), tag) == r.tags.end())
                r.tags.push_back(tag);

            tag.clear();
        }

    if (!m_onDay.checked())
    {
        r.due.reset();
        r.allDay = true;
        r.rule.clear();
        return r == m_original ? std::nullopt : std::optional(r);
    }

    // What can't be read: as it was
    const auto day { ParseDate(m_day.text()) };
    const auto minute { ParseTime(m_time.text()) };
    const Day on { day ? *day : m_original.due ? DayOf(*m_original.due) : Today() };
    r.allDay = !m_atTime.checked() || (!minute && m_original.allDay);

    if (r.allDay)
        r.due = LocalTime(on);
    else
    {
        r.due = LocalTime(on, minute ? *minute : MinuteOf(*m_original.due));

        // The field has no seconds
        if (m_original.due && !m_original.allDay && *r.due / 60 == *m_original.due / 60)
            r.due = m_original.due;
    }

    const size_t chosen { m_repeat.selectedIndex() };
    const std::string rule { chosen < m_rules.size() ? m_rules[chosen] : std::string() };
    const bool same { !m_original.rule.empty() && m_original.due && int(chosen) == Repeat::ChoiceOf(m_original.rule, *m_original.due) + 1 };
    const auto until { !rule.empty() && m_end.selectedIndex() == 1 ? ParseDate(m_endDay.text()) : std::nullopt };

    // The same one: with what it says in detail
    if (!same || *r.due != *m_original.due)
        r.rule = rule;

    if (!r.rule.empty() && (until != Repeat::Until(r.rule) || r.allDay != m_original.allDay))
        r.rule = Repeat::WithUntil(r.rule, until, r.allDay);

    return r == m_original ? std::nullopt : std::optional(r);
}

}
