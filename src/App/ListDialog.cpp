#include <App/ListDialog.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/Nodes/AKButton.h>
#include <CZ/Core/Events/CZColorSchemeEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <linux/input-event-codes.h>
#include <algorithm>

using namespace CZ;

namespace RM
{

// macOS Reminders'
static constexpr uint32_t Colors[] { 0xFFFF383C, 0xFFFF8D28, 0xFFFFCC00, 0xFF34C759, 0xFF5AC8FA, 0xFF0088FF,
                                     0xFF6155F5, 0xFFFF2D55, 0xFFCB30E0, 0xFFAC7F5E, 0xFF5B626A, 0xFFD9A69F };

static constexpr const char *Icons[] { ListDialog::DefaultIcon, "bookmark", "card_giftcard", "cake", "school", "menu_book", "work", "payments",
                                       "home", "shopping_cart", "restaurant", "flight", "directions_car", "fitness_center", "sports_soccer", "medication",
                                       "pets", "music_note", "computer", "sports_esports", "lightbulb", "star", "favorite", "location_on" };

static constexpr float PickSize { 30.f }, PickGap { 4.f };
static constexpr float RowWidth { 12.f * (PickSize + PickGap) - PickGap };

/// A color, or an icon, with a ring if it's the one chosen.
class ListDialog::Pick final : public AKContainer
{
public:
    Pick(const std::string &icon, AKNode *parent) noexcept : AKContainer(YGFlexDirectionRow, false, parent), icon(icon)
    {
        setCursor(CZCursorShape::Default);
        layout().setWidth(PickSize);
        layout().setHeight(PickSize);
        layout().setAlignItems(YGAlignCenter);
        layout().setJustifyContent(YGJustifyCenter);
        const SkRegion empty;
        m_ring.setInputRegion(&empty);
        m_ring.layout().setPositionType(YGPositionTypeAbsolute);
        m_ring.layout().setPosition(YGEdgeAll, 0.f);
        m_tile.setBorderRadius(CZBorderRadius::Make(11));
        m_tile.icon.setSize(15);
        m_tile.icon.setIconFromName(icon);
        m_tile.icon.setVisible(!icon.empty());
    }

    void set(CZAdaptiveColor tile, CZAdaptiveColor icon, bool chosen) noexcept
    {
        m_tile.setTileColor(tile);
        m_tile.setIconColor(icon);
        m_chosen = chosen;
        update();
    }

    const std::string icon;
    std::function<void()> onClick;

protected:
    void pointerButtonEvent(const CZPointerButtonEvent &e) override
    {
        AKContainer::pointerButtonEvent(e);

        if (e.pressed && e.button == BTN_LEFT)
            onClick();
    }

    void colorSchemeEvent(const CZColorSchemeEvent &e) override
    {
        AKContainer::colorSchemeEvent(e);
        update();
    }

private:
    void update() noexcept
    {
        m_ring.setBackgroundColor(m_chosen ? AKTheme::ControlHoverFill.resolve(colorScheme()) : SK_ColorTRANSPARENT);
    }

    AKRoundSolidColor m_ring { 0, CZBorderRadius::Make(15), this };
    AKIconTile m_tile { "", CZAdaptiveColor(0), 22, this };
    bool m_chosen { false };
};

ListDialog::ListDialog(const std::string &title, const Choice &choice, const std::vector<std::pair<std::string, std::string>> &places,
                       std::function<void(const Choice&)> done) noexcept :
    MDialog(title), m_choice(choice), m_done(std::move(done))
{
    content.layout().setMinWidth(RowWidth);
    content.layout().setGap(YGGutterRow, 12.f);
    name.setText(choice.name);

    for (AKContainer *box : { &m_colors, &m_icons })
    {
        box->layout().setWidth(RowWidth);
        box->layout().setFlexWrap(YGWrapWrap);
        box->layout().setGap(YGGutterAll, PickGap);
    }

    for (const uint32_t color : Colors)
        m_colorPicks.emplace_back(std::make_unique<Pick>("", &m_colors))->onClick = [this, color]{ m_choice.color = color; show(); };

    for (const char *icon : Icons)
        m_iconPicks.emplace_back(std::make_unique<Pick>(icon, &m_icons))->onClick = [this, icon]{ m_choice.icon = icon; show(); };

    // With an account to choose
    m_accountRow.setVisible(places.size() > 1);
    m_accountRow.layout().setAlignItems(YGAlignCenter);
    m_accountRow.layout().setJustifyContent(YGJustifySpaceBetween);
    m_accountText.setTextColor(AKTheme::Label);
    m_accountText.setFontSize(13.f);
    std::vector<std::string> names;
    size_t chosen { 0 };

    for (const auto &[id, text] : places)
    {
        if (id == choice.account)
            chosen = names.size();

        names.push_back(text);
    }

    m_account.setItems(names, chosen);
    m_account.onSelected.subscribe(this, [this, places](size_t i){ m_choice.account = places[i].first; });

    addButton("Cancel", Role::Cancel);
    m_ok = &addButton("OK", Role::Default, [this]{
        m_choice.name = Trim(name.text());

        if (m_choice.name.empty())
            return false;

        m_done(m_choice);
        return true;
    });
    m_ok->setEnabled(!Trim(choice.name).empty());
    m_timer.setCallback([this](CZTimer*){ m_accept ? accept() : reject(); });
    name.onTextChanged.subscribe(this, [this](const std::string &text){ m_ok->setEnabled(!Trim(text).empty()); });
    name.onSubmit.subscribe(this, [this](const std::string &){ m_accept = true; m_timer.start(0); });
    name.onCancel.subscribe(this, [this]{ m_accept = false; m_timer.start(0); });
    show();
}

uint32_t ListDialog::UnusedColor(const std::vector<List> &lists) noexcept
{
    // Blue first
    for (size_t i = 0; i < std::size(Colors); i++)
        if (const uint32_t color { Colors[(i + 5) % std::size(Colors)] }; std::none_of(lists.begin(), lists.end(), [color](const List &l){ return l.color == color; }))
            return color;

    return Colors[5];
}

ListDialog::~ListDialog() noexcept = default;

void ListDialog::show() noexcept
{
    for (size_t i = 0; i < m_colorPicks.size(); i++)
        m_colorPicks[i]->set(Colors[i], AKTheme::White, (Colors[i] & 0xFFFFFF) == (m_choice.color & 0xFFFFFF));

    for (const auto &pick : m_iconPicks)
    {
        const bool chosen { pick->icon == m_choice.icon };
        pick->set(chosen ? CZAdaptiveColor(m_choice.color) : AKTheme::ControlFill, chosen ? AKTheme::White : AKTheme::SecondaryLabel, chosen);
    }
}

}
