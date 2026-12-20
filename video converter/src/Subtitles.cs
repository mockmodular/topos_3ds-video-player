// External subtitles: finding the file, reading any common encoding, and writing the script that libass burns in.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;

namespace Topos
{
    public sealed class Cue
    {
        public double Start, End;
        public string Text;                   // SRT: raw with tags. ASS: plain, lines separated by \n
        public double X = double.NaN, Y = double.NaN; // ASS: where the line sits, as a share of the screen
    }

    // What the command has to know about an external file that becomes a track.
    public sealed class Soft { public string Name, Language; }

    public sealed class SubtitleFile
    {
        public string Path, Raw;
        public bool Ass;
        public bool Doubled;                  // ASS already laid out for 3D: every line twice, once per eye
        public List<Cue> Cues = new List<Cue>();

        static readonly string[] Types = { ".srt", ".ass", ".ssa" };
        public static bool IsSubtitle(string path) { return Array.IndexOf(Types, System.IO.Path.GetExtension(path).ToLowerInvariant()) >= 0; }

        // Language marks between the film's name and the extension: film.chs.srt, film_sc.ass, film.zh-CN.default.srt
        const string Tag = @"(?:sc|chs|gb|gbk|gb2312|zh|zho|chi|cn|zh-?(?:cn|hans|sg|tw|hk|hant)|tc|cht|big5|tw|hk|jp|jpn|ja|ja-jp|jpsc|jptc|scjp|tcjp|en|eng|en-?(?:us|gb)|english|"
            + @"chinese|ko|kor|kr|fr|fre|fra|de|ger|deu|es|spa|it|ita|pt|por|pt-?br|ru|rus|chs&eng|chs&en|cht&eng|chs&jpn|cht&jpn|zh&en|default|forced|full|sdh|utf-?8|"
            + @"简体|简中|繁体|繁體|繁中|中文|中字|英文|双语|中英|中日|简英|简日|简体中文|繁体中文|简体&英文|繁体&英文|中英双语)";
        static readonly Regex Suffix = new Regex(@"^(?:[._\- \[(]+" + Tag + @"[\])]*)+$", RegexOptions.IgnoreCase);
        static readonly Regex Simplified = new Regex(@"sc|chs|gb|cn|hans|简|^\W*zh\W*$|中文|中字|中英|双语", RegexOptions.IgnoreCase);

        // srt, then ass, then ssa with exactly the film's name. Only if there is none, the same order with a language mark.
        public static List<string> Candidates(string video)
        {
            var found = new List<string>();
            string stem = System.IO.Path.GetFileNameWithoutExtension(video);
            string[] files;
            try { files = Directory.GetFiles(System.IO.Path.GetDirectoryName(video)); }
            catch (Exception) { return found; }
            Array.Sort(files, StringComparer.OrdinalIgnoreCase);
            foreach (string type in Types)
                foreach (string f in files)
                    if (Is(f, type) && string.Equals(System.IO.Path.GetFileNameWithoutExtension(f), stem, StringComparison.OrdinalIgnoreCase)) found.Add(f);
            foreach (string type in Types)
                foreach (bool simplified in new[] { true, false })
                    foreach (string f in files)
                    {
                        string name = System.IO.Path.GetFileNameWithoutExtension(f);
                        if (!Is(f, type) || name.Length <= stem.Length || !name.StartsWith(stem, StringComparison.OrdinalIgnoreCase)) continue;
                        string rest = name.Substring(stem.Length);
                        if (Suffix.IsMatch(rest) && Simplified.IsMatch(rest) == simplified) found.Add(f);
                    }
            return found;
        }
        static bool Is(string file, string type) { return string.Equals(System.IO.Path.GetExtension(file), type, StringComparison.OrdinalIgnoreCase); }
        public static bool Belongs(string subtitle, string video)
        {
            string a = System.IO.Path.GetFileNameWithoutExtension(subtitle), b = System.IO.Path.GetFileNameWithoutExtension(video);
            return string.Equals(a, b, StringComparison.OrdinalIgnoreCase)
                || (a.StartsWith(b, StringComparison.OrdinalIgnoreCase) && Suffix.IsMatch(a.Substring(b.Length)));
        }

        // The first candidate that really contains lines. Null when there is none.
        public static SubtitleFile Find(string video, string chosen)
        {
            foreach (string f in string.IsNullOrEmpty(chosen) ? Candidates(video) : new List<string> { chosen })
            {
                SubtitleFile s = Load(f);
                if (s != null) return s;
            }
            return null;
        }

