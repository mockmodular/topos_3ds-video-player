// topos video converter: settings, source probing, filter/command building, ffmpeg runner.
// No UI code here. C# 5 only, so the csc.exe that ships with Windows can build it.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

namespace Topos
{
    public enum Kind { Auto, Stereo, Flat }
    public enum Arrange { Auto, SideBySide, TopBottom }
    public enum PixelShape { Auto, Square, Stretched }    // Stretched: each pixel counts twice along the squeezed axis
    public enum Fit { Crop, Pad }
    public enum VideoCodec { H264, Mpeg2 }
    public enum VideoEncoder { Cpu, Nvidia }              // who makes the H.264
    public enum AudioTracks { All, First, None }

    public sealed class Settings
    {
        public Kind Kind = Kind.Auto;
        public Arrange Arrange = Arrange.Auto;
        public PixelShape Pixels = PixelShape.Auto;
        public bool SwapEyes;
        public Fit Fit = Fit.Crop;
        public bool Squeezed;                 // 3D only: 400x240 with 2:1 pixels instead of 800x240
        public string Fps = "";               // "" = same as source, else an ffmpeg rate such as 20 or 24000/1001
        public VideoCodec Codec = VideoCodec.H264;
        public int Crf = 16;
        public string Speed = "slow";
        public int VideoKbps = 2000;          // MPEG-2
        public VideoEncoder Encoder = VideoEncoder.Cpu;
        // NVENC, after the 1.4 script. CQ 15 measured the same quality as x264 at CRF 16, in a file about half as large again.
        public int Cq = 15, NvPreset = 7, NvMaxKbps = 5000, NvPasses = 2, NvAq = 15;
        public bool NvSpatial = true, NvTemporal = true;
        // x264, after the 3.1 script. AqStrength in tenths, Qcomp in hundredths.
        public string Tune = "";
        public int AqMode = 3, AqStrength = 10, Qcomp = 65;
        public int Refs = 4, BFrames = 4;     // both H.264 encoders
        public int KeySeconds;                // longest distance between keyframes, 0 = the encoder's default
        public bool GpuDecode = true, FineScale = true;
        public bool AudioMp2;
        public int AudioKbps = 128;
        public AudioTracks Tracks = AudioTracks.All;
        public bool KeepSubtitles = true;     // embedded text tracks
        public bool Embed;                    // the external file becomes a track. With neither this nor Burn it is copied next to the video
        public bool Burn;                     // external file with the film's name
        public bool Effects = true;
        public int TextSize = 16;             // height of a character on the 240 line screen
        public int Depth = DefaultDepth;      // pixels each eye's text moves on the 400 pixel wide screen, + = towards the viewer
        public int LimitSeconds;              // 0 = whole file

        // The same unit, sign and default as Subtitles > 3d depth in the player.
        public const int DefaultDepth = 1, MinDepth = -8, MaxDepth = 12;

        public Settings Clone() { return (Settings)MemberwiseClone(); }

        public static readonly string[] Speeds = { "ultrafast", "veryfast", "fast", "medium", "slow", "slower", "veryslow" };
        public static readonly string[] FpsValues = { "", "20", "24000/1001", "24", "25", "30" };
        public static readonly int[] AudioRates = { 96, 128, 160, 192 };
        public static readonly int[] TextSizes = { 14, 16, 18, 21 };
        public static readonly string[] Tunes = { "", "film", "animation", "grain" };
        public static readonly int[] KeyValues = { 0, 5, 2, 1 };
        public const int PresetCount = 2;

        public bool Nvenc { get { return Codec == VideoCodec.H264 && Encoder == VideoEncoder.Nvidia; } }

        // These follow the release scripts.
        public static Settings Preset(int index)
        {
            var s = new Settings();
            if (index >= 1)
            {
                s.Codec = VideoCodec.Mpeg2;
                s.AudioMp2 = true;
                s.AudioKbps = 96;
            }
            return s;
        }

        // Only what a preset is about: the format for a console. The rest describes the film or is taste.
        public bool Matches(Settings p)
        {
            return Squeezed == p.Squeezed && Fps == p.Fps && Codec == p.Codec
                && KeySeconds == p.KeySeconds && FineScale == p.FineScale
                && (Codec != VideoCodec.H264 ? VideoKbps == p.VideoKbps : Refs == p.Refs && BFrames == p.BFrames && (Nvenc
                    ? Cq == p.Cq && NvPreset == p.NvPreset && NvMaxKbps == p.NvMaxKbps && NvPasses == p.NvPasses && NvSpatial == p.NvSpatial && NvTemporal == p.NvTemporal && NvAq == p.NvAq
                    : Crf == p.Crf && Speed == p.Speed && Tune == p.Tune && AqMode == p.AqMode && AqStrength == p.AqStrength && Qcomp == p.Qcomp))
                && (Tracks == AudioTracks.None || (AudioMp2 == p.AudioMp2 && AudioKbps == p.AudioKbps));
        }

        public int FindPreset()
        {
            for (int i = 0; i < PresetCount; i++) if (Matches(Preset(i))) return i;
            return -1;
        }

        public void ApplyPreset(int index)
        {
            Settings p = Preset(index);
            Squeezed = p.Squeezed; Fps = p.Fps; Codec = p.Codec;
            Crf = p.Crf; Speed = p.Speed; VideoKbps = p.VideoKbps; KeySeconds = p.KeySeconds; FineScale = p.FineScale; Refs = p.Refs; BFrames = p.BFrames;
            Cq = p.Cq; NvPreset = p.NvPreset; NvMaxKbps = p.NvMaxKbps; NvPasses = p.NvPasses; NvSpatial = p.NvSpatial; NvTemporal = p.NvTemporal; NvAq = p.NvAq;
            Tune = p.Tune; AqMode = p.AqMode; AqStrength = p.AqStrength; Qcomp = p.Qcomp;
            AudioMp2 = p.AudioMp2; AudioKbps = p.AudioKbps;
        }

        public Dictionary<string, string> ToMap()
        {
            var m = new Dictionary<string, string>();
            m["kind"] = Kind.ToString(); m["arrange"] = Arrange.ToString(); m["pixels"] = Pixels.ToString(); m["swap"] = SwapEyes ? "1" : "0";
            m["fit"] = Fit.ToString(); m["squeezed"] = Squeezed ? "1" : "0";
            m["fps"] = Fps; m["codec"] = Codec.ToString(); m["crf"] = Crf.ToString(); m["speed"] = Speed;
            m["video_kbps"] = VideoKbps.ToString(); m["audio_mp2"] = AudioMp2 ? "1" : "0";
            m["audio_kbps"] = AudioKbps.ToString(); m["tracks"] = Tracks.ToString();
            m["keep_subtitles"] = KeepSubtitles ? "1" : "0"; m["embed_external"] = Embed ? "1" : "0"; m["burn_external"] = Burn ? "1" : "0"; m["effects"] = Effects ? "1" : "0";
            m["text_size"] = TextSize.ToString(); m["depth"] = Depth.ToString();
            m["encoder"] = Encoder.ToString(); m["cq"] = Cq.ToString(); m["nv_preset"] = NvPreset.ToString(); m["nv_max_kbps"] = NvMaxKbps.ToString();
            m["nv_passes"] = NvPasses.ToString(); m["nv_spatial"] = NvSpatial ? "1" : "0"; m["nv_temporal"] = NvTemporal ? "1" : "0"; m["nv_aq"] = NvAq.ToString();
            m["tune"] = Tune; m["aq_mode"] = AqMode.ToString(); m["aq_strength"] = AqStrength.ToString(); m["qcomp"] = Qcomp.ToString();
            m["refs"] = Refs.ToString(); m["bframes"] = BFrames.ToString(); m["key_seconds"] = KeySeconds.ToString();
            m["gpu_decode"] = GpuDecode ? "1" : "0"; m["fine_scale"] = FineScale ? "1" : "0";
            return m;
        }

        static void Read<T>(Dictionary<string, string> m, string key, ref T field) where T : struct
        {
            string v; T t;
            if (m.TryGetValue(key, out v) && Enum.TryParse(v, out t) && Enum.IsDefined(typeof(T), t)) field = t;
        }
        static void Read(Dictionary<string, string> m, string key, ref bool field) { string v; if (m.TryGetValue(key, out v)) field = v == "1"; }
        static void Read(Dictionary<string, string> m, string key, ref int field, int min, int max)
        {
            string v; int n;
            if (m.TryGetValue(key, out v) && int.TryParse(v, out n)) field = Math.Max(min, Math.Min(max, n));
        }

