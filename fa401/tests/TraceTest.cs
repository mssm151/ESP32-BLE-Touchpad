using System;
using System.IO;
using System.Linq;
using Fa401;
class TraceTest {
    static int Main(string[] args) {
        int count=0;
        foreach (var line in File.ReadLines(args[0])) {
            TouchFrame frame, copy;
            if (!TouchFrame.TryParse(line,out frame) || !TouchFrame.TryParse(frame.Line,out copy) ||
                frame.Milliseconds!=copy.Milliseconds || frame.Line!=copy.Line) return 1;
            ++count;
        }
        TouchFrame ignored;
        if (count!=23 || TouchFrame.TryParse("frame 0 1234",out ignored)) return 1;
        string temp=Path.GetTempFileName();
        try {
            File.WriteAllLines(temp,new[]{
                "120.5,40,5,2,0403000100021300010002230001000228000502",
                "120.8,40,0,2,0433000100024300010002000000000028000002"
            });
            var joined=TraceReader.Read(temp).Single();
            if (joined.Contacts.Count!=5 || joined.Contacts[4].Id!=4 || !joined.Secondary || !joined.FromBluetooth) return 1;
        } finally { File.Delete(temp); }
        Console.WriteLine("23 hardware frames parsed; recording/replay round trip passed.");
        return 0;
    }
}