        public static SubtitleFile Load(string path)
        {
            try
            {
                if (new FileInfo(path).Length > 64 * 1024 * 1024) return null;
                var s = new SubtitleFile { Path = path, Raw = TextFile.Decode(File.ReadAllBytes(path)).Replace("\r\n", "\n").Replace('\r', '\n').Replace("\0", "") };
                // Files are often named wrongly, so the content decides.
                s.Ass = Regex.IsMatch(s.Raw, @"^\s*Dialogue\s*:", RegexOptions.Multiline | RegexOptions.IgnoreCase);
                if (s.Ass) s.ReadAss(); else s.ReadSrt();
                s.Cues.Sort(delegate(Cue a, Cue b) { return a.Start.CompareTo(b.Start); });
                return s.Cues.Count > 0 ? s : null;
            }
            catch (Exception) { return null; }
        }

        // ---- SRT ------------------------------------------------------------------------------------------------

        static readonly Regex Timing = new Regex(@"^\s*(?:(\d+)\s*:\s*)?(\d+)\s*:\s*(\d+)(?:\s*[,.:]\s*(\d+))?\s*-{1,3}\s*>\s*(?:(\d+)\s*:\s*)?(\d+)\s*:\s*(\d+)(?:\s*[,.:]\s*(\d+))?");

        // Driven by the timing lines only: missing numbers, missing blank lines and blank lines inside a text are all fine.
        void ReadSrt()
        {
            string[] lines = Raw.Split('\n');
            Cue open = null;
            var text = new List<string>();
            foreach (string line in lines)
            {
                Match m = Timing.Match(line);
                if (!m.Success) { if (open != null) text.Add(line.Trim()); continue; }
                Close(open, text, true);
                open = new Cue { Start = Time(m, 1), End = Time(m, 5) };
                text.Clear();
            }
            Close(open, text, false);
        }

        void Close(Cue c, List<string> text, bool numberFollows)
        {
            if (c == null) return;
            while (text.Count > 0 && text[text.Count - 1] == "") text.RemoveAt(text.Count - 1);
            // The last number before the next timing line is that line's number, not text.
            if (numberFollows && text.Count > 0 && Regex.IsMatch(text[text.Count - 1], @"^\d+$")) text.RemoveAt(text.Count - 1);
            while (text.Count > 0 && text[text.Count - 1] == "") text.RemoveAt(text.Count - 1);
            while (text.Count > 0 && text[0] == "") text.RemoveAt(0);
            c.Text = string.Join("\n", text.ToArray());
            if (c.End > c.Start && Plain(c.Text) != "") Cues.Add(c);
        }

        static double Time(Match m, int g)
        {
            double t = Int(m.Groups[g].Value) * 3600.0 + Int(m.Groups[g + 1].Value) * 60.0 + Int(m.Groups[g + 2].Value);
            string f = m.Groups[g + 3].Value;
            return f == "" ? t : t + double.Parse("0." + f, CultureInfo.InvariantCulture);
        }
        static int Int(string s) { int n; return int.TryParse(s, out n) ? n : 0; }

        // ---- ASS / SSA ------------------------------------------------------------------------------------------

