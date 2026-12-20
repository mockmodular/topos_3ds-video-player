// topos video converter: window, queue and preview. C# 5 / .NET Framework 4.0 API only.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

[assembly: AssemblyTitle("topos video converter")]
[assembly: AssemblyProduct("topos video converter")]
[assembly: AssemblyVersion("1.3.0.0")]

namespace Topos
{
    static class Program
    {
        [STAThread]
        static void Main(string[] args)
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new MainForm(args));
        }
    }

    enum State { Reading, Ready, Unreadable, Running, Done, Failed, Stopped }

    sealed class Job
    {
        public string Path, Message = "", Output, Log = "";
        public string Chosen;                 // subtitle file picked by hand
        public string Subtitle;               // the one that would be used now
        public Soft Soft;                     // the same one as a track
        public SourceInfo Info;
        public State State = State.Reading;
        public double Progress = -1, Eta = -1;
        public double At = -1;                // preview position picked by hand, in seconds
        public bool Slow;                     // its pictures take a while to reach, so say that one is on its way
    }

    enum OutputTo { App, Source, Folder }
    enum Language { System, Chinese, English }

    // Saved as plain key=value lines in %APPDATA%\topos converter\settings.ini.
    sealed class Config
    {
        static readonly string File_ = System.IO.Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), @"topos converter\settings.ini");
        public Settings Settings = new Settings();
        public string Ffmpeg = "", OutputFolder = "";
        public OutputTo OutputTo = OutputTo.App;
        public CustomCode Custom;             // only kept while it is in use
        public Language Language = Language.System;
        readonly bool systemChinese = SystemIsChinese();
        public bool Chinese { get { return Language == Language.System ? systemChinese : Language == Language.Chinese; } }

        // The display language of Windows. English for any other language, and if it cannot be found out.
        static bool SystemIsChinese()
        {
            try { return CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh"; }
            catch (Exception) { return false; }
        }

        public static Config Load()
        {
            var c = new Config();
            try
            {
                var m = new Dictionary<string, string>();
                if (File.Exists(File_))
                    foreach (string line in File.ReadAllLines(File_, Encoding.UTF8))
                    {
                        int eq = line.IndexOf('=');
                        if (eq > 0) m[line.Substring(0, eq)] = line.Substring(eq + 1);
                    }
                string v;
                c.Settings = Settings.FromMap(m);
                if (m.TryGetValue("ffmpeg", out v)) c.Ffmpeg = v;
                if (m.TryGetValue("output", out v)) c.OutputFolder = v;
                if (c.OutputFolder != "") c.OutputTo = OutputTo.Folder;
                OutputTo to;
                if (m.TryGetValue("output_to", out v) && Enum.TryParse(v, out to) && (to != OutputTo.Folder || c.OutputFolder != "")) c.OutputTo = to;
                if (m.TryGetValue("custom", out v) && v != "")
                {
                    c.Custom = new CustomCode { Text = v };
                    if (m.TryGetValue("custom_filter", out v)) c.Custom.Filter = v;
                    if (m.TryGetValue("custom_maps", out v)) c.Custom.Maps = v;
                }
                // Before 1.2.2 "language" was saved without anyone choosing it, so it says nothing.
                if (m.TryGetValue("ui_language", out v)) c.Language = v == "zh" ? Language.Chinese : v == "en" ? Language.English : Language.System;
            }
            catch (Exception) { }
            return c;
        }

        public void Save()
        {
            try
            {
                Dictionary<string, string> m = Settings.ToMap();
                m["ffmpeg"] = Ffmpeg; m["output"] = OutputFolder; m["output_to"] = OutputTo.ToString(); m["ui_language"] = Language == Language.Chinese ? "zh" : Language == Language.English ? "en" : "system";
                if (Custom != null)
                {
                    m["custom"] = System.Text.RegularExpressions.Regex.Replace(Custom.Text, @"\s*\^?[ \t]*\r?\n\s*", " ").Trim();
                    m["custom_filter"] = Custom.Filter; m["custom_maps"] = Custom.Maps;
                }
                var b = new StringBuilder();
                foreach (KeyValuePair<string, string> p in m) b.Append(p.Key).Append('=').Append(p.Value).Append("\r\n");
                Directory.CreateDirectory(System.IO.Path.GetDirectoryName(File_));
                File.WriteAllText(File_, b.ToString(), Encoding.UTF8);
            }
            catch (Exception) { }
        }
    }

    sealed class QueueView : ListView
    {
        public QueueView() { DoubleBuffered = true; }
    }

    sealed class MainForm : Form
    {
        static readonly Color Back = Color.FromArgb(246, 246, 244), Ink = Color.FromArgb(28, 30, 33), Muted = Color.FromArgb(118, 123, 130),
            Line = Color.FromArgb(222, 223, 220), Accent = Color.FromArgb(38, 72, 118), Bad = Color.FromArgb(168, 50, 44), Picked = Color.FromArgb(230, 235, 242);
        static readonly string[] VideoTypes = { ".mkv", ".mp4", ".m4v", ".mov", ".avi", ".ts", ".m2ts", ".mts", ".wmv", ".webm", ".mpg", ".mpeg", ".vob", ".flv", ".ogv", ".3gp" };

        [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint flags);

        readonly Config config = Config.Load();
        readonly List<Job> jobs = new List<Job>();
        readonly Queue<Job> toProbe = new Queue<Job>();
        readonly System.Windows.Forms.Timer previewTimer = new System.Windows.Forms.Timer { Interval = 300 };
        readonly string[] startFiles;
        readonly float dpi;
        string ffmpeg, ffmpegProblem;         // problem: null = none, "" = not found, otherwise what ffmpeg said
        bool probing, filling, running, stopping, previewBusy, previewStereo, previewSqueezed, refreshing;
        volatile bool previewAgain, previewEncoding, previewWanted; // superseded, in its slow part, the next one should encode
        Encoder encoder;
        Thread encodeThread;
        Job current;
        Image preview, plain;                 // the encoded picture, and the same one before encoding
        volatile Process previewProcess;
        Job busyJob;                          // what is being made right now
        double busyFor;
        Job shownJob;                         // the film and position the preview was made for, and the time of the frame it shows
        double shownFor = -1, shownAt = -1;
        int previewKbps;                      // 0 = the picture is not an encoded one
        Form big;                             // enlarged preview
        bool holding;                         // shows the picture before encoding
        Code shown;                           // what the code box was filled with
        CustomCode custom;                    // the edited code, or null while the box follows the settings
        bool fillingCode, advanced;
        string nvencProblem;                  // null = works or not known yet
        string previewNote = "";

        QueueView list;
        Panel canvas, banner, side, sideFrame;
        Scrubber scrubber;
        TextBox codeBox;
        Label bannerText, presetNote, sizeNote, encoderNote, subtitleNote, codeNote, outputText, overall;
        LinkLabel advancedLink;
        ComboBox languageBox;
        ComboBox preset, kind, arrange, pixels, fit, size, fps, codec, hardware, speed, nvPreset, audio, tracks, textSize, length, tune, aqMode, passes, refs, bframes, keys;
        Slider depth;
        NumericUpDown crf, cq, kbps, aqStrength, qcomp, maxKbps, nvAq;
        CheckBox swap, keep, embed, burn, effects, gpuDecode, fineScale, nvSpatial, nvTemporal, useCustom;
        Button start, stop, addButton, addFolderButton, removeButton, clearButton, folderButton, openButton, restoreButton, defaultsButton;
        readonly List<KeyValuePair<Control[], Predicate<Settings>>> rules = new List<KeyValuePair<Control[], Predicate<Settings>>>(); // rows that only show sometimes
        readonly List<Control> inputs = new List<Control>();

        string T(string zh, string en) { return config.Chinese ? zh : en; }
        int Px(int v) { return (int)Math.Round(v * dpi); }

        public MainForm(string[] args)
        {
            startFiles = args;
            using (Graphics g = Graphics.FromHwnd(IntPtr.Zero)) dpi = g.DpiX / 96f;
            Font = SystemFonts.MessageBoxFont;
            BackColor = Back; ForeColor = Ink;
            Text = "topos video converter";
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch (Exception) { }
            Rectangle area = Screen.PrimaryScreen.WorkingArea;
            MinimumSize = new Size(Math.Min(Px(880), area.Width), Math.Min(Px(680), area.Height));
            Size = new Size(Math.Min(Px(1180), area.Width), Math.Min(Px(920), area.Height));
            StartPosition = FormStartPosition.CenterScreen;
            AllowDrop = true;
            DragEnter += delegate(object o, DragEventArgs e) { e.Effect = e.Data.GetDataPresent(DataFormats.FileDrop) ? DragDropEffects.Copy : DragDropEffects.None; };
            DragDrop += delegate(object o, DragEventArgs e) { AddPaths((string[])e.Data.GetData(DataFormats.FileDrop)); };
            previewTimer.Tick += delegate { previewTimer.Stop(); RenderPreview(!scrubber.Dragging); };
            custom = config.Custom;
            BuildUi();
            Activated += delegate { RefreshSubtitles(); };
            ThreadPool.QueueUserWorkItem(delegate { Ffmpeg.RemoveOldFolders(); });
            Shown += delegate { SetFfmpeg(Ffmpeg.Find(config.Ffmpeg)); AddPaths(startFiles); };
        }

        // ---- layout ---------------------------------------------------------------------------------------------

        void BuildUi()
        {
            Job chosen = list == null ? null : Selected();
            SuspendLayout();
            while (Controls.Count > 0) Controls[0].Dispose();
            rules.Clear(); inputs.Clear();

            var left = new Panel { Dock = DockStyle.Fill, Padding = new Padding(Px(16), Px(12), Px(16), Px(12)) };
            sideFrame = new Panel { Dock = DockStyle.Right, Width = Px(344), BackColor = Color.White };
            side = new Panel { Dock = DockStyle.Fill, AutoScroll = true, Padding = new Padding(Px(18), Px(10), Px(18), Px(10)) };
            sideFrame.Controls.Add(side); sideFrame.Controls.Add(BuildFooter());
            var rule = new Panel { Dock = DockStyle.Right, Width = 1, BackColor = Line };
            BuildBanner();
            Controls.Add(left); Controls.Add(rule); Controls.Add(sideFrame); Controls.Add(banner);
            BuildLeft(left);
            BuildSide();
            FillSide();
            foreach (Job j in jobs) list.Items.Add(NewRow(j));
            if (list.Items.Count > 0) list.Items[Math.Max(0, jobs.IndexOf(chosen))].Selected = true;
            UpdateButtons();
            ResumeLayout(true);
            ShowCode();
        }

        Control BuildFooter()
        {
            var footer = new Panel { Dock = DockStyle.Bottom, Height = Px(50), Padding = new Padding(Px(18), Px(9), Px(18), Px(9)) };
            footer.Paint += delegate(object o, PaintEventArgs e) { using (var p = new Pen(Line)) e.Graphics.DrawLine(p, 0, 0, footer.Width, 0); };
            defaultsButton = NewButton(T("恢复默认设置", "Reset to defaults"), delegate { RestoreDefaults(); });
            defaultsButton.Dock = DockStyle.Left;
            languageBox = Combo(T("语言：跟随系统", "Language: system"), "中文", "English"); // these two are not translated, so that anyone finds theirs
            languageBox.Dock = DockStyle.Right; languageBox.Width = Px(150);
            languageBox.SelectedIndex = (int)config.Language;
            languageBox.SelectedIndexChanged += delegate
            {
                if (running) return;
                bool before = config.Chinese;
                config.Settings = ReadSide(); config.Language = (Language)languageBox.SelectedIndex; config.Save();
                if (config.Chinese != before) BeginInvoke((Action)BuildUi); // after this control's own event has finished
            };
            var right = new Panel { Dock = DockStyle.Right, Width = Px(150), Padding = new Padding(0, Px(3), 0, 0) };
            right.Controls.Add(languageBox);
            footer.Controls.Add(defaultsButton); footer.Controls.Add(right);
            return footer;
        }

        void RestoreDefaults()
        {
            config.Settings = new Settings();
            custom = null; fillingCode = true; useCustom.Checked = false; fillingCode = false;
            FillSide();
            foreach (Job j in jobs) ShowStatus(j);
            ShowCode(); RequestPreview();
        }

        void BuildBanner()
        {
            banner = new Panel { Dock = DockStyle.Top, Height = Px(46), BackColor = Color.FromArgb(250, 240, 214), Visible = false };
            var flow = new FlowLayoutPanel { Dock = DockStyle.Right, AutoSize = true, WrapContents = false, Padding = new Padding(0, Px(8), Px(12), 0) };
            flow.Controls.Add(NewButton(T("选择 ffmpeg.exe", "Choose ffmpeg.exe"), delegate { BrowseFfmpeg(); }));
            flow.Controls.Add(NewButton(T("下载页面", "Download page"), delegate { Open(Ffmpeg.DownloadPage); }));
            bannerText = new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft, Padding = new Padding(Px(16), 0, 0, 0), AutoEllipsis = true };
            banner.Controls.Add(bannerText); banner.Controls.Add(flow);
            ShowBanner();
        }

        Button NewButton(string text, EventHandler click)
        {
            var b = new Button { Text = text, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, FlatStyle = FlatStyle.Flat, BackColor = Color.White,
                Padding = new Padding(Px(8), Px(2), Px(8), Px(2)), Margin = new Padding(0, 0, Px(8), 0), UseVisualStyleBackColor = false };
            b.FlatAppearance.BorderColor = Line;
            b.Click += click;
            return b;
        }

        void BuildLeft(Panel left)
        {
            var top = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, WrapContents = false, Padding = new Padding(0, 0, 0, Px(8)) };
            addButton = NewButton(T("添加视频", "Add videos"), delegate { Browse(); });
            addFolderButton = NewButton(T("添加文件夹", "Add folder"), delegate { AddPaths(FolderDialog.Show(this, T("选择装视频的文件夹", "Choose folders with videos"), "", true)); });
            removeButton = NewButton(T("移除", "Remove"), delegate { RemoveSelected(); });
            clearButton = NewButton(T("清空", "Clear"), delegate { jobs.RemoveAll(delegate(Job j) { return j != current; }); Relist(); });
            top.Controls.AddRange(new Control[] { addButton, addFolderButton, removeButton, clearButton });

            list = new QueueView { Dock = DockStyle.Fill, View = View.Details, FullRowSelect = true, HideSelection = false, BorderStyle = BorderStyle.None,
                OwnerDraw = true, HeaderStyle = ColumnHeaderStyle.Nonclickable, ShowItemToolTips = true, BackColor = Color.White,
                SmallImageList = new ImageList { ImageSize = new Size(1, Px(30)) } };
            list.Columns.Add(T("文件", "File")); list.Columns.Add(T("片源", "Source")); list.Columns.Add(T("外挂字幕", "Subtitles")); list.Columns.Add(T("状态", "Status"));
            list.Resize += delegate { SizeColumns(); if (IsHandleCreated) BeginInvoke((Action)SizeColumns); };
            list.DrawColumnHeader += DrawHeader;
            list.DrawSubItem += DrawCell;
            list.SelectedIndexChanged += delegate { UpdateButtons(); ShowCode(); RequestPreview(); };
            list.KeyDown += delegate(object o, KeyEventArgs e)
            {
                if (e.KeyCode == Keys.Delete) RemoveSelected();
                if (e.Control && e.KeyCode == Keys.A) foreach (ListViewItem i in list.Items) i.Selected = true;
            };
            list.DoubleClick += delegate { Job j = Selected(); if (j == null) return; if (j.State == State.Done) Reveal(j); else if (j.Log != "") ShowLog(j); };
            list.ContextMenuStrip = BuildMenu();

            canvas = new Panel { Dock = DockStyle.Bottom, Height = Px(216), Cursor = Cursors.Hand };
            typeof(Panel).GetProperty("DoubleBuffered", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(canvas, true, null);
            canvas.Paint += DrawPreview;
            canvas.Resize += delegate { canvas.Invalidate(); };
            canvas.Click += delegate { ShowBig(); };
            left.Resize += delegate { canvas.Height = Math.Max(Px(170), Math.Min(Px(300), left.Height * 3 / 10)); };
            scrubber = new Scrubber { Dock = DockStyle.Bottom, Height = Px(28), Scale_ = dpi, Track = Line, Fill = Accent, ForeColor = Muted, Font = Font };
            scrubber.Moved += delegate
            {
                Job j = Selected();
                if (j == null) return;
                j.At = scrubber.Time;
                previewTimer.Stop();
                RenderPreview(!scrubber.Dragging && !scrubber.Stepping);
                if (scrubber.Stepping) { previewTimer.Interval = 300; previewTimer.Start(); } // encode when the key rests
            };

            var bottom = new Panel { Dock = DockStyle.Bottom, Height = Px(46), Padding = new Padding(0, Px(12), 0, 0) };
            var buttons = new FlowLayoutPanel { Dock = DockStyle.Right, AutoSize = true, WrapContents = false };
            outputText = new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft, AutoEllipsis = true, ForeColor = Muted, Margin = new Padding(0, 0, Px(8), 0) };
            var where = new ContextMenuStrip();
            where.Items.Add(T("选择文件夹", "Choose a folder"), null, delegate { BrowseOutput(); });
            where.Items.Add(T("本软件所在的文件夹（默认）", "This program's folder (default)"), null, delegate { config.OutputTo = OutputTo.App; ShowOutput(); });
            where.Items.Add(T("与原视频相同的文件夹", "Same folder as the source"), null, delegate { config.OutputTo = OutputTo.Source; ShowOutput(); });
            openButton = NewButton(T("打开", "Open"), delegate { Open(OutputFolder() ?? ""); });
            folderButton = NewButton(T("更改输出位置", "Change folder"), delegate { where.Show(folderButton, new Point(0, 0), ToolStripDropDownDirection.AboveRight); });
            overall = new Label { AutoSize = true, Anchor = AnchorStyles.None, ForeColor = Muted, Margin = new Padding(0, 0, Px(12), 0) };
            stop = NewButton(T("停止", "Stop"), delegate { StopAll(); });
            start = NewButton(T("开始转换", "Start"), delegate { StartAll(); });
            start.BackColor = Accent; start.ForeColor = Color.White; start.FlatAppearance.BorderColor = Accent; start.Margin = new Padding(0);
            start.Padding = new Padding(Px(18), Px(2), Px(18), Px(2));
            buttons.Controls.AddRange(new Control[] { openButton, folderButton, overall, stop, start });
            bottom.Controls.Add(outputText); bottom.Controls.Add(buttons);

            var frame = new Panel { Dock = DockStyle.Fill, BackColor = Line, Padding = new Padding(1) };
            frame.Controls.Add(list);
            left.Controls.Add(frame); left.Controls.Add(canvas); left.Controls.Add(scrubber); left.Controls.Add(BuildCode()); left.Controls.Add(bottom); left.Controls.Add(top);
            ShowOutput();
        }

        Control BuildCode()
        {
            var panel = new Panel { Dock = DockStyle.Bottom, Height = Px(158), Padding = new Padding(0, Px(8), 0, 0) };
            var head = new TableLayoutPanel { Dock = DockStyle.Top, Height = Px(34), ColumnCount = 4, RowCount = 1 };
            for (int i = 0; i < 4; i++) head.ColumnStyles.Add(new ColumnStyle(i == 1 ? SizeType.Percent : SizeType.AutoSize, 100));
            var title = new Label { Text = T("FFmpeg 代码", "FFmpeg"), AutoSize = true, Anchor = AnchorStyles.Left, Font = new Font(Font, FontStyle.Bold), ForeColor = Accent, Margin = new Padding(0, 0, Px(10), 0) };
            codeNote = new Label { AutoEllipsis = true, Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft, ForeColor = Muted, Margin = new Padding(0) };
            useCustom = new CheckBox { Text = T("用框里的代码编码", "Use this command"), AutoSize = true, Anchor = AnchorStyles.Right, Margin = new Padding(Px(8), 0, Px(10), 0), Checked = custom != null && config.Custom != null };
            restoreButton = NewButton(T("恢复为当前设置的代码", "Restore"), delegate { custom = null; ShowCode(); ShowSide(); RequestPreview(); });
            restoreButton.Anchor = AnchorStyles.Right; restoreButton.Margin = new Padding(0);
            head.Controls.Add(title, 0, 0); head.Controls.Add(codeNote, 1, 0); head.Controls.Add(useCustom, 2, 0); head.Controls.Add(restoreButton, 3, 0);
            var frame = new Panel { Dock = DockStyle.Fill, BackColor = Color.White, Padding = new Padding(Px(8), Px(6), 0, Px(4)) };
            frame.Paint += delegate(object o, PaintEventArgs e) { using (var p = new Pen(Line)) e.Graphics.DrawRectangle(p, 0, 0, frame.Width - 1, frame.Height - 1); };
            frame.Resize += delegate { frame.Invalidate(); };
            codeBox = new TextBox { Multiline = true, AcceptsReturn = true, WordWrap = true, ScrollBars = ScrollBars.Vertical, BorderStyle = BorderStyle.None, Dock = DockStyle.Fill, BackColor = Color.White, ForeColor = Ink,
                Font = new Font("Consolas", Font.SizeInPoints), MaxLength = 0 };
            codeBox.KeyDown += delegate(object o, KeyEventArgs e) { if (e.Control && e.KeyCode == Keys.A) { codeBox.SelectAll(); e.SuppressKeyPress = true; } };
            codeBox.TextChanged += delegate
            {
                if (fillingCode) return;
                if (custom == null) { custom = new CustomCode { Filter = shown == null ? "" : shown.Filter, Maps = shown == null ? "" : Ffmpeg.Join(shown.Maps) }; }
                custom.Text = codeBox.Text;
                ShowCodeState();
                if (useCustom.Checked) { ShowSide(); RequestPreview(); previewTimer.Interval = 900; } // wait until the typing pauses
            };
            useCustom.CheckedChanged += delegate { if (fillingCode) return; ShowSide(); ShowCodeState(); RequestPreview(); };
            new ToolTip { AutoPopDelay = 20000 }.SetToolTip(codeNote, T("{input} 和 {output} 会换成实际的文件。subtitle.ass 是本软件准备好的字幕。\n没有改过的滤镜和音轨部分，会按每个视频自动调整；改过的部分对所有视频原样使用。\n可以直接粘贴 bat 里的 ffmpeg 命令。",
                "{input} and {output} become the real files. subtitle.ass is the subtitle script this program prepares.\nThe filter and track selection follow each video as long as you leave them alone. What you change is used as written for every video.\nA command from one of the bat files can be pasted as it is."));
            frame.Controls.Add(codeBox);
            panel.Controls.Add(frame); panel.Controls.Add(head);
            return panel;
        }

        bool CustomActive { get { return custom != null && useCustom != null && useCustom.Checked; } }

        // Shows the command for the selected video, unless the user has changed the text.
        void ShowCode()
        {
            if (codeBox == null || codeBox.IsDisposed) return;
            ShowSubtitleNote();
            Job j = Selected();
            string text = "";
            shown = null;
            if (j != null && j.Info != null && j.Info.Error == null)
            {
                Settings s = ReadSide();
                shown = Command.Build(j.Info, s, s.Burn && j.Subtitle != null ? SubtitleFile.ScriptName : null, s.Embed && j.Subtitle != null ? j.Soft : null, false);
                text = Code.Show(shown.Args());
            }
            if (custom != null) { text = custom.Text; if (!text.Contains("\n")) try { text = custom.Text = Code.Show(Code.Parse(text)); } catch (FormatException) { } }
            fillingCode = true;
            if (codeBox.Text != text) codeBox.Text = text;
            fillingCode = false;
            ShowCodeState();
        }

        // What will happen to the external subtitles, and what to do in the player.
        void ShowSubtitleNote()
        {
            Settings s = ReadSide();
            Job j = Selected();
            bool known = j != null && j.Info != null && j.Info.Error == null;
            bool inside = s.KeepSubtitles && known && j.Subtitle != null && j.Info.Subtitles.Exists(delegate(SubtitleStream x) { return Command.IsTextSubtitle(x.Codec); });
            string t = !s.Embed && !s.Burn ? T("字幕会复制到转换后的视频旁边，并改成同名。两个文件一起放进 SD 卡，播放时按 Y 显示。", "Subtitles are copied next to the new video, under the same name. Put both files on the SD card and press Y in the player.")
                : !s.Burn ? T("播放时按 Y 显示或隐藏。", "Press Y in the player to show or hide them.") : T("烧进画面的字幕关不掉。", "Burnt-in subtitles cannot be turned off.");
            if (inside && !s.Embed && !s.Burn) t += T("\n这个视频自带内嵌字幕，播放器会先显示自带的。要看外挂的，把播放器的 Use first 改成 External。", "\nThis video has subtitles of its own, which the player shows first. Set Use first to External there to see these.");
            if (s.Burn && (s.Embed || inside)) t += T("\n播放时如果字幕重叠，按 Y 关掉另一份。", "\nIf two texts overlap in the player, press Y to hide the other one.");
            if (subtitleNote.Text != t) subtitleNote.Text = t;
        }

        // Null = the edited command can be run.
        string CodeProblem()
        {
            try
            {
                List<string> a = Code.Parse(custom.Text);
                if (a.IndexOf("-i") < 0 || !a.Exists(delegate(string x) { return x.Contains(Code.In); })) return T("代码里要有 -i \"{input}\"", "The command needs -i \"{input}\"");
                if (!a.Contains(Code.Out)) return T("代码里要有 \"{output}\"", "The command needs \"{output}\"");
                return null;
            }
            catch (FormatException) { return T("引号没有成对", "A quotation mark is missing"); }
        }

        void ShowCodeState()
        {
            string problem = custom == null ? null : CodeProblem();
            codeNote.ForeColor = problem != null ? Bad : CustomActive ? Accent : Muted;
            codeNote.Text = problem != null ? problem : custom == null ? T("和当前设置一致，可以修改", "Follows the settings, can be edited")
                : CustomActive ? T("正在使用，右边大部分设置不起作用", "In use, most settings on the right have no effect") : T("已修改，勾选后才会使用", "Edited, tick the box to use it");
            restoreButton.Enabled = custom != null && !running;
            codeBox.ReadOnly = running; useCustom.Enabled = !running;
        }

        ContextMenuStrip BuildMenu()
        {
            var menu = new ContextMenuStrip();
            ToolStripItem open = menu.Items.Add(T("打开输出位置", "Show output file"), null, delegate { Job j = Selected(); if (j != null) Reveal(j); });
            ToolStripItem again = menu.Items.Add(T("重新转换", "Convert again"), null, delegate
            {
                foreach (Job j in SelectedJobs()) if (j.Info != null && j.Info.Error == null && j.State != State.Running) SetState(j, State.Ready, "");
                UpdateButtons();
            });
            ToolStripItem log = menu.Items.Add(T("查看日志", "Show log"), null, delegate { Job j = Selected(); if (j != null) ShowLog(j); });
            menu.Items.Add(new ToolStripSeparator());
            ToolStripItem choose = menu.Items.Add(T("选择外挂字幕", "Choose external subtitles"), null, delegate { BrowseSubtitle(); });
            ToolStripItem automatic = menu.Items.Add(T("恢复自动查找字幕", "Find subtitles automatically"), null, delegate
            {
                foreach (Job j in SelectedJobs()) j.Chosen = null;
                RefreshSubtitles(); RequestPreview();
            });
            menu.Opening += delegate(object o, System.ComponentModel.CancelEventArgs e)
            {
                Job j = Selected();
                e.Cancel = j == null;
                if (j == null) return;
                bool ok = j.Info != null && j.Info.Error == null;
                open.Enabled = j.State == State.Done; log.Enabled = j.Log != "";
                choose.Enabled = j.State != State.Running; automatic.Enabled = j.Chosen != null && j.State != State.Running;
                again.Enabled = ok && (j.State == State.Done || j.State == State.Failed || j.State == State.Stopped);
            };
            return menu;
        }

        void BuildSide()
        {
            var grid = new TableLayoutPanel { Dock = DockStyle.Top, AutoSize = true, ColumnCount = 2 };
            grid.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, Px(96)));
            grid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));

            Section(grid, T("方案", "Preset"));
            preset = Combo("New 3DS · H.264", "Old 3DS · MPEG-2", T("自定义", "Custom"));
            preset.Margin = new Padding(0, Px(4), 0, Px(10));
            Wide(grid, preset);
            presetNote = Hint(); Wide(grid, presetNote);

            Section(grid, T("画面", "Picture"));
            kind = Combo(T("自动判定", "Detect automatically"), T("强制 3D", "Force 3D"), T("强制 2D", "Force 2D"));
            Row(grid, T("视频类型", "Video type"), kind);
            arrange = Combo(T("自动", "Automatic"), T("左右", "Side by side"), T("上下", "Top and bottom"));
            When(Is3D, Row(grid, T("3D 排列", "3D layout"), arrange));
            pixels = Combo(T("自动", "Automatic"), T("强制 1:1", "Force 1:1"), T("强制 1:2，拉宽一倍", "Force 1:2, stretch ×2"));
            Row(grid, T("像素比例", "Pixel shape"), pixels);
            fit = Combo(T("居中裁切，铺满屏幕", "Crop to fill the screen"), T("完整画面，留黑边", "Whole picture, black bars"));
            Row(grid, T("画面适配", "Fit"), fit);
            size = Combo("800×240", "400×240 (2:1)");
            When(Is3D, Row(grid, T("输出尺寸", "Output size"), size));
            swap = Check(T("交换左右眼", "Swap left and right eye"));
            When(Is3D, Wide(grid, swap));
            fps = Combo(T("与片源相同", "Same as source"), "20 fps", "23.976 fps", "24 fps", "25 fps", "30 fps");
            Row(grid, T("帧率", "Frame rate"), fps);

            Section(grid, T("字幕", "Subtitles"));
            keep = Check(T("保留内嵌字幕", "Keep embedded subtitles")); Wide(grid, keep);
            embed = Check(T("外挂字幕加入内嵌字幕", "Add external subtitles to the video")); Wide(grid, embed);
            burn = Check(T("外挂字幕烧进画面", "Burn external subtitles into the picture")); Wide(grid, burn);
            Predicate<Settings> burning = delegate(Settings s) { return s.Burn; }, deep = delegate(Settings s) { return s.Burn && Is3D(s); };
            effects = Check(T("保留字幕特效", "Keep subtitle effects")); When(burning, Wide(grid, effects));
            effects.Margin = new Padding(Px(21), effects.Margin.Top, 0, effects.Margin.Bottom);
            textSize = Combo(T("小", "Small"), T("标准", "Normal"), T("大", "Large"), T("特大", "Extra large"));
            When(burning, Row(grid, T("文字大小", "Text size"), textSize));
            depth = new Slider { Minimum = Settings.MinDepth, Maximum = Settings.MaxDepth, Usual = Settings.DefaultDepth, Scale_ = dpi, Track = Line, Fill = Accent, Off = Color.FromArgb(188, 196, 206), ForeColor = Ink, Font = Font,
                Height = Px(25), Dock = DockStyle.Fill, Margin = new Padding(0, Px(4), 0, Px(4)) };
            When(deep, Row(grid, T("3D 字幕深度", "3D text depth"), depth));
            var depthNote = Hint(); depthNote.Text = T("0 贴着屏幕，越大越靠近你", "0 is on the screen, higher is closer");
            When(deep, Row(grid, "", depthNote));
            subtitleNote = Hint(); Wide(grid, subtitleNote);
            var tips = new ToolTip { AutoPopDelay = 20000 };
            tips.SetToolTip(keep, T("只保留文字字幕。图形字幕 (PGS、VobSub) 播放器不支持。", "Text tracks only. The player cannot show picture subtitles (PGS, VobSub)."));
            tips.SetToolTip(embed, T("成为视频里的第一条字幕，排在自带的前面，只有一个文件。\n特效会在播放器里变成普通文字。", "Becomes the first subtitle track, before those the video has, so there is one file only.\nThe player shows effects as plain text."));
            tips.SetToolTip(burn, T("视频旁边的同名字幕，只用一个：srt，其次 ass，再次 ssa。\n没有完全同名的，再找 片名.chs.srt 这类带语言标记的。", "The file next to the video with the same name. One file only: srt, then ass, then ssa.\nIf there is none, names with a language mark such as film.en.srt."));
            tips.SetToolTip(effects, T("关闭后一律是白字黑描边。", "When off, all text is plain white with a black outline."));
            tips.SetToolTip(textSize, T("用于 srt 和无特效字幕。带特效的 ass 用它自己的大小。", "For srt and plain text. ass with effects has its own sizes."));
            tips.SetToolTip(pixels, T("有些 3D 视频编码是 1920×1080，实际应按 3840×1080 显示，但文件里没写。\n人物太瘦选 1:2，太胖选 1:1。", "Some 3D videos are stored as 1920×1080 but meant to be shown as 3840×1080, without saying so.\nPeople too thin: 1:2. Too wide: 1:1."));

            Section(grid, T("编码", "Encoding"));
            codec = Combo("H.264 (New 3DS)", "MPEG-2 (Old 3DS)");
            Row(grid, T("格式", "Format"), codec);
            hardware = Combo(T("CPU (x264)，画质优先", "CPU (x264), best quality"), T("NVIDIA 显卡，速度优先", "NVIDIA card, fastest"));
            When(IsH264, Row(grid, T("编码器", "Encoder"), hardware));
            encoderNote = Hint(); When(IsH264, Row(grid, "", encoderNote));
            crf = Number(10, 30, 1, 0); cq = Number(10, 30, 1, 0);
            When(IsNvenc, Row(grid, T("质量 CQ", "Quality CQ"), cq));
            When(IsX264, Row(grid, T("质量 CRF", "Quality CRF"), crf));
            sizeNote = Hint(); sizeNote.Text = T("越小越清晰，文件越大", "Lower is sharper and larger");
            When(IsH264, Row(grid, "", sizeNote));
            speed = Combo(T("极快，文件最大", "Ultra fast, largest"), T("很快", "Very fast"), T("快", "Fast"), T("中等", "Medium"),
                T("慢 (默认)", "Slow (default)"), T("更慢", "Slower"), T("最慢，文件最小", "Very slow, smallest"));
            When(IsX264, Row(grid, T("编码速度", "Speed"), speed));
            nvPreset = Combo(T("p1，最快", "p1, fastest"), "p2", "p3", "p4", "p5", "p6", T("p7，画质最好 (默认)", "p7, best (default)"));
            When(IsNvenc, Row(grid, T("编码速度", "Speed"), nvPreset));
            kbps = Number(500, 8000, 100, 0);
            When(IsMpeg2, Row(grid, T("码率 kbps", "Bitrate kbps"), kbps));

            advancedLink = new LinkLabel { AutoSize = true, LinkColor = Accent, ActiveLinkColor = Accent, LinkBehavior = LinkBehavior.HoverUnderline, Margin = new Padding(0, Px(8), 0, Px(4)) };
            advancedLink.LinkClicked += delegate { advanced = !advanced; ShowSide(); };
            Wide(grid, advancedLink);
            string usual = T(" (默认)", " (default)");
            gpuDecode = Check(T("用显卡解码片源", "Decode the source on the graphics card")); When(IsAdvanced, Wide(grid, gpuDecode));
            tips.SetToolTip(gpuDecode, T("画面完全一样，通常快很多。显卡不支持时自动改用 CPU。", "Exactly the same picture, usually much faster. Falls back to the CPU where the card cannot."));
            fineScale = Check(T("高质量缩放 (zscale)", "High quality scaling (zscale)")); When(IsAdvanced, Wide(grid, fineScale));
            tips.SetToolTip(fineScale, T("spline36 缩放加误差扩散抖动，颜色转换也更准。两种编码器都能用，因为缩放在编码之前完成。\n关闭后用 ffmpeg 普通缩放，速度差不多。HDR 片源总是用 zscale。", "spline36 with error diffusion, and more exact colour conversion. Works with both encoders, scaling happens before encoding.\nWhen off, ffmpeg's ordinary scaler is used, at about the same speed. HDR sources always use zscale."));
            tune = Combo(T("通用", "General") + usual, T("实拍电影 film", "Live action (film)"), T("动画 animation", "Animation"), T("保留颗粒 grain", "Keep grain"));
            When(IsX264Advanced, Row(grid, T("内容优化", "Tune"), tune));
            aqMode = Combo(T("关闭", "Off"), T("1，按复杂度", "1, variance"), T("2，自动强度", "2, auto-variance"), T("3，照顾暗部", "3, favours dark") + usual);
            When(IsX264Advanced, Row(grid, T("自适应量化", "AQ mode"), aqMode));
            tips.SetToolTip(aqMode, T("把码率分给容易看出瑕疵的地方。3 能减少暗部色块。", "Gives more bits to places where flaws are easy to see. 3 reduces blocks in dark scenes."));
            aqStrength = Number(0, 3, 0.1m, 1); When(IsX264Advanced, Row(grid, T("量化强度", "AQ strength"), aqStrength));
            qcomp = Number(0, 1, 0.05m, 2); When(IsX264Advanced, Row(grid, "qcomp", qcomp));
            tips.SetToolTip(qcomp, T("越大，动作场面得到的码率越多。默认 0.65。", "Higher gives action scenes more bits. Default 0.65."));
            maxKbps = Number(1000, 14000, 500, 0); When(IsNvencAdvanced, Row(grid, T("码率上限 kbps", "Max kbps"), maxKbps));
            passes = Combo(T("单遍", "One pass"), T("两遍，首遍四分之一尺寸", "Two, first at quarter size"), T("两遍，完整尺寸", "Two, full size") + usual);
            When(IsNvencAdvanced, Row(grid, T("编码遍数", "Passes"), passes));
            nvSpatial = Check(T("空间自适应量化", "Spatial AQ")); When(IsNvencAdvanced, Wide(grid, nvSpatial));
            nvTemporal = Check(T("时间自适应量化", "Temporal AQ")); When(IsNvencAdvanced, Wide(grid, nvTemporal));
            nvAq = Number(1, 15, 1, 0); When(IsNvencAdvanced, Row(grid, T("量化强度", "AQ strength"), nvAq));
            refs = Combo("1", "2", "3", "4" + usual); When(IsH264Advanced, Row(grid, T("参考帧", "Reference frames"), refs));
            bframes = Combo("0", "1", "2", "3", "4" + usual); When(IsH264Advanced, Row(grid, T("连续 B 帧", "B-frames"), bframes));
            keys = Combo(T("由编码器决定", "Up to the encoder") + usual, T("最长 5 秒", "At most 5 s"), T("最长 2 秒", "At most 2 s"), T("最长 1 秒", "At most 1 s"));
            When(IsAdvanced, Row(grid, T("关键帧间隔", "Keyframes"), keys));
            tips.SetToolTip(keys, T("越短，播放器按关键帧拖动时越准，文件也越大。", "Shorter makes keyframe seeking in the player more exact, and files larger."));

            Section(grid, T("声音", "Audio"));
            tracks = Combo(T("保留全部音轨", "Keep all tracks"), T("只要第一条", "First track only"), T("不要声音", "No audio"));
            Row(grid, T("音轨", "Tracks"), tracks);
            var names = new List<string>();
            foreach (string c in new[] { "AAC", "MP2" }) foreach (int r in Settings.AudioRates) names.Add(c + " " + r + " kbps");
            audio = Combo(names.ToArray());
            Row(grid, T("音频格式", "Audio format"), audio);

            Section(grid, T("范围", "Range"));
            length = Combo(T("整部影片", "Whole video"), T("前 30 秒，试看效果", "First 30 seconds, as a test"), T("前 2 分钟，试看效果", "First 2 minutes, as a test"));
            Row(grid, T("转换长度", "Length"), length);

            side.Controls.Add(grid);

            preset.SelectedIndexChanged += delegate
            {
                if (filling) return;
                if (preset.SelectedIndex < Settings.PresetCount) { config.Settings = ReadSide(); config.Settings.ApplyPreset(preset.SelectedIndex); FillSide(); RequestPreview(); }
                else ShowSide();
            };
            inputs.AddRange(new Control[] { preset, kind, arrange, pixels, fit, size, fps, codec, hardware, speed, nvPreset, audio, tracks, textSize, length, tune, aqMode, passes, refs, bframes, keys,
                crf, cq, kbps, depth, aqStrength, qcomp, maxKbps, nvAq, swap, keep, embed, burn, effects, gpuDecode, fineScale, nvSpatial, nvTemporal });
            foreach (Control c in inputs)
            {
                if (c is ComboBox && c != preset) ((ComboBox)c).SelectedIndexChanged += SideChanged;
                if (c is NumericUpDown) ((NumericUpDown)c).ValueChanged += SideChanged;
                if (c is Slider) ((Slider)c).ValueChanged += SideChanged;
                if (c is CheckBox) ((CheckBox)c).CheckedChanged += SideChanged;
            }
        }

        static bool Is3D(Settings s) { return s.Kind != Kind.Flat; }
        static bool IsMpeg2(Settings s) { return s.Codec == VideoCodec.Mpeg2; }
        static bool IsH264(Settings s) { return s.Codec == VideoCodec.H264; }
        static bool IsNvenc(Settings s) { return s.Nvenc; }
        static bool IsX264(Settings s) { return IsH264(s) && !s.Nvenc; }
        bool IsAdvanced(Settings s) { return advanced; }
        bool IsH264Advanced(Settings s) { return advanced && IsH264(s); }
        bool IsX264Advanced(Settings s) { return advanced && IsX264(s); }
        bool IsNvencAdvanced(Settings s) { return advanced && s.Nvenc; }
        void When(Predicate<Settings> test, Control[] row) { rules.Add(new KeyValuePair<Control[], Predicate<Settings>>(row, test)); }

        NumericUpDown Number(decimal min, decimal max, decimal step, int digits)
        {
            var n = new NumericUpDown { Font = Font, Minimum = min, Maximum = max, Increment = step, DecimalPlaces = digits, Dock = DockStyle.Fill, Margin = new Padding(Px(3), Px(4), 0, Px(4)) };
            n.MouseWheel += delegate(object o, MouseEventArgs e) { ((HandledMouseEventArgs)e).Handled = true; };
            return n;
        }

        ComboBox Combo(params string[] items)
        {
            var c = new ComboBox { Font = Font, DropDownStyle = ComboBoxStyle.DropDownList, Dock = DockStyle.Fill, MaxDropDownItems = 12, Margin = new Padding(Px(3), Px(4), 0, Px(4)) };
            c.Items.AddRange(items);
            // Scrolling the panel must not change a value the pointer happens to be over.
            c.MouseWheel += delegate(object o, MouseEventArgs e) { if (!c.DroppedDown) ((HandledMouseEventArgs)e).Handled = true; };
            return c;
        }

        CheckBox Check(string text) { return new CheckBox { Text = text, AutoSize = true, Margin = new Padding(Px(3), Px(5), 0, Px(5)) }; }

        Label Hint() { return new Label { AutoSize = true, ForeColor = Muted, Margin = new Padding(Px(3), 0, 0, Px(4)), MaximumSize = new Size(Px(290), 0) }; }

        void Section(TableLayoutPanel g, string text)
        {
            var l = new Label { Text = text, AutoSize = true, Font = new Font(Font, FontStyle.Bold), ForeColor = Accent, Margin = new Padding(0, g.RowCount > 1 ? Px(12) : 0, 0, Px(4)) };
            Wide(g, l);
        }

        Control[] Wide(TableLayoutPanel g, Control c)
        {
            int row = g.RowCount++;
            g.Controls.Add(c, 0, row);
            g.SetColumnSpan(c, 2);
            return new[] { c };
        }

        Control[] Row(TableLayoutPanel g, string name, Control c)
        {
            int row = g.RowCount++;
            var l = new Label { Text = name, AutoSize = true, Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft, Margin = new Padding(0),
                MinimumSize = new Size(0, name == "" ? 0 : Px(33)) }; // .NET underestimates the height of a combo box with this font
            g.Controls.Add(l, 0, row); g.Controls.Add(c, 1, row);
            return new Control[] { l, c };
        }

        // ---- settings -------------------------------------------------------------------------------------------

        void FillSide()
        {
            Settings s = config.Settings;
            filling = true;
            kind.SelectedIndex = (int)s.Kind; arrange.SelectedIndex = (int)s.Arrange; pixels.SelectedIndex = (int)s.Pixels; swap.Checked = s.SwapEyes;
            fit.SelectedIndex = (int)s.Fit; size.SelectedIndex = s.Squeezed ? 1 : 0;
            fps.SelectedIndex = Math.Max(0, Array.IndexOf(Settings.FpsValues, s.Fps));
            codec.SelectedIndex = (int)s.Codec; crf.Value = s.Crf; kbps.Value = s.VideoKbps;
            speed.SelectedIndex = Math.Max(0, Array.IndexOf(Settings.Speeds, s.Speed));
            audio.SelectedIndex = (s.AudioMp2 ? Settings.AudioRates.Length : 0) + Math.Max(0, Array.IndexOf(Settings.AudioRates, s.AudioKbps));
            tracks.SelectedIndex = (int)s.Tracks;
            keep.Checked = s.KeepSubtitles; embed.Checked = s.Embed; burn.Checked = s.Burn; effects.Checked = s.Effects; depth.Value = s.Depth;
            textSize.SelectedIndex = Math.Max(0, Array.IndexOf(Settings.TextSizes, s.TextSize));
            hardware.SelectedIndex = (int)s.Encoder; cq.Value = s.Cq; nvPreset.SelectedIndex = s.NvPreset - 1; maxKbps.Value = s.NvMaxKbps; passes.SelectedIndex = s.NvPasses;
            nvSpatial.Checked = s.NvSpatial; nvTemporal.Checked = s.NvTemporal; nvAq.Value = s.NvAq;
            tune.SelectedIndex = Math.Max(0, Array.IndexOf(Settings.Tunes, s.Tune)); aqMode.SelectedIndex = s.AqMode; aqStrength.Value = s.AqStrength / 10m; qcomp.Value = s.Qcomp / 100m;
            refs.SelectedIndex = s.Refs - 1; bframes.SelectedIndex = s.BFrames; keys.SelectedIndex = Math.Max(0, Array.IndexOf(Settings.KeyValues, s.KeySeconds));
            gpuDecode.Checked = s.GpuDecode; fineScale.Checked = s.FineScale;
            length.SelectedIndex = s.LimitSeconds == 0 ? 0 : s.LimitSeconds == 30 ? 1 : 2;
            filling = false;
            ShowSide();
        }

        Settings ReadSide()
        {
            var s = new Settings();
            s.Kind = (Kind)kind.SelectedIndex; s.Arrange = (Arrange)arrange.SelectedIndex; s.Pixels = (PixelShape)pixels.SelectedIndex; s.SwapEyes = swap.Checked;
            s.Fit = (Fit)fit.SelectedIndex; s.Squeezed = size.SelectedIndex == 1;
            s.Fps = Settings.FpsValues[fps.SelectedIndex]; s.Codec = (VideoCodec)codec.SelectedIndex;
            s.Crf = (int)crf.Value; s.VideoKbps = (int)kbps.Value; s.Speed = Settings.Speeds[speed.SelectedIndex];
            s.AudioMp2 = audio.SelectedIndex >= Settings.AudioRates.Length; s.AudioKbps = Settings.AudioRates[audio.SelectedIndex % Settings.AudioRates.Length];
            s.Tracks = (AudioTracks)tracks.SelectedIndex; 
            s.KeepSubtitles = keep.Checked; s.Embed = embed.Checked; s.Burn = burn.Checked; s.Effects = effects.Checked; s.TextSize = Settings.TextSizes[textSize.SelectedIndex]; s.Depth = depth.Value;
            s.Encoder = (VideoEncoder)hardware.SelectedIndex; s.Cq = (int)cq.Value; s.NvPreset = nvPreset.SelectedIndex + 1; s.NvMaxKbps = (int)maxKbps.Value; s.NvPasses = passes.SelectedIndex;
            s.NvSpatial = nvSpatial.Checked; s.NvTemporal = nvTemporal.Checked; s.NvAq = (int)nvAq.Value;
            s.Tune = Settings.Tunes[tune.SelectedIndex]; s.AqMode = aqMode.SelectedIndex; s.AqStrength = (int)Math.Round(aqStrength.Value * 10); s.Qcomp = (int)Math.Round(qcomp.Value * 100);
            s.Refs = refs.SelectedIndex + 1; s.BFrames = bframes.SelectedIndex; s.KeySeconds = Settings.KeyValues[keys.SelectedIndex];
            s.GpuDecode = gpuDecode.Checked; s.FineScale = fineScale.Checked;
            s.LimitSeconds = new[] { 0, 30, 120 }[length.SelectedIndex];
            return s;
        }

        void SideChanged(object sender, EventArgs e)
        {
            if (filling) return;
            // The usual sound format for each video format; it can still be changed afterwards.
            if (sender == codec)
            {
                filling = true;
                audio.SelectedIndex = codec.SelectedIndex == 1 ? Settings.AudioRates.Length : 1;
                filling = false;
            }
            config.Settings = ReadSide();
            ShowSide();
            ShowCode();
            if (Array.IndexOf(new object[] { audio, tracks, length, keep, embed }, sender) < 0) RequestPreview();
            if (sender == kind || sender == arrange || sender == pixels || sender == burn) foreach (Job j in jobs) ShowStatus(j);
        }

        void ShowSide()
        {
            Settings s = ReadSide();
            int p = s.FindPreset();
            filling = true; preset.SelectedIndex = p < 0 ? Settings.PresetCount : p; filling = false;
            string[] notes = {
                T("硬件解码，画质最好。推荐。", "Hardware decoding, best picture. Recommended."),
                T("软件解码用。画面可能跟不上声音。", "For software decoding. Video may lag behind the sound."),
                T("已改动设置。重新选择方案可恢复。", "Settings changed. Pick a preset to go back.") };
            presetNote.Text = notes[p < 0 ? Settings.PresetCount : p];
            encoderNote.ForeColor = s.Nvenc && nvencProblem != null ? Bad : Muted;
            encoderNote.Text = !s.Nvenc ? T("同样画质下文件更小", "Smaller files at the same quality")
                : nvencProblem != null ? T("这台电脑用不了，会自动改用 CPU。", "Not available on this computer, the CPU will be used. ") + NvencReason()
                : T("快很多，同样画质下文件约大一半", "Much faster, files about half as large again at the same quality");
            advancedLink.Text = advanced ? T("收起高级参数", "Hide advanced options") : T("高级参数", "Advanced options");
            side.SuspendLayout();
            foreach (KeyValuePair<Control[], Predicate<Settings>> r in rules) { bool on = r.Value(s); foreach (Control c in r.Key) c.Visible = on; }
            bool free = !CustomActive; // the subtitle script is made from these even for custom code
            foreach (Control c in inputs) c.Enabled = free || c == burn || c == effects || c == textSize;
            if (s.Tracks == AudioTracks.None) audio.Enabled = false;
            if (s.AqMode == 0) aqStrength.Enabled = false;
            if (!s.NvSpatial) nvAq.Enabled = false;
            side.ResumeLayout(true);
        }

        string NvencReason()
        {
            string p = nvencProblem ?? "";
            if (p.IndexOf("API version", StringComparison.OrdinalIgnoreCase) >= 0 || p.IndexOf("driver", StringComparison.OrdinalIgnoreCase) >= 0 && p.IndexOf("load", StringComparison.OrdinalIgnoreCase) < 0) return T("请更新 NVIDIA 驱动。", "Please update the NVIDIA driver.");
            if (p.IndexOf("Cannot load", StringComparison.OrdinalIgnoreCase) >= 0 || p.IndexOf("No capable", StringComparison.OrdinalIgnoreCase) >= 0) return T("没有找到 NVIDIA 显卡。", "No NVIDIA card was found.");
            return p;
        }

        // Null = next to each source.
        string OutputFolder() { return config.OutputTo == OutputTo.App ? Application.StartupPath : config.OutputTo == OutputTo.Folder ? config.OutputFolder : null; }

        void ShowOutput()
        {
            outputText.Text = T("输出到：", "Output: ") + (OutputFolder() ?? T("与原视频相同的文件夹", "same folder as the source"));
            openButton.Visible = OutputFolder() != null;
        }

        // ---- ffmpeg ---------------------------------------------------------------------------------------------

        void SetFfmpeg(string path)
        {
            ffmpeg = path;
            ffmpegProblem = path == null ? "" : null;
            ShowBanner(); UpdateButtons();
            if (path == null) return;
            ThreadPool.QueueUserWorkItem(delegate
            {
                string problem = Ffmpeg.Check(path), card = problem == null ? Ffmpeg.CheckNvenc(path) : null;
                Ui(delegate
                {
                    if (ffmpeg != path) return;
                    nvencProblem = card; ShowSide(); ShowCode();
                    if (problem == null) return;
                    ffmpeg = null;
                    ffmpegProblem = problem;
                    ShowBanner(); UpdateButtons();
                });
            });
            foreach (Job j in jobs) if (j.Info == null && !toProbe.Contains(j)) { SetState(j, State.Reading, ""); toProbe.Enqueue(j); }
            ProbeNext();
        }

        void ShowBanner()
        {
            banner.Visible = ffmpegProblem != null;
            bannerText.Text = string.IsNullOrEmpty(ffmpegProblem) ? T("没有找到 ffmpeg。把 ffmpeg.exe 放到本程序旁边，或手动选择。", "ffmpeg was not found. Put ffmpeg.exe next to this program, or choose it.")
                : T("这个 ffmpeg 不能用：", "This ffmpeg cannot be used: ") + ffmpegProblem;
        }

        void BrowseFfmpeg()
        {
            using (var d = new OpenFileDialog { Filter = "ffmpeg.exe|ffmpeg.exe|*.exe|*.exe" })
                if (d.ShowDialog(this) == DialogResult.OK) { config.Ffmpeg = d.FileName; config.Save(); SetFfmpeg(d.FileName); }
        }

        // ---- queue ----------------------------------------------------------------------------------------------

        void Browse()
        {
            using (var d = new OpenFileDialog { Multiselect = true, Filter = T("视频", "Video") + "|*" + string.Join(";*", VideoTypes) + "|" + T("所有文件", "All files") + "|*.*" })
                if (d.ShowDialog(this) == DialogResult.OK) AddPaths(d.FileNames);
        }

        void BrowseOutput()
        {
            string[] d = FolderDialog.Show(this, T("转换后的文件放在哪里？", "Where should converted files go?"), OutputFolder() ?? "", false);
            if (d.Length > 0) { config.OutputTo = OutputTo.Folder; config.OutputFolder = d[0]; ShowOutput(); }
        }

        static bool Writable(string folder)
        {
            try { using (new FileStream(System.IO.Path.Combine(folder, "topos " + Guid.NewGuid().ToString("N") + ".tmp"), FileMode.CreateNew, FileAccess.Write, FileShare.None, 1, FileOptions.DeleteOnClose)) return true; }
            catch (Exception) { return false; }
        }

        void AddPaths(string[] paths)
        {
            if (paths == null) return;
            var files = new List<string>(); var texts = new List<string>();
            string results = OutputFolder();
            foreach (string p in paths)
            {
                if (Directory.Exists(p)) AddFolder(p, files, results, 0);
                else if (File.Exists(p)) (SubtitleFile.IsSubtitle(p) ? texts : files).Add(System.IO.Path.GetFullPath(p));
            }
            bool first = jobs.Count == 0;
            foreach (string f in files)
            {
                if (jobs.Exists(delegate(Job x) { return string.Equals(x.Path, f, StringComparison.OrdinalIgnoreCase); })) continue;
                var j = new Job { Path = f };
                jobs.Add(j); list.Items.Add(NewRow(j)); toProbe.Enqueue(j);
            }
            SizeColumns();
            if (first && list.Items.Count > 0) { list.Items[0].Selected = true; list.Items[0].Focused = true; }
            foreach (string t in texts)
            {
                Job j = jobs.Find(delegate(Job x) { return SubtitleFile.Belongs(t, x.Path); }) ?? (jobs.Count == 1 ? jobs[0] : list.SelectedItems.Count == 1 ? Selected() : null);
                if (j != null && j != current) Choose(j, t);
            }
            if (texts.Count > 0) { RefreshSubtitles(); RequestPreview(); }
            UpdateButtons(); ProbeNext();
        }

        static void AddFolder(string folder, List<string> files, string results, int level)
        {
            try
            {
                string[] inside = Directory.GetFiles(folder);
                Array.Sort(inside, StringComparer.CurrentCultureIgnoreCase);
                foreach (string f in inside)
                {
                    if (Array.IndexOf(VideoTypes, System.IO.Path.GetExtension(f).ToLowerInvariant()) < 0) continue;
                    // Results of an earlier run lie next to their source. They are not new films.
                    var own = System.Text.RegularExpressions.Regex.Match(System.IO.Path.GetFileName(f), @"^(.+)_(?:(?:h264|mpeg2)(?:_test)?|custom)(?: \(\d+\))?\.mkv$");
                    if (own.Success && results != null && string.Equals(System.IO.Path.GetFullPath(folder).TrimEnd('\\'), results.TrimEnd('\\'), StringComparison.OrdinalIgnoreCase)) continue;
                    if (own.Success && Array.Exists(inside, delegate(string x) { return x != f && string.Equals(System.IO.Path.GetFileNameWithoutExtension(x), own.Groups[1].Value, StringComparison.OrdinalIgnoreCase)
                        && Array.IndexOf(VideoTypes, System.IO.Path.GetExtension(x).ToLowerInvariant()) >= 0; })) continue;
                    files.Add(f);
                }
                if (level < 8) foreach (string d in Directory.GetDirectories(folder))
                    if ((File.GetAttributes(d) & (FileAttributes.ReparsePoint | FileAttributes.System)) == 0) AddFolder(d, files, results, level + 1);
            }
            catch (Exception) { } // folders without permission
        }

        void BrowseSubtitle()
        {
            Job j = Selected();
            if (j == null) return;
            using (var d = new OpenFileDialog { Filter = T("字幕", "Subtitles") + "|*.srt;*.ass;*.ssa", InitialDirectory = System.IO.Path.GetDirectoryName(j.Path) })
                if (d.ShowDialog(this) == DialogResult.OK) { Choose(j, d.FileName); RefreshSubtitles(); RequestPreview(); }
        }

        void Choose(Job j, string subtitle)
        {
            j.Chosen = subtitle;
            if (shownJob == j) shownJob = null; // look for a moment with a line again
            if (j.State == State.Done) SetState(j, State.Ready, ""); // so that Start converts it again
            UpdateButtons();
        }

        // Subtitle files may be added, renamed or removed while this window is open.
        void RefreshSubtitles()
        {
            if (refreshing || jobs.Count == 0) return;
            refreshing = true;
            Job[] all = jobs.ToArray();
            ThreadPool.QueueUserWorkItem(delegate
            {
                var found = new SubtitleFile[all.Length];
                for (int i = 0; i < all.Length; i++) found[i] = SubtitleFile.Find(all[i].Path, all[i].Chosen);
                Ui(delegate
                {
                    refreshing = false;
                    for (int i = 0; i < all.Length; i++)
                    {
                        Job j = all[i];
                        string path = found[i] == null ? null : found[i].Path;
                        if (j.Subtitle == path || j.State == State.Done) continue;
                        j.Subtitle = path; j.Soft = path == null ? null : found[i].Soft;
                        ShowStatus(j);
                        if (j == Selected()) { if (j.At < 0) shownJob = null; ShowCode(); RequestPreview(); }
                    }
                });
            });
        }

        void ProbeNext()
        {
            if (probing || ffmpeg == null || toProbe.Count == 0) return;
            Job j = toProbe.Dequeue();
            if (!jobs.Contains(j)) { ProbeNext(); return; }
            probing = true;
            string exe = ffmpeg;
            ThreadPool.QueueUserWorkItem(delegate
            {
                SourceInfo info;
                SubtitleFile text = SubtitleFile.Find(j.Path, j.Chosen);
                try { info = SourceInfo.Probe(exe, j.Path, null); }
                catch (Exception e) { info = new SourceInfo { Error = e.Message }; }
                Ui(delegate
                {
                    probing = false;
                    j.Info = info; j.Subtitle = text == null ? null : text.Path; j.Soft = text == null ? null : text.Soft;
                    SetState(j, info.Error == null ? State.Ready : State.Unreadable, info.Error ?? "");
                    ListViewItem row = RowOf(j);
                    if (row != null && row.Selected) { ShowCode(); RequestPreview(); }
                    UpdateButtons(); ProbeNext();
                    if (running && current == null) RunNext();
                });
            });
        }

        ListViewItem NewRow(Job j)
        {
            var i = new ListViewItem(System.IO.Path.GetFileName(j.Path)) { Tag = j, ToolTipText = Tip(j) };
            i.SubItems.Add(Describe(j)); i.SubItems.Add(SubtitleText(j)); i.SubItems.Add(StatusText(j));
            return i;
        }

        void Relist()
        {
            list.BeginUpdate(); list.Items.Clear();
            foreach (Job j in jobs) list.Items.Add(NewRow(j));
            if (list.Items.Count > 0) list.Items[0].Selected = true;
            list.EndUpdate();
            SizeColumns();
            UpdateButtons(); ShowCode(); RequestPreview();
        }

        void RemoveSelected()
        {
            List<Job> gone = SelectedJobs();
            if (gone.Count == 0) return;
            jobs.RemoveAll(delegate(Job j) { return j != current && gone.Contains(j); });
            Relist();
        }

        Job Selected() { return list.SelectedItems.Count == 0 ? null : (Job)list.SelectedItems[0].Tag; }
        List<Job> SelectedJobs() { var r = new List<Job>(); foreach (ListViewItem i in list.SelectedItems) r.Add((Job)i.Tag); return r; }
        ListViewItem RowOf(Job j) { foreach (ListViewItem i in list.Items) if (i.Tag == j) return i; return null; }

        string Describe(Job j)
        {
            if (j.Info == null || j.Info.Error != null) return "";
            SourceInfo s = j.Info;
            EyeView v = s.Resolve(config.Settings);
            string type = !v.Stereo ? "2D" : (v.TopBottom ? T("3D 上下", "3D TB") : T("3D 左右", "3D SBS")) + (v.Half ? T("半宽", " half") : "");
            if (v.TopBottom && v.Half) type = T("3D 上下半高", "3D TB half");
            return type + " · " + s.Width + "×" + s.Height + (s.Hdr ? " HDR" : "") + (s.Fps != "" ? " · " + s.Fps + " fps" : "") + (s.Duration > 0 ? " · " + Clock(s.Duration) : "");
        }

        string SubtitleText(Job j)
        {
            if (j.Info == null) return "";
            return j.Subtitle == null ? T("无", "none") : System.IO.Path.GetExtension(j.Subtitle).TrimStart('.').ToUpperInvariant();
        }

        string Tip(Job j)
        {
            string tip = j.Path;
            if (j.Info != null && j.Info.Error == null)
            {
                SourceInfo s = j.Info;
                string why = "";
                int alike = (int)Math.Round(Math.Max(s.SideScore, s.TopScore) * 100);
                switch (s.Why)
                {
                    case Why.Content: why = s.Stereo ? T("两半画面相似度 " + alike + "%", "halves are " + alike + "% alike") : T("两半画面不同", "halves differ"); break;
                    case Why.Tag: why = T("文件里有 3D 标记", "the file is tagged as 3D"); break;
                    case Why.Name: why = T("根据文件名", "from the file name"); break;
                    case Why.Shape: why = T("根据画面形状", "from the picture's shape"); break;
                    case Why.Unclear: why = T("没有把握，请看预览", "not certain, check the preview"); break;
                }
                tip += "\n" + T("自动判定：", "Detected: ") + (s.Stereo ? "3D" : "2D") + T("，", ", ") + why;
            }
            if (j.Subtitle != null) tip += "\n" + T("外挂字幕：", "External subtitles: ") + System.IO.Path.GetFileName(j.Subtitle);
            return tip + (j.Message != "" ? "\n" + StatusText(j) : "");
        }

        static string Clock(double seconds)
        {
            var t = TimeSpan.FromSeconds(Math.Round(seconds));
            return t.TotalHours >= 1 ? (int)t.TotalHours + t.ToString(@"\:mm\:ss") : t.ToString(@"m\:ss");
        }

        string StatusText(Job j)
        {
            switch (j.State)
            {
                case State.Reading: return ffmpeg == null ? T("等待 ffmpeg", "Waiting for ffmpeg") : T("读取中", "Reading");
                case State.Ready: return T("待转换", "Ready")
                    + (j.Info.DolbyVision5 ? T(" · 颜色会不准 (杜比视界 5)", " · colours will be off (Dolby Vision 5)") : j.Info.Why == Why.Unclear && config.Settings.Kind == Kind.Auto ? T(" · 请看预览确认", " · check the preview") : "");
                case State.Unreadable: return j.Message == SourceInfo.NoVideo ? T("没有视频画面", "No video in this file") : T("无法读取：", "Cannot read: ") + j.Message;
                case State.Running:
                    if (j.Progress < 0) return T("转换中", "Converting");
                    return (j.Progress * 100).ToString("0") + "%" + (j.Eta >= 0 ? T(" · 剩余 ", " · left ") + Clock(j.Eta) : "");
                case State.Done: return T("完成", "Done") + " · " + j.Message;
                case State.Failed: return T("失败：", "Failed: ") + j.Message;
                default: return T("已停止", "Stopped");
            }
        }

        void SetState(Job j, State s, string message)
        {
            j.State = s; j.Message = message; j.Progress = -1; j.Eta = -1;
            ShowStatus(j);
        }

        void ShowStatus(Job j)
        {
            ListViewItem row = RowOf(j);
            if (row == null) return;
            string[] texts = { Describe(j), SubtitleText(j), StatusText(j) };
            for (int i = 0; i < 3; i++) if (row.SubItems[i + 1].Text != texts[i]) row.SubItems[i + 1].Text = texts[i];
            row.ToolTipText = Tip(j);
        }

        void UpdateButtons()
        {
            bool any = false;
            foreach (Job j in jobs) if (j.Info != null && j.Info.Error == null || j.State == State.Reading) any = true;
            start.Enabled = !running && ffmpeg != null && any;
            start.BackColor = start.Enabled ? Accent : Color.FromArgb(188, 196, 206);
            start.FlatAppearance.BorderColor = start.BackColor;
            stop.Visible = running; stop.Enabled = !stopping;
            removeButton.Enabled = list.SelectedItems.Count > 0; clearButton.Enabled = jobs.Count > 0;
            side.Enabled = defaultsButton.Enabled = languageBox.Enabled = folderButton.Enabled = !running;
            ShowCodeState();
            int done = 0;
            foreach (Job j in jobs) if (j.State == State.Done) done++;
            overall.Text = running || done > 0 ? T("完成 ", "Done ") + done + " / " + jobs.Count : "";
        }

        // ---- converting -----------------------------------------------------------------------------------------

        void SaveConfig() { config.Settings = ReadSide(); config.Custom = CustomActive ? custom : null; config.Save(); }

        void StartAll()
        {
            if (CustomActive && CodeProblem() != null) { MessageBox.Show(this, CodeProblem(), Text, MessageBoxButtons.OK, MessageBoxIcon.Information); codeBox.Focus(); return; }
            string folder = OutputFolder();
            if (folder != null && config.OutputTo == OutputTo.Folder) try { Directory.CreateDirectory(folder); } catch (Exception) { }
            if (folder != null && !Writable(folder))
            {
                MessageBox.Show(this, T("不能往这个文件夹里写文件，请换一个输出位置：\n", "Files cannot be written to this folder, please choose another one:\n") + folder, Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            SaveConfig();
            // Stopped and failed rows are tried again. Finished ones only when nothing else is left.
            bool pending = jobs.Exists(delegate(Job j) { return j.State != State.Done && j.State != State.Unreadable; });
            foreach (Job j in jobs)
                if (j.State == State.Failed || j.State == State.Stopped || (!pending && j.State == State.Done)) SetState(j, State.Ready, "");
            running = true; stopping = false;
            SetThreadExecutionState(0x80000001); // keep the computer awake
            RunNext();
        }

        void RunNext()
        {
            Job j = stopping ? null : jobs.Find(delegate(Job x) { return x.State == State.Ready; });
            if (j == null)
            {
                if (!stopping && jobs.Exists(delegate(Job x) { return x.State == State.Reading; })) { UpdateButtons(); return; } // continued by ProbeNext
                running = stopping = false;
                SetThreadExecutionState(0x80000000);
                UpdateButtons();
                return;
            }
            current = j;
            SetState(j, State.Running, "");
            UpdateButtons();
            Settings s = config.Settings.Clone();
            string exe = ffmpeg, output = Command.OutputPath(j.Path, OutputFolder(), s, CustomActive);
            CustomCode code = CustomActive ? new CustomCode { Text = custom.Text, Filter = custom.Filter, Maps = custom.Maps } : null;
            var work = encoder = new Encoder();
            var thread = new Thread(delegate()
            {
                string error = work.Encode(exe, j.Path, output, j.Chosen, j.Info, s, code, delegate(double p, double eta)
                {
                    Ui(delegate { if (j.State != State.Running) return; j.Progress = p; j.Eta = eta; ShowStatus(j); });
                });
                Ui(delegate
                {
                    lock (work.Log) j.Log = work.Log.ToString();
                    current = null; encoder = null;
                    if (work.Cancelled) SetState(j, State.Stopped, "");
                    else if (error != null) SetState(j, State.Failed, error);
                    else
                    {
                        j.Output = output; j.Subtitle = work.Used;
                        SetState(j, State.Done, (new FileInfo(output).Length / 1048576.0).ToString("0.0") + " MB" + Remarks(work.Notes));
                    }
                    RunNext();
                });
            });
            thread.IsBackground = true;
            encodeThread = thread;
            thread.Start();
        }

        string Remarks(Note n)
        {
            string s = "";
            if ((n & Note.Short) != 0) s += T(" · 比片源短，片源可能损坏", " · shorter than the source, which may be damaged");
            if ((n & Note.EmbeddedLost) != 0) s += T(" · 内嵌字幕没能保留", " · embedded subtitles were lost");
            if ((n & Note.NoSubtitleFile) != 0) s += T(" · 指定的字幕读不了，没有使用", " · the chosen subtitles could not be read");
            if ((n & Note.Beside) != 0) s += T(" · 同名字幕在旁边", " · subtitles next to it");
            if ((n & Note.BesideFailed) != 0) s += T(" · 字幕没能复制过去", " · the subtitles could not be copied");
            if ((n & Note.PlainText) != 0) s += T(" · 字幕本来就是 3D 排版，已按无特效烧录", " · subtitles were already laid out for 3D, burnt in as plain text");
            if ((n & Note.CpuUsed) != 0) s += T(" · 显卡没能编码，用了 CPU", " · the card could not encode this, the CPU did");
            if ((n & Note.SafeMode) != 0) s += T(" · 用了兼容模式，请检查颜色", " · compatibility mode was used, check the colours");
            return s;
        }

        void StopAll()
        {
            if (!running) return;
            stopping = true;
            if (encoder != null) encoder.Cancel(); else RunNext();
            UpdateButtons();
        }

        void Ui(Action a)
        {
            try { if (IsHandleCreated && !IsDisposed) BeginInvoke(a); } catch (InvalidOperationException) { }
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (running && e.CloseReason == CloseReason.UserClosing && MessageBox.Show(this, T("还在转换。停止并退出？", "Still converting. Stop and exit?"),
                Text, MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK) { e.Cancel = true; base.OnFormClosing(e); return; }
            SaveConfig();
            if (big != null) big.Close();
            Ffmpeg.Kill(previewProcess);
            if (encoder != null)
            {
                encoder.Cancel();
                if (encodeThread != null) encodeThread.Join(3000); // lets it remove the unfinished file
            }
            base.OnFormClosing(e);
        }

        // ---- opening things -------------------------------------------------------------------------------------

        static void Open(string target) { try { Process.Start(target); } catch (Exception) { } }

        void Reveal(Job j)
        {
            if (j.Output != null && File.Exists(j.Output)) try { Process.Start("explorer.exe", "/select,\"" + j.Output + "\""); } catch (Exception) { }
        }

        void ShowLog(Job j)
        {
            var f = new Form { Text = System.IO.Path.GetFileName(j.Path), Size = new Size(Px(820), Px(520)), StartPosition = FormStartPosition.CenterParent, Font = Font, Icon = Icon, ShowInTaskbar = false };
            var box = new TextBox { Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Both, WordWrap = false, Dock = DockStyle.Fill, BackColor = Color.White, Text = j.Log, Font = new Font("Consolas", Font.SizeInPoints) };
            f.Controls.Add(box);
            box.Select(box.TextLength, 0);
            f.Shown += delegate { box.ScrollToCaret(); };
            f.FormClosed += delegate { f.Dispose(); };
            f.Show(this);
        }

        // ---- preview --------------------------------------------------------------------------------------------

        void RequestPreview()
        {
            Job j = Selected();
            bool ok = j != null && j.Info != null && j.Info.Error == null;
            scrubber.Duration = ok ? j.Info.Duration : 0;
            double fps;
            if (ok && double.TryParse(j.Info.Fps, NumberStyles.Float, CultureInfo.InvariantCulture, out fps) && fps > 1) scrubber.Frame = 1 / fps;
            if (ok && !scrubber.Dragging) scrubber.Time = shownJob == j && shownFor == StartOf(j) ? shownAt : StartOf(j);
            scrubber.Enabled = ok && j.Info.Duration > 0;
            previewTimer.Stop(); previewTimer.Interval = 300; previewTimer.Start();
        }

        static double StartOf(Job j) { return j.At >= 0 ? j.At : j.Info.Duration > 2 ? j.Info.Duration * 0.3 : 0; }

        // First the picture at the slider, not encoded, as fast as they come. Then, with "encode", two seconds around that very frame
        // go through the real command, and the same frame from the result takes its place.
        void RenderPreview(bool encode)
        {
            Job j = Selected();
            if (previewBusy)
            {
                previewWanted = encode; previewAgain = true;
                // A picture on the way is worth waiting for while the slider moves, but not once it has stopped somewhere else.
                if (previewEncoding || j != busyJob || encode && StartOf(j) != busyFor) Ffmpeg.Kill(previewProcess);
                return;
            }
            if (j == null || j.Info == null || j.Info.Error != null || ffmpeg == null) { shownJob = null; SetPreview(null, null, 0, ""); return; }
            if (CustomActive && CodeProblem() != null) { shownJob = null; SetPreview(null, null, 0, CodeProblem()); return; }
            Settings s = ReadSide();
            string exe = ffmpeg, chosen = j.Chosen;
            bool compare = big != null, picked = j.At >= 0;
            CustomCode code = CustomActive ? new CustomCode { Text = custom.Text, Filter = custom.Filter, Maps = custom.Maps } : null;
            double asked = StartOf(j), end = j.Info.Duration, frame = Math.Max(1 / 120.0, scrubber.Frame);
            bool known = shownJob == j && shownFor == asked; // the frame is on screen already
            double at = known ? shownAt : asked;
            bool glance = picked && !known;
            if (!glance && !encode) return;
            previewBusy = true; previewEncoding = false; busyJob = j; busyFor = asked;
            bool large = s.GpuDecode && (long)j.Info.Width * j.Info.Height > 1920 * 1200; // for smaller films starting the card takes longer than it saves
            if (!glance || j.Slow) { previewNote = glance ? T("正在读取这一帧", "Reading this frame") : T("正在编码这一段", "Encoding this part"); Redraw(); }
            Action<Process> started = delegate(Process p) { previewProcess = p; if (previewEncoding && previewAgain) Ffmpeg.Kill(p); };
            ThreadPool.QueueUserWorkItem(delegate
            {
                string error = "", folder = null;
                bool stereo = j.Info.Resolve(s).Stereo, done = false;
                try
                {
                    folder = Ffmpeg.NewFolder();
                    string png = System.IO.Path.Combine(folder, "preview.png"), clip = System.IO.Path.Combine(folder, "clip.mkv"), text = null;
                    SubtitleFile subtitle = s.Burn || code != null ? SubtitleFile.Find(j.Path, chosen) : null;
                    if (subtitle != null && s.Burn)
                    {
                        subtitle.Write(folder, s.Effects, s.TextSize, stereo);
                        text = SubtitleFile.ScriptName;
                        if (!picked && !known) at = subtitle.MomentNear(at, end); // show a line if there is one
                    }
                    if (end > 0) at = Math.Max(0, Math.Min(at, end - 0.2));
                    var commands = new List<List<string>>();
                    if (code != null) { commands.Add(code.For(Command.Build(j.Info, s, text, null, false))); SubtitleFile.Provide(folder, commands[0], subtitle, s, stereo); }
                    else foreach (Try t in Command.Tries(j.Info, s)) commands.Add(Command.Build(j.Info, t.Settings, text, null, t.Safe).Args());
                    int exit;
                    string log;

                    if (glance)
                    {
                        Image quick = null;
                        bool tried = false; // one try is always made, or a steady drag would never show anything
                        for (int i = 0; i < commands.Count * 3 && quick == null && !(tried && previewAgain); i++)
                        {
                            if (i % 3 == 0 && !large) continue;
                            tried = true;
                            bool precise = i % 3 < 2; // the last frames of a damaged film may only be reached the other way
                            var watch = Stopwatch.StartNew();
                            log = Ffmpeg.Capture(exe, Code.Glance(commands[i / 3], j.Path, png, at, frame, precise, i % 3 == 0), folder, started, out exit);
                            quick = LoadImage(png);
                            if (quick == null) { if (error == "") error = Ffmpeg.LastError(log); continue; }
                            j.Slow = watch.ElapsedMilliseconds > 450;
                            double real = Code.TimeOf(log, at, frame, precise);
                            if (real >= 0) at = real;
                        }
                        if (quick != null)
                        {
                            error = ""; done = true;
                            double time = at;
                            File.Delete(png);
                            Ui(delegate { Publish(j, asked, time, quick, null, 0, stereo, s, code); });
                        }
                    }

                    if (encode && !previewAgain)
                    {
                        previewEncoding = true;
                        Image image = null, before = null;
                        int rate = 0;
                        double inside, from = Code.ClipStart(at, frame, out inside), length = Math.Min(2, end > 0 ? Math.Max(0.5, end - from) : 2);
                        for (int i = 0; i < commands.Count && image == null && !previewAgain; i++)
                        {
                            log = Ffmpeg.Capture(exe, Code.Clip(commands[i], j.Path, clip, from, length), folder, started, out exit);
                            if (exit == 0 && File.Exists(clip))
                            {
                                rate = Math.Max(1, (int)(new FileInfo(clip).Length * 8 / 1000 / length));
                                log = Ffmpeg.Capture(exe, Code.Still(clip, png, inside), folder, started, out exit);
                                // The end of a film may be shorter than its file says.
                                if (exit == 0 && !File.Exists(png)) log = Ffmpeg.Capture(exe, Code.Still(clip, png, 0), folder, started, out exit);
                            }
                            image = LoadImage(png);
                            if (image == null) { if (error == "") error = Ffmpeg.LastError(log); continue; }
                            if (!compare || previewAgain) continue;
                            string raw = System.IO.Path.Combine(folder, "raw.mkv"), rawPng = System.IO.Path.Combine(folder, "raw.png");
                            Ffmpeg.Capture(exe, Code.Uncompressed(commands[i], j.Path, raw, from, inside + 0.2), folder, started, out exit);
                            if (File.Exists(raw)) Ffmpeg.Capture(exe, Code.Still(raw, rawPng, inside), folder, started, out exit);
                            before = LoadImage(rawPng);
                        }
                        if (image != null) { error = ""; done = true; double time = at; Ui(delegate { Publish(j, asked, time, image, before, rate, stereo, s, code); }); }
                        else done = false;
                    }
                }
                catch (Exception e) { error = e.Message; done = false; }
                if (folder != null) Ffmpeg.RemoveFolder(folder);
                Ui(delegate
                {
                    previewBusy = previewEncoding = false; previewProcess = null;
                    bool again = previewAgain;
                    previewAgain = false;
                    if (again) { RenderPreview(previewWanted); return; }
                    if (!done && Selected() == j) { shownJob = null; SetPreview(null, null, 0, error); }
                });
            });
        }

        void Publish(Job j, double asked, double time, Image image, Image before, int rate, bool stereo, Settings s, CustomCode code)
        {
            if (Selected() != j) { image.Dispose(); if (before != null) before.Dispose(); return; }
            previewSqueezed = stereo && (code == null ? s.Squeezed : code.Text.Contains("setsar=2"));
            previewStereo = code == null ? stereo : previewSqueezed || image.Width > image.Height * 2; // an edited command may make something else
            shownJob = j; shownFor = asked; shownAt = time;
            // The slider settles on the frame that is shown, unless it has moved on.
            if (!scrubber.Dragging && StartOf(j) == asked)
            {
                if (j.At >= 0) { j.At = time; shownFor = time; }
                scrubber.Time = time;
            }
            SetPreview(image, before, rate, "");
        }

        static Image LoadImage(string file)
        {
            if (!File.Exists(file)) return null;
            try { using (var m = new MemoryStream(File.ReadAllBytes(file))) using (Image raw = Image.FromStream(m)) return new Bitmap(raw); }
            catch (Exception) { return null; }
        }

        void SetPreview(Image image, Image before, int rate, string note)
        {
            if (preview != null) preview.Dispose();
            if (plain != null) plain.Dispose();
            preview = image; plain = before; previewKbps = rate; previewNote = note;
            Redraw();
        }

        void Redraw() { canvas.Invalidate(); if (big != null) big.Invalidate(true); }

        string Caption()
        {
            if (previewNote != "") return previewNote;
            if (preview == null) return "";
            if (previewKbps == 0) return scrubber.Dragging ? T("编码前，松开后编码这一帧", "Not encoded yet, let go to encode this frame") : T("编码前，正在编码这一帧", "Not encoded yet, encoding this frame");
            return T("编码后的真实画面 · 这一段约 ", "Real encoder output · about ") + (previewKbps / 1000.0).ToString("0.0") + T(" Mbps", " Mbps here");
        }

        void DrawPreview(object sender, PaintEventArgs e)
        {
            int caption = Px(26), top = Px(8) + caption;
            string title = Caption();
            if (title != "" || preview != null) title = T("预览 · ", "Preview · ") + title;
            TextRenderer.DrawText(e.Graphics, title, Font, new Rectangle(0, Px(8), canvas.Width, caption), Muted, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix);
            var area = new Rectangle(0, top, canvas.Width, canvas.Height - top);
            if (preview != null) { PaintPicture(e.Graphics, area, preview, false); return; }
            Rectangle box = Screen3ds(area, false);
            using (var p = new Pen(Line)) e.Graphics.DrawRectangle(p, box);
            TextRenderer.DrawText(e.Graphics, jobs.Count == 0 ? T("把视频或文件夹拖到窗口里", "Drop videos or a folder onto this window") : "", Font, box, Muted, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
        }

        Rectangle Screen3ds(Rectangle area, bool centre)
        {
            int units = previewStereo ? 800 : 400;
            float scale = Math.Min((area.Width - 1) / (float)units, (area.Height - 1) / 240f);
            int w = (int)(units * scale), h = (int)(240 * scale);
            return new Rectangle(area.X + (centre ? (area.Width - w) / 2 : 0), area.Y + (centre ? (area.Height - h) / 2 : 0), w, h);
        }

        void PaintPicture(Graphics g, Rectangle area, Image picture, bool centre)
        {
            Rectangle box = Screen3ds(area, centre);
            // Narrow sources have fewer columns. 400x240 side-by-side pixels are twice as wide.
            float wide = Math.Min(box.Width, (float)box.Height * picture.Width / picture.Height * (previewSqueezed ? 2 : 1));
            g.FillRectangle(Brushes.Black, box);
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            g.DrawImage(picture, box.X + (box.Width - wide) / 2, box.Y, wide, box.Height);
        }

        // A large window to judge the quality. Follows the slider and the settings while it is open.
        void ShowBig()
        {
            if (big != null) { big.Activate(); return; }
            if (preview == null) return;
            Rectangle area = Screen.FromControl(this).WorkingArea;
            int times = 2;
            while (times > 1 && 800 * times > area.Width * 9 / 10) times--;
            big = new Form { Text = T("预览", "Preview"), Icon = Icon, Font = Font, BackColor = Color.Black, ClientSize = new Size(800 * times, 240 * times + Px(34)), StartPosition = FormStartPosition.CenterParent, ShowInTaskbar = false, KeyPreview = true, Cursor = Cursors.Hand };
            typeof(Form).GetProperty("DoubleBuffered", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(big, true, null);
            big.Resize += delegate { big.Invalidate(); };
            big.Paint += delegate(object o, PaintEventArgs e)
            {
                var foot = new Rectangle(Px(12), big.ClientSize.Height - Px(34), big.ClientSize.Width - Px(24), Px(34));
                if (preview != null) PaintPicture(e.Graphics, new Rectangle(0, 0, big.ClientSize.Width, foot.Y), holding && plain != null ? plain : preview, true);
                string text = holding && plain != null ? T("编码前", "Before encoding") : Caption() + (plain != null ? T(" · 按住鼠标看编码前", " · hold the mouse button to see it before encoding") : "");
                TextRenderer.DrawText(e.Graphics, text, Font, foot, Color.Silver, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
            };
            big.MouseDown += delegate { holding = true; big.Invalidate(); };
            big.MouseUp += delegate { holding = false; big.Invalidate(); };
            big.KeyDown += delegate(object o, KeyEventArgs e) { if (e.KeyCode == Keys.Escape) big.Close(); };
            big.FormClosed += delegate { big.Dispose(); big = null; holding = false; };
            big.Show(this);
            RequestPreview(); // once more, now with the picture before encoding
        }

        // ---- list drawing ---------------------------------------------------------------------------------------

        void SizeColumns()
        {
            if (list.IsDisposed || list.Columns.Count < 4) return; // a delayed call can arrive after closing
            int w = list.Width, n = list.Items.Count;
            if (w < 50) return;
            if ((n + 2) * (list.SmallImageList.ImageSize.Height + 1) + Px(4) > list.Height) w -= SystemInformation.VerticalScrollBarWidth;
            int source = Math.Min(Px(270), w * 2 / 5), burned = Px(76), status = Math.Min(Px(170), w / 4);
            int[] widths = { w - source - burned - status, source, burned, status };
            list.Columns[3].Width = widths[3] - 1; // a change makes Windows work out the scroll bars again
            for (int i = 0; i < 4; i++) if (list.Columns[i].Width > widths[i]) list.Columns[i].Width = widths[i]; // shrink first: no scroll bar
            for (int i = 0; i < 4; i++) list.Columns[i].Width = widths[i];
        }

        void DrawHeader(object sender, DrawListViewColumnHeaderEventArgs e)
        {
            using (var b = new SolidBrush(Color.White)) e.Graphics.FillRectangle(b, e.Bounds);
            using (var p = new Pen(Line)) e.Graphics.DrawLine(p, e.Bounds.Left, e.Bounds.Bottom - 1, e.Bounds.Right, e.Bounds.Bottom - 1);
            TextRenderer.DrawText(e.Graphics, e.Header.Text, Font, Inset(e.Bounds), Muted, TextFormatFlags.Left | TextFormatFlags.VerticalCenter);
        }

        Rectangle Inset(Rectangle r) { return new Rectangle(r.X + Px(8), r.Y, Math.Max(0, r.Width - Px(12)), r.Height); }

        void DrawCell(object sender, DrawListViewSubItemEventArgs e)
        {
            var j = (Job)e.Item.Tag;
            Rectangle r = e.Bounds;
            if (e.ColumnIndex == 0) r.Width = list.Columns[0].Width;
            using (var b = new SolidBrush(e.Item.Selected ? Picked : Color.White)) e.Graphics.FillRectangle(b, r);
            Color color = e.ColumnIndex == 0 ? Ink : Muted;
            if (e.ColumnIndex == 3)
            {
                if (j.State == State.Failed || j.State == State.Unreadable) color = Bad;
                if (j.State == State.Done || j.State == State.Running) color = Accent;
                if (j.State == State.Running && j.Progress >= 0)
                {
                    Rectangle t = Inset(r); t.Y = r.Bottom - Px(5); t.Height = Math.Max(2, Px(2));
                    using (var b = new SolidBrush(Line)) e.Graphics.FillRectangle(b, t);
                    t.Width = (int)(t.Width * j.Progress);
                    using (var b = new SolidBrush(Accent)) e.Graphics.FillRectangle(b, t);
                }
            }
            TextRenderer.DrawText(e.Graphics, e.SubItem.Text, Font, Inset(r), color, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix);
        }
    }
}
