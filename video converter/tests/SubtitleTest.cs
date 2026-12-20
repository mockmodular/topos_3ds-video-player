// Subtitle files: encodings, damaged SRT, ASS, choice of file. Prints only what is wrong, then the totals.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using Topos;

static class SubtitleTest
{
    static int good, bad;
    static void Check(string name, object got, object want)
    {
        if (Equals(got, want)) { good++; return; }
        bad++; Console.WriteLine("WRONG " + name + "\n   got  " + got + "\n   want " + want);
    }
    static SubtitleFile Load(string dir, string name, byte[] data) { string p = Path.Combine(dir, name); File.WriteAllBytes(p, data); return SubtitleFile.Load(p); }
    static SubtitleFile Load(string dir, string name, string text) { return Load(dir, name, Encoding.UTF8.GetBytes(text)); }

    static int Main(string[] a)
    {
        Console.OutputEncoding = Encoding.UTF8;
        string dir = Path.Combine(a[0], "subs"); if (Directory.Exists(dir)) Directory.Delete(dir, true); Directory.CreateDirectory(dir);

        string[,] texts = {
            { "gb18030", "你们到底在说什么？我们现在必须离开这里。\r\n他知道这件事，但是没有告诉我。" },
            { "gb18030", "好的。" },
            { "big5", "你們到底在說什麼？我們現在必須離開這裡。\r\n他知道這件事，但是沒有告訴我。" },
            { "shift_jis", "どうしてここにいるの？早く逃げなさい！\r\n私はあなたを信じています。" },
            { "euc-kr", "여기서 뭐 하는 거예요? 빨리 가야 해요.\r\n나는 당신을 믿습니다." },
            { "windows-1251", "Что ты здесь делаешь? Нам нужно уходить.\r\nЯ верю тебе." },
            { "windows-1252", "Où étais-tu passé ? Très bien, ça va être prêt à côté.\r\nJ'espère que l'été sera là." },
            { "windows-1252", "Müssen wir schon gehen? Schön, größer, über Österreich." },
            { "us-ascii", "Plain English text." } };
        for (int i = 0; i < texts.GetLength(0); i++)
        {
            string srt = "1\r\n00:00:01,000 --> 00:00:02,000\r\n" + texts[i, 1] + "\r\n\r\n";
            Check("encoding " + texts[i, 0] + " " + i, TextFile.Decode(Encoding.GetEncoding(texts[i, 0]).GetBytes(srt)), srt);
            Check("utf-8 " + i, TextFile.Decode(Encoding.UTF8.GetBytes(srt)), srt);
            Check("utf-16 " + i, TextFile.Decode(Encoding.Unicode.GetBytes(srt)), srt);
            Check("utf-16be " + i, TextFile.Decode(Encoding.BigEndianUnicode.GetBytes(srt)), srt);
            var marked = new List<byte>(Encoding.Unicode.GetPreamble()); marked.AddRange(Encoding.Unicode.GetBytes(srt));
            Check("utf-16 bom " + i, TextFile.Decode(marked.ToArray()), srt);
        }

        SubtitleFile s = Load(dir, "odd.srt", "\uFEFF1\n00:00:01,000 --> 00:00:02,500\nfirst\n2\n00:00:03.5-->00:00:04\nno blank line before\n\nblank inside\n\n3\n0:0:5,0 --> 0:0:6,0 X1:1\n1984\n\n4\n00:00:08,000 --> 00:00:07,000\nbackwards\n\n5\n00:00:09,000 --> 00:00:10,000\n\n\n6\n01:10,000 --> 01:12,000\n<i>no hours</i> {\\an8}top");
        Check("odd count", s.Cues.Count, 4);
        Check("odd 1", s.Cues[0].Text + s.Cues[0].End, "first2.5");
        Check("odd 2", s.Cues[1].Text, "no blank line before\n\nblank inside");
        Check("odd 3 is a number", s.Cues[2].Text, "1984");
        Check("odd 4", s.Cues[3].Start + " " + SubtitleFile.Plain(s.Cues[3].Text), "70 no hours top");
        Check("empty", Load(dir, "empty.srt", "") == null, true);
        Check("garbage", Load(dir, "garbage.srt", "hello\nworld") == null, true);

        s = Load(dir, "tags.srt", "1\n00:00:01,000 --> 00:00:02,000\n<i>a</i> <font color=\"#FF8000\">b</font> <font face=\"x\" color=red>c</font> {y:i}d 1 < 2 &amp; <3\n");
        string body = Script(s, dir, true, false);
        Check("tags kept", body, "{\\i1}a{\\i0} {\\c&H0080FF&}b{\\c} {\\c&H0000FF&}c{\\c} d 1 < 2 & <3");
        Check("tags dropped", Script(s, dir, false, false), "a b c d 1 < 2 & <3");

        string head = "; comment first\n[Script Info]\nPlayResX: 1920\nPlayResY: 1080\n\n[V4+ Styles]\nFormat: Name, Fontname, Fontsize, MarginL, MarginR, MarginV\nStyle: Main,Arial,60,20,20,40\nStyle: Left,Arial,60,0,960,40\nStyle: Right,Arial,60,960,0,40\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
        s = Load(dir, "look.ass", head + "Dialogue: 0,0:00:01.00,0:00:02.00,Main,,0,0,0,,{\\blur2\\c&HFF&}Hello, world\\Nsecond\nDialogue: 1,0:00:01.00,0:00:02.00,Main,,0,0,0,,{\\blur0}Hello, world\\Nsecond\n"
            + "Dialogue: 0,0:00:01.00,0:00:02.00,Main,,0,0,0,,{\\p1}m 0 0 l 100 0{\\p0}\nComment: 0,0:00:01.00,0:00:02.00,Main,,0,0,0,,note\nDialogue: 0,0:00:03.00,0:00:04.00,Main,,0,0,0,fx,ka\n"
            + "Dialogue: 0,0:00:05.00,0:00:05.04,Main,,0,0,0,,{\\pos(10,10)}sign\nDialogue: 0,0:00:05.04,0:00:05.08,Main,,0,0,0,,{\\pos(12,10)}sign\n");
        Check("ass plain merges layers and frames", Script(s, dir, false, true), "Hello, world\\Nsecond|sign");
        Check("ass not doubled", s.Doubled, false);
        Script(s, dir, true, true);
        Check("ass kept from its header on", File.ReadAllText(Path.Combine(dir, SubtitleFile.ScriptName)).StartsWith("[Script Info]\nPlayResX: 1920"), true);
        var b = new StringBuilder(head);
        for (int i = 1; i < 9; i++) foreach (string side in new[] { "Left", "Right" }) b.Append("Dialogue: 0,0:00:0" + i + ".00,0:00:0" + i + ".90," + side + ",,0,0,0,,line " + i + "\n");
        s = Load(dir, "sbs.ass", b.ToString());
        Check("3d script noticed", s.Doubled, true);
        Check("3d script once per eye", Script(s, dir, true, true).Split('|').Length, 8);
        Check("ass named srt", Load(dir, "wrong.srt", b.ToString()).Ass, true);

        // which file
        string d2 = Path.Combine(dir, "pick"); Directory.CreateDirectory(d2);
        string film = Path.Combine(d2, "My Film [2024].mkv"), srt1 = "1\n00:00:01,000 --> 00:00:02,000\nx\n", ass1 = head + "Dialogue: 0,0:00:01.00,0:00:02.00,Main,,0,0,0,,x\n";
        Func<string> pick = delegate { SubtitleFile f = SubtitleFile.Find(film, null); return f == null ? "none" : Path.GetFileName(f.Path); };
        Check("none", pick(), "none");
        File.WriteAllText(Path.Combine(d2, "My Film [2024] 2.srt"), srt1); File.WriteAllText(Path.Combine(d2, "My Film [2024].part2.srt"), srt1);
        Check("other film's file", pick(), "none");
        File.WriteAllText(Path.Combine(d2, "My Film [2024].eng.srt"), srt1); Check("language", pick(), "My Film [2024].eng.srt");
        File.WriteAllText(Path.Combine(d2, "My Film [2024].zh-CN.default.srt"), srt1); Check("chinese first", pick(), "My Film [2024].zh-CN.default.srt");
        File.WriteAllText(Path.Combine(d2, "My Film [2024].ssa"), ass1); Check("exact name first", pick(), "My Film [2024].ssa");
        File.WriteAllText(Path.Combine(d2, "my film [2024].ASS"), ass1); Check("ass before ssa", pick(), "my film [2024].ASS");
        File.WriteAllText(Path.Combine(d2, "My Film [2024].srt"), srt1); Check("srt before ass", pick(), "My Film [2024].srt");
        File.WriteAllText(Path.Combine(d2, "My Film [2024].srt"), "broken"); Check("unusable srt is skipped", pick(), "my film [2024].ASS");
        Console.WriteLine("subtitles: " + good + " right, " + bad + " wrong");
        return bad;
    }

    static string Script(SubtitleFile s, string dir, bool effects, bool stereo)
    {
        s.Write(dir, effects, 16, stereo);
        var r = new List<string>();
        foreach (string l in File.ReadAllLines(Path.Combine(dir, SubtitleFile.ScriptName))) if (l.StartsWith("Dialogue")) r.Add(l.Split(new[] { ',' }, 10)[9]);
        return string.Join("|", r.ToArray());
    }
}