        void ReadAss()
        {
            string section = "";
            string[] format = { "layer", "start", "end", "style", "name", "marginl", "marginr", "marginv", "effect", "text" }, styleFormat = null;
            double resX = 384, resY = 288;
            var styles = new Dictionary<string, double[]>(StringComparer.OrdinalIgnoreCase);
            foreach (string raw in Raw.Split('\n'))
            {
                string line = raw.Trim('\uFEFF', ' ', '\t');
                if (line.StartsWith("[")) { section = line.ToLowerInvariant(); continue; }
                int colon = line.IndexOf(':');
                if (colon < 0) continue;
                string key = line.Substring(0, colon).Trim().ToLowerInvariant(), value = line.Substring(colon + 1).Trim();
                if (key == "playresx") { Positive(value, ref resX); continue; }
                if (key == "playresy") { Positive(value, ref resY); continue; }
                if (key == "format")
                {
                    string[] f = value.ToLowerInvariant().Split(',');
                    for (int i = 0; i < f.Length; i++) f[i] = f[i].Trim();
                    if (section.Contains("styles")) styleFormat = f; else if (Array.IndexOf(f, "text") >= 0) format = f;
                    continue;
                }
                if (key == "style" && styleFormat != null)
                {
                    string[] v = value.Split(',');
                    styles[Field(styleFormat, v, "name").TrimStart('*')] = new[] { Num(Field(styleFormat, v, "marginl")), Num(Field(styleFormat, v, "marginr")), Num(Field(styleFormat, v, "marginv")) };
                    continue;
                }
                if (key != "dialogue") continue;
                string[] p = value.Split(new[] { ',' }, format.Length);
                if (p.Length < format.Length) continue;
                string text = Field(format, p, "text");
                if (Field(format, p, "effect").StartsWith("fx", StringComparison.OrdinalIgnoreCase)) continue; // generated karaoke pieces
                if (Regex.IsMatch(text, @"\\p\s*[1-9]")) continue;                                             // vector drawings
                var c = new Cue { Start = AssTime(Field(format, p, "start")), End = AssTime(Field(format, p, "end")), Text = Plain(text) };
                if (c.Text == "" || c.End <= c.Start) continue;
                Match pos = Regex.Match(text, @"\\(?:pos|move)\s*\(\s*(-?[\d.]+)\s*,\s*(-?[\d.]+)");
                if (pos.Success) { c.X = Num(pos.Groups[1].Value) / resX; c.Y = Num(pos.Groups[2].Value) / resY; }
                else
                {
                    double[] st;
                    if (!styles.TryGetValue(Field(format, p, "style").TrimStart('*'), out st)) st = new double[3];
                    double l = Num(Field(format, p, "marginl")), r = Num(Field(format, p, "marginr")), v = Num(Field(format, p, "marginv"));
                    c.X = 0.5 + ((l > 0 ? l : st[0]) - (r > 0 ? r : st[1])) / 2 / resX;
                    c.Y = 1 - (v > 0 ? v : st[2]) / resY;
                }
                Cues.Add(c);
            }
            // Scripts made for side-by-side or top-bottom films hold each line twice, half a screen apart.
            var seen = new Dictionary<string, Cue>();
            int twins = 0;
            foreach (Cue c in Cues)
            {
                string id = c.Start.ToString("0.00", CultureInfo.InvariantCulture) + "|" + c.End.ToString("0.00", CultureInfo.InvariantCulture) + "|" + c.Text;
                Cue other;
                if (!seen.TryGetValue(id, out other)) seen[id] = c;
                else if (Math.Abs(c.X - other.X) > 0.25 || Math.Abs(c.Y - other.Y) > 0.35) twins++;
            }
            Doubled = twins >= 3 && twins * 2 >= Cues.Count * 0.7;
        }

        static string Field(string[] names, string[] values, string name) { int i = Array.IndexOf(names, name); return i >= 0 && i < values.Length ? values[i].Trim() : ""; }
        static double Num(string s) { double d; return double.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out d) ? d : 0; }
        static void Positive(string s, ref double d) { double v = Num(s); if (v > 0) d = v; }
        static double AssTime(string s)
        {
            string[] p = s.Split(':');
            return p.Length == 3 ? Num(p[0]) * 3600 + Num(p[1]) * 60 + Num(p[2]) : 0;
        }

        // ---- output ---------------------------------------------------------------------------------------------

        public static string Plain(string s)
        {
            s = Regex.Replace(s, @"\{[^}]*\}", "");
            s = Regex.Replace(s, @"</?[A-Za-z][^>\n]*>", "");
            s = Entities(s.Replace("\\N", "\n").Replace("\\n", "\n").Replace("\\h", " "));
            var lines = new List<string>();
            foreach (string l in s.Split('\n')) if (l.Trim() != "") lines.Add(l.Trim());
            return string.Join("\n", lines.ToArray());
        }

        static string Entities(string s) { return s.Replace("&nbsp;", " ").Replace("&lt;", "<").Replace("&gt;", ">").Replace("&quot;", "\"").Replace("&#39;", "'").Replace("&amp;", "&"); }