        public static Settings FromMap(Dictionary<string, string> m)
        {
            var s = new Settings();
            string v;
            Read(m, "kind", ref s.Kind); Read(m, "arrange", ref s.Arrange); Read(m, "pixels", ref s.Pixels); Read(m, "swap", ref s.SwapEyes);
            Read(m, "fit", ref s.Fit); Read(m, "squeezed", ref s.Squeezed); Read(m, "codec", ref s.Codec); Read(m, "tracks", ref s.Tracks);
            if (m.TryGetValue("fps", out v) && Array.IndexOf(FpsValues, v) >= 0) s.Fps = v;
            if (m.TryGetValue("speed", out v) && Array.IndexOf(Speeds, v) >= 0) s.Speed = v;
            Read(m, "crf", ref s.Crf, 10, 30); Read(m, "video_kbps", ref s.VideoKbps, 500, 8000);
            Read(m, "audio_mp2", ref s.AudioMp2); Read(m, "audio_kbps", ref s.AudioKbps, 0, 1000);
            if (Array.IndexOf(AudioRates, s.AudioKbps) < 0) s.AudioKbps = 128;
            Read(m, "keep_subtitles", ref s.KeepSubtitles); Read(m, "embed_external", ref s.Embed); Read(m, "burn_external", ref s.Burn); Read(m, "effects", ref s.Effects);
            Read(m, "text_size", ref s.TextSize, 0, 1000);
            if (Array.IndexOf(TextSizes, s.TextSize) < 0) s.TextSize = 16;
            Read(m, "depth", ref s.Depth, MinDepth, MaxDepth);
            Read(m, "encoder", ref s.Encoder); Read(m, "cq", ref s.Cq, 10, 30); Read(m, "nv_preset", ref s.NvPreset, 1, 7); Read(m, "nv_max_kbps", ref s.NvMaxKbps, 1000, 14000);
            Read(m, "nv_passes", ref s.NvPasses, 0, 2); Read(m, "nv_spatial", ref s.NvSpatial); Read(m, "nv_temporal", ref s.NvTemporal); Read(m, "nv_aq", ref s.NvAq, 1, 15);
            if (m.TryGetValue("tune", out v) && Array.IndexOf(Tunes, v) >= 0) s.Tune = v;
            Read(m, "aq_mode", ref s.AqMode, 0, 3); Read(m, "aq_strength", ref s.AqStrength, 0, 30); Read(m, "qcomp", ref s.Qcomp, 0, 100);
            Read(m, "refs", ref s.Refs, 1, 4); Read(m, "bframes", ref s.BFrames, 0, 4); Read(m, "key_seconds", ref s.KeySeconds, 0, 1000);
            if (Array.IndexOf(KeyValues, s.KeySeconds) < 0) s.KeySeconds = 0;
            Read(m, "gpu_decode", ref s.GpuDecode); Read(m, "fine_scale", ref s.FineScale);
            return s;
        }
    }

    public sealed class SubtitleStream { public int Index; public string Codec; }

    public enum Why { Content, Tag, Name, Shape, Unclear }

    // How one film is going to be read, after the automatic choices and the user's settings.
    public sealed class EyeView
    {
        public bool Stereo, TopBottom, Swap, Half;
        public long SarNum, SarDen;           // shape of one eye's pixels
    }

    public sealed class SourceInfo
    {
        public int VideoIndex = -1;           // absolute stream index
        public int Width, Height;
        public string Format = "", Matrix = "unknown", Primaries = "unknown", Transfer = "unknown";
        public long SarNum = 1, SarDen = 1;
        public string Fps = "", Tbr = "";
        public double Duration;               // seconds, 0 = unknown
        public bool Interlaced, DolbyVision5;
        public List<int> Audio = new List<int>(); // absolute indexes of tracks ffmpeg can decode
        public List<SubtitleStream> Subtitles = new List<SubtitleStream>();
        public string Error;                  // null when usable
        public const string NoVideo = "no video stream";
        public string VideoCodec = "";
        public bool FirstVideo = true, FirstAudio = true, AllAudio = true; // no earlier or other stream was left out

        // Result of the automatic 3D detection.
        public bool Stereo, TopBottom, Swapped;
        public Why Why = Why.Unclear;
        public double SideScore, TopScore;    // how alike the halves are, 1 = the same picture
        public string StereoTag = "";         // what the container says
        bool namedStereo, namedTop, namedHalf, namedFull;

        public bool Hdr { get { return Same(Transfer, "smpte2084") || Same(Transfer, "arib-std-b67"); } }
        public double Sar { get { return (double)SarNum / SarDen; } }
        public double Aspect { get { return Height == 0 ? 0 : (double)Width / Height * Sar; } }
        static bool Same(string a, string b) { return string.Equals(a, b, StringComparison.OrdinalIgnoreCase); }

        static readonly Regex StreamLine = new Regex(@"^\s*Stream #0:(\d+)(?:\[[^\]]*\])?(?:\([^)]*\))*: (Video|Audio|Subtitle): ([\w-]+)(.*)$");

        public static SourceInfo Probe(string ffmpeg, string file, Action<Process> started)
        {
            // First pass reads the stream list, second reads the first decoded frame's tags, then the picture is looked at.
            var info = new SourceInfo();
            string text = Ffmpeg.Capture(ffmpeg, new[] { "-hide_banner", "-nostdin", "-i", file }, started);
            info.ParseStreams(text);
            if (info.VideoIndex < 0) { info.Error = text.Contains("Input #0") ? NoVideo : Ffmpeg.LastError(text); return info; }
            text = Ffmpeg.Capture(ffmpeg, new[] { "-hide_banner", "-nostdin", "-nostats", "-loglevel", "info", "-i", file,
                "-map", "0:" + info.VideoIndex, "-an", "-sn", "-dn", "-vf", "showinfo=checksum=0", "-frames:v", "1", "-f", "null", "-" }, started);
            info.ParseFrame(text);
            if (info.Width <= 0 || info.Height <= 0) { info.Error = Ffmpeg.LastError(text); return info; }
            info.ReadName(System.IO.Path.GetFileNameWithoutExtension(file));
            info.Compare(ffmpeg, file, started);
            info.Decide();
            return info;
        }

        public void ParseStreams(string text)
        {
            int current = -1;
            foreach (string raw in text.Split('\n'))
            {
                string line = raw.TrimEnd('\r');
                Match m = Regex.Match(line, @"^\s*Duration: (\d+):(\d+):(\d+(?:\.\d+)?)");
                if (m.Success && Duration == 0)
                    Duration = Num(m.Groups[1].Value) * 3600 + Num(m.Groups[2].Value) * 60 + Num(m.Groups[3].Value);
                if (current >= 0 && current == VideoIndex) SideData(line);
                m = StreamLine.Match(line);
                if (!m.Success) continue;
                int index = current = int.Parse(m.Groups[1].Value);
                string codec = m.Groups[3].Value, rest = m.Groups[4].Value;
                bool known = codec != "none" && codec != "unknown";
                switch (m.Groups[2].Value)
                {
                    case "Video":
                        if (VideoIndex >= 0) break;
                        if (!known || rest.Contains("(attached pic)") || rest.Contains("(still image)")) { FirstVideo = false; break; }
                        VideoIndex = index; VideoCodec = codec;
                        Match f = Regex.Match(rest, @"([\d.]+k?) fps"); if (f.Success) Fps = f.Groups[1].Value;
                        f = Regex.Match(rest, @"([\d.]+k?) tbr"); if (f.Success) Tbr = f.Groups[1].Value;
                        Interlaced = Regex.IsMatch(rest, @"\b(top|bottom) (coded )?first\b");
                        break;
                    case "Audio":
                        if (known && !Regex.IsMatch(rest, @"\b0 channels")) Audio.Add(index);
                        else { AllAudio = false; if (Audio.Count == 0) FirstAudio = false; }
                        break;
                    case "Subtitle": Subtitles.Add(new SubtitleStream { Index = index, Codec = codec }); break;
                }
            }
        }

        void SideData(string line)
        {
            Match m = Regex.Match(line, @"stereo ?3d: *(.*)$", RegexOptions.IgnoreCase);
            if (m.Success && StereoTag == "") StereoTag = m.Groups[1].Value.Trim().ToLowerInvariant();
            if (Regex.IsMatch(line, @"DOVI configuration record:.*profile: 5\b")) DolbyVision5 = true;
        }

