#include <App/Widgets.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/Events/CZColorSchemeEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Events/CZPointerEnterEvent.h>
#include <CZ/Core/Events/CZPointerLeaveEvent.h>
#include <CZ/Core/Events/CZWindowStateEvent.h>
#include <CZ/skia/core/SkCanvas.h>
#include <CZ/skia/core/SkPaint.h>
#include <linux/input-event-codes.h>

using namespace CZ;

namespace RM
{

const SkFontStyle Medium { SkFontStyle::kMedium_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant };
const SkFontStyle Bold { SkFontStyle::kBold_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant };

static const SkRegion NoInput;

bool PointerOver(const AKNode &node) noexcept
{
    const SkPoint pos { AKApp::Get()->pointer().pos() };
    return node.visible() && SkRect::Make(node.worldRect()).contains(pos.x(), pos.y());
}

/* -------------------------------------------- Check -------------------------------------------- */

Check::Check(AKNode *parent) noexcept : AKCanvas(parent)
{
    layout().setWidth(22.f);
    layout().setHeight(22.f);
    layout().setFlexShrink(0.f);
}

void Check::set(CZAdaptiveColor color, bool done, bool enabled) noexcept
{
    m_color = color;
    m_done = done;
    m_enabled = enabled;
    redraw();
}

void Check::draw(SkCanvas &canvas, const SkSize &size)
{
    const SkPoint center { size.width() / 2.f, size.height() / 2.f };
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor((m_done ? m_color : AKTheme::TertiaryLabel).resolve(colorScheme()));

    if (m_pressed)
        paint.setAlphaf(paint.getAlphaf() * 0.6f);

    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(1.2f);
    canvas.drawCircle(center, 8.f, paint);

    if (m_done)
    {
        paint.setStyle(SkPaint::kFill_Style);
        canvas.drawCircle(center, 5.8f, paint);
    }
}

void Check::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKCanvas::pointerButtonEvent(e);

    if (!m_enabled || e.button != BTN_LEFT)
        return;

    const bool click { m_pressed && !e.pressed && isPointerOver() };
    m_pressed = e.pressed;
    redraw();

    if (click && onClick)
        onClick();
}

/* --------------------------------------------- Link --------------------------------------------- */

Link::Link(const std::string &text, const std::string &icon, CZAdaptiveColor color, AKNode *parent) noexcept :
    AKContainer(YGFlexDirectionRow, false, parent), m_icon(icon, 18, this), m_color(color)
{
    setCursor(CZCursorShape::Pointer);
    layout().setAlignItems(YGAlignCenter);
    layout().setAlignSelf(YGAlignFlexStart);
    layout().setGap(YGGutterColumn, 5.f);
    layout().setFlexShrink(1.f);
    m_icon.setInputRegion(&NoInput);
    m_icon.setVisible(!icon.empty());
    m_text.setInputRegion(&NoInput);
    m_text.setTruncates(true);
    m_text.layout().setFlexShrink(1.f);
    m_text.setText(text);
    m_text.setFontSize(13.f);
    setColor(color);
}

void Link::setColor(CZAdaptiveColor color) noexcept
{
    m_color = color;
    m_text.setTextColor(color);
    m_icon.setColor(color.resolve(colorScheme()));
}

void Link::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKContainer::pointerButtonEvent(e);

    if (e.pressed && e.button == BTN_LEFT && onClick)
        onClick(e);
}

void Link::colorSchemeEvent(const CZColorSchemeEvent &e)
{
    AKContainer::colorSchemeEvent(e);
    setColor(m_color);
}

/* --------------------------------------------- Chip --------------------------------------------- */

Chip::Chip(const std::string &icon, AKNode *parent) noexcept :
    AKRoundSolidColor(0, CZBorderRadius::Make(5), parent), m_icon(icon, 15, this), m_clear("close", 13, this), m_iconColor(AKTheme::SecondaryLabel)
{
    setCursor(CZCursorShape::Default);
    layout().setFlexDirection(YGFlexDirectionRow);
    layout().setAlignItems(YGAlignCenter);
    layout().setHeight(22.f);
    layout().setFlexShrink(0.f);
    layout().setPadding(YGEdgeHorizontal, 7.f);
    layout().setGap(YGGutterColumn, 5.f);
    m_text.setFontSize(12.f);
    m_text.setInputRegion(&NoInput);
    m_icon.setInputRegion(&NoInput);
    m_icon.setVisible(!icon.empty());
    m_clear.setInputRegion(&NoInput);
    set("", false);
}

