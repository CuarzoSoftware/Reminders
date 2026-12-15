#include <App/App.h>
#include <App/RemindersWindow.h>
#include <CZ/Marco/MApp.h>
#include <CZ/Marco/MTheme.h>
#include <CZ/Core/CZTimer.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace CZ;
using namespace RM;

int main(int argc, char **argv)
{
    App::Request request { App::Request::Open };
    std::string id;

    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--show") && i + 1 < argc)
        {
            request = App::Request::Show;
            id = argv[++i];
        }
        else if (!strcmp(argv[i], "--complete") && i + 1 < argc)
        {
            request = App::Request::Complete;
            id = argv[++i];
        }
        else
        {
            printf("Usage: cz-reminders [--show ID | --complete ID]\n\n"
                   "Your reminders (%s), and the ones of the Internet accounts (System Settings),\n"
                   "kept up to date, with their alerts, by cz-taskd (the cz-reminders-task task) even\n"
                   "while Reminders isn't running. Running it again brings the open window forward.\n\n"
                   "  --show ID      Shows a reminder\n"
                   "  --complete ID  Marks a reminder as completed (without opening the window)\n",
                   Store::Dir().c_str());
            return strcmp(argv[i], "--help") && strcmp(argv[i], "-h");
        }
    }

    // Already running: that one does it
    if (App::AskRunning(request, id))
        return 0;

    if (request == App::Request::Complete)
        return App::CompleteAlone(id) ? 0 : 1;

    auto app { MApp::Make() };

    if (!app)
        return 1;

    app->setAppId("org.cuarzo.Reminders");
    MTheme::CSDMoveOutset = 60; // The window is also dragged by the space above the title
    App::Load();
    App::InitBus();
    App::Heaven(); // The menu bar's name

    RemindersWindow &window { App::Window() };
    window.setMapped(true);
    App::AskForAccounts();
    App::CheckProblems();

    if (request == App::Request::Show)
        window.show(id);

    // For scripts and tests: commands run a second apart ("new-reminder,today")
    std::vector<std::string> commands;

    if (const char *list { getenv("REMINDERS_COMMANDS") })
        for (std::string rest { list }; !rest.empty(); )
        {
            const size_t comma { std::min(rest.find(','), rest.size()) };
            commands.emplace_back(rest.substr(0, comma));
            rest.erase(0, std::min(comma + 1, rest.size()));
        }

    CZTimer commandTimer;
    size_t next { 0 };
    commandTimer.setCallback([&](CZTimer *timer){
        if (next >= commands.size())
            return;

        App::Window().command(commands[next]);

        if (++next < commands.size())
            timer->start(1000);
    });

    if (!commands.empty())
        commandTimer.start(1500);

    const int code { app->run() };
    App::Unload();
    return code;
}