        public void ParseFrame(string text)
        {
            foreach (string line in text.Split('\n'))
            {
                if (!line.StartsWith("[Parsed_showinfo_0")) continue;
                SideData(line.TrimEnd('\r'));
                Match m = Regex.Match(line, @"\] n: *\d+ ");
                if (m.Success)
                {
                    m = Regex.Match(line, @" fmt:(\S+)"); if (m.Success) Format = m.Groups[1].Value;
                    m = Regex.Match(line, @" s:(\d+)x(\d+)");
                    if (m.Success) { Width = int.Parse(m.Groups[1].Value); Height = int.Parse(m.Groups[2].Value); }
                    m = Regex.Match(line, @" sar:(\d+)/(\d+)");
                    if (m.Success)
                    {
                        long n = (long)Num(m.Groups[1].Value), d = (long)Num(m.Groups[2].Value);
                        // Nonsense values are treated like missing ones.
                        if (n > 0 && d > 0 && n <= d * 8 && d <= n * 8) { SarNum = n; SarDen = d; }
                    }
                    if (Regex.IsMatch(line, @" i:[TB] ")) Interlaced = true;
                }
                m = Regex.Match(line, @"color_range:\s*\S+ color_space:\s*(\S+) color_primaries:\s*(\S+) color_trc:\s*(\S+)");
                if (m.Success) { Matrix = Tag(m.Groups[1].Value); Primaries = Tag(m.Groups[2].Value); Transfer = Tag(m.Groups[3].Value); }
            }
        }
        static string Tag(string s) { return s == "reserved" || s == "unspecified" || s == "unspec" ? "unknown" : s; }

        // ---- 3D or not ------------------------------------------------------------------------------------------

        public void ReadName(string name)
        {
            string n = " " + Regex.Replace(name.ToLowerInvariant(), @"[^\p{L}\p{Nd}]+", " ") + " ";
            bool side = Regex.IsMatch(n, @" (?:(?:3d)?[hf]? ?sbs(?:3d)?|(?:half|full) ?sbs|side by side|lr|rl) |左右"),
                top = Regex.IsMatch(n, @" (?:[hf] ?(?:ou|tab|tb)|(?:half|full) (?:ou|tab|tb)|tab|ou|over under|top (?:and )?bottom) |上下");
            namedTop = top && !side;
            namedStereo = side || top || Regex.IsMatch(n, @" 3d |立体");
            namedHalf = Regex.IsMatch(n, @" (?:3d)?h ?(?:sbs|ou|tab|tb) | half |半宽|半高");
            namedFull = Regex.IsMatch(n, @" (?:3d)?f ?(?:sbs|ou|tab|tb) | full (?:sbs|ou|tab|tb) |全宽|全高");
        }

        const int SampleW = 128, SampleH = 72;

        // Looks at key frames spread over the film. Both halves of a 3D frame show the same scene, halves of a 2D frame do not.
        void Compare(string ffmpeg, string file, Action<Process> started)
        {
            var side = new List<double>(); var top = new List<double>();
            string folder = Ffmpeg.NewFolder(), sample = System.IO.Path.Combine(folder, "sample.gray");
            try
            {
                int[] order = { 30, 60, 45, 75, 15, 85, 37, 52, 67, 22, 8, 92 };
                for (int i = 0; i < order.Length; i++)
                {
                    if (Duration < 1 && i > 0) break;
                    double at = Duration < 1 ? 0 : Duration * order[i] / 100;
                    var args = new List<string> { "-v", "error", "-nostdin", "-y" };
                    if (at > 0) args.AddRange(new[] { "-ss", at.ToString("0.###", CultureInfo.InvariantCulture), "-noaccurate_seek", "-skip_frame", "nokey" });
                    args.AddRange(new[] { "-i", file, "-map", "0:" + VideoIndex, "-frames:v", "1", "-fps_mode", "passthrough", // otherwise frames before the seek point are dropped
                        "-vf", ColorTags(true) + ",scale=" + SampleW + ":" + SampleH + ":flags=area,format=gray", "-f", "rawvideo", sample });
                    File.Delete(sample);
                    Ffmpeg.Capture(ffmpeg, args, started);
                    if (!File.Exists(sample)) continue;
                    byte[] g = File.ReadAllBytes(sample);
                    if (g.Length < SampleW * SampleH) continue;
                    double s = Alike(g, false), t = Alike(g, true);
                    if (double.IsNaN(s) || double.IsNaN(t)) continue; // black, faded or empty
                    side.Add(s); top.Add(t);
                    // Four clear frames that agree are enough.
                    if (side.Count >= 4 && (side.TrueForAll(Yes) || top.TrueForAll(Yes) || (side.TrueForAll(No) && top.TrueForAll(No)))) break;
                }
            }
            finally { Ffmpeg.RemoveFolder(folder); }
            samples = side.Count;
            SideScore = Median(side); TopScore = Median(top);
        }
        int samples;
        static bool Yes(double v) { return v > 0.7; }
        static bool No(double v) { return v < 0.45; }
        static double Median(List<double> v) { if (v.Count == 0) return 0; v.Sort(); return v.Count % 2 == 1 ? v[v.Count / 2] : (v[v.Count / 2 - 1] + v[v.Count / 2]) / 2; }

        // Correlation of the two halves, at the sideways shift that fits best. Each row (or column, for top-bottom) is
        // compared without its average, so black bars and a bright sky do not make unrelated halves look alike.
        public static double Alike(byte[] g, bool topBottom)
        {
            int w = topBottom ? SampleW : SampleW / 2, h = topBottom ? SampleH / 2 : SampleH;
            int second = topBottom ? h * SampleW : w;
            double best = double.NaN;
            for (int shift = -4; shift <= 4; shift++)
            {
                int x0 = Math.Max(0, shift), x1 = w + Math.Min(0, shift);
                double ab = 0, aa = 0, bb = 0;
                int lines = topBottom ? x1 - x0 : h, length = topBottom ? h : x1 - x0;
                for (int l = 0; l < lines; l++)
                {
                    double ma = 0, mb = 0;
                    for (int pass = 0; pass < 2; pass++)
                    {
                        for (int k = 0; k < length; k++)
                        {
                            int x = topBottom ? x0 + l : x0 + k, y = topBottom ? k : l;
                            double a = g[y * SampleW + x], b = g[second + y * SampleW + x - shift];
                            if (pass == 0) { ma += a; mb += b; }
                            else { a -= ma; b -= mb; ab += a * b; aa += a * a; bb += b * b; }
                        }
                        if (pass == 0) { ma /= length; mb /= length; }
                    }
                }
                double n = lines * length;
                if (Math.Sqrt(Math.Max(aa, bb) / n) < 2.5) continue; // nothing to see
                double c = aa > 0 && bb > 0 ? ab / Math.Sqrt(aa * bb) : 0;
                if (double.IsNaN(best) || c > best) best = c;
            }
            return best;
        }

        void Decide()
        {
            double shape = Aspect;
            bool tagSide = StereoTag.StartsWith("side by side"), tagTop = StereoTag.StartsWith("top and bottom");
            Swapped = (tagSide || tagTop) && StereoTag.Contains("inverted");
            double top = Math.Max(SideScore, TopScore);
            if (samples >= 2 && top > 0.7) { Stereo = true; TopBottom = TopScore > SideScore; Why = Why.Content; }
            else if (tagSide || tagTop) { Stereo = true; TopBottom = tagTop; Why = Why.Tag; }
            else if (samples >= 4 && top < 0.45) { Stereo = false; Why = Why.Content; }
            // The picture did not settle it: too few usable frames, or halves that are only partly alike.
            else if (namedStereo) { Stereo = true; TopBottom = namedTop || (TopScore > SideScore && TopScore > 0.45); Why = Why.Name; }
            else if (shape >= 3.1 || shape < 1.0 && shape > 0.8 && Height >= 1440) { Stereo = true; TopBottom = shape < 1.0; Why = Why.Shape; }
            else { Stereo = samples >= 1 && top > 0.7; TopBottom = TopScore > SideScore; Why = Why.Unclear; }
            if (!Stereo) TopBottom = namedTop || (TopScore > SideScore + 0.2) || shape < 1.2 && Height > Width; // only used when 3D is forced
        }

