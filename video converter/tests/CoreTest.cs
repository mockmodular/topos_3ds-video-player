// CoreTest.exe <ffmpeg> <input> <output folder> <preset 0-1> [key=value ...]   encodes one file without the UI
// Extra keys: limit=<s>  custom=<file with a command>  based=<film it was written for>  nvenc_level=<0-2>  check=1 (NVENC test)  preview=<s> (pictures next to the result)
using System;
using System.Collections.Generic;
using System.IO;
using Topos;

static class CoreTest
{
    static int Main(string[] a)
    {
        SourceInfo src = SourceInfo.Probe(a[0], a[1], null);
        if (src.Error != null) { Console.WriteLine("PROBE FAILED: " + src.Error); return 2; }
        Settings s = Settings.Preset(int.Parse(a[3]));
        Dictionary<string, string> m = s.ToMap();
        for (int i = 4; i < a.Length; i++) { int eq = a[i].IndexOf('='); m[a[i].Substring(0, eq)] = a[i].Substring(eq + 1); }
        int limit = m.ContainsKey("limit") ? int.Parse(m["limit"]) : 0;
        s = Settings.FromMap(m);
        s.LimitSeconds = limit;
        if (m.ContainsKey("check")) { Console.WriteLine("nvenc: " + (Ffmpeg.CheckNvenc(a[0]) ?? "works, level " + Command.NvencLevel)); }
        if (m.ContainsKey("nvenc_level")) Command.NvencLevel = int.Parse(m["nvenc_level"]);
        CustomCode custom = null;
        if (m.ContainsKey("custom"))
        {
            custom = new CustomCode { Text = File.ReadAllText(m["custom"]) };
            if (m.ContainsKey("based")) { Code c = Command.Build(SourceInfo.Probe(a[0], m["based"], null), s, SubtitleFile.Find(m["based"], null) != null && s.Burn ? SubtitleFile.ScriptName : null, SubtitleFile.Find(m["based"], null) != null && s.Embed ? SubtitleFile.Find(m["based"], null).Soft : null, false); custom.Filter = c.Filter; custom.Maps = Ffmpeg.Join(c.Maps); }
        }
        SubtitleFile side = SubtitleFile.Find(a[1], null);
        Code code = Command.Build(src, s, side != null && s.Burn ? SubtitleFile.ScriptName : null, side != null && s.Embed ? side.Soft : null, false);
        if (string.Join("|", Code.Parse(Code.Show(code.Args())).ToArray()) != string.Join("|", code.Args().ToArray())) Console.WriteLine("ROUND TRIP WRONG\n" + Code.Show(code.Args()));
        if (m.ContainsKey("show")) Console.WriteLine(Code.Show(code.Args()));
        EyeView v = src.Resolve(s);
        Console.WriteLine("{0}x{1} sar {2}/{3} {4} fps ({5} tbr) {6:0.##}s audio {7} subs {8} {9}/{10}/{11} {12}| {13} {14} | side {15:0.00} top {16:0.00} tag '{17}' -> {18} {19}eye sar {20}/{21}{22}",
            src.Width, src.Height, src.SarNum, src.SarDen, src.Fps, src.Tbr, src.Duration, src.Audio.Count, src.Subtitles.Count, src.Matrix, src.Primaries, src.Transfer,
            src.Interlaced ? "interlaced " : "", src.Stereo ? "3D" : "2D", src.Why, src.SideScore, src.TopScore, src.StereoTag,
            v.Stereo ? (v.TopBottom ? "TB" : "SBS") : "2D", v.Half ? "half " : "", v.SarNum, v.SarDen, v.Swap ? " swapped" : "");
        if (m.ContainsKey("break")) src.Subtitles.Add(new SubtitleStream { Index = 99, Codec = "text" }); // a track that cannot be converted
        var e = new Encoder();
        double last = -1;
        string output = Command.OutputPath(a[1], a[2], s, custom != null);
        string error = e.Encode(a[0], a[1], output, null, src, s, custom, delegate(double p, double eta) { last = p; });
        Console.WriteLine(error == null ? "OK " + Path.GetFileName(output) + " progress " + last.ToString("0.00") + " notes " + e.Notes + (e.Used == null ? "" : " used " + Path.GetFileName(e.Used)) : "FAILED: " + error);
        if (error != null || m.ContainsKey("log")) Console.WriteLine(e.Log);
        if (m.ContainsKey("preview") && error == null)
        {
            double at = double.Parse(m["preview"], System.Globalization.CultureInfo.InvariantCulture), frame = 1 / double.Parse(src.Fps, System.Globalization.CultureInfo.InvariantCulture), inside, from;
            string folder = Ffmpeg.NewFolder(), stem = output.Substring(0, output.Length - 4);
            SubtitleFile t = s.Burn ? SubtitleFile.Find(a[1], null) : null;
            if (t != null) t.Write(folder, s.Effects, s.TextSize, v.Stereo); 
            code = Command.Build(src, s, t != null ? SubtitleFile.ScriptName : null, null, false);
            List<string> args = custom != null ? custom.For(code) : code.Args();
            SubtitleFile.Provide(folder, args, side, s, v.Stereo);
            int exit; string log;
            var w = System.Diagnostics.Stopwatch.StartNew();
            foreach (bool exact in new[] { false, true })
            {
                w.Restart();
                log = Ffmpeg.Capture(a[0], Code.Glance(args, a[1], stem + "_glance.png", at, frame, exact, m.ContainsKey("gpu_glance")), folder, null, out exit); if (exit != 0) Console.WriteLine(log);
                Console.WriteLine("   " + (exact ? "exact" : "keyframe") + " picture of " + Code.TimeOf(log, at, frame, exact).ToString("0.000") + " in " + w.ElapsedMilliseconds + " ms");
                if (exact || m.ContainsKey("keyframe")) { at = Code.TimeOf(log, at, frame, exact); break; }
            }
            from = Code.ClipStart(at, frame, out inside); w.Restart();
            log = Ffmpeg.Capture(a[0], Code.Clip(args, a[1], Path.Combine(folder, "clip.mkv"), from, 2), folder, null, out exit); if (exit != 0) Console.WriteLine(log);
            log = Ffmpeg.Capture(a[0], Code.Still(Path.Combine(folder, "clip.mkv"), stem + "_preview.png", inside), folder, null, out exit); if (exit != 0) Console.WriteLine(log);
            Console.WriteLine("   encoded in " + w.ElapsedMilliseconds + " ms");
            log = Ffmpeg.Capture(a[0], Code.Uncompressed(args, a[1], Path.Combine(folder, "raw.mkv"), from, inside + 0.2), folder, null, out exit); if (exit != 0) Console.WriteLine(log);
            log = Ffmpeg.Capture(a[0], Code.Still(Path.Combine(folder, "raw.mkv"), stem + "_raw.png", inside), folder, null, out exit); if (exit != 0) Console.WriteLine(log);
            Ffmpeg.Capture(a[0], Code.Still(output, stem + "_result.png", at), folder, null, out exit);
            Ffmpeg.RemoveFolder(folder);
        }
        return error == null ? 0 : 1;
    }
}
