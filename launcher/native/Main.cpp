#define NOMINMAX
#define NETHOST_USE_AS_STATIC
#include <windows.h>
#include <filesystem>
#include <nethost.h>
#include <hostfxr.h>

// Run the existing WinUI XAML application and feature services on this STA.
// MSIX includes the runtime. Portable installs use the registered .NET host.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    namespace fs = std::filesystem;
    wchar_t path[32768];
    auto size = GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
    if (!size || size >= std::size(path)) return 1;
    fs::path exe(path), assembly = exe;
    assembly.replace_extension(L".dll");
    auto root = exe.parent_path();
    auto host = root / L"hostfxr.dll";
    if (!fs::exists(host)) {
        size_t length = std::size(path);
        get_hostfxr_parameters options{sizeof(options),assembly.c_str(),nullptr};
        if (get_hostfxr_path(path,&length,&options) != 0) {
            MessageBoxW(nullptr,L"WSUAP requires .NET 10 x64.",L"WSUAP",MB_ICONERROR);
            return 1;
        }
        host = path;
        root = host.parent_path().parent_path().parent_path().parent_path();
    }
    auto runtime = LoadLibraryExW(host.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    auto run = runtime ? reinterpret_cast<hostfxr_main_startupinfo_fn>(GetProcAddress(runtime,"hostfxr_main_startupinfo")) : nullptr;
    if (!run) {
        MessageBoxW(nullptr,host.c_str(),L"WSUAP",MB_ICONERROR);
        return 1;
    }
    return run(__argc,const_cast<wchar_t const**>(__wargv),exe.c_str(),root.c_str(),assembly.c_str());
}