        public EyeView Resolve(Settings s)
        {
            var v = new EyeView { SarNum = SarNum, SarDen = SarDen };
            v.Stereo = s.Kind == Kind.Stereo || (s.Kind == Kind.Auto && Stereo);
            v.TopBottom = v.Stereo && (s.Arrange == Arrange.TopBottom || (s.Arrange == Arrange.Auto && TopBottom));
            v.Swap = v.Stereo && (s.SwapEyes != Swapped);
            if (s.Pixels != PixelShape.Auto) { v.SarNum = v.SarDen = 1; v.Half = s.Pixels == PixelShape.Stretched; }
            else if (v.Stereo)
            {
                // Full frames already show two normal pictures. Half frames need each eye stretched to twice its size.
                // 5:2 and 5:4 are the limits of the 3.1 script. Near them the file name may know better.
                double a = Aspect;
                v.Half = v.TopBottom ? a >= 1.25 : a < 2.5;
                bool near = v.TopBottom ? a > 1.0 && a < 1.5 : a > 2.2 && a < 3.0;
                if (near && namedHalf != namedFull) v.Half = namedHalf;
            }
            if (v.Half) { if (v.TopBottom) v.SarDen *= 2; else v.SarNum *= 2; }
            return v;
        }

        static double Num(string s) { double d; double.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out d); return d; }

