// Window chrome, navigation and welcome layout adapted from teamCreating/wsm
// b054a4d (Launcher.cpp and Ui.cpp). See WSM-LICENSE.txt.
#include "pch.h"
#include "App.xaml.h"
#include "Services.h"
#include "../../iNT/src/windows/guest_commands.hpp"
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
#include <microsoft.ui.xaml.window.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <winrt/Microsoft.Windows.ApplicationModel.Resources.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Documents.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.System.Profile.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>
#include <format>
#include <future>
#include <deque>
#include <chrono>
#include <sstream>
#include <algorithm>
#include <windows.h>
#undef GetCurrentTime
#include <unknwn.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Windows.System.h>
#include <vector>
#include <algorithm>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Windows::Foundation;

namespace {
#include "Ui.inl"
#include "Guest.inl"
struct Launcher : std::enable_shared_from_this<Launcher> {
    Window window;
    FrameworkElement root{nullptr};
    NavigationView nav{nullptr};
    TitleBar caption{nullptr};
    std::vector<hstring> history;
    hstring current;
#include "Actions.inl"
    bool ready{}, busy{true}, booting{};

    template <class T> T find(W const &name) { return root.FindName(name).as<T>(); }
    bool allowed(hstring const &page) const {
        return !busy && !(booting && page == L"Setup") && (ready || (page != L"Apps" && page != L"Modes"));
    }
    void state(bool working, bool installed, bool running) {
        busy = working;
        ready = installed;
        booting = running;
        for (auto id : {L"HomeItem", L"FirmwareItem", L"SystemItem", L"AppsItem", L"SettingsItem"}) {
            auto item = find<NavigationViewItem>(id);
            item.IsEnabled(allowed(unbox_value<hstring>(item.Tag())));
        }
        for (auto id : {L"LaunchSystem", L"LaunchApps", L"ManageFirmware"})
            find<Button>(id).IsEnabled(!busy && (id != std::wstring_view{L"ManageFirmware"} || !booting));
        caption.IsBackButtonEnabled(!history.empty() && allowed(history.back()));
    }
    void show(hstring const &page) {
        if (page == current)
            return;
        if (!current.empty()) {
            if (history.size() >= 100)
                history.erase(history.begin());
            history.push_back(current);
        }
        current = page;
        for (auto id : {L"HomeItem", L"FirmwareItem", L"SystemItem", L"AppsItem", L"SettingsItem"}) {
            auto item = find<NavigationViewItem>(id);
            auto name = unbox_value<hstring>(item.Tag());
            find<FrameworkElement>(W(name)).Visibility(page == name ? Visibility::Visible
                                                                    : Visibility::Collapsed);
            if (page == name)
                nav.SelectedItem(item);
        }
        find<ScrollViewer>(L"Scroller").ScrollToVerticalOffset(0);
        if (nav.DisplayMode() != NavigationViewDisplayMode::Expanded)
            nav.IsPaneOpen(false);
        state(busy, ready, booting);
    }
    void navigate(hstring const &page) {
        if (!allowed(page))
            return;
        show(page);
        command(page.c_str());
    }
    void back() {
        if (history.empty() || !allowed(history.back()))
            return;
        auto page = history.back();
        history.pop_back();
        current.clear();
        navigate(page);
    }
    void resize(double width) {
        auto inset = width <= 640 ? 16.0 : 32.0;
        find<StackPanel>(L"Body").Padding({inset, inset, inset, inset});
        find<StackPanel>(L"DownloadActions")
            .Orientation(width < 400 ? Orientation::Vertical : Orientation::Horizontal);
        for (auto id : {L"Steps", L"ModeGrid", L"Tools"}) {
            auto grid = find<Grid>(id);
            bool tools = id == std::wstring_view{L"Tools"};
            bool across = tools ? width > 640 : width >= 1008;
            grid.ColumnSpacing(across ? 16 : 0);
            grid.RowSpacing(across ? 0 : 12);
            if (!tools)
                grid.ColumnDefinitions().GetAt(1).Width(across ? GridLength{1, GridUnitType::Star}
                                                               : GridLength{0, GridUnitType::Pixel});
            auto second = grid.Children().GetAt(1).as<FrameworkElement>();
            Grid::SetColumn(second, across ? 1 : 0);
            Grid::SetRow(second, across ? 0 : 1);
        }
    }
    void start() {

        root = layout(L"Shell");
        nav = find<NavigationView>(L"Nav");
        caption = find<TitleBar>(L"Caption");
        window.ExtendsContentIntoTitleBar(true);
        window.SystemBackdrop(Media::MicaBackdrop());
        window.Title(caption.Title());
        window.Content(root);
        window.SetTitleBar(caption);
        find<ScrollViewer>(L"Scroller").SizeChanged([this](auto &&, SizeChangedEventArgs const &args) {
            resize(args.NewSize().Width);
        });
        caption.PaneToggleRequested([this](auto &&, auto &&) { nav.IsPaneOpen(!nav.IsPaneOpen()); });
        caption.BackRequested([this](auto &&, auto &&) { back(); });
        nav.SelectionChanged([this](auto &&, NavigationViewSelectionChangedEventArgs const &args) {
            if (auto item = args.SelectedItem().try_as<NavigationViewItem>()) {
                auto name = unbox_value<hstring>(item.Tag());
                if (name != current)
                    navigate(name);
            }
        });
        Input::KeyboardAccelerator shortcut;
        shortcut.Key(Windows::System::VirtualKey::Left);
        shortcut.Modifiers(Windows::System::VirtualKeyModifiers::Menu);
        shortcut.Invoked([this](auto &&, Input::KeyboardAcceleratorInvokedEventArgs const &args) {
            back();
            args.Handled(true);
        });
        root.KeyboardAccelerators().Append(shortcut);
        auto art = find<Image>(L"WorkspaceArt");
        auto title = find<TextBlock>(L"WelcomeTitle");
        find<Grid>(L"WelcomeHeader").SizeChanged([art, title](auto &&, SizeChangedEventArgs const &args) {
            double width = args.NewSize().Width;
            constexpr double titleWidth = 430, minArtWidth = 170;
            bool stacked = width < titleWidth + minArtWidth;
            art.MaxWidth(stacked ? std::min(192.0, width * 0.4) : std::min(width - titleWidth, 256.0));
            Grid::SetRow(art, stacked ? 0 : 1);
            Grid::SetColumn(art, stacked ? 0 : 1);
            title.HorizontalAlignment(stacked ? HorizontalAlignment::Center : HorizontalAlignment::Left);
            title.TextAlignment(stacked ? TextAlignment::Center : TextAlignment::Left);
        });
        auto action = [this](auto name, auto label, auto invoke) {
            auto button = find<Button>(name);
            Automation::AutomationProperties::SetLabeledBy(button, find<TextBlock>(label));
            button.Click([invoke](auto &&, auto &&) { invoke(); });
        };
        action(L"LaunchSystem", L"HomeCreate", [this] {
            if (ready)
                navigate(L"Modes");
            else {
                navigate(L"Setup");
                command(L"PickImage");
            }
        });
        action(L"LaunchApps", L"HomeImport", [this] {
            if (ready)
                navigate(L"Apps");
            else
                command(L"PickSystem");
        });
        action(L"ManageFirmware", L"HomeFirmware", [this] { navigate(L"Setup"); });
        show(L"Welcome");
        bind();
        window.Activate();
    }
};
} // namespace
void winrt::Wsuap::implementation::App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const &) {
    int count{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    std::unique_ptr<wchar_t *, decltype(&LocalFree)> release(args, LocalFree);
    if (args && count == 6 && !wcscmp(args[1], L"--ios-window")) {
        auto guest = std::make_shared<GuestWindow>();
        controller = guest;
        guest->start(wcstoul(args[2], nullptr, 10), !wcscmp(args[3], L"system"),
                     std::clamp(_wtoi(args[4]), 1, 32768), std::clamp(_wtoi(args[5]), 1, 32768));
        return;
    }
    auto app = std::make_shared<Launcher>();
    controller = app;
    app->start();
}
