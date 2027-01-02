#pragma once
#include <memory>
#include "App.xaml.g.h"

namespace winrt::Wsuap::implementation {
struct App : AppT<App> {
    App();
    std::shared_ptr<void> controller;
    void OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&);
};
}
