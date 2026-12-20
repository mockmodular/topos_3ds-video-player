// Operates the real window from inside the process and saves pictures of it. No mouse or focus needed.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Text;
using System.Windows.Forms;
using Topos;

static class UiTest
{
    static MainForm form;
    static string shots;
    static int wrong;
    static T Get<T>(string name) { return (T)typeof(MainForm).GetField(name, BindingFlags.Instance | BindingFlags.NonPublic).GetValue(form); }
    static void Call(string name, params object[] args) { typeof(MainForm).GetMethod(name, BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.DeclaredOnly).Invoke(form, args); }
    static void Wait(double seconds) { var w = Stopwatch.StartNew(); while (w.Elapsed.TotalSeconds < seconds) { Application.DoEvents(); System.Threading.Thread.Sleep(10); } }
    static void Until(Func<bool> done, double limit) { var w = Stopwatch.StartNew(); while (!done() && w.Elapsed.TotalSeconds < limit) Wait(0.05); if (!done()) Wrong("timed out"); }
    static void Wrong(string s) { wrong++; Console.WriteLine("   WRONG: " + s); }
    static void Check(string what, bool ok) { if (!ok) Wrong(what); }
    static void Status(string title) { Console.WriteLine(title); foreach (ListViewItem i in Get<QueueView>("list").Items) Console.WriteLine("   " + i.Text + " | " + i.SubItems[1].Text + " | " + i.SubItems[2].Text + " | " + i.SubItems[3].Text); }
    static void Shot(string name) { using (var b = new Bitmap(form.Width, form.Height)) { form.DrawToBitmap(b, new Rectangle(Point.Empty, form.Size)); b.Save(Path.Combine(shots, name + ".png")); } }
    static void Mouse(Control c, string what, int x) { c.GetType().GetMethod(what, BindingFlags.Instance | BindingFlags.NonPublic).Invoke(c, new object[] { new MouseEventArgs(MouseButtons.Left, 1, x, c.Height / 2, 0) }); }
    static double Difference(Bitmap a, Bitmap b)
    {
        if (a.Size != b.Size) return 255;
        double sum = 0; int n = 0;
        for (int y = 2; y < a.Height; y += 5) for (int x = 2; x < a.Width; x += 5) { Color p = a.GetPixel(x, y), q = b.GetPixel(x, y); sum += Math.Abs(p.R - q.R) + Math.Abs(p.G - q.G) + Math.Abs(p.B - q.B); n += 3; }
        return sum / n;
    }
    static void BigShot(Form f, string name) { f.Invalidate(); Wait(0.1); using (var b = new Bitmap(f.Width, f.Height)) { f.DrawToBitmap(b, new Rectangle(Point.Empty, f.Size)); b.Save(Path.Combine(shots, name + ".png")); } }
    static string[] Files(string dir) { var r = new List<string>(); foreach (FileInfo f in new DirectoryInfo(dir).GetFiles()) r.Add(f.Name); Console.WriteLine("      " + string.Join(", ", r.ToArray())); return r.ToArray(); }
    static bool Idle() { return !Get<bool>("running"); }
    static bool Settled() { return !Get<bool>("previewBusy") && !Get<bool>("refreshing") && !Get<System.Windows.Forms.Timer>("previewTimer").Enabled; }
    static void Pick(int row) { foreach (ListViewItem i in Get<QueueView>("list").Items) i.Selected = i.Index == row; if (Get<QueueView>("list").SelectedItems.Count != 1) Console.WriteLine("   not selected at once"); Wait(0.4); Until(Settled, 20); }
    static void Set(string combo, int index) { Get<ComboBox>(combo).SelectedIndex = index; Wait(0.4); Until(Settled, 20); }

    [STAThread]
    static void Main(string[] a)
    {
        try { Run(a); }
        catch (Exception e) { Console.WriteLine("EXCEPTION " + e.GetType() + " " + e.Message + "\n" + e.StackTrace); Environment.Exit(1); }
    }