        // Port of :build_video_filter colour guessing from convert3dscpuh264.3dperfect3.1.bat.
        // "safe" ignores the file's tags, for files whose tags contradict each other.
        public string ColorTags(bool safe)
        {
            if (safe) return "setparams=range=limited:colorspace=bt709:color_primaries=bt709:color_trc=bt709";
            string m = "bt709", p = "bt709", t = "bt709";
            if (Width <= 960 && Height > 0 && Height <= 576) { m = p = t = "smpte170m"; }
            if (Width <= 960 && Height >= 560 && Height <= 576) { m = p = "bt470bg"; t = "smpte170m"; }
            string family = (Same(Matrix, "unknown") ? Primaries : Matrix).ToLowerInvariant();
            if (family == "bt709") { m = p = t = "bt709"; }
            if (family == "smpte170m") { m = p = t = "smpte170m"; }
            if (family == "bt470bg") { m = p = "bt470bg"; t = "smpte170m"; }
            if (family == "bt2020nc" || family == "bt2020c" || family == "bt2020") { m = "bt2020nc"; p = "bt2020"; t = "bt2020-10"; }
            if (Hdr) { m = "bt2020nc"; p = "bt2020"; t = Transfer; }
            string f3 = Format.Length >= 3 ? Format.Substring(0, 3).ToLowerInvariant() : "";
            bool rgb = Same(Matrix, "gbr") || f3 == "rgb" || f3 == "bgr" || f3 == "gbr" || f3 == "arg" || f3 == "abg";
            if (rgb && !Hdr) { p = "bt709"; t = "iec61966-2-1"; }
            if (rgb) m = "gbr";
            if (!Same(Matrix, "unknown")) m = "auto";
            if (!Same(Primaries, "unknown")) p = "auto";
            if (!Same(Transfer, "unknown")) t = "auto";
            return "setparams=colorspace=" + m + ":color_primaries=" + p + ":color_trc=" + t;
        }
    }

    public sealed class Try { public Settings Settings; public bool Safe, AnyTime; public Note Note; }

    // An ffmpeg command in pieces. In and Out stand for the files.
    public sealed class Code
    {
        public const string In = "{input}", Out = "{output}";
        public readonly List<string> Input = new List<string>(), Extra = new List<string>(), Maps = new List<string>(), Output = new List<string>();
        public string Filter;

        public List<string> Args()
        {
            var a = new List<string>(Input);
            a.AddRange(Extra);
            a.AddRange(new[] { "-filter_complex", Filter, "-map", "[V]" });
            a.AddRange(Maps); a.AddRange(Output);
            return a;
        }

        // ---- text the user can read and edit ----

        static readonly string[] NewLine = { "-filter_complex", "-vf", "-c:v", "-x264-params", "-color_primaries", "-c:a", Out };

        public static string Show(IEnumerable<string> args)
        {
            var b = new StringBuilder("ffmpeg");
            bool mapped = false;
            foreach (string a in args)
            {
                bool map = a == "-map";
                b.Append(Array.IndexOf(NewLine, a) >= 0 || (map && !mapped) ? "\r\n" : " ");
                mapped |= map;
                b.Append(a == In || a == Out ? "\"" + a + "\"" : Ffmpeg.Quote(a));
            }
            return b.ToString();
        }

        // Splits the text the way Windows does. Also takes a command copied from one of the release scripts.
        public static List<string> Parse(string text)
        {
            text = Regex.Replace(text, @"\^[ \t]*(\r?\n|$)", " ");
            text = Regex.Replace(text, "%(FILE_IN|INPUT)%", In, RegexOptions.IgnoreCase);
            text = Regex.Replace(text, "%(FILE_OUT|OUTPUT)%", Out, RegexOptions.IgnoreCase);
            text = Regex.Replace(text, "%SUB_ESC%", SubtitleFile.ScriptName, RegexOptions.IgnoreCase);
            var r = new List<string>(); var b = new StringBuilder();
            bool quoted = false, any = false;
            for (int i = 0; i < text.Length; i++)
            {
                char c = text[i];
                if (c == '\\')
                {
                    int n = 1;
                    while (i + n < text.Length && text[i + n] == '\\') n++;
                    bool quote = i + n < text.Length && text[i + n] == '"';
                    b.Append('\\', quote ? n / 2 : n); any = true;
                    i += n - 1;
                    if (quote && n % 2 == 1) { b.Append('"'); i++; }
                }
                else if (c == '"') { quoted = !quoted; any = true; }
                else if (char.IsWhiteSpace(c) && !quoted) { if (any) r.Add(b.ToString()); b.Length = 0; any = false; }
                else { b.Append(char.IsWhiteSpace(c) ? ' ' : c); any = true; }
            }
            if (any) r.Add(b.ToString());
            if (quoted) throw new FormatException("\"");
            if (r.Count > 0 && Regex.IsMatch(r[0], @"(^|[\\/])ffmpeg(\.exe)?$|^%\w+%$", RegexOptions.IgnoreCase)) r.RemoveAt(0);
            r.RemoveAll(delegate(string x) { return x == "-stats"; }); // would fill the log
            return r;
        }

        // Everything a run needs around the visible part.
        public static List<string> Complete(List<string> args, string input, string output)
        {
            var a = new List<string> { "-hide_banner", "-nostdin", "-y", "-nostats", "-progress", "pipe:1" };
            int file = args.LastIndexOf("-i");
            bool format = file >= 0 && args.IndexOf("-f", file) >= 0;
            foreach (string x in args)
            {
                if (x == Out && !format) { a.Add("-f"); a.Add("matroska"); } // the name ends in .part while it is written
                a.Add(x.Replace(In, input).Replace(Out, output));
            }
            return a;
        }

        // ---- preview ----

        static string Num(double v) { return v.ToString("0.###", CultureInfo.InvariantCulture); }

        // These formats have no list of keyframes. A jump lands somewhere before the next one, which may come after the wanted picture.
        static double Early(string input, double from)
        {
            return Regex.IsMatch(input, @"\.(ts|m2ts|mts|m2t|vob|mpg|mpeg)$", RegexOptions.IgnoreCase) ? Math.Max(0, from - 5) : from;
        }

        // The same command for a few seconds only. Time stamps stay those of the film, so subtitles and filters see what they would see.
        public static List<string> Clip(List<string> args, string input, string output, double from, double length)
        {
            var a = new List<string>();
            foreach (string x in args)
            {
                if (x == "-i") a.AddRange(new[] { "-ss", Num(Early(input, from)), "-copyts", "-start_at_zero" });
                if (x == Out) a.AddRange(new[] { "-ss", Num(from), "-t", Num(length), "-an", "-sn", "-dn" });
                a.Add(x);
            }
            return Complete(a, input, output);
        }

        // Only the picture part of the command: what goes into the encoder. null = nothing is done to the picture.
        static List<string> Picture(List<string> args)
        {
            var r = new List<string>();
            int at = args.FindIndex(delegate(string x) { return x == "-filter_complex" || x == "-lavfi" || x == "-vf" || x == "-filter:v"; });
            if (at < 0 || at + 1 >= args.Count) return r;
            r.Add(args[at]); r.Add(args[at + 1]);
            string label = args.Find(delegate(string x) { return x.StartsWith("[") && x.EndsWith("]") && x.IndexOf(']') == x.Length - 1; });
            if (args[at].Length > 4 && args[at] != "-filter:v" && label != null) { r.Add("-map"); r.Add(label); }
            return r;
        }

        // One picture as it goes into the encoder. exact: the frame at that time, otherwise the keyframe before it, which is quicker to reach.
        // The log says which frame it was, see TimeOf.
        public static List<string> Glance(List<string> args, string input, string output, double at, double frame, bool exact, bool gpu)
        {
            double start = Math.Max(0, at - frame / 4); // time stamps are rounded in most files
            var a = new List<string> { "-hide_banner", "-nostdin", "-y", "-nostats" };
            if (gpu) a.AddRange(new[] { "-hwaccel", "auto" });
            if (!exact) a.Add("-noaccurate_seek");
            a.AddRange(new[] { "-ss", Num(exact ? Early(input, start) : start), "-copyts", "-start_at_zero", "-i", input });
            List<string> p = Picture(args);
            const string Report = "showinfo=checksum=0";
            if (p.Count == 4) { p[1] += ";" + p[3] + Report + "[shown]"; p[3] = "[shown]"; }
            else if (p.Count == 2) p[1] += "," + Report;
            else p.AddRange(new[] { "-vf", Report });
            a.AddRange(p);
            if (exact) a.AddRange(new[] { "-ss", Num(start) });
            a.AddRange(new[] { "-frames:v", "1", "-update", "1", "-f", "image2", "-c:v", "png", output });
            return a;
        }

        // When the picture Glance made is shown in the film, or -1.
        public static double TimeOf(string log, double at, double frame, bool exact)
        {
            foreach (Match m in Regex.Matches(log, @"\[Parsed_showinfo_\d+ @ [^\]]*\] n: *\d+ .*?pts_time:(-?[\d.]+)"))
            {
                double t = double.Parse(m.Groups[1].Value, CultureInfo.InvariantCulture);
                if (!exact || t >= Math.Max(0, at - frame / 4) - 0.0006) return Math.Max(0, t);
            }
            return -1;
        }

        // Where a clip has to start so that the frame shown at "at" is its frame number "index", whatever the rounding.
        public static double ClipStart(double at, double frame, out double inside)
        {
            int index = (int)Math.Min(Math.Round(0.5 / frame), Math.Floor(at / frame + 0.01));
            double from = Math.Max(0, at - (index + 0.25) * frame);
            inside = index * frame;
            return from;
        }

        // The clip before encoding, to compare with.
        public static List<string> Uncompressed(List<string> args, string input, string output, double from, double length)
        {
            var a = new List<string> { "-hide_banner", "-nostdin", "-y", "-nostats", "-ss", Num(Early(input, from)), "-copyts", "-start_at_zero", "-i", input };
            a.AddRange(Picture(args));
            a.AddRange(new[] { "-ss", Num(from), "-t", Num(length), "-an", "-sn", "-dn", "-fps_mode", "cfr", "-c:v", "ffv1", "-color_primaries", "bt709", "-color_trc", "bt709", "-colorspace", "bt709", "-f", "matroska", output });
            return a;
        }

        public static List<string> Still(string clip, string output, double at)
        {
            return new List<string> { "-hide_banner", "-nostdin", "-y", "-nostats", "-ss", Num(Math.Max(0, at - 0.008)), "-i", clip, "-frames:v", "1", "-update", "1", "-f", "image2", "-c:v", "png", output };
        }
    }

    // A command written by the user, with the pieces that belonged to the film it was written for.
    public sealed class CustomCode
    {
        public string Text = "", Filter = "", Maps = "";

        // Pieces the user left alone follow each film. Everything else is used as written.
        public List<string> For(Code film)
        {
            List<string> a = Code.Parse(Text), maps = Code.Parse(Maps);
            if (Filter != "") for (int i = 0; i < a.Count; i++) if (a[i] == Filter) a[i] = film.Filter;
            for (int i = 0; maps.Count > 0 && i + maps.Count <= a.Count; i++)
            {
                int n = 0;
                while (n < maps.Count && a[i + n] == maps[n]) n++;
                if (n < maps.Count) continue;
                a.RemoveRange(i, n); a.InsertRange(i, film.Maps);
                // The tracks name the external file as second input, so that one has to follow as well.
                int soft = a.FindIndex(delegate(string x) { return x == SubtitleFile.SoftSrt || x == SubtitleFile.SoftAss; });
                if (soft > 0 && a[soft - 1] == "-i" && maps.Contains(Command.SoftMap)) { a.RemoveRange(soft - 1, 2); soft = -1; }
                int input = a.IndexOf(Code.In);
                if (soft < 0 && input > 0 && a[input - 1] == "-i") a.InsertRange(input + 1, film.Extra);
                break;
            }
            return a;
        }
    }

    public static class Command
    {
        // With one picture size and no burnt-in text this is the graph of the 3.1 script, with its choices made beforehand.
        // text: subtitle script in ffmpeg's working folder, or null.
        public static string Filter(SourceInfo src, Settings s, string text, string rate, bool safe)
        {
            EyeView v = src.Resolve(s);
            bool squeezed = s.Squeezed && v.Stereo;
            // Text is drawn at full width and squeezed together with the picture afterwards.
            bool narrow = squeezed && text == null;

            // Output pixels are twice as wide when squeezed, so an eye has half the columns.
            string maxW = narrow ? "200" : "400", perH = narrow ? "120" : "240";
            bool fine = s.FineScale || (src.Hdr && !safe); // only zscale can bring HDR down
            string scale = fine ? "zscale=" : "scale=", kernel = fine ? ":filter=spline36" : ":flags=spline+accurate_rnd+full_chroma_int";
            string size = @"w=2*max(1\,round(min(" + maxW + @"\," + perH + @"*iw*sar/ih)/2)):h=240" + kernel;
            string crop = @"crop=min(iw\,ih*5/3/sar):ih,";
            string pad = "";
            if (s.Fit == Fit.Pad)
            {
                crop = "";
                size = @"w=2*max(1\,round(min(" + maxW + @"\," + perH + @"*iw*sar/ih)/2)):h=2*max(1\,round(min(240\,400*ih/iw/sar)/2))" + kernel;
                pad = ",pad=" + maxW + ":240:(ow-iw)/2:(oh-ih)/2";
            }
            const string OutColor = "m=bt709:p=bt709:t=bt709:r=limited:dither=error_diffusion";
            string eye = crop + scale + size + (!fine ? ":out_color_matrix=bt709:out_range=tv" : src.Hdr && !safe
                ? ":t=linear:npl=100,format=gbrpf32le,tonemap=tonemap=mobius,zscale=" + OutColor
                : ":" + OutColor) + ",format=yuv420p" + pad;
            string squeeze = squeezed && !narrow ? "," + scale + @"w=2*max(1\,round(iw/4)):h=ih" + kernel + (fine ? ":dither=error_diffusion" : "") + ",format=yuv420p" : "";
            string end = squeeze + ",setsar=" + (squeezed ? "2" : "1");
            int depth = v.Stereo ? s.Depth : 0;

            string head = (src.FirstVideo ? "[0:v:0]" : "[0:" + src.VideoIndex + "]") + (src.Interlaced ? "bwdif=mode=send_frame:deint=interlaced," : "")
                + src.ColorTags(safe) + ",setsar=sar=" + v.SarNum + "/" + v.SarDen + ":max=10000";
            string tail = (rate == "" ? "" : s.Fps != "" ? "minterpolate=fps=" + rate + ":mi_mode=blend," : "fps=" + rate + ",")
                + "setparams=range=limited:color_primaries=bt709:color_trc=bt709:colorspace=bt709[V]";
            if (!v.Stereo) return head + "," + eye + Text(text, 0) + end + "," + tail;

            string half = v.TopBottom ? "trunc(iw/hsub)*hsub:trunc(ih/2/vsub)*vsub" : "trunc(iw/2/hsub)*hsub:trunc(ih/vsub)*vsub";
            string first = ":0:0,", second = v.TopBottom ? ":0:ih-oh," : ":iw-ow:0,";
            return head + ",split[L][R];[L]crop=" + half + (v.Swap ? second : first) + eye + Text(text, depth) + end
                + "[Lo];[R]crop=" + half + (v.Swap ? first : second) + eye + Text(text, -depth) + end
                + "[Ro];[Lo][Ro]hstack," + tail;
        }

        // Moves the text by moving the picture the other way under it: widen, draw, cut back. The picture stays untouched,
        // and every script, with or without positions of its own, moves by exactly the same whole pixels.
        static string Text(string script, int shift)
        {
            if (script == null) return "";
            string draw = "subtitles=" + script + ":wrap_unicode=1";
            if (shift == 0) return "," + draw;
            string extra = (2 * Math.Abs(shift)).ToString(CultureInfo.InvariantCulture), x = shift > 0 ? "0" : extra;
            return ",pad=iw+" + extra + ":ih:" + x + ":0," + draw + ",crop=iw-" + extra + ":ih:" + x + ":0";
        }

        static readonly string[] Rates = { "24000/1001", "24", "25", "30000/1001", "30", "50", "60000/1001", "60" };
        static readonly double[] RateValues = { 24000 / 1001.0, 24, 25, 30000 / 1001.0, 30, 50, 60000 / 1001.0, 60 };

        // "" = leave the rate alone. Phone and screen recordings often claim 90000 or 120 fps, and MPEG-2 only knows some rates.
        public static string Rate(SourceInfo src, Settings s)
        {
            if (s.Fps != "") return s.Fps;
            double fps = Value(src.Fps), tbr = Value(src.Tbr);
            if (tbr == 0) tbr = fps;
            if (fps == 0) fps = tbr;
            if (tbr == 0) return "";
            bool sane = tbr <= 60.5 && tbr >= 1 && !(tbr > 31 && fps < 31 && Math.Abs(tbr - 2 * fps) > 0.1);
            int near = Nearest(tbr);
            if (sane && (s.Codec == VideoCodec.H264 || Math.Abs(RateValues[near] - tbr) < 0.02)) return "";
            if (fps > 60.5) { while (fps > 60.5) fps /= 2; }
            return Rates[Nearest(fps)];
        }
        static int Nearest(double v) { int b = 0; for (int i = 1; i < Rates.Length; i++) if (Math.Abs(RateValues[i] - v) < Math.Abs(RateValues[b] - v)) b = i; return b; }
        static double Value(string s)
        {
            double d;
            double.TryParse(s.TrimEnd('k'), NumberStyles.Float, CultureInfo.InvariantCulture, out d);
            return s.EndsWith("k") ? d * 1000 : d;
        }

        // Pictures (PGS, VobSub) are left out, the player cannot show them.
        public static bool IsTextSubtitle(string codec)
        {
            return Array.IndexOf(new[] { "subrip", "srt", "ass", "ssa", "mov_text", "webvtt", "text", "subviewer", "subviewer1", "microdvd", "sami" }, codec) >= 0;
        }

        // What makes NVENC work on this computer's card: 0 = everything, 1 = no B-frames as reference (before RTX), 2 = only the basics.
        public static int NvencLevel;
        public const string SoftMap = "1:s:0";

        static string Int(int v) { return v.ToString(CultureInfo.InvariantCulture); }

        public static List<string> NvencArgs(Settings s, int level)
        {
            var a = new List<string> { "-c:v", "h264_nvenc", "-preset", "p" + Int(s.NvPreset), "-tune", "hq", "-rc", "vbr", "-cq", Int(s.Cq), "-b:v", "0",
                "-maxrate", Int(s.NvMaxKbps) + "k", "-bufsize", Int(s.NvMaxKbps * 2) + "k", "-profile:v", "high", "-level", "3.1", "-fps_mode", "cfr",
                "-bf", Int(level < 2 ? s.BFrames : 0) };
            if (level < 2) a.AddRange(new[] { "-refs", Int(s.Refs) });
            if (level < 1 && s.BFrames > 1) a.AddRange(new[] { "-b_ref_mode", "middle" });
            if (level < 2) a.AddRange(new[] { "-multipass", Int(s.NvPasses) });
            a.AddRange(new[] { "-spatial-aq", s.NvSpatial ? "1" : "0" });
            if (level < 2) a.AddRange(new[] { "-temporal-aq", s.NvTemporal ? "1" : "0" });
            if (s.NvSpatial) a.AddRange(new[] { "-aq-strength", Int(s.NvAq) });
            return a;
        }

        // Decoding these on the graphics card gives exactly the same pixels, only faster. ffmpeg falls back by itself where a card cannot.
        static bool OnCard(SourceInfo src) { return !src.Interlaced && Array.IndexOf(new[] { "h264", "hevc", "vp9", "av1" }, src.VideoCodec) >= 0; }

        // safe: last try after a failure, without everything that may have caused it.
        // soft: external file that becomes the first subtitle track, or null.
        public static Code Build(SourceInfo src, Settings s, string text, Soft soft, bool safe)
        {
            string rate = Rate(src, s);
            var c = new Code { Filter = Filter(src, s, text, rate, safe) };
            if (safe) c.Input.AddRange(new[] { "-fflags", "+genpts+discardcorrupt", "-err_detect", "ignore_err" });
            else if (s.GpuDecode && OnCard(src)) c.Input.AddRange(new[] { "-hwaccel", "auto" });
            c.Input.AddRange(new[] { "-i", Code.In });

            // Written so that they fit other films too, as long as no stream has to be left out.
            if (s.Tracks == AudioTracks.All && src.AllAudio) { if (src.Audio.Count > 0) c.Maps.AddRange(new[] { "-map", "0:a?" }); }
            else if (s.Tracks == AudioTracks.First && src.FirstAudio) { if (src.Audio.Count > 0) c.Maps.AddRange(new[] { "-map", "0:a:0?" }); }
            else if (s.Tracks != AudioTracks.None)
                for (int i = 0; i < src.Audio.Count && (i == 0 || s.Tracks == AudioTracks.All); i++) { c.Maps.Add("-map"); c.Maps.Add("0:" + src.Audio[i]); }
            int n = 0;
            if (soft != null && !safe)
            {
                // First, because that is the one the player starts with.
                n = 1;
                c.Extra.AddRange(new[] { "-i", soft.Name });
                c.Maps.AddRange(new[] { "-map", SoftMap, "-c:s:0", "copy" });
                if (soft.Language != null) c.Maps.AddRange(new[] { "-metadata:s:s:0", "language=" + soft.Language });
                c.Maps.AddRange(new[] { "-disposition:s:0", "default" });
            }
            if (s.KeepSubtitles && !safe)
            {
                foreach (SubtitleStream sub in src.Subtitles)
                {
                    if (!IsTextSubtitle(sub.Codec)) continue;
                    // The player reads SRT and ASS. Everything else that is text becomes SRT.
                    bool keep = sub.Codec == "subrip" || sub.Codec == "ass" || sub.Codec == "ssa";
                    c.Maps.AddRange(new[] { "-map", "0:" + sub.Index, "-c:s:" + n++, keep ? "copy" : "srt" });
                }
            }

            List<string> a = c.Output;
            if (s.LimitSeconds > 0) { a.Add("-t"); a.Add(Int(s.LimitSeconds)); }
            double fps = Value(rate.Contains("/") ? "" : rate);
            if (rate.Contains("/")) { string[] p = rate.Split('/'); fps = Value(p[0]) / Value(p[1]); }
            if (fps == 0) fps = Value(src.Fps);
            int gop = s.KeySeconds > 0 ? Math.Max(1, (int)Math.Round(s.KeySeconds * (fps > 0 ? fps : 24))) : 0;
            if (s.Nvenc) a.AddRange(NvencArgs(s, NvencLevel));
            else if (s.Codec == VideoCodec.H264)
            {
                a.AddRange(new[] { "-c:v", "libx264", "-preset", s.Speed, "-crf", Int(s.Crf) });
                if (s.Tune != "") a.AddRange(new[] { "-tune", s.Tune });
                a.AddRange(new[] { "-profile:v", "high", "-level", "3.1", "-fps_mode", "cfr", "-x264-params",
                    "aq-mode=" + Int(s.AqMode) + ":aq-strength=" + (s.AqStrength / 10.0).ToString("0.0", CultureInfo.InvariantCulture)
                    + ":qcomp=" + (s.Qcomp / 100.0).ToString("0.0#", CultureInfo.InvariantCulture) + ":ref=" + Int(s.Refs) + ":bframes=" + Int(s.BFrames) + ":no-fast-pskip=1" });
            }
            else
            {
                string bits = Int(s.VideoKbps) + "k";
                a.AddRange(new[] { "-c:v", "mpeg2video", "-b:v", bits, "-maxrate", bits, "-bufsize", Int(s.VideoKbps * 2) + "k",
                    "-bf", "0", "-profile:v", "main", "-level:v", "main", "-fps_mode", "cfr" });
                if (gop == 0) gop = s.Fps == "20" ? 20 : 30;
            }
            if (gop > 0) a.AddRange(new[] { "-g", Int(gop) });
            a.AddRange(new[] { "-color_primaries", "bt709", "-color_trc", "bt709", "-colorspace", "bt709", "-metadata:s:v:0", "stereo_mode=mono" });
            if (s.Tracks != AudioTracks.None && src.Audio.Count > 0)
                a.AddRange(new[] { "-c:a", s.AudioMp2 ? "mp2" : "aac", "-b:a", Int(s.AudioKbps) + "k", "-ac", "2", "-ar", "48000" });
            a.Add(Code.Out);
            return c;
        }

        // What to try one after the other until something works. Only the first is what the settings say.
        public static List<Try> Tries(SourceInfo src, Settings s)
        {
            var t = new List<Try> { new Try { Settings = s } };
            if (s.GpuDecode && OnCard(src)) { s = s.Clone(); s.GpuDecode = false; t.Add(new Try { Settings = s, AnyTime = true }); }
            if (s.Nvenc) { s = s.Clone(); s.Encoder = VideoEncoder.Cpu; t.Add(new Try { Settings = s, Note = Note.CpuUsed }); }
            t.Add(new Try { Settings = s, Safe = true, Note = Note.SafeMode | (t[t.Count - 1].Note & Note.CpuUsed) });
            return t;
        }

        // Never reuses an existing name, so neither the source nor an earlier result is overwritten.
        public static string OutputPath(string input, string folder, Settings s, bool custom)
        {
            string dir = string.IsNullOrEmpty(folder) ? Path.GetDirectoryName(input) : folder;
            string stem = Path.Combine(dir, Path.GetFileNameWithoutExtension(input)
                + (custom ? "_custom" : (s.Codec == VideoCodec.H264 ? "_h264" : "_mpeg2") + (s.LimitSeconds > 0 ? "_test" : "")));
            string path = stem + ".mkv";
            // Subtitles that happen to have the new name would be shown with the film.
            for (int i = 2; File.Exists(path) || File.Exists(path + ".part") || SubtitleFile.Beside(path.Substring(0, path.Length - 4)); i++) path = stem + " (" + i + ").mkv";
            return path;
        }
    }

    public static class Ffmpeg
    {
        public const string DownloadPage = "https://www.gyan.dev/ffmpeg/builds/";

        public static string Find(string saved)
        {
            string here = AppDomain.CurrentDomain.BaseDirectory;
            var list = new List<string> { saved, Path.Combine(here, "ffmpeg.exe"), Path.Combine(here, @"ffmpeg\ffmpeg.exe"),
                Path.Combine(here, @"ffmpeg\bin\ffmpeg.exe"), @"C:\software\ffmpeg\bin\ffmpeg.exe" };
            foreach (string dir in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(';'))
                if (dir.Trim() != "") { try { list.Add(Path.Combine(dir.Trim().Trim('"'), "ffmpeg.exe")); } catch (ArgumentException) { } }
            foreach (string p in list) if (!string.IsNullOrEmpty(p) && File.Exists(p)) return p;
            return null;
        }

        // Runs the parts every job needs, so an unsuitable build is found before a long encode. Null = fine.
        public static string Check(string ffmpeg)
        {
            try
            {
                int code;
                string text = Capture(ffmpeg, new[] { "-hide_banner", "-nostdin", "-nostats", "-f", "lavfi", "-i", "color=s=320x240:r=24:d=0.2",
                    "-vf", "zscale=w=160:h=120:filter=spline36,format=yuv420p,minterpolate=fps=20:mi_mode=blend", "-c:v", "libx264",
                    "-fps_mode", "cfr", "-f", "null", "-" }, null, null, out code);
                return code == 0 ? null : LastError(text);
            }
            catch (Exception e) { return e.Message; }
        }

        // Finds out what the card can do. Null = NVENC works, at Command.NvencLevel.
        public static string CheckNvenc(string ffmpeg)
        {
            string first = null;
            for (int level = 0; level < 3; level++)
                try
                {
                    int code;
                    var a = new List<string> { "-hide_banner", "-nostdin", "-nostats", "-f", "lavfi", "-i", "color=s=800x240:r=24:d=0.5", "-pix_fmt", "yuv420p" };
                    a.AddRange(Command.NvencArgs(new Settings(), level)); a.AddRange(new[] { "-f", "null", "-" });
                    string text = Capture(ffmpeg, a, null, null, out code);
                    if (code == 0) { Command.NvencLevel = level; return null; }
                    first = first ?? LastError(text);
                    if (Regex.IsMatch(text, "Cannot load|No capable devices|API version|Unknown encoder", RegexOptions.IgnoreCase)) return first;
                }
                catch (Exception e) { return e.Message; }
            return first;
        }

        public static string Quote(string arg)
        {
            if (arg.Length > 0 && arg.IndexOfAny(new[] { ' ', '\t', '"', '&', '(', ')', '^', ';', ',', '[', ']' }) < 0) return arg;
            var b = new StringBuilder("\"");
            int slashes = 0;
            foreach (char c in arg)
            {
                if (c == '\\') { slashes++; continue; }
                if (c == '"') { b.Append('\\', slashes * 2 + 1); b.Append('"'); }
                else { b.Append('\\', slashes); b.Append(c); }
                slashes = 0;
            }
            return b.Append('\\', slashes * 2).Append('"').ToString();
        }

        public static string Join(IEnumerable<string> args)
        {
            var b = new StringBuilder();
            foreach (string a in args) { if (b.Length > 0) b.Append(' '); b.Append(Quote(a)); }
            return b.ToString();
        }

        public static string LastError(string log)
        {
            string last = "";
            foreach (string raw in log.Split('\n'))
            {
                string line = raw.Trim();
                if (line == "" || line.StartsWith("At least one output file")) continue;
                if (Regex.IsMatch(line, @"^(Stream #|Input #|Output #|Duration:|Metadata:|Side data:|[\w .-]+? +: )")) continue; // the description of the files, not a message
                last = line;
                if (Regex.IsMatch(line, "Error|Invalid|No such|not found|No space|Permission denied|Unknown|Unrecognized", RegexOptions.IgnoreCase)
                    && !line.StartsWith("Conversion failed")) return Regex.Replace(line, @"^\[[^\]]*\]\s*", "");
            }
            return last == "" ? "ffmpeg" : last;
        }

        static int folders;
        // Each task gets its own folder. Scripts are passed by bare name from there, so no path needs escaping inside a filter.
        public static string NewFolder()
        {
            string f = Path.Combine(Path.GetTempPath(), "topos converter " + Process.GetCurrentProcess().Id + "-" + Interlocked.Increment(ref folders));
            Directory.CreateDirectory(f);
            return f;
        }
        // Left behind when Windows or the converter stopped suddenly.
        public static void RemoveOldFolders()
        {
            try
            {
                foreach (string f in Directory.GetDirectories(Path.GetTempPath(), "topos converter *-*"))
                {
                    int id;
                    Match m = Regex.Match(Path.GetFileName(f), @"^topos converter (\d+)-\d+$");
                    if (!m.Success || !int.TryParse(m.Groups[1].Value, out id)) continue;
                    try { Process.GetProcessById(id).Dispose(); } catch (ArgumentException) { RemoveFolder(f); }
                }
            }
            catch (Exception) { }
        }
        public static void RemoveFolder(string f) { try { Directory.Delete(f, true); } catch (Exception) { } }

        public static string Capture(string ffmpeg, IEnumerable<string> args, Action<Process> started)
        {
            int code;
            return Capture(ffmpeg, args, null, started, out code);
        }

        public static string Capture(string ffmpeg, IEnumerable<string> args, string folder, Action<Process> started, out int code)
        {
            var log = new StringBuilder();
            code = Run(ffmpeg, args, folder, started, null, delegate(string line) { log.Append(line).Append('\n'); });
            return log.ToString();
        }

        // Blocks until ffmpeg exits. Both callbacks arrive on worker threads, never after this returns.
        public static int Run(string ffmpeg, IEnumerable<string> args, string folder, Action<Process> started, Action<string> onOut, Action<string> onErr)
        {
            using (var p = new Process())
            {
                p.StartInfo = new ProcessStartInfo(ffmpeg, Join(args))
                {
                    UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = folder ?? Path.GetTempPath(),
                    RedirectStandardOutput = true, RedirectStandardError = true,
                    StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
                };
                p.OutputDataReceived += delegate(object o, DataReceivedEventArgs e) { if (e.Data != null && onOut != null) onOut(e.Data); };
                p.ErrorDataReceived += delegate(object o, DataReceivedEventArgs e) { if (e.Data != null && onErr != null) onErr(e.Data); };
                p.Start();
                ChildJob.Add(p);
                try { p.PriorityClass = ProcessPriorityClass.BelowNormal; } catch (Exception) { }
                if (started != null) started(p);
                p.BeginOutputReadLine();
                p.BeginErrorReadLine();
                p.WaitForExit();
                return p.ExitCode;
            }
        }

        public static void Kill(Process p)
        {
            try { if (p != null && !p.HasExited) p.Kill(); } catch (Exception) { }
        }
    }

    // Windows ends every ffmpeg in this job when the converter exits, even if it crashes.
    static class ChildJob
    {
        [StructLayout(LayoutKind.Sequential)]
        struct Basic { public long ProcessTime, JobTime; public uint Flags; public UIntPtr MinSet, MaxSet; public uint Active; public UIntPtr Affinity; public uint Priority, Scheduling; }
        [StructLayout(LayoutKind.Sequential)]
        struct Extended { public Basic Info; public ulong R, W, O, RB, WB, OB; public UIntPtr ProcessMemory, JobMemory, PeakProcess, PeakJob; }
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr CreateJobObject(IntPtr attributes, string name);
        [DllImport("kernel32.dll")] static extern bool SetInformationJobObject(IntPtr job, int kind, ref Extended info, int size);
        [DllImport("kernel32.dll")] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);

        static readonly IntPtr Job = Create();
        static IntPtr Create()
        {
            IntPtr job = CreateJobObject(IntPtr.Zero, null);
            var e = new Extended();
            e.Info.Flags = 0x2000; // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
            SetInformationJobObject(job, 9, ref e, Marshal.SizeOf(typeof(Extended)));
            return job;
        }
        public static void Add(Process p) { try { AssignProcessToJobObject(Job, p.Handle); } catch (Exception) { } }
    }

    [Flags]
    public enum Note { None = 0, NoSubtitleFile = 1, EmbeddedLost = 2, SafeMode = 4, Short = 8, PlainText = 16, CpuUsed = 32, Beside = 64, BesideFailed = 128 }

    public sealed class Encoder
    {
        Process process;
        volatile bool cancelled;
        public readonly StringBuilder Log = new StringBuilder();
        public Note Notes;                    // things the user should know about a finished file
        public string Used;                   // subtitle file that was burnt in, added or copied
        public bool Cancelled { get { return cancelled; } }

        public void Cancel() { cancelled = true; Ffmpeg.Kill(process); }

        // Returns null on success, otherwise a message. Writes to <output>.part and renames it at the end.
        // "chosen" is a subtitle file picked by hand, or null to look for one with the film's name. "custom" replaces the command the settings give.
        public string Encode(string ffmpeg, string input, string output, string chosen, SourceInfo src, Settings s, CustomCode custom, Action<double, double> progress)
        {
            string part = output + ".part", folder = null, error = null;
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(output));
                folder = Ffmpeg.NewFolder();
                string text = null;
                bool stereo = src.Resolve(s).Stereo;
                SubtitleFile subtitle = SubtitleFile.Find(input, chosen);
                Soft soft = null;
                List<string> args = null;
                if (subtitle == null) { if (!string.IsNullOrEmpty(chosen)) Notes |= Note.NoSubtitleFile; }
                else Used = subtitle.Path;
                if (subtitle != null && s.Embed) { soft = subtitle.Soft; subtitle.WriteSoft(folder); }
                if (subtitle != null && s.Burn)
                {
                    subtitle.Write(folder, s.Effects, s.TextSize, stereo);
                    text = SubtitleFile.ScriptName;
                    if (s.Effects && stereo && subtitle.Doubled) Notes |= Note.PlainText;
                }

                double reached;
                if (custom != null)
                {
                    args = custom.For(Command.Build(src, s, text, soft, false));
                    SubtitleFile.Provide(folder, args, subtitle, s, stereo);
                    error = Attempt(ffmpeg, Code.Complete(args, input, part), folder, Seconds(args, src.Duration), progress, out reached);
                }
                else
                {
                    // Contradictory colour tags, a broken subtitle track, a script libass cannot read or a moody driver should not cost the film.
                    string first = null;
                    reached = 0;
                    foreach (Try t in Command.Tries(src, s))
                    {
                        if (first != null && (cancelled || Hopeless(error) || (reached >= 1 && !t.AnyTime))) break;
                        if (t.Safe && text != null) subtitle.Write(folder, false, s.TextSize, stereo);
                        if (first != null) Log.Append("\r\n\r\n");
                        args = Command.Build(src, t.Settings, text, soft, t.Safe).Args();
                        error = Attempt(ffmpeg, Code.Complete(args, input, part), folder,
                            s.LimitSeconds == 0 ? src.Duration : src.Duration > 0 ? Math.Min(src.Duration, s.LimitSeconds) : s.LimitSeconds, progress, out reached);
                        if (error == null)
                        {
                            Notes |= t.Note;
                            if (t.Safe && s.KeepSubtitles && src.Subtitles.Exists(delegate(SubtitleStream x) { return Command.IsTextSubtitle(x.Codec); })) Notes |= Note.EmbeddedLost;
                            break;
                        }
                        first = first ?? error;
                    }
                    if (error != null && !cancelled) error = first;
                }
                if (error == null)
                {
                    // Audio and subtitles may outlast the picture a little. A large gap means a damaged or cut off source.
                    if (custom == null && s.LimitSeconds == 0 && src.Duration > 20 && reached < src.Duration * 0.9) Notes |= Note.Short;
                    File.Move(part, output);
                    // Subtitles the command did not take go next to the video, under its name.
                    if (subtitle != null && !args.Exists(delegate(string x) { return x == SubtitleFile.SoftSrt || x == SubtitleFile.SoftAss || x.Contains(SubtitleFile.ScriptName); }))
                        try { subtitle.WriteBeside(output); Notes |= Note.Beside; }
                        catch (Exception) { Notes |= Note.BesideFailed; }
                }
            }
            catch (Exception e) { error = e.Message; }
            finally { process = null; if (folder != null) Ffmpeg.RemoveFolder(folder); }
            if (error != null)
            {
                for (int i = 0; i < 10 && File.Exists(part); i++)
                    try { File.Delete(part); } catch (IOException) { Thread.Sleep(100); } catch (UnauthorizedAccessException) { Thread.Sleep(100); }
            }
            return error;
        }

        static bool Hopeless(string error) { return Regex.IsMatch(error, "No space|Permission denied|No such file|Read-only", RegexOptions.IgnoreCase); }

        // How long the result of a custom command will be, for the progress display.
        static double Seconds(List<string> args, double film)
        {
            int at = args.LastIndexOf("-t");
            double t;
            if (at < 0 || at + 1 >= args.Count || !double.TryParse(args[at + 1], NumberStyles.Float, CultureInfo.InvariantCulture, out t) || t <= 0) return film;
            return film > 0 ? Math.Min(film, t) : t;
        }

        string Attempt(string ffmpeg, List<string> args, string folder, double total, Action<double, double> progress, out double reached)
        {
            Log.Append(Ffmpeg.Quote(ffmpeg)).Append(' ').Append(Ffmpeg.Join(args)).Append("\r\n\r\n");
            int begin = Log.Length;
            double time = 0;
            int code = Ffmpeg.Run(ffmpeg, args, folder,
                delegate(Process p) { process = p; if (cancelled) Ffmpeg.Kill(p); },
                delegate(string line)
                {
                    int eq = line.IndexOf('=');
                    if (eq < 0) return;
                    string key = line.Substring(0, eq), value = line.Substring(eq + 1).Trim();
                    if (key == "out_time")
                    {
                        TimeSpan t;
                        if (value.Length > 12 && TimeSpan.TryParse(value.Substring(0, 12), CultureInfo.InvariantCulture, out t) && t.TotalSeconds > time) time = t.TotalSeconds;
                    }
                    else if (key == "speed")
                    {
                        double speed;
                        double.TryParse(value.TrimEnd('x'), NumberStyles.Float, CultureInfo.InvariantCulture, out speed);
                        progress(total > 0 ? Math.Min(1, Math.Max(0, time / total)) : -1, speed > 0 && total > 0 ? Math.Max(0, total - time) / speed : -1);
                    }
                },
                delegate(string line) { lock (Log) { if (Log.Length < 2000000) Log.Append(line).Append("\r\n"); } });
            reached = time;
            if (cancelled) return "cancelled";
            if (code == 0) return null;
            lock (Log) return Ffmpeg.LastError(Log.ToString(begin, Log.Length - begin));
        }
    }
}
