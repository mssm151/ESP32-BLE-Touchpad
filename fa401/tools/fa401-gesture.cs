// FA401 hold-and-tap right click.
//
// Windows Precision Touchpad has no native "rest one finger, tap another"
// gesture. Reading the touchpad's raw HID reports and injecting the click with
// SendInput is the same approach Sunshine uses for mouse buttons, and unlike a
// synthetic HID button it never moves the pointer.
//
// The right button goes down 2 ms after the second finger lands and comes up
// when that finger lifts, so the menu appears with the tap instead of waiting
// for the anchor finger to be released.
//
// Usage: fa401-gesture.exe [log path]
using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

static class Fa401Gesture
{
    const int WM_INPUT = 0x00FF;
    const uint RID_INPUT = 0x10000003;
    const uint RIDEV_INPUTSINK = 0x00000100;
    const uint RIM_TYPEHID = 2;

    const int HOLD_MS = 180;        // anchor must rest this long before the tap
    const int TAP_MS = 600;         // the whole tap must finish within this
    const int NEAR = 110;           // anchor drift tolerance, ~3.7 mm
    const int CANCEL_MOVE = 30;     // tap finger movement that cancels the tap
    const int CONFIRM_MS = 2;       // delay from second finger landing to right-down
    const int COOLDOWN_MS = 300;