void Chip::set(const std::string &text, bool isSet) noexcept
{
    m_text.setText(text);
    m_text.setVisible(!text.empty());
    m_clear.setVisible(isSet && onClear);
    m_text.setTextColor(isSet ? AKTheme::Label : AKTheme::SecondaryLabel);
    updateColors();
}

void Chip::setIcon(const std::string &icon, CZAdaptiveColor color) noexcept
{
    m_icon.setIconFromName(icon);
    m_iconColor = color;
    updateColors();
}

void Chip::updateColors() noexcept
{
    const auto scheme { colorScheme() };
    setBackgroundColor((m_hover ? AKTheme::ControlHoverFill : AKTheme::ControlFill).resolve(scheme));
    m_icon.setColor(m_iconColor.resolve(scheme));
    m_clear.setColor(AKTheme::SecondaryLabel.resolve(scheme));
}

void Chip::pointerEnterEvent(const CZPointerEnterEvent &e)
{
    AKRoundSolidColor::pointerEnterEvent(e);
    m_hover = true;
    updateColors();
}

void Chip::pointerLeaveEvent(const CZPointerLeaveEvent &e)
{
    AKRoundSolidColor::pointerLeaveEvent(e);
    m_hover = false;
    updateColors();
}

void Chip::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKRoundSolidColor::pointerButtonEvent(e);

    if (!e.pressed || e.button != BTN_LEFT)
        return;

    if (m_clear.visible() && AKApp::Get()->pointer().pos().x() >= float(m_clear.worldRect().x() - 3))
        onClear();
    else if (onClick)
        onClick(e);
}

void Chip::colorSchemeEvent(const CZColorSchemeEvent &e)
{
    AKRoundSolidColor::colorSchemeEvent(e);
    updateColors();
}

/* --------------------------------------------- Tile --------------------------------------------- */

// Over the sidebar's blur: lighter than it
static constexpr CZAdaptiveColor TileFill { 0xA6FFFFFF, 0x1FFFFFFF };
static constexpr CZAdaptiveColor TileInactive { 0x33000000, 0x52FFFFFF };

Tile::Tile(const std::string &key, AKNode *parent) noexcept : AKRoundSolidColor(0, CZBorderRadius::Make(10), parent), key(key)
{
    layout().setHeight(Height);
    layout().setFlex(1.f);
    layout().setMinWidth(0.f);
    layout().setFlexDirection(YGFlexDirectionColumn);
    layout().setJustifyContent(YGJustifySpaceBetween);
    layout().setPadding(YGEdgeHorizontal, 8.f);
    layout().setPadding(YGEdgeTop, 6.f);
    layout().setPadding(YGEdgeBottom, 5.f);
    m_top.setInputRegion(&NoInput);
    m_top.layout().setAlignItems(YGAlignCenter);
    m_icon.setBorderRadius(CZBorderRadius::Make(13));
    m_icon.icon.setSize(17);
    m_count.setInputRegion(&NoInput);
    m_count.setFontSize(18.f);
    m_count.setFontStyle(Bold);
    m_count.layout().setMarginAuto(YGEdgeLeft);
    m_title.setInputRegion(&NoInput);
    m_title.setFontSize(12.f);
    m_title.setFontStyle(Medium);
    m_title.setTruncates(true);
    m_day.setInputRegion(&NoInput);
    m_day.setFontSize(7.f);
    m_day.setFontStyle(Bold);
    m_day.setTextColor(AKTheme::White);
    m_day.setVisible(false);
    m_day.layout().setPositionType(YGPositionTypeAbsolute);
    m_day.layout().setPosition(YGEdgeTop, 10.f);
}

void Tile::set(const std::string &title, const std::string &icon, CZAdaptiveColor color, const std::string &count) noexcept
{
    m_title.setText(title);
    m_icon.icon.setIconFromName(icon);
    m_count.setText(count);
    m_count.setVisible(!count.empty());
    m_color = color;
    updateColors();
}

void Tile::setDay(const std::string &day) noexcept
{
    m_day.setText(day);
    m_day.setVisible(!day.empty());
}

void Tile::setSelected(bool selected) noexcept
{
    if (std::exchange(m_selected, selected) != selected)
        updateColors();
}

void Tile::setDropTarget(bool target) noexcept
{
    if (std::exchange(m_dropTarget, target) != target)
        updateColors();
}