        static string SrtTags(string s)
        {
            s = Regex.Replace(s, @"\{(?!\\)[^}]*\}", "");
            s = Regex.Replace(s, @"<\s*(/?)\s*([bius])\s*>", delegate(Match m) { return "{\\" + m.Groups[2].Value.ToLowerInvariant() + (m.Groups[1].Value == "" ? "1" : "0") + "}"; }, RegexOptions.IgnoreCase);
            s = Regex.Replace(s, @"<\s*font[^>]*?color\s*=\s*[""']?\s*(#?\w+)[^>]*>", delegate(Match m)
            {
                try
                {
                    string v = m.Groups[1].Value;
                    if (Regex.IsMatch(v, "^[0-9A-Fa-f]{6}$")) v = "#" + v;
                    System.Drawing.Color c = System.Drawing.ColorTranslator.FromHtml(v);
                    if (c.A == 0) return "";
                    return "{\\c&H" + c.B.ToString("X2") + c.G.ToString("X2") + c.R.ToString("X2") + "&}";
                }
                catch (Exception) { return ""; }
            }, RegexOptions.IgnoreCase);
            s = Regex.Replace(s, @"<\s*/\s*font\s*>", "{\\c}", RegexOptions.IgnoreCase);
            return Entities(Regex.Replace(s, @"</?[A-Za-z][^>\n]*>", ""));
        }

        public const string ScriptName = "subtitle.ass";
        // The external file on its way into the video as a track that can be switched on and off.
        public const string SoftSrt = "external.srt", SoftAss = "external.ass";
        public Soft Soft { get { return new Soft { Name = Ass ? SoftAss : SoftSrt, Language = Language() }; } }
        public void WriteSoft(string folder) { WriteClean(System.IO.Path.Combine(folder, Ass ? SoftAss : SoftSrt)); }

        // An edited command may name the script or the track whatever the settings say. A film without subtitles gets
        // an empty script, and a track with one empty line, because ffmpeg rejects a file without any.
        public static void Provide(string folder, List<string> args, SubtitleFile file, Settings s, bool stereo)
        {
            if (!File.Exists(System.IO.Path.Combine(folder, ScriptName)) && args.Exists(delegate(string x) { return x.IndexOf(ScriptName, StringComparison.OrdinalIgnoreCase) >= 0; }))
                (file ?? new SubtitleFile()).Write(folder, file != null && s.Effects, s.TextSize, stereo);
            foreach (string name in new[] { SoftSrt, SoftAss })
            {
                if (!args.Contains(name) || File.Exists(System.IO.Path.Combine(folder, name))) continue;
                if (file != null && file.Ass == (name == SoftAss)) { file.WriteSoft(folder); continue; }
                new SubtitleFile { Ass = name == SoftAss, Raw = "[Script Info]\nScriptType: v4.00+\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\nDialogue: 0,0:00:00.00,0:00:00.01,Default,,0,0,0,, \n",
                    Cues = new List<Cue> { new Cue { Start = 0, End = 0.01, Text = " " } } }.WriteSoft(folder);
            }
        }

        // The player takes a file with exactly the video's name: srt, then ass, then ssa.
        public static bool Beside(string stem) { return Array.Exists(Types, delegate(string t) { return File.Exists(stem + t); }); }
        public void WriteBeside(string video) { WriteClean(System.IO.Path.ChangeExtension(video, Ass ? ".ass" : ".srt")); }

        // The same text in UTF-8. The player does not know Big5 or Shift-JIS, and ffmpeg is strict about blank lines and numbers in an srt.
        void WriteClean(string target)
        {
            string text = Raw.TrimStart('\uFEFF');
            if (!Ass)
            {
                var b = new StringBuilder();
                int n = 0;
                foreach (Cue c in Cues)
                    b.Append(++n).Append('\n').Append(SrtStamp(c.Start)).Append(" --> ").Append(SrtStamp(c.End)).Append('\n')
                        .Append(Regex.Replace(c.Text, @"\n\s*\n+", "\n")).Append("\n\n");
                text = b.ToString();
            }
            using (var w = new StreamWriter(new FileStream(target, FileMode.CreateNew, FileAccess.Write), new UTF8Encoding(false))) w.Write(text.Replace("\n", "\r\n"));
        }

