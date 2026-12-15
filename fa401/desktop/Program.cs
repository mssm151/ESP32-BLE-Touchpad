using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Ports;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Fa401 {
    sealed class Surface : Control {
        public TouchFrame Frame;
        static readonly Color[] Palette = { Color.Teal, Color.RoyalBlue, Color.DarkOrange, Color.MediumVioletRed, Color.DarkOliveGreen };
        public Surface() { DoubleBuffered=true; BackColor=Color.White; Dock=DockStyle.Fill; }
        protected override void OnPaint(PaintEventArgs e) {
            base.OnPaint(e);
            var g=e.Graphics;
            g.SmoothingMode=System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
            float width=Math.Min(ClientSize.Width-34,(ClientSize.Height-28)*127f/78f);
            if (width < 40) return;
            float height=width*78/127, left=(Width-width)/2, top=(Height-height)/2;
            using (var bg=new SolidBrush(Color.FromArgb(239,246,246))) g.FillRectangle(bg,left,top,width,height);
            g.DrawRectangle(Frame!=null && Frame.Pressed ? Pens.Teal : Pens.LightSlateGray,left,top,width,height);
            if (Frame==null) return;
            foreach (var c in Frame.Contacts) {
                float x=left+c.X*width/4010, y=top+c.Y*height/2443;
                Color color=c.Confident ? Palette[c.Id%Palette.Length] : Color.Gray;
                using (var pen=new Pen(color,2)) g.DrawEllipse(pen,x-8,y-8,16,16);
                if (c.Down) using (var fill=new SolidBrush(color)) g.FillEllipse(fill,x-5,y-5,10,10);
                g.DrawString(c.Id.ToString(),Font,Brushes.Black,x+9,y-11);
            }
        }
    }

    sealed class MonitorWindow : Form {
        readonly ComboBox ports=new ComboBox { Width=95, DropDownStyle=ComboBoxStyle.DropDownList };
        readonly Button connect=new Button(), trace=new Button(), record=new Button(), replay=new Button(), stopReplay=new Button();
        readonly Label status=new Label(), stats=new Label();
        readonly TextBox log=new TextBox { Multiline=true, ReadOnly=true, ScrollBars=ScrollBars.Vertical, Dock=DockStyle.Fill };
        readonly TextBox address=new TextBox { Width=126, Text="", AccessibleName="FA401 蓝牙地址" };
        readonly Button capture=new Button();
        readonly TrackBar sensitivity=new TrackBar { Minimum=5, Maximum=50, Value=20, TickFrequency=5,
            LargeChange=5, SmallChange=1, Width=215, Height=32, AutoSize=false, AccessibleName="指针灵敏度" };
        readonly Label gainLabel=new Label { Text="100%", Width=48, TextAlign=ContentAlignment.MiddleLeft };
        readonly FlowLayoutPanel gainBar=new FlowLayoutPanel { Dock=DockStyle.Fill, AutoSize=true };
        bool changingGain;
        TaskCompletionSource<int> serialGain;
        Process recorder;
        string captureFile;
        readonly Surface surface=new Surface();
        readonly Timer timer=new Timer { Interval=16 };
        readonly Stopwatch playClock=new Stopwatch();
        List<TouchFrame> playback;
        int index, observed;
        uint playBase;
        SerialPort port;
        string pending="";
        bool supportsFrames, tracing, waitingTrace;
        DateTime traceDeadline, probeAt;
        int probes;
        bool identified;
        StreamWriter writer;

        public MonitorWindow(bool readDeviceOnOpen=true) {
            Text="FA401 触控板开发工具";
            Font=new Font("Microsoft YaHei UI",9);
            AutoScaleMode=AutoScaleMode.Dpi;
            ClientSize=new Size(900,615);
            MinimumSize=new Size(780,515);
            StartPosition=FormStartPosition.CenterScreen;
            var grid=new TableLayoutPanel { Dock=DockStyle.Fill, RowCount=6, ColumnCount=1, Padding=new Padding(10) };
            grid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent,100));
            foreach (int h in new[]{0,0,0,-1,0,108})
                grid.RowStyles.Add(h==-1 ? new RowStyle(SizeType.Percent,100) :
                                   h==0 ? new RowStyle(SizeType.AutoSize) : new RowStyle(SizeType.Absolute,h));
            Controls.Add(grid);
            var bar=new FlowLayoutPanel { Dock=DockStyle.Fill, AutoSize=true, WrapContents=true };
            bar.Controls.Add(ports);
            Add(bar,new Button(),"刷新串口",RefreshPorts);
            Add(bar,connect,"连接",ToggleConnection);
            Add(bar,trace,"显示实时触点",ToggleTrace);
            Add(bar,record,"录制",ToggleRecord);
            Add(bar,replay,"打开回放",OpenTrace);
            Add(bar,stopReplay,"停止回放",StopPlayback);
            Add(bar,new Button(),"Windows 触摸板设置",()=>Process.Start(new ProcessStartInfo("ms-settings:devices-touchpad") { UseShellExecute=true }));
            bar.Controls.Add(new Label { AutoSize=true, Text="蓝牙地址", Padding=new Padding(0,6,0,0) });
            bar.Controls.Add(address);
            Add(bar,capture,"录制蓝牙 30 秒",CaptureBluetooth);
            grid.Controls.Add(bar,0,0);
            gainBar.Controls.Add(new Label { Text="单指灵敏度", AutoSize=true, Padding=new Padding(0,6,0,0) });
            gainBar.Controls.Add(sensitivity);
            gainBar.Controls.Add(gainLabel);
            sensitivity.ValueChanged+=(s,e)=>gainLabel.Text=(sensitivity.Value*5)+"%";
            Add(gainBar,new Button(),"应用到触控板",()=>ChangeGain(sensitivity.Value*5));
            Add(gainBar,new Button(),"读取设备",()=>ChangeGain(null));
            Add(gainBar,new Button(),"恢复 100%",()=>ChangeGain(100));
            grid.Controls.Add(gainBar,0,1);
            status.AutoSize=stats.AutoSize=true;
            status.Margin=stats.Margin=new Padding(4,5,4,5);
            grid.Controls.Add(status,0,2);
            grid.Controls.Add(surface,0,3);
            grid.Controls.Add(stats,0,4);
            grid.Controls.Add(log,0,5);
            timer.Tick+=(s,e)=>Tick();
            FormClosing+=(s,e)=>{ Disconnect(); if (recorder!=null) recorder.Dispose(); };
            RefreshPorts();
            State("选择 SuperMini 串口，或打开触点记录回放。");
            if (readDeviceOnOpen) Shown+=(s,e)=>{ if (playback==null) ChangeGain(null); };
            timer.Start();
        }
        void Add(FlowLayoutPanel p, Button b, string text, Action action) {
            b.Text=text; b.AutoSize=true;
            b.Click+=(s,e)=>{ try { action(); } catch (Exception ex) { Log(ex.Message); State(ex.Message); } };
            p.Controls.Add(b);
        }
        void State(string text) {
            status.Text=text;
            connect.Text=port==null ? "连接" : "断开";
            connect.Enabled=recorder==null && playback==null && (port!=null || ports.SelectedItem!=null);
            ports.Enabled=port==null;
            trace.Enabled=port!=null && supportsFrames && !waitingTrace;
            trace.Text=tracing ? "停止实时触点" : "显示实时触点";
            record.Enabled=tracing && !waitingTrace;
            record.Text=writer==null ? "录制" : "结束录制";
            replay.Enabled=port==null && recorder==null;
            stopReplay.Enabled=playback!=null;
            address.Enabled=capture.Enabled=!changingGain && port==null && playback==null && recorder==null;
        }
        async void ChangeGain(int? requested) {
            if (changingGain) return;
            string mac=address.Text.Replace(":","").Replace("-","").Trim();
            if (port==null && (mac.Length!=12 || !mac.All(Uri.IsHexDigit))) { State("请输入 FA401 的 12 位蓝牙地址。"); return; }
            var tool=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"ptp-mode.exe");
            changingGain=true;
            gainBar.Enabled=false;
            State(requested.HasValue?"正在保存指针灵敏度…":"正在读取触控板灵敏度…");
            string outcome="";
            try {
                int value;
                if (port!=null) {
                    if (!supportsFrames) throw new IOException("请先等待 SuperMini 开发固件的串口握手。");
                    serialGain=new TaskCompletionSource<int>();
                    Task<int> response=serialGain.Task;
                    port.Write("~"+(requested.HasValue?requested.Value.ToString():"")+"\n");
                    if (await Task.WhenAny(response,Task.Delay(2500))!=response)
                        throw new IOException("串口没有返回灵敏度，请核对固件版本。");
                    value=await response;
                    if (requested.HasValue && requested.Value!=value) throw new IOException("设备回读值与请求不一致。");
                } else {
                    value=await Task.Run(()=>ReadOrSetGain(tool,mac,requested));
                }
                if (IsDisposed) return;
                sensitivity.Value=value/5;
                outcome=requested.HasValue ? "已保存到触控板，单指灵敏度 "+value+"%。" : "设备当前单指灵敏度 "+value+"%。";
            } catch (Exception ex) { outcome=ex.Message; }
            finally {
                serialGain=null; changingGain=false;
                if (!IsDisposed) { gainBar.Enabled=true; State(outcome); }
            }
        }
        internal static int ReadOrSetGain(string tool,string mac,int? requested) {
            if (!File.Exists(tool)) throw new IOException("请把开发包里的 ptp-mode.exe 放在本程序旁边。");
            string arguments=mac+" gain"+(requested.HasValue?" "+requested.Value:"");
            using (var helper=Process.Start(new ProcessStartInfo(tool,arguments) {
                UseShellExecute=false, CreateNoWindow=true, RedirectStandardOutput=true
            })) {
                if (!helper.WaitForExit(6500)) {
                    helper.Kill();
                    throw new IOException("触控板没有及时应答，请确认蓝牙已连接，再点读取设备。");
                }
                string result=helper.StandardOutput.ReadToEnd().Trim();
                int value;
                if (helper.ExitCode!=0 || !result.StartsWith("gain=") || !int.TryParse(result.Substring(5),out value) ||
                    value<25 || value>250 || value%5!=0 || (requested.HasValue && requested.Value!=value))
                    throw new IOException("未读到灵敏度，请确认 FA401 蓝牙已连接，且已刷入支持调速的固件。");
                return value;
            }
        }
        void RefreshPorts() {
            if (port!=null) return;
            string previous=ports.Text;
            ports.Items.Clear();
            ports.Items.AddRange(SerialPort.GetPortNames().OrderBy(s=>s).ToArray());
            if (ports.Items.Contains(previous)) ports.SelectedItem=previous;
            else if (ports.Items.Count>0) ports.SelectedIndex=0;
            State(ports.Items.Count==0 ? "未发现串口，可离线回放。" : "请选择 SuperMini 的串口。");
        }
        void Log(string text) {
            if (log.TextLength>16000) log.Clear();
            log.AppendText(text+Environment.NewLine);
        }
        void ToggleConnection() {
            if (port!=null) { Disconnect(); return; }
            var next=new SerialPort(ports.Text,115200) { DtrEnable=false, RtsEnable=false, WriteTimeout=250 };
            try { next.Open(); next.Write("?"); } catch { next.Dispose(); throw; }
            port=next; pending=""; observed=0; probes=1; identified=false;
            probeAt=DateTime.UtcNow.AddSeconds(2); ShowFrame(null);
            State("等待固件响应。");
        }
        void CloseRecording() { var w=writer; writer=null; if (w!=null) w.Dispose(); }
        void Disconnect() {
            if (serialGain!=null) serialGain.TrySetException(new IOException("串口已断开。"));
            try {
                if (port!=null && (tracing || waitingTrace) && port.IsOpen) port.Write("]");
            } catch (Exception ex) { Log(ex.Message); }
            finally {
                if (port!=null) port.Dispose();
                port=null; tracing=waitingTrace=supportsFrames=false; CloseRecording();
                ShowFrame(null); State("已断开串口。");
            }
        }
        void ToggleTrace() {
            port.Write(tracing ? "]" : "[");
            waitingTrace=true; traceDeadline=DateTime.UtcNow.AddSeconds(3);
            State("等待设备确认。");
        }
        void ToggleRecord() {
            if (writer!=null) { CloseRecording(); State("录制已保存。"); return; }
            using (var save=new SaveFileDialog { Filter="FA401 触点记录|*.txt", FileName="FA401-"+DateTime.Now.ToString("yyyyMMdd-HHmmss")+".txt" }) {
                if (save.ShowDialog(this)!=DialogResult.OK) return;
                writer=new StreamWriter(save.FileName,false,new UTF8Encoding(false));
                State("正在录制完整触点帧。");
            }
        }
        void OpenTrace() {
            using (var open=new OpenFileDialog { Filter="FA401 触点记录|*.txt;*.log;*.csv|所有文件|*.*" }) {
                if (open.ShowDialog(this)!=DialogResult.OK) return;
                PlayFile(open.FileName);
            }
        }
        internal void PlayFile(string path) {
            var frames=TraceReader.Read(path).ToList();
            if (frames.Count==0) { State("文件中没有有效的 FA401 多点帧。"); return; }
            playback=frames; index=observed=0; playBase=frames[0].Milliseconds; playClock.Restart();
            State("回放 "+Path.GetFileName(path)+" · "+frames.Count+" 帧");
        }
        void StopPlayback() { playClock.Stop(); playback=null; State("回放已结束。"); }
        void CaptureBluetooth() {
            string mac=address.Text.Replace(":","").Replace("-","").Trim();
            if (mac.Length!=12 || !mac.All(Uri.IsHexDigit)) { State("请输入 FA401 的 12 位蓝牙地址。"); return; }
            string helper=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"ptp-capture.exe");
            if (!File.Exists(helper)) { State("请把开发包中的 ptp-capture.exe 与本程序放在同一目录。"); return; }
            using (var save=new SaveFileDialog { Filter="蓝牙 HID 记录|*.csv", FileName="FA401-BLE-"+DateTime.Now.ToString("yyyyMMdd-HHmmss")+".csv" }) {
                if (save.ShowDialog(this)!=DialogResult.OK) return;
                if (File.Exists(save.FileName)) { State("请选择新文件名。"); return; }
                captureFile=save.FileName;
            }
            recorder=Process.Start(new ProcessStartInfo(helper,mac+" 30 \""+captureFile+"\"") {
                UseShellExecute=false, CreateNoWindow=true, RedirectStandardError=true
            });
            State("正在记录 Windows 收到的蓝牙触点，请在 30 秒内操作 FA401。");
        }
        void ShowFrame(TouchFrame f) {
            surface.Frame=f; surface.Invalidate();
            if (f==null) { stats.Text=""; return; }
            stats.Text=string.Format("{0} · 第 {1} 帧     接触 {2} 指     机械按钮 {3}     扫描时间 {4}（100 µs）{5}",
                f.DebugMirror?"蓝牙原始触点":f.FromBluetooth?"蓝牙多点报告":"面板 I²C",++observed,f.Contacts.Count(c=>c.Down && c.Confident),
                f.Pressed?"按下":"松开",f.ScanTime,f.FromBluetooth && !f.DebugMirror ? (f.Secondary?"     右键按下":"     右键松开") : "");
        }
        void Line(string line) {
            const string prefix="fa401-dev gain=";
            if (serialGain!=null && line.StartsWith(prefix)) {
                int value;
                if (int.TryParse(line.Substring(prefix.Length),out value) && value>=25 && value<=250 && value%5==0)
                    serialGain.TrySetResult(value);
                else serialGain.TrySetException(new IOException("设备返回了无效的灵敏度。"));
                return;
            }
            if (serialGain!=null && line=="fa401-dev gain-error") {
                serialGain.TrySetException(new IOException("触控板未保存该灵敏度。")); return;
            }
            TouchFrame frame;
            if (TouchFrame.TryParse(line,out frame)) {
                if (writer!=null) writer.WriteLine(frame.Line);
                ShowFrame(frame); return;
            }
            if (line.StartsWith("fa401-dev v1 ")) { identified=supportsFrames=true; State("已连接 FA401 开发固件。"); }
            if (line.StartsWith("fa401-dev trace=")) {
                tracing=line.StartsWith("fa401-dev trace=1"); waitingTrace=false;
                if (!tracing) { CloseRecording(); ShowFrame(null); }
                State(tracing ? "实时触点已开启。" : "实时触点已关闭，固件由电脑选择输入模式。");
            }
            if (!supportsFrames && line.StartsWith("usb-status:")) {
                identified=true; State("已连接诊断固件。实时触点需要 FA401 开发版。");
            }
            if (line.Length>0 && !line.StartsWith("FA401-OTA ")) Log(line);
        }
        void Tick() {
            if (recorder!=null && recorder.HasExited) {
                int code=recorder.ExitCode;
                string error=recorder.StandardError.ReadToEnd().Trim();
                recorder.Dispose(); recorder=null;
                if (code==0) {
                    try { PlayFile(captureFile); } catch (IOException ex) { State(ex.Message); }
                } else State(code==3 ? "本次没有收到该地址的多点报告。" : "采集失败。"+error);
            }
            if (playback!=null) {
                while (index<playback.Count && unchecked(playback[index].Milliseconds-playBase)<=playClock.ElapsedMilliseconds)
                    ShowFrame(playback[index++]);
                if (index==playback.Count) StopPlayback();
            }
            if (port==null) return;
            try {
                pending+=port.ReadExisting();
                int end;
                while ((end=pending.IndexOf('\n'))>=0) {
                    string line=pending.Substring(0,end).TrimEnd('\r');
                    pending=pending.Substring(end+1); Line(line);
                }
                if (pending.Length>8192) pending="";
                if (!identified && DateTime.UtcNow>=probeAt) {
                    if (probes>=3) { Disconnect(); State("未收到 FA401 响应，请核对串口。"); return; }
                    port.Write("?"); ++probes; probeAt=DateTime.UtcNow.AddSeconds(2);
                }
                if (waitingTrace && DateTime.UtcNow>traceDeadline) {
                    Disconnect(); State("设备未确认采集命令，已关闭串口。");
                }
            } catch (Exception ex) { Disconnect(); State(ex.Message); }
        }
    }
    static class Program {
        [STAThread] static void Main(string[] args) {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            using (var window=new MonitorWindow()) {
                if (args.Length==1) {
                    try { window.PlayFile(args[0]); }
                    catch (IOException ex) { MessageBox.Show(ex.Message,window.Text); }
                    catch (UnauthorizedAccessException ex) { MessageBox.Show(ex.Message,window.Text); }
                }
                Application.Run(window);
            }
        }
    }
}