void Tile::updateColors() noexcept
{
    const auto scheme { colorScheme() };
    const bool strong { m_selected && activated() };
    setBackgroundColor(strong ? m_color.resolve(scheme) : (m_selected || m_dropTarget ? TileInactive : TileFill).resolve(scheme));
    m_icon.setTileColor(strong ? AKTheme::White : m_color);
    m_icon.setIconColor(strong ? m_color : AKTheme::White);
    m_day.setTextColor(strong ? m_color : AKTheme::White);
    m_count.setTextColor(strong ? AKTheme::White : AKTheme::Label);
    m_title.setTextColor(strong ? AKTheme::White : AKTheme::SecondaryLabel);
}

void Tile::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKRoundSolidColor::pointerButtonEvent(e);

    if (!e.pressed)
        return;

    if (e.button == BTN_LEFT && onClick)
        onClick();
    else if (e.button == BTN_RIGHT && onContextMenu)
        onContextMenu(e);
}

void Tile::colorSchemeEvent(const CZColorSchemeEvent &e)
{
    AKRoundSolidColor::colorSchemeEvent(e);
    updateColors();
}

void Tile::windowStateEvent(const CZWindowStateEvent &e)
{
    AKRoundSolidColor::windowStateEvent(e);
    updateColors();
}

/* ------------------------------------------- TagChip ------------------------------------------- */

TagChip::TagChip(const std::string &text, AKNode *parent) noexcept : AKRoundSolidColor(0, CZBorderRadius::Make(6), parent), m_text(text, this)
{
    layout().setHeight(22.f);
    layout().setFlexDirection(YGFlexDirectionRow);
    layout().setAlignItems(YGAlignCenter);
    layout().setPadding(YGEdgeHorizontal, 8.f);
    layout().setMaxWidthPercent(100.f);
    m_text.setInputRegion(&NoInput);
    m_text.setFontSize(12.f);
    m_text.setTruncates(true);
    m_text.layout().setFlexShrink(1.f);
    updateColors();
}

void TagChip::setSelected(bool selected) noexcept
{
    if (std::exchange(m_selected, selected) != selected)
        updateColors();
}

void TagChip::updateColors() noexcept
{
    const auto scheme { colorScheme() };
    const bool strong { m_selected && activated() };
    setBackgroundColor(strong ? AKTheme::ControlAccent.resolve(scheme) : (m_selected ? TileInactive : TileFill).resolve(scheme));
    m_text.setTextColor(strong ? AKTheme::White : AKTheme::Label);
}

void TagChip::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKRoundSolidColor::pointerButtonEvent(e);

    if (e.pressed && e.button == BTN_LEFT && onClick)
        onClick();
}

void TagChip::colorSchemeEvent(const CZColorSchemeEvent &e)
{
    AKRoundSolidColor::colorSchemeEvent(e);
    updateColors();
}

void TagChip::windowStateEvent(const CZWindowStateEvent &e)
{
    AKRoundSolidColor::windowStateEvent(e);
    updateColors();
}

/* -------------------------------------------- Field -------------------------------------------- */

Field::Field(const std::string &placeholderText, float fontSize, AKNode *parent) noexcept : AKContainer(YGFlexDirectionRow, false, parent)
{
    layout().setFlexShrink(1.f);
    editor.setEditable(true);
    editor.setFontSize(fontSize);
    editor.setTextColor(AKTheme::Label);
    editor.layout().setFlex(1.f);
    editor.layout().setMinWidth(4.f);
    placeholder.setText(placeholderText);
    placeholder.setFontSize(fontSize);
    placeholder.setTextColor(AKTheme::TertiaryLabel);
    placeholder.setInputRegion(&NoInput);
    placeholder.layout().setPositionType(YGPositionTypeAbsolute);
    placeholder.layout().setPosition(YGEdgeLeft, 0.f);
    placeholder.layout().setPosition(YGEdgeTop, 0.f);
    editor.onTextChanged.subscribe(this, [this]{ placeholder.setVisible(editor.text().empty()); });
}

void Field::setText(const std::string &text) noexcept
{
    editor.setText(text);
    placeholder.setVisible(text.empty());
}

void Field::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKContainer::pointerButtonEvent(e);

    if (e.pressed && e.button == BTN_LEFT)
        editor.setKeyboardFocus(true);
}

bool PlainScroll::eventFilter(const CZEvent &event, CZObject &target) noexcept
{
    if (event.type() == CZEvent::Type::KeyboardKey)
        return AKContainer::eventFilter(event, target);

    return AKScroll::eventFilter(event, target);
}

}
