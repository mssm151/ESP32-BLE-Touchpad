// Sample the system cursor and log large jumps.
// Usage: cursor-log.exe <log path> <seconds>
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;

static class CursorLog
{
    [StructLayout(LayoutKind.Sequential)]
    struct POINT { public int X, Y; }

    [DllImport("user32.dll")] static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] static extern int GetSystemMetrics(int index);

    static void Main(string[] args)
    {
        string path = args.Length > 0 ? args[0] : "cursor.log";
        int seconds = args.Length > 1 ? int.Parse(args[1]) : 120;
        var log = new StreamWriter(path, false);
        log.WriteLine("screen " + GetSystemMetrics(0) + "x" + GetSystemMetrics(1));
        DateTime end = DateTime.Now.AddSeconds(seconds);
        int lastX = int.MinValue, lastY = 0;
        while (DateTime.Now < end)
        {
            POINT p;
            if (GetCursorPos(out p) && Math.Abs(p.X - lastX) > 20)
            {
                log.WriteLine(DateTime.Now.ToString("HH:mm:ss.fff") + " " + p.X + "," + p.Y);
                log.Flush();
                lastX = p.X;
                lastY = p.Y;
            }
            Thread.Sleep(8);
        }
        log.Close();
    }
}