    [StructLayout(LayoutKind.Sequential)]
    struct RAWINPUTDEVICE
    {
        public ushort usUsagePage;
        public ushort usUsage;
        public uint dwFlags;
        public IntPtr hwndTarget;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct RAWINPUTHEADER
    {
        public uint dwType;
        public uint dwSize;
        public IntPtr hDevice;
        public IntPtr wParam;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct MOUSEINPUT
    {
        public int dx;
        public int dy;
        public uint mouseData;
        public uint dwFlags;
        public uint time;
        public IntPtr dwExtraInfo;
    }

    [StructLayout(LayoutKind.Explicit)]
    struct INPUT
    {
        [FieldOffset(0)] public uint type;
        [FieldOffset(8)] public MOUSEINPUT mi;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct POINT { public int X, Y; }

    [DllImport("user32.dll", SetLastError = true)]
    static extern bool RegisterRawInputDevices(RAWINPUTDEVICE[] devices, uint count, uint size);

    [DllImport("user32.dll")]
    static extern uint GetRawInputData(IntPtr hRawInput, uint command, IntPtr data, ref uint size, uint headerSize);

    [DllImport("user32.dll")]
    static extern uint SendInput(uint count, INPUT[] inputs, int size);

    [DllImport("user32.dll")]
    static extern bool GetCursorPos(out POINT p);

    [DllImport("user32.dll")]
    static extern IntPtr WindowFromPoint(POINT p);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern int GetClassName(IntPtr hWnd, System.Text.StringBuilder sb, int max);

    static StreamWriter log;

    static bool anchorValid;
    static int anchorId = -1;
    static int anchorX, anchorY;
    static DateTime anchorSince;
    static bool pending;            // a second contact has landed
    static int secondX, secondY;
    static readonly Stopwatch clock = Stopwatch.StartNew();
    static double secondSinceMs;    // clock time when the second contact landed
    static bool rightHeld;
    static DateTime rightHeldAt;
    static DateTime lastClick = DateTime.MinValue;

    class Sink : Form
    {
        protected override void WndProc(ref Message m)
        {
            if (m.Msg == WM_INPUT)
            {
                uint size = 0;
                GetRawInputData(m.LParam, RID_INPUT, IntPtr.Zero, ref size, (uint)Marshal.SizeOf<RAWINPUTHEADER>());
                if (size > 0)
                {
                    IntPtr buffer = Marshal.AllocHGlobal((int)size);
                    try
                    {
                        if (GetRawInputData(m.LParam, RID_INPUT, buffer, ref size, (uint)Marshal.SizeOf<RAWINPUTHEADER>()) == size)
                        {
                            var header = Marshal.PtrToStructure<RAWINPUTHEADER>(buffer);
                            if (header.dwType == RIM_TYPEHID)
                            {
                                int offset = Marshal.SizeOf<RAWINPUTHEADER>();
                                uint hidSize = (uint)Marshal.ReadInt32(buffer, offset);
                                uint count = (uint)Marshal.ReadInt32(buffer, offset + 4);
                                offset += 8;
                                for (uint n = 0; n < count; ++n)
                                {
                                    int at = offset + (int)(n * hidSize);
                                    if (at + (int)hidSize <= size) HandleReport(buffer, at, (int)hidSize);
                                }
                            }
                        }
                    }
                    finally { Marshal.FreeHGlobal(buffer); }
                }
            }
            base.WndProc(ref m);
        }
    }

    static void HandleReport(IntPtr buffer, int at, int len)
    {
        if (len < 50 || Marshal.ReadByte(buffer, at) != 5) return;
        int contactCount = Marshal.ReadByte(buffer, at + 48);
        if (contactCount > 5) return;

        int active = 0;
        int id0 = -1, x0 = 0, y0 = 0, id1 = -1, x1 = 0, y1 = 0;
        for (int i = 0; i < contactCount; ++i)
        {
            int p = at + 1 + i * 9;
            int flags = Marshal.ReadByte(buffer, p);
            if ((flags & 2) == 0) continue;
            int id = Marshal.ReadByte(buffer, p + 1)
                   | (Marshal.ReadByte(buffer, p + 2) << 8)
                   | (Marshal.ReadByte(buffer, p + 3) << 16)
                   | (Marshal.ReadByte(buffer, p + 4) << 24);
            int x = Marshal.ReadByte(buffer, p + 5) | (Marshal.ReadByte(buffer, p + 6) << 8);
            int y = Marshal.ReadByte(buffer, p + 7) | (Marshal.ReadByte(buffer, p + 8) << 8);
            if (active == 0) { id0 = id; x0 = x; y0 = y; }
            else if (active == 1) { id1 = id; x1 = x; y1 = y; }
            ++active;
        }

        DateTime now = DateTime.UtcNow;

        // Never leave a synthesized right button held down.
        if (rightHeld && (now - rightHeldAt).TotalMilliseconds > TAP_MS + 300)
        {
            RightUp("timeout");
        }

        if (active == 0)
        {
            if (rightHeld) RightUp("all lifted");
            anchorValid = pending = false;
            return;
        }
        if (active > 2)
        {
            if (rightHeld) RightUp("third finger");
            anchorValid = pending = false;
            return;
        }

        if (active == 1)
        {
            if (pending)
            {
                bool isAnchor = id0 == anchorId;
                int adx = x0 - anchorX, ady = y0 - anchorY;
                bool nearAnchor = adx * adx + ady * ady <= NEAR * NEAR;
                bool tap = clock.Elapsed.TotalMilliseconds - secondSinceMs <= TAP_MS;
                bool valid = isAnchor && nearAnchor && tap;
                pending = false;
                if (rightHeld) RightUp(valid ? "tap released" : "cancelled");
                if (!valid) anchorValid = false;
            }

            int dx = x0 - anchorX, dy = y0 - anchorY;
            if (!anchorValid || id0 != anchorId || dx * dx + dy * dy > NEAR * NEAR)
            {
                anchorValid = true;
                anchorId = id0;
                anchorX = x0; anchorY = y0;
                anchorSince = now;
            }
            return;
        }

        // Two active contacts: the anchor must already have rested, and the
        // other finger is the tap candidate.
        if (!anchorValid || (now - anchorSince).TotalMilliseconds < HOLD_MS)
        {
            if (rightHeld) RightUp("anchor moved");
            anchorValid = false;
            pending = false;
            return;
        }

        int bx, by;
        if (id0 == anchorId) { bx = x1; by = y1; }
        else if (id1 == anchorId) { bx = x0; by = y0; }
        else
        {
            // Contact IDs changed under us; fall back to position.
            int da = (x0 - anchorX) * (x0 - anchorX) + (y0 - anchorY) * (y0 - anchorY);
            int db = (x1 - anchorX) * (x1 - anchorX) + (y1 - anchorY) * (y1 - anchorY);
            if (da <= db) { bx = x1; by = y1; }
            else { bx = x0; by = y0; }
        }

        if (!pending)
        {
            pending = true;
            secondX = bx; secondY = by;
            secondSinceMs = clock.Elapsed.TotalMilliseconds;
            return;
        }

        double elapsed = clock.Elapsed.TotalMilliseconds - secondSinceMs;
        int mx = bx - secondX, my = by - secondY;
        if (mx * mx + my * my > CANCEL_MOVE * CANCEL_MOVE || elapsed > TAP_MS)
        {
            if (rightHeld) RightUp("cancelled");
            pending = false;
            anchorValid = false;
            return;
        }

        if (!rightHeld && elapsed >= CONFIRM_MS
            && (now - lastClick).TotalMilliseconds > COOLDOWN_MS)
        {
            RightDown();
        }
    }

    static void LogPoint(string what)
    {
        POINT p;
        GetCursorPos(out p);
        var cls = new System.Text.StringBuilder(64);
        IntPtr h = WindowFromPoint(p);
        GetClassName(h, cls, cls.Capacity);
        log.WriteLine(DateTime.Now.ToString("HH:mm:ss.fff") + " " + what + " at " + p.X + "," + p.Y + " [" + cls + "]");
        log.Flush();
    }

    static INPUT Mouse(uint flags, int dx = 0, int dy = 0)
    {
        var input = new INPUT[1];
        input[0].type = 0; // INPUT_MOUSE
        input[0].mi.dx = dx;
        input[0].mi.dy = dy;
        input[0].mi.dwFlags = flags;
        return input[0];
    }

    static void RightDown()
    {
        rightHeld = true;
        rightHeldAt = DateTime.UtcNow;
        int size = Marshal.SizeOf<INPUT>();
        // A zero-distance move makes the shell refresh its hover target, which
        // some taskbar builds need before they treat the click as a real one.
        SendInput(1, new[] { Mouse(0x0001) }, size); // MOUSEEVENTF_MOVE
        SendInput(1, new[] { Mouse(0x0008) }, size); // MOUSEEVENTF_RIGHTDOWN
        LogPoint("right down");
    }

    static void RightUp(string why)
    {
        rightHeld = false;
        lastClick = DateTime.UtcNow;
        int size = Marshal.SizeOf<INPUT>();
        SendInput(1, new[] { Mouse(0x0010) }, size); // MOUSEEVENTF_RIGHTUP
        LogPoint("right up (" + why + ")");
    }

    [STAThread]
    static void Main(string[] args)
    {
        string path = args.Length > 0 ? args[0] : "fa401-gesture.log";
        log = new StreamWriter(path, true);
        var sink = new Sink();
        var devices = new[]
        {
            new RAWINPUTDEVICE { usUsagePage = 0x0D, usUsage = 0x05, dwFlags = RIDEV_INPUTSINK, hwndTarget = sink.Handle },
        };
        if (!RegisterRawInputDevices(devices, 1, (uint)Marshal.SizeOf<RAWINPUTDEVICE>()))
        {
            log.WriteLine("RegisterRawInputDevices failed: " + Marshal.GetLastWin32Error());
            log.Flush();
            return;
        }
        log.WriteLine("started " + DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss"));
        log.Flush();
        Application.Run();
    }
}
