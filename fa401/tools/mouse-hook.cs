// Log global mouse button transitions (low-level hook) for a fixed duration.
// Usage: mouse-hook.exe <log path> <seconds>
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

static class MouseHook
{
    const int WH_MOUSE_LL = 14;
    const int WM_LBUTTONDOWN = 0x0201, WM_LBUTTONUP = 0x0202;
    const int WM_RBUTTONDOWN = 0x0204, WM_RBUTTONUP = 0x0205;

    delegate IntPtr HookProc(int nCode, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern IntPtr SetWindowsHookEx(int idHook, HookProc lpfn, IntPtr hMod, uint dwThreadId);
    [DllImport("user32.dll")] static extern IntPtr CallNextHookEx(IntPtr hhk, int nCode, IntPtr wParam, IntPtr lParam);
    [DllImport("kernel32.dll")] static extern IntPtr GetModuleHandle(string name);

    static StreamWriter log;
    static HookProc proc = Hook;

    static IntPtr Hook(int nCode, IntPtr wParam, IntPtr lParam)
    {
        if (nCode >= 0)
        {
            int m = wParam.ToInt32();
            if (m == WM_LBUTTONDOWN || m == WM_LBUTTONUP || m == WM_RBUTTONDOWN || m == WM_RBUTTONUP)
            {
                log.WriteLine(DateTime.Now.ToString("HH:mm:ss.fff") + " " + m.ToString("X4"));
                log.Flush();
            }
        }
        return CallNextHookEx(IntPtr.Zero, nCode, wParam, lParam);
    }

    [STAThread]
    static void Main(string[] args)
    {
        string path = args.Length > 0 ? args[0] : "mouse.log";
        int seconds = args.Length > 1 ? int.Parse(args[1]) : 120;
        log = new StreamWriter(path, false);
        IntPtr hook = SetWindowsHookEx(WH_MOUSE_LL, proc, GetModuleHandle(null), 0);
        Console.WriteLine(hook == IntPtr.Zero ? "hook failed" : "hook ok");
        new System.Threading.Timer(_ => Application.Exit(), null, seconds * 1000, Timeout.Infinite);
        Application.Run();
        log.Close();
    }
}
