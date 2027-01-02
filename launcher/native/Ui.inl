using namespace svc;
using namespace std::chrono_literals;
using namespace Windows::Storage::Pickers;
using Automation::AutomationProperties;
using Media::Imaging::BitmapImage;
W tr(W key, std::vector<W> values = {}) {
    static thread_local Microsoft::Windows::ApplicationModel::Resources::ResourceLoader loader;
    W text{loader.GetString(key)}, out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{' && i + 2 < text.size() && iswdigit(text[i + 1]) &&
            size_t(text[i + 1] - '0') < values.size()) {
            auto end = text.find('}', i + 2);
            if (end != W::npos) {
                out += values[text[i + 1] - '0'];
                i = end;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}
W message() {
    try {
        throw;
    } catch (hresult_error const &e) {
        return W(e.message());
    } catch (...) {
        return svc::error();
    }
}
FrameworkElement layout(hstring key) {
    return Application::Current()
        .Resources()
        .Lookup(box_value(key))
        .as<DataTemplate>()
        .LoadContent()
        .as<FrameworkElement>();
}
Style style(hstring key) {
    return Application::Current().Resources().Lookup(box_value(key)).as<Style>();
}
void visible(UIElement const &c, bool v) {
    c.Visibility(v ? Visibility::Visible : Visibility::Collapsed);
}
TextBlock label(W value) {
    TextBlock t;
    t.Text(value);
    t.TextWrapping(TextWrapping::Wrap);
    return t;
}
Button button(W title) {
    Button b;
    b.Content(box_value(title));
    return b;
}
bool checked(Primitives::ToggleButton const &b) {
    auto value = b.IsChecked();
    return value && value.Value();
}
void open(W const &path) {
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
BitmapImage logo(Paths const &paths, W const &id) {
    BitmapImage bitmap;
    bitmap.DecodePixelWidth(256);
    bitmap.UriSource(Uri((paths.bin / L"Assets" / (id + L".png")).wstring()));
    return bitmap;
}
IAsyncAction background(std::function<void()> job) {
    co_await resume_background();
    try {
        job();
    } catch (...) {
        throw hresult_error(E_FAIL, message());
    }
}
W capacity(uint64_t n) {
    double size = double(n);
    int unit = 0;
    while (size >= 1024 && unit < 4) {
        ++unit;
        size /= 1024;
    }
    static const wchar_t *units[] = {L"B", L"KiB", L"MiB", L"GiB", L"TiB"};
    return std::format(L"{:.1f} {}", size, units[unit]);
}
#include "Developer.inl"