        static string SrtStamp(double t)
        {
            long ms = (long)Math.Round(t * 1000);
            return string.Format(CultureInfo.InvariantCulture, "{0:00}:{1:00}:{2:00},{3:000}", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
        }

        // The three-letter code Matroska uses, or null. The player remembers the language that was last chosen, so a track without one may be passed over.
        string Language()
        {
            string name = System.IO.Path.GetFileNameWithoutExtension(Path);
            var all = new StringBuilder();
            foreach (Cue c in Cues) all.Append(Plain(c.Text)).Append('\n');
            string text = all.ToString();
            int kana = 0, hangul = 0, han = 0, cyrillic = 0, latin = 0;
            foreach (char ch in text)
            {
                if (ch >= 0x3040 && ch <= 0x30FF) kana++;
                else if (ch >= 0xAC00 && ch <= 0xD7A3) hangul++;
                else if (ch >= 0x4E00 && ch <= 0x9FFF) han++;
                else if (ch >= 0x400 && ch <= 0x4FF) cyrillic++;
                else if (ch >= 'A' && ch <= 'Z' || ch >= 'a' && ch <= 'z' || ch >= 0xC0 && ch <= 0x24F) latin++;
            }
            if (han > 0 && Regex.IsMatch(name, @"(?:^|[._\- \[(&])(?:sc|chs|tc|cht|zh|zho|chi|chinese)(?:$|[._\- \])&])|[简繁中]", RegexOptions.IgnoreCase)) return "chi"; // also Chinese with Japanese
            if (hangul > han && hangul > kana && hangul * 10 > latin) return "kor";
            if (kana > han / 4 && kana * 10 > latin) return "jpn";
            if (han * 20 > latin) return han > 0 ? "chi" : null;
            if (cyrillic > latin) return "rus";
            Match mark = Regex.Match(name, @"[._\- \[(](en|eng|english|fr|fre|fra|de|ger|deu|es|spa|it|ita|pt|por)(?:[\])]|[._\-](?:us|gb|br|sdh|forced|default|full))*$", RegexOptions.IgnoreCase);
            if (mark.Success)
                switch (mark.Groups[1].Value.ToLowerInvariant().Substring(0, 2))
                {
                    case "en": return "eng"; case "fr": return "fre"; case "de": case "ge": return "ger"; case "es": case "sp": return "spa"; case "it": return "ita"; default: return "por";
                }
            return Regex.Matches(text, @"\b(?:the|you|and|what|is)\b", RegexOptions.IgnoreCase).Count * 60 > latin ? "eng" : null;
        }

        // Writes the script ffmpeg will draw. ASS keeps its own look when effects are wanted.
        // SRT has no look of its own, so it always gets the standard one, with its italics and colours if wanted.
        public void Write(string folder, bool effects, int size, bool stereo)
        {
            string target = System.IO.Path.Combine(folder, ScriptName);
            var utf8 = new UTF8Encoding(false);
            if (Ass && effects && !(stereo && Doubled))
            {
                int at = Raw.IndexOf("[Script Info]", StringComparison.OrdinalIgnoreCase);
                File.WriteAllText(target, at >= 0 ? Raw.Substring(at) : "[Script Info]\nScriptType: v4.00+\n\n" + Raw.TrimStart('\uFEFF', '\n', ' '), utf8);
                return;
            }
            var all = new StringBuilder();
            foreach (Cue c in Cues) all.Append(c.Text);
            var b = new StringBuilder();
            b.Append("[Script Info]\nScriptType: v4.00+\nPlayResX: 400\nPlayResY: 240\nWrapStyle: 0\nScaledBorderAndShadow: yes\n\n[V4+ Styles]\n"
                + "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
                + "Style: Default,").Append(FontFor(all.ToString())).Append(',')
                // libass counts the whole line height, which is 1.32 times the size of the characters in these fonts.
                .Append((size * 1.32).ToString("0.#", CultureInfo.InvariantCulture))
                .Append(",&H00FFFFFF,&H00FFFFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,1.2,0,2,10,10,8,1\n\n[Events]\n"
                + "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n");
            foreach (Cue c in effects && !Ass ? Cues : Merged())
                b.Append("Dialogue: 0,").Append(Stamp(c.Start)).Append(',').Append(Stamp(c.End)).Append(",Default,,0,0,0,,")
                    .Append((effects && !Ass ? SrtTags(c.Text) : Plain(c.Text).Replace("{", "(").Replace("}", ")")).Replace("\n", "\\N")).Append('\n');
            File.WriteAllText(target, b.ToString(), utf8);
        }

        // Layers, both eyes of a 3D script and frame-by-frame animation all repeat a text. Once is enough.
        List<Cue> Merged()
        {
            var result = new List<Cue>();
            var last = new Dictionary<string, Cue>();
            foreach (Cue c in Cues)
            {
                Cue p;
                string text = Plain(c.Text);
                if (last.TryGetValue(text, out p) && c.Start <= p.End + 0.05) { p.End = Math.Max(p.End, c.End); continue; }
                last[text] = p = new Cue { Start = c.Start, End = c.End, Text = text };
                result.Add(p);
            }
            return result;
        }

        static string Stamp(double t)
        {
            long cs = (long)Math.Round(t * 100);
            return string.Format(CultureInfo.InvariantCulture, "{0}:{1:00}:{2:00}.{3:00}", cs / 360000, cs / 6000 % 60, cs / 100 % 60, cs % 100);
        }

        // All of these come with Windows. libass looks elsewhere for characters a font does not have.
        static string FontFor(string text)
        {
            int kana = 0, hangul = 0, han = 0;
            foreach (char ch in text)
            {
                if (ch >= 0x3040 && ch <= 0x30FF) kana++;
                else if (ch >= 0xAC00 && ch <= 0xD7A3) hangul++;
                else if (ch >= 0x4E00 && ch <= 0x9FFF) han++;
            }
            if (hangul > han && hangul > kana) return "Malgun Gothic";
            return kana > han / 2 && kana > 20 ? "Yu Gothic" : "Microsoft YaHei";
        }

        // A moment near the wanted one at which a line is on screen, for the preview.
        public double MomentNear(double wanted, double duration)
        {
            double best = wanted, distance = double.MaxValue;
            foreach (Cue c in Cues)
            {
                double mid = (c.Start + Math.Min(c.End, c.Start + 6)) / 2;
                if (duration > 0 && mid > duration - 0.5) continue;
                if (Math.Abs(mid - wanted) < distance) { distance = Math.Abs(mid - wanted); best = mid; }
            }
            return best;
        }
    }

