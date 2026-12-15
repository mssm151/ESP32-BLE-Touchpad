using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;

namespace Fa401 {
    public sealed class Contact {
        public int Id, X, Y;
        public bool Down, Confident;
    }

    public sealed class TouchFrame {
        public uint Milliseconds;
        public int ScanTime;
        public bool Pressed, FromBluetooth, DebugMirror, Secondary;
        public readonly List<Contact> Contacts = new List<Contact>();
        public string Line;

        public static bool TryParse(string line, out TouchFrame frame) {
            frame = null;
            uint time;
            string hex;
            if (line.StartsWith("frame ", StringComparison.Ordinal)) {
                int end = line.IndexOf(' ', 6);
                if (end < 0 || !uint.TryParse(line.Substring(6,end-6), out time)) return false;
                hex = line.Substring(end+1).Trim();
            } else {
                int mark = line.IndexOf(" frame: ", StringComparison.Ordinal);
                DateTimeOffset stamp;
                if (mark < 0 || !DateTimeOffset.TryParse(line.Substring(0, mark), CultureInfo.InvariantCulture,
                    DateTimeStyles.None, out stamp)) return false;
                time = unchecked((uint)stamp.ToUnixTimeMilliseconds());
                hex = line.Substring(mark+8).Replace(" ", "").Trim();
            }
            if (hex.Length != 104) return false;
            byte[] raw = new byte[52];
            for (int i=0; i<52; ++i)
                if (!byte.TryParse(hex.Substring(2*i,2), NumberStyles.AllowHexSpecifier,
                                   CultureInfo.InvariantCulture, out raw[i])) return false;
            if (raw[0]!=52 || raw[1]!=0 || raw[2]!=4 || raw[30]>5) return false;
            TouchFrame result = new TouchFrame { Milliseconds=time, Pressed=(raw[31]&1)!=0,
                ScanTime=raw[28]+256*raw[29], Line="frame "+time+" "+hex };
            int ids=0;
            for (int i=0; i<raw[30]; ++i) {
                int n=3+5*i, flags=raw[n];
                Contact c = new Contact { Id=flags>>4, X=raw[n+1]+256*raw[n+2], Y=raw[n+3]+256*raw[n+4],
                                          Down=(flags&2)!=0, Confident=(flags&1)!=0 };
                if ((ids & (1<<c.Id))!=0 || c.X>4010 || c.Y>2443) return false;
                ids |= 1<<c.Id;
                result.Contacts.Add(c);
            }
            frame=result;
            return true;
        }
    }

    public static class TraceReader {
        public static IEnumerable<TouchFrame> Read(string path) {
            TouchFrame pending=null;
            int remaining=0;
            foreach (string line in File.ReadLines(path)) {
                TouchFrame frame;
                if (TouchFrame.TryParse(line,out frame)) { pending=null; yield return frame; continue; }
                string[] fields=line.Split(',');
                double ms;
                if (fields.Length!=5 || fields[4].Length!=40 ||
                    !double.TryParse(fields[0],NumberStyles.Float,CultureInfo.InvariantCulture,out ms) ||
                    !(ms>=0 && ms<=uint.MaxValue)) continue;
                byte[] packet=new byte[20];
                bool valid=true;
                for (int i=0;i<20;++i)
                    valid &= byte.TryParse(fields[4].Substring(i*2,2),NumberStyles.AllowHexSpecifier,CultureInfo.InvariantCulture,out packet[i]);
                if (!valid || (packet[0]!=4 && packet[0]!=10) || packet[18]>5) { pending=null; continue; }
                int scan=packet[16]+256*packet[17];
                int count=packet[18];
                if (count!=0 || pending==null || pending.ScanTime!=scan) {
                    pending=new TouchFrame { Milliseconds=(uint)ms, ScanTime=scan, FromBluetooth=true, DebugMirror=packet[0]==7,
                        Pressed=(packet[19]&1)!=0, Secondary=(packet[19]&2)!=0 };
                    remaining=count;
                }
                int used=Math.Min(remaining,3);
                for (int i=0;i<used;++i) {
                    int n=1+5*i;
                    var c=new Contact { Id=packet[n]>>4, Down=(packet[n]&2)!=0, Confident=(packet[n]&1)!=0,
                                        X=packet[n+1]+256*packet[n+2],Y=packet[n+3]+256*packet[n+4] };
                    if (c.X>4010 || c.Y>2443 || pending.Contacts.Exists(p=>p.Id==c.Id)) { valid=false; break; }
                    pending.Contacts.Add(c);
                }
                remaining-=used;
                if (!valid) { pending=null; continue; }
                if (remaining==0) { yield return pending; pending=null; }
            }
        }
    }
}
