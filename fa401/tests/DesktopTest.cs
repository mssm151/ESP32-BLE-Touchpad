using System;
using System.Drawing;
using System.Linq;
using System.Windows.Forms;
using Fa401;
class DesktopTest {
    [STAThread] static int Main(string[] args) {
        Application.EnableVisualStyles();
        using (var window=new MonitorWindow(false)) {
            window.StartPosition=FormStartPosition.Manual;
            window.Location=new Point(-10000,-10000);
            window.ShowInTaskbar=false;
            window.Show();
            window.PlayFile(args[0]);
            var panel=window.Controls.OfType<TableLayoutPanel>().Single();
            var surface=panel.Controls.OfType<Surface>().Single();
            var gainRow=panel.Controls.OfType<FlowLayoutPanel>().Single(row=>row.Controls.OfType<TrackBar>().Any());
            var slider=gainRow.Controls.OfType<TrackBar>().Single();
            if (slider.Value!=20 || slider.Minimum!=5 || slider.Maximum!=50) return 1;
            slider.Value=30;
            if (!gainRow.Controls.OfType<Label>().Any(label=>label.Text=="150%")) return 1;
            var timeout=DateTime.UtcNow.AddSeconds(3);
            while (surface.Frame==null && DateTime.UtcNow<timeout) {
                Application.DoEvents();
                System.Threading.Thread.Sleep(10);
            }
            if (surface.Frame==null || surface.Frame.Contacts.Count==0) return 1;
            using (var bitmap=new Bitmap(window.ClientSize.Width,window.ClientSize.Height)) {
                window.DrawToBitmap(bitmap,new Rectangle(Point.Empty,bitmap.Size));
            }
            window.Close();
            Console.WriteLine("Windows Forms replay opened, rendered a physical contact and closed.");
            return 0;
        }
    }
}
