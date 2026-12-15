// Log raw HID reports for the FA401 touchpad (0x0D/0x05) and mouse (0x01/0x02).
// Usage: raw-hid-log.exe <log path> <seconds>
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows.Forms;

static class RawHidLog
{
    const int WM_INPUT = 0x00FF;
    const uint RID_INPUT = 0x10000003;
    const uint RIDEV_INPUTSINK = 0x00000100;
    const uint RIM_TYPEHID = 2;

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

    [DllImport("user32.dll", SetLastError = true)]
    static extern bool RegisterRawInputDevices(RAWINPUTDEVICE[] devices, uint count, uint size);

    [DllImport("user32.dll")]
    static extern uint GetRawInputData(IntPtr hRawInput, uint command, IntPtr data, ref uint size, uint headerSize);

    static StreamWriter log;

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
                                var text = new System.Text.StringBuilder();
                                int shown = Math.Min((int)hidSize, 64);
                                for (int i = 0; i < shown && offset + i < size; ++i)
                                    text.Append(Marshal.ReadByte(buffer, offset + i).ToString("X2")).Append(' ');
                                log.WriteLine(DateTime.Now.ToString("HH:mm:ss.fff") + " n=" + count + " len=" + hidSize + " " + text);
                                log.Flush();
                            }
                        }
                    }
                    finally { Marshal.FreeHGlobal(buffer); }
                }
            }
            base.WndProc(ref m);
        }
    }

    [STAThread]
    static void Main(string[] args)
    {
        string path = args.Length > 0 ? args[0] : "raw.log";
        int seconds = args.Length > 1 ? int.Parse(args[1]) : 120;
        log = new StreamWriter(path, false);
        var sink = new Sink();
        var devices = new[]
        {
            new RAWINPUTDEVICE { usUsagePage = 0x0D, usUsage = 0x05, dwFlags = RIDEV_INPUTSINK, hwndTarget = sink.Handle },
            new RAWINPUTDEVICE { usUsagePage = 0x0D, usUsage = 0x0E, dwFlags = RIDEV_INPUTSINK, hwndTarget = sink.Handle },
            new RAWINPUTDEVICE { usUsagePage = 0x01, usUsage = 0x02, dwFlags = RIDEV_INPUTSINK, hwndTarget = sink.Handle },
        };
        Console.WriteLine(RegisterRawInputDevices(devices, (uint)devices.Length, (uint)Marshal.SizeOf<RAWINPUTDEVICE>()) ? "registered" : "register failed");
        new System.Threading.Timer(_ => Application.Exit(), null, seconds * 1000, System.Threading.Timeout.Infinite);
        Application.Run();
        log.Close();
    }
}