    public static class TextFile
    {
        // Common characters of each language. Text decoded with the wrong table rarely contains them.
        const string Simplified = "的一是不了人我在有他这中大来上国个到说们为子和你地出道也时年得就那要下以生会自着去之过家学对可她里后小么心多天而能好都然没日于起还发成事只作当想看文无开手十用主行方又如前所本见经头面公同三已老从动两长知样现分将外但身些与高意进把法此实回二理美点月明其种声全工己话儿者向情部正名定女问力机给等几很业最间新什打便位因重被走电四第门相次东政海口使教西再平真听世气信北少关并内加化由却代军产入先山五太水万市眼体别处总才场师书比住员九笑性通目华报立马命张活难神数件安表原车白应路期叫死常提感金何更反合放做系计或司利受光王果亲界及今京务制解各任至清物台象记边共风战干接它许八特觉望直服毛林题建南度统色字请交爱让认算论百吃义科怎元社术结六功指思非流每青管夫连远资队跟带花快条院变联言权往展该领传近留红治决周保达办运武半候七必城父强步完革深区即求品士转量空甚众技轻程告江语英基派满式李息写呢识极令黄德收脸钱党倒未持取设始版双历越史商千片容研像找友孩站广改议形委早房音火际则首单据导影失拿网香似斯专石若兵弟谁校读志飞观争究包组造落视济喜离虽坏兴切格般具吗吧啊哦嗯呀";
        const string Traditional = "的一是不了人我在有他這中大來上國個到說們為子和你地出道也時年得就那要下以生會自著去之過家學對可她裡後小麼心多天而能好都然沒日於起還發成事只作當想看文無開手十用主行方又如前所本見經頭面公同三已老從動兩長知樣現分將外但身些與高意進把法此實回二理美點月明其種聲全工己話兒者向情部正名定女問力機給等幾很業最間新什打便位因重被走電四第門相次東政海口使教西再平真聽世氣信北少關並內加化由卻代軍產入先山五太水萬市眼體別處總才場師書比住員九笑性通目華報立馬命張活難神數件安表原車白應路期叫死常提感金何更反合放做系計或司利受光王果親界及今京務制解各任至清物台象記邊共風戰幹接它許八特覺望直服毛林題建南度統色字請交愛讓認算論百吃義科怎元社術結六功指思非流每青管夫連遠資隊跟帶花快條院變聯言權往展該領傳近留紅治決周保達辦運武半候七必城父強步完革深區即求品士轉量空甚眾技輕程告江語英基派滿式李息寫呢識極令黃德收臉錢黨倒未持取設始版雙歷越史商千片容研像找友孩站廣改議形委早房音火際則首單據導影失拿網香似斯專石若兵弟誰校讀志飛觀爭究包組造落視濟喜離雖壞興切格般具嗎吧啊哦嗯呀";

