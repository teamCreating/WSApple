using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace Launcher;

public sealed partial class MainWindow
{
    // The main module owns the C++/WinRT shell. All calls stay on the WinUI thread.
    delegate void Command([MarshalAs(UnmanagedType.LPWStr)] string name);
    delegate int Create(out nint window);
    delegate int Start(nint view, Command callback);
    delegate int Show([MarshalAs(UnmanagedType.LPWStr)] string page);
    delegate int StateChange(int busy, int installed, int booting);
    delegate void Stop();
    static T Export<T>(string name) where T : Delegate => Marshal.GetDelegateForFunctionPointer<T>(
        NativeLibrary.GetExport(NativeLibrary.GetMainProgramHandle(), name));

    static readonly Show show = Export<Show>("ShowLauncherPage");
    static readonly StateChange state = Export<StateChange>("SetLauncherState");
    Command? command;

    readonly Window window = CreateWindow();
    static Window CreateWindow()
    {
        Marshal.ThrowExceptionForHR(Export<Create>("CreateLauncherWindow")(out var pointer));
        try { return WinRT.MarshalInspectable<Window>.FromAbi(pointer); }
        finally { WinRT.MarshalInspectable<Window>.DisposeAbi(pointer); }
    }

    internal void StartShell()
    {
        command = OnCommand;
        window.Closed += (_, _) => Export<Stop>("StopLauncher")();
        var pointer = WinRT.MarshalInspectable<object>.FromManaged(this);
        try { Marshal.ThrowExceptionForHR(Export<Start>("StartLauncher")(pointer, command)); }
        finally { WinRT.MarshalInspectable<object>.DisposeAbi(pointer); }
    }

    void SyncShell()
    {
        var installed = system.Length > 0;
        HomeCreate.Text = resources.GetString(installed ? "HomeSystem" : "HomePick");
        HomeImport.Text = resources.GetString(installed ? "HomeApps" : "HomeFolder");
        PrimaryIcon.Glyph = installed ? "\uE768" : "\uE8E5";
        SecondaryIcon.Glyph = installed ? "\uECAA" : "\uE8B7";
        Marshal.ThrowExceptionForHR(state(busy || !profileReady ? 1 : 0, installed ? 1 : 0, booting ? 1 : 0));
    }

    void OnCommand(string name)
    {
        if (busy) return;
        try {
            Message("");
            Record($"Command: {name}");
            switch (name) {
                case nameof(Apps): _ = Work(Refresh); break;
                case nameof(PickImage): _ = ChooseImage(); break;
                case nameof(PickSystem): _ = ChooseSystem(); break;
            }
        } catch (Exception ex) { Message(ex.Message, InfoBarSeverity.Error); }
    }

    void ShowPage(StackPanel page)
    {
        Record($"Page: {page.Name}");
        Marshal.ThrowExceptionForHR(show(page.Name));
        Scroller.ChangeView(null, 0, null, true);
        Message("");
    }
}
