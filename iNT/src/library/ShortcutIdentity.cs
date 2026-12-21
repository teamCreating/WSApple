// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by the WPF library and both PowerShell shortcut writers.
using System;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using Microsoft.Win32.SafeHandles;

namespace Iuwp.Library
{
    public static class ShortcutIdentity
    {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr security,
                                                 uint disposition, uint flags, IntPtr template);

        [DllImport("kernel32.dll")]
        static extern bool GetFileInformationByHandleEx(SafeFileHandle file, int kind,
                                                         [Out] byte[] info, uint length);

        // The same FILE_ID_INFO bytes as windowKey() in src/desktop.cpp.
        internal static string AppId(string data)
        {
            using var dir = CreateFileW(data, 0x80, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero);
            var info = new byte[24];
            if (dir.IsInvalid || !GetFileInformationByHandleEx(dir, 18, info, (uint)info.Length))
                return string.Empty; // Allow links created before installation.
            return "iUWP.App." + BitConverter.ToUInt64(info, 0).ToString(CultureInfo.InvariantCulture) +
                   "." + Convert.ToHexString(info, 8, 16).ToLowerInvariant();
        }

        [StructLayout(LayoutKind.Sequential, Pack = 4)]
        struct PropertyKey { public Guid Format; public uint Id; }

        [StructLayout(LayoutKind.Explicit, Size = 24)]
        struct PropVariant
        {
            [FieldOffset(0)] public ushort Type;
            [FieldOffset(8)] public IntPtr Text;
        }

        [ComImport, Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IPropertyStore
        {
            void GetCount(out uint count);
            void GetAt(uint index, out PropertyKey key);
            void GetValue(ref PropertyKey key, out PropVariant value);
            void SetValue(ref PropertyKey key, ref PropVariant value);
            void Commit();
        }

        // IShellLinkW vtable order. The WScript shortcut writer can convert
        // both the link path and its arguments through the ANSI code page.
        [ComImport, Guid("000214F9-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IShellLinkW
        {
            void GetPath(IntPtr path, int size, IntPtr findData, uint flags);
            void GetIDList(out IntPtr list);
            void SetIDList(IntPtr list);
            void GetDescription(IntPtr text, int size);
            void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string text);
            void GetWorkingDirectory(IntPtr path, int size);
            void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string path);
            void GetArguments(IntPtr text, int size);
            void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string text);
            void GetHotkey(out ushort hotkey);
            void SetHotkey(ushort hotkey);
            void GetShowCmd(out int command);
            void SetShowCmd(int command);
            void GetIconLocation(IntPtr path, int size, out int index);
            void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string path, int index);
            void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string path, uint reserved);
            void Resolve(IntPtr window, uint flags);
            void SetPath([MarshalAs(UnmanagedType.LPWStr)] string path);
        }

        static object NewLink() => Activator.CreateInstance(Type.GetTypeFromCLSID(
            new Guid("00021401-0000-0000-C000-000000000046"), true)!)!;

        public static void Create(string temporaryLink, string target, string workingDirectory,
                                  string arguments, string icon, string description = "")
        {
            var link = (IShellLinkW)NewLink();
            try
            {
                link.SetPath(target);
                link.SetWorkingDirectory(workingDirectory);
                link.SetArguments(arguments);
                if (description.Length != 0) link.SetDescription(description);
                if (icon.Length != 0) link.SetIconLocation(icon, 0);
                ((IPersistFile)link).Save(temporaryLink, true);
            }
            finally { Marshal.ReleaseComObject(link); }
        }

        public static string IconPath(string data)
        {
            var icon = new FileInfo(Path.Combine(Path.GetDirectoryName(data)!, "shell.ico"));
            return icon.Exists && !icon.Attributes.HasFlag(FileAttributes.ReparsePoint) &&
                   icon.Length > 0 && icon.Length <= 1048576 ? icon.FullName : string.Empty;
        }

        public static void Stamp(string temporaryLink, string data)
        {
            string id = AppId(data);
            if (id.Length == 0) return;
            // Open the unpublished shell link itself, never the target executable.
            object link = NewLink();
            var value = new PropVariant { Type = 31, Text = Marshal.StringToCoTaskMemUni(id) };
            try
            {
                var file = (IPersistFile)link;
                file.Load(temporaryLink, 2);
                var key = new PropertyKey { Format = new Guid("9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3"), Id = 5 };
                ((IPropertyStore)link).SetValue(ref key, ref value);
                file.Save(temporaryLink, true);
            }
            finally
            {
                Marshal.FreeCoTaskMem(value.Text);
                Marshal.ReleaseComObject(link);
            }
        }
    }
}
