#ifndef RM_LISTDIALOG_H
#define RM_LISTDIALOG_H

#include <App/Widgets.h>
#include <Model/Store.h>
#include <CZ/AK/Nodes/AKTextInput.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <CZ/Core/CZTimer.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace RM
{

/// A list's name, color, icon and (a new one) account.
class ListDialog final : public CZ::MDialog
{
public:
    static constexpr const char *DefaultIcon { "format_list_bulleted" };

    struct Choice
    {
        std::string name;
        uint32_t color { 0xFF0088FF };
        std::string icon { DefaultIcon };
        std::string account;
    };

    /// @p places: the accounts it can be in (empty: it isn't asked).
    ListDialog(const std::string &title, const Choice &choice, const std::vector<std::pair<std::string, std::string>> &places,
               std::function<void(const Choice&)> done) noexcept;
    ~ListDialog() noexcept;

    /// One that none of @p lists has.
    static uint32_t UnusedColor(const std::vector<List> &lists) noexcept;

    CZ::AKTextInput name { "List Name", &content };

private:
    class Pick;
    void show() noexcept;

    Choice m_choice;
    std::function<void(const Choice&)> m_done;
    CZ::AKContainer m_colors { YGFlexDirectionRow, false, &content };
    CZ::AKContainer m_icons { YGFlexDirectionRow, false, &content };
    CZ::AKContainer m_accountRow { YGFlexDirectionRow, false, &content };
    CZ::AKText m_accountText { "Account", &m_accountRow };
    CZ::MPopUpButton m_account { {}, &m_accountRow };
    std::vector<std::unique_ptr<Pick>> m_colorPicks, m_iconPicks;
    CZ::AKButton *m_ok { nullptr };
    CZ::CZTimer m_timer;    // Closing from a key of the field it destroys
    bool m_accept { false };
};

}

#endif // RM_LISTDIALOG_H