        public static string Decode(byte[] b)
        {
            if (b.Length >= 4 && b[0] == 0xFF && b[1] == 0xFE && b[2] == 0 && b[3] == 0) return Encoding.UTF32.GetString(b, 4, b.Length - 4);
            if (b.Length >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) return Encoding.UTF8.GetString(b, 3, b.Length - 3);
            if (b.Length >= 2 && b[0] == 0xFF && b[1] == 0xFE) return Encoding.Unicode.GetString(b, 2, b.Length - 2);
            if (b.Length >= 2 && b[0] == 0xFE && b[1] == 0xFF) return Encoding.BigEndianUnicode.GetString(b, 2, b.Length - 2);
            // UTF-16 without a mark: line ends and digits leave a zero in every second byte.
            int even = 0, odd = 0, n = Math.Min(b.Length, 4000);
            for (int i = 0; i < n; i++) if (b[i] == 0) { if (i % 2 == 0) even++; else odd++; }
            if (odd > n / 10 && odd > even * 4) return Encoding.Unicode.GetString(b);
            if (even > n / 10 && even > odd * 4) return Encoding.BigEndianUnicode.GetString(b);
            string s = Try(b, 65001);
            if (s != null) return s;

            string best = null;
            double top = 0.15; // below this nothing looks like real text
            foreach (int page in new[] { 936, 950, 932, 949, 1251 })
            {
                string t = Try(b, page) ?? Damaged(b, page);
                if (t == null) continue;
                double score = Score(t, page);
                if (score > top) { top = score; best = t; }
            }
            if (best != null) return best;
            // Mostly valid UTF-8 with a few broken bytes, otherwise Western European.
            s = Encoding.UTF8.GetString(b);
            int bad = 0, wide = 0;
            foreach (char c in s) { if (c == '\uFFFD') bad++; else if (c > 127) wide++; }
            return wide > bad * 4 ? s : Encoding.GetEncoding(1252).GetString(b);
        }

        static string Try(byte[] b, int page)
        {
            try { return Encoding.GetEncoding(page == 936 ? 54936 : page, EncoderFallback.ExceptionFallback, DecoderFallback.ExceptionFallback).GetString(b); }
            catch (Exception) { return null; }
        }

        // A few bad bytes must not rule an encoding out.
        static string Damaged(byte[] b, int page)
        {
            try
            {
                string t = Encoding.GetEncoding(page == 936 ? 54936 : page, EncoderFallback.ReplacementFallback, new DecoderReplacementFallback("\uFFFD")).GetString(b);
                int bad = 0, wide = 0;
                foreach (char c in t) { if (c == '\uFFFD') bad++; else if (c > 127) wide++; }
                return bad * 50 < wide ? t : null;
            }
            catch (Exception) { return null; }
        }

        static double Score(string t, int page)
        {
            int hit = 0, all = 0;
            char before = ' ';
            foreach (char c in t)
            {
                char previous = before;
                before = c;
                if (c < 128 || (c >= 0x3000 && c <= 0x303F) || c >= 0xFF00) continue;
                all++;
                switch (page)
                {
                    case 936: if (Simplified.IndexOf(c) >= 0 || (c >= 0x3041 && c <= 0x30FE)) hit++; break;
                    case 950: if (Traditional.IndexOf(c) >= 0) hit++; break;
                    case 932: if ((c >= 0x3041 && c <= 0x30FE) || Traditional.IndexOf(c) >= 0) hit++; break;
                    case 949: if (c >= 0xAC00 && c <= 0xD7A3) hit++; break;
                    case 1251: if (c >= 0x430 && c <= 0x44F && previous >= 0x410 && previous <= 0x44F) hit++; break; // French accents stand alone
                }
            }
            if (all == 0) return 0;
            double score = (double)hit / all;
            // Most Chinese byte pairs are also Korean syllables or Russian letters, so those two have to be almost pure.
            if (page == 949 && score < 0.9 || page == 1251 && score < 0.6) return 0;
            return page == 949 ? score * 0.6 : score;
        }
    }
}