    static void Run(string[] a)
    {
        string src = a[0], work = a[1], gui = Path.Combine(work, "gui"), films = Path.Combine(work, "films"), app = Path.Combine(work, "appdata");
        shots = Path.Combine(work, "shots");
        if (Directory.Exists(work)) foreach (string d in new[] { gui, shots, app, films }) if (Directory.Exists(d)) Directory.Delete(d, true);
        foreach (string d in new[] { gui, shots, app, films, Path.Combine(films, "season 1") }) Directory.CreateDirectory(d);
        Action<string, string> film = delegate(string from, string to) { File.Copy(Path.Combine(src, from), Path.Combine(films, to)); };
        film("a half.mkv", "3D 电影 & (half).mkv"); film("h 2d.mkv", "普通 2D.mkv"); film("f tb half.mkv", @"season 1\上下.mkv"); film("b full.mkv", "long.mkv");
        film("w silent.mkv", "long_h264.mkv"); // looks like an earlier result, must not be queued
        File.WriteAllText(Path.Combine(films, "broken.mp4"), "not a video");
        string line = "1\r\n00:00:02,000 --> 00:00:20,000\r\n你们到底在说什么？\r\nWhat are you talking about?\r\n";
        File.WriteAllBytes(Path.Combine(films, "3D 电影 & (half).srt"), Encoding.GetEncoding(54936).GetBytes(line));
        File.WriteAllText(Path.Combine(work, "other.srt"), line.Replace("What", "PICKED. What"));

        Console.OutputEncoding = Encoding.UTF8;
        Application.ThreadException += delegate(object o, System.Threading.ThreadExceptionEventArgs e)
        {
            Console.WriteLine("EXCEPTION " + e.Exception.Message + "\n" + e.Exception.StackTrace);
            Environment.Exit(1);
        };
        Application.EnableVisualStyles();
        form = new MainForm(new[] { films });
        // Keep the user's own settings out of the test.
        var config = Get<Config>("config");
        typeof(Config).GetField("File_", BindingFlags.Static | BindingFlags.NonPublic).SetValue(null, Path.Combine(app, "settings.ini"));
        config.Settings = new Settings(); config.Language = Language.Chinese; config.Custom = null; config.Ffmpeg = a[2];
        // language: the one of Windows, English if that is another one or unknown, unless one was chosen
        var thread = System.Threading.Thread.CurrentThread; var ours = thread.CurrentUICulture;
        foreach (string name in new[] { "zh-CN", "zh-TW", "zh-HK", "zh-Hans", "en-US", "ja-JP", "fr-FR", "" })
        {
            thread.CurrentUICulture = new System.Globalization.CultureInfo(name);
            Check("language of " + name, new Config().Language == Language.System && new Config().Chinese == name.StartsWith("zh"));
            Check("chosen language on " + name, new Config { Language = Language.Chinese }.Chinese && !new Config { Language = Language.English }.Chinese);
        }
        new Config().Save(); Check("following is saved as following", Config.Load().Language == Language.System);
        File.WriteAllText(Path.Combine(app, "settings.ini"), "language=zh\r\n"); Check("old automatic entry ignored", Config.Load().Language == Language.System && !Config.Load().Chinese);
        thread.CurrentUICulture = ours; Console.WriteLine("   Windows here: " + ours.Name);
        Check("output next to the program by default", new Config().OutputTo == OutputTo.App);
        config.OutputTo = OutputTo.App; typeof(MainForm).GetField("custom", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(form, null);
        Call("BuildUi");
        Check("output folder", Get<Label>("outputText").Text.Contains(Application.StartupPath));
        config.OutputTo = OutputTo.Folder; config.OutputFolder = gui; Call("ShowOutput");
        form.ShowInTaskbar = false; form.StartPosition = FormStartPosition.Manual; form.Location = new Point(-6000, 0); form.Show(); // out of the way of the mouse
        var jobs = Get<List<Job>>("jobs");
        Until(delegate { return jobs.Count >= 5 && jobs.TrueForAll(delegate(Job j) { return j.State != State.Reading; }) && Settled(); }, 60);
        Status("1 a folder with subfolder");
        Check("five files", jobs.Count == 5);
        foreach (string box in new[] { "keep", "effects" }) Check(box + " is on by default", Get<CheckBox>(box).Checked);
        foreach (string box in new[] { "embed", "burn" }) Check(box + " is off by default", !Get<CheckBox>(box).Checked);
        Check("depth default", Get<Slider>("depth").Value == 1);
        Check("detection", jobs[0].Info.Stereo && !jobs.Find(delegate(Job j) { return j.Path.Contains("2D"); }).Info.Stereo);
        Pick(0); Shot("1 opened");
        // external subtitles: copied next to the video, unless they become a track or part of the picture
        string plain = Get<TextBox>("codeBox").Text;
        Check("command without subtitles", !plain.Contains("subtitle.ass") && !plain.Contains("external") && Get<QueueView>("list").Items[0].SubItems[2].Text == "SRT" && !Get<CheckBox>("effects").Visible);
        Check("note says two files", Get<Label>("subtitleNote").Text.Contains("同名"));
        Get<CheckBox>("embed").Checked = true; Wait(0.3); Check("command with a track", Get<TextBox>("codeBox").Text.Contains("-i external.srt") && Get<TextBox>("codeBox").Text.Contains("language=chi")); Shot("1j embed");
        Get<CheckBox>("burn").Checked = true; Wait(0.4); Until(Settled, 20); Check("note warns of two texts", Get<Label>("subtitleNote").Text.Contains("重叠") && Get<CheckBox>("effects").Visible); Shot("1k both");
        Get<CheckBox>("embed").Checked = false;
        Until(delegate { return Get<string>("nvencProblem") != null || Command.NvencLevel >= 0; }, 10);

        // preview slider and big window
        var slider = Get<Scrubber>("scrubber"); var code = Get<TextBox>("codeBox"); var use = Get<CheckBox>("useCustom");
        Check("real preview", Get<int>("previewKbps") > 0 && Get<Image>("preview") != null);
        Check("slider length", slider.Duration > 23 && slider.Duration < 25);
        Mouse(slider, "OnMouseDown", slider.Width / 4); for (int i = 0; i < 20; i++) { Mouse(slider, "OnMouseMove", slider.Width / 4 + i * 4); Wait(0.03); }
        Until(delegate { return Get<int>("previewKbps") == 0 && Get<Image>("preview") != null; }, 5);
        // pictures keep coming while the slider never rests, and letting go far away ends on that frame
        var pictures = new HashSet<double>();
        for (int i = 0; i < 150; i++) { Mouse(slider, "OnMouseMove", slider.Width / 8 + i * slider.Width / 220); Wait(0.02); pictures.Add(Get<double>("shownAt")); }
        Console.WriteLine("   pictures during a 3 s drag: " + pictures.Count); Check("pictures follow a steady drag", pictures.Count >= 4);
        Mouse(slider, "OnMouseMove", slider.Width / 4); Mouse(slider, "OnMouseUp", slider.Width / 4); double target = slider.Time; Wait(0.1); Until(Settled, 20);
        Check("ends where it was let go", Math.Abs(Get<double>("shownAt") - target) < 0.05 && Get<int>("previewKbps") > 0);
        Mouse(slider, "OnMouseDown", slider.Width / 4 + 76); Until(delegate { return Get<int>("previewKbps") == 0; }, 5);
        Shot("1a dragging");
        Until(delegate { return !Get<bool>("previewBusy"); }, 10);
        using (var seen = new Bitmap(Get<Image>("preview")))
        {
            double time = Get<double>("shownAt"), wanted = slider.Time;
            jobs[0].Slow = true; // must not change which frame is shown
            Mouse(slider, "OnMouseUp", slider.Width / 4 + 76); Wait(0.1); Until(Settled, 20);
            double off = Difference(seen, (Bitmap)Get<Image>("preview"));
            Console.WriteLine("   difference after letting go: " + off.ToString("0.0") + " of 255");
            Check("same frame after letting go", off < 8 && Get<double>("shownAt") == time && slider.Time == time && Math.Abs(time - wanted) < 0.05);
        }
        double before = slider.Time;
        slider.GetType().GetMethod("OnKeyDown", BindingFlags.Instance | BindingFlags.NonPublic).Invoke(slider, new object[] { new KeyEventArgs(Keys.Right) }); Wait(0.4); Until(Settled, 20);
        Check("arrow key moves one frame", Math.Abs(slider.Time - before - 1 / 24.0) < 0.003);
        Console.WriteLine("   position " + jobs[0].At.ToString("0.000") + ", slider " + slider.Time.ToString("0.000") + ", picture " + Get<double>("shownAt").ToString("0.000"));
        Check("position kept", Math.Abs(jobs[0].At - slider.Time) < 0.01 && Math.Abs(Get<double>("shownAt") - slider.Time) < 0.01 && jobs[0].At > 3);
        Check("encoded after letting go", Get<int>("previewKbps") > 0);
        Call("ShowBig"); Wait(0.5); Until(Settled, 20);
        var big = Get<Form>("big"); Check("picture before encoding", Get<Image>("plain") != null);
        BigShot(big, "1b big"); typeof(MainForm).GetField("holding", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(form, true); BigShot(big, "1c big before encoding");
        big.Close(); Check("big window closed", Get<Form>("big") == null);

        // a computer without an NVIDIA card
        typeof(MainForm).GetField("nvencProblem", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(form, "Cannot load nvEncodeAPI64.dll");
        Set("hardware", 1); Check("missing card is explained", Get<Label>("encoderNote").Text.Contains("CPU") && Get<Label>("encoderNote").Text.Contains("没有找到")); Shot("1i no card");
        typeof(MainForm).GetField("nvencProblem", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(form, null); Set("hardware", 0);

        // the code box follows the settings until it is edited
        string original = code.Text;
        Check("command shown", original.StartsWith("ffmpeg ") && original.Contains("libx264") && original.Contains("{input}") && original.Contains("subtitle.ass"));
        Get<NumericUpDown>("crf").Value = 18; Check("command follows", code.Text.Contains("-crf 18"));
        Set("hardware", 1); Check("nvenc command", code.Text.Contains("h264_nvenc")); Shot("1d nvidia");
        Get<LinkLabel>("advancedLink").GetType(); typeof(MainForm).GetField("advanced", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(form, true); Call("ShowSide");
        Get<Panel>("side").AutoScrollPosition = new Point(0, 9999); Wait(0.2); Shot("1e nvidia advanced");
        Set("hardware", 0); Get<Panel>("side").AutoScrollPosition = new Point(0, 9999); Wait(0.2); Shot("1f x264 advanced");
        code.Text = code.Text.Replace("-crf 18", "-crf 35"); string edited = code.Text;
        Check("not used until ticked", Get<NumericUpDown>("crf").Enabled);
        Get<NumericUpDown>("crf").Value = 17; Check("edit survives a setting", code.Text == edited);
        int plainRate = Get<int>("previewKbps");
        use.Checked = true; Wait(0.4); Until(Settled, 20);
        Check("settings off", !Get<NumericUpDown>("crf").Enabled && Get<CheckBox>("burn").Enabled);
        Check("preview uses the edited command", Get<int>("previewKbps") < plainRate * 0.6);
        Shot("1g custom");
        code.Text = "ffmpeg -i \"{input}\" -crf 20"; Wait(0.1); Check("problem shown", Get<Label>("codeNote").Text.Contains("{output}")); Shot("1h custom wrong");
        code.Text = edited; Wait(1); Until(Settled, 20);
        Get<Button>("start").PerformClick(); Until(Idle, 120);
        Status("1 edited command"); int own = 0; foreach (string f in Files(gui)) if (f.Contains("_custom")) own++;
        Check("every film with the edited command", own == 4);
        foreach (Job j in jobs) if (j.State == State.Done) Check("edited quality used", j.Log.Contains("-crf 35"));
        foreach (FileInfo f in new DirectoryInfo(gui).GetFiles()) f.Delete();
        Get<Button>("restoreButton").PerformClick(); Check("restored", code.Text.Contains("-crf 17") && Get<NumericUpDown>("crf").Enabled);
        use.Checked = false; Set("hardware", 1); 
        Get<Button>("defaultsButton").PerformClick(); Wait(0.4); Until(Settled, 20);
        Check("defaults", code.Text == plain && Get<ComboBox>("hardware").SelectedIndex == 0 && !Get<CheckBox>("burn").Checked && Get<ComboBox>("preset").SelectedIndex == 0);
        Set("length", 1); Get<Button>("start").PerformClick(); Until(Idle, 120); Status("1 subtitles beside"); int beside = 0;
        foreach (string f in Files(gui)) if (f.EndsWith(".srt")) { beside++; Check("video with the same name", File.Exists(Path.Combine(gui, Path.ChangeExtension(f, ".mkv")))); }
        Check("one subtitle file", beside == 1 && Get<QueueView>("list").Items[0].SubItems[3].Text.Contains("同名字幕")); Shot("1l beside");
        foreach (FileInfo f in new DirectoryInfo(gui).GetFiles()) f.Delete();
        Set("length", 0); Get<CheckBox>("burn").Checked = true; Wait(0.4); Until(Settled, 20); Check("same command as before", code.Text == original);
        Call("ShowSide"); Get<Panel>("side").AutoScrollPosition = new Point(0, 0);
        foreach (Job j in jobs) if (j.State == State.Done) Call("SetState", j, State.Ready, "");

        Get<Button>("start").PerformClick(); Until(delegate { return jobs[0].State == State.Done; }, 60); Wait(0.5);
        Shot("2 running");
        Get<Button>("stop").PerformClick(); Until(Idle, 10);
        Status("2 stopped"); foreach (string f in Files(gui)) Check("no unfinished file", !f.EndsWith(".part"));
        Get<Button>("start").PerformClick(); Until(Idle, 120);
        Status("3 finished"); int n = Files(gui).Length;
        Set("length", 1); Set("preset", 1);
        Get<Button>("start").PerformClick(); Until(Idle, 120);
        Status("4 again as MPEG-2 test"); Check("nothing overwritten", Files(gui).Length == n + 4);
        Set("preset", 0);

        // 2D row: give it a subtitle by dropping the file, then change every option that redraws the preview
        int flat = jobs.FindIndex(delegate(Job j) { return j.Path.Contains("2D"); });
        Pick(flat); Console.WriteLine("   row " + flat + " selected: " + Get<QueueView>("list").SelectedItems.Count + ", handle " + Get<QueueView>("list").IsHandleCreated);
        Call("AddPaths", new object[] { new[] { Path.Combine(work, "other.srt") } }); Wait(0.5); Until(Settled, 20);
        Check("dropped subtitle is used", jobs[flat].Chosen != null && jobs.Count == 5 && jobs[flat].State == State.Ready && Get<QueueView>("list").Items[flat].SubItems[2].Text == "SRT");
        Shot("3 2d with dropped subtitle");
        Pick(0); Get<Slider>("depth").Value = 8; Wait(0.4); Until(Settled, 20); Shot("4 depth 8");
        Set("pixels", 2); Shot("5 forced 1 to 2"); Set("pixels", 0);
        Set("kind", 2); Shot("6 forced 2d"); Check("3D options hidden", !Get<Slider>("depth").Visible); Set("kind", 0);
        Get<CheckBox>("burn").Checked = false; Wait(0.4); Until(Settled, 20);
        Check("burn options off", !Get<CheckBox>("effects").Visible); Get<CheckBox>("burn").Checked = true;
        Get<CheckBox>("swap").Checked = true; Get<CheckBox>("effects").Checked = false; Set("textSize", 2); Set("arrange", 1);
        Check("taste does not leave the preset", Get<ComboBox>("preset").SelectedIndex == 0);
        Get<NumericUpDown>("crf").Value = 20; Wait(0.2); Check("format does", Get<ComboBox>("preset").SelectedIndex == Settings.PresetCount);

        config.Settings = (Settings)typeof(MainForm).GetMethod("ReadSide", BindingFlags.Instance | BindingFlags.NonPublic).Invoke(form, null);
        Pick(2); Set("languageBox", 2); Check("english at once", !config.Chinese && Get<Button>("defaultsButton").Text == "Reset to defaults" && Get<ComboBox>("languageBox").SelectedIndex == 2);
        Check("same film stays selected", Get<QueueView>("list").SelectedIndices[0] == 2); Check("language saved", Config.Load().Language == Language.English && !Config.Load().Chinese); Pick(0); Shot("7 english");
        Check("settings survive the language change", Get<NumericUpDown>("crf").Value == 20 && Get<CheckBox>("swap").Checked && Get<ComboBox>("textSize").SelectedIndex == 2);
        form.Size = form.MinimumSize; Wait(0.3); Shot("8 small");
        Check("start button visible", Get<Button>("start").Parent.Right <= form.ClientSize.Width);
        typeof(MainForm).GetField("ffmpeg", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(form, null);
        Call("SetFfmpeg", new object[] { null }); Wait(0.2); Shot("9 no ffmpeg");
        Check("banner in English", Get<Label>("bannerText").Text.StartsWith("ffmpeg was not")); Set("languageBox", 1); Check("banner in Chinese", Get<Label>("bannerText").Text.StartsWith("没有找到") && Get<Panel>("banner").Visible);
        for (int i = 0; i < 40; i++) { form.Width += i % 2 == 0 ? 60 : -60; Wait(0.02); } form.Width += 60; // close with resize work still queued
        // an edited command in use survives a restart
        Get<TextBox>("codeBox").Text = "ffmpeg -i \"{input}\" ^\r\n  -crf 21 \"{output}\""; Get<CheckBox>("useCustom").Checked = true;
        form.Close(); Wait(0.5);
        Check("edited command saved", Config.Load().Custom != null && Config.Load().Custom.Text == "ffmpeg -i \"{input}\" -crf 21 \"{output}\"");
        Settings saved = Config.Load().Settings;
        Check("settings saved", saved.Depth == 8 && saved.SwapEyes && !saved.Effects && saved.Burn && saved.TextSize == 18 && saved.Crf == 20 && saved.Arrange == Arrange.SideBySide);
        Check("no temporary folders left", Directory.GetDirectories(Path.GetTempPath(), "topos converter " + Process.GetCurrentProcess().Id + "-*").Length == 0);
        Console.WriteLine("ui: " + wrong + " wrong");

        // leaves ffmpeg running and dies; the caller checks that ffmpeg goes too
        string longFilm = Path.Combine(films, "long.mkv");
        new System.Threading.Thread(delegate() { new Topos.Encoder().Encode(a[2], longFilm, Path.Combine(gui, "crash.mkv"), null, SourceInfo.Probe(a[2], longFilm, null), new Settings { Speed = "veryslow", Kind = Kind.Stereo }, null, delegate { }); }).Start();
        System.Threading.Thread.Sleep(3500);
        Console.WriteLine("ffmpeg while converting: " + Process.GetProcessesByName("ffmpeg").Length);
        Process.GetCurrentProcess().Kill();
    }
}
