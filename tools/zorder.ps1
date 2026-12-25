$ErrorActionPreference = "Stop"

$code = @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class ZOrderInspector {
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool SetProcessDpiAwarenessContext(IntPtr dpiContext);

    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern int GetWindowLong(IntPtr hWnd, int nIndex);

    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowText(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

    [DllImport("dwmapi.dll")]
    public static extern int DwmGetWindowAttribute(IntPtr hwnd, int dwAttribute, out int pvAttribute, int cbAttribute);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left, Top, Right, Bottom; }

    public static List<string> Inspect() {
        SetProcessDpiAwarenessContext(new IntPtr(-4));
        var results = new List<string>();
        int z = 0;
        EnumWindows((h, l) => {
            z++;
            if (!IsWindowVisible(h)) return true;
            int ex = GetWindowLong(h, -20);
            bool topmost = (ex & 0x8) != 0;
            var clsSb = new StringBuilder(256);
            GetClassName(h, clsSb, 256);
            string cls = clsSb.ToString();

            if (!topmost && cls != "YLandNotch" && cls != "MyFinderApp") return true;

            int cloaked = 0;
            DwmGetWindowAttribute(h, 14, out cloaked, sizeof(int));

            RECT r;
            GetWindowRect(h, out r);
            var titleSb = new StringBuilder(256);
            GetWindowText(h, titleSb, 256);
            uint pid;
            GetWindowThreadProcessId(h, out pid);

            results.Add(string.Format("z={0,3} pid={1,6} top={2,-5} cloak={3} ex=0x{4:X8} rect=[{5},{6},{7},{8}] ({9}x{10}) cls={11} title={12}",
                z, pid, topmost, cloaked, ex, r.Left, r.Top, r.Right, r.Bottom, r.Right - r.Left, r.Bottom - r.Top, cls, titleSb.ToString()));
            return true;
        }, IntPtr.Zero);
        return results;
    }
}
"@

Add-Type -TypeDefinition $code
[ZOrderInspector]::Inspect() | ForEach-Object { Write-Output $_ }
