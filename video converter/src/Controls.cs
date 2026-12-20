// Small controls of the converter: the preview slider and the folder dialog.
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace Topos
{
    // A thin slider over the length of the film. Arrow keys move one frame, Page keys ten seconds.
    sealed class Scrubber : Control
    {
        public Color Track = Color.Silver, Fill = Color.Navy;
        public float Scale_ = 1;
        public double Frame = 1 / 24.0;
        double time, duration;
        bool dragging;
        public event Action Moved;
        public bool Stepping;                 // the last move was made with a key, one exact step

        public Scrubber()
        {
            SetStyle(ControlStyles.OptimizedDoubleBuffer | ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.ResizeRedraw | ControlStyles.Selectable, true);
            TabStop = true;
        }

        public bool Dragging { get { return dragging; } }
        public double Duration { get { return duration; } set { duration = value; Invalidate(); } }
        public double Time { get { return time; } set { time = Math.Max(0, Math.Min(Duration, value)); Invalidate(); } }
        int Px(int v) { return (int)Math.Round(v * Scale_); }

        public static string Clock(double seconds)
        {
            var t = TimeSpan.FromSeconds(Math.Max(0, seconds));
            return t.TotalHours >= 1 ? (int)t.TotalHours + t.ToString(@"\:mm\:ss") : t.ToString(@"m\:ss");
        }

        Rectangle Bar()
        {
            int text = TextRenderer.MeasureText(Clock(Duration) + " / " + Clock(Duration), Font).Width + Px(10), r = Px(6);
            return new Rectangle(r, Height / 2 - Math.Max(1, Px(1)), Math.Max(1, Width - text - 2 * r), Math.Max(2, Px(3)));
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Rectangle b = Bar();
            Graphics g = e.Graphics;
            bool on = Enabled && Duration > 0;
            using (var p = new SolidBrush(Track)) g.FillRectangle(p, b);
            TextRenderer.DrawText(g, on ? Clock(time) + " / " + Clock(Duration) : "", Font, new Rectangle(0, 0, Width, Height), ForeColor, TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
            if (!on) return;
            int x = b.X + (int)(b.Width * time / Duration), r = Px(Focused || dragging ? 7 : 6);
            g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
            using (var p = new SolidBrush(Fill)) { g.FillRectangle(p, b.X, b.Y, x - b.X, b.Height); g.FillEllipse(p, x - r, b.Y + b.Height / 2f - r, 2 * r, 2 * r); }
        }

        void Go(double t, bool key) { Stepping = key; Time = t; if (Moved != null) Moved(); }
        double At(int x) { Rectangle b = Bar(); return Math.Max(0, Math.Min(1, (x - b.X) / (double)b.Width)) * Duration; }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button != MouseButtons.Left || Duration <= 0) return;
            Focus(); dragging = true; Go(At(e.X), false);
        }
        protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); if (dragging) Go(At(e.X), false); }
        protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); if (dragging) { dragging = false; Go(At(e.X), false); } }
        protected override void OnMouseCaptureChanged(EventArgs e) { base.OnMouseCaptureChanged(e); if (dragging && !Capture) { dragging = false; Go(time, false); } }
        protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Invalidate(); }
        protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Invalidate(); }
        protected override void OnEnabledChanged(EventArgs e) { base.OnEnabledChanged(e); Invalidate(); }
        protected override bool IsInputKey(Keys k) { return k == Keys.Left || k == Keys.Right || base.IsInputKey(k); }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            double step = e.KeyCode == Keys.Left ? -Frame : e.KeyCode == Keys.Right ? Frame : e.KeyCode == Keys.PageUp ? -10 : e.KeyCode == Keys.PageDown ? 10 : 0;
            if (step != 0 && Duration > 0) { e.Handled = true; Go(time + step, true); }
        }
    }

    // A slider for a small whole number, with a mark at its usual value.
    sealed class Slider : Control
    {
        public Color Track = Color.Silver, Fill = Color.Navy, Off = Color.Silver;
        public float Scale_ = 1;
        public int Minimum, Maximum = 10, Usual;
        int number;
        public event EventHandler ValueChanged;

        public Slider()
        {
            SetStyle(ControlStyles.OptimizedDoubleBuffer | ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.ResizeRedraw | ControlStyles.Selectable, true);
            TabStop = true;
        }

        public int Value
        {
            get { return number; }
            set
            {
                int v = Math.Max(Minimum, Math.Min(Maximum, value));
                if (v == number) return;
                number = v; Invalidate();
                if (ValueChanged != null) ValueChanged(this, EventArgs.Empty);
            }
        }
        int Px(int v) { return (int)Math.Round(v * Scale_); }
        Rectangle Bar() { int r = Px(7); return new Rectangle(r, Height / 2 - Math.Max(1, Px(1)), Math.Max(1, Width - Px(30) - 2 * r), Math.Max(2, Px(3))); }
        int X(int v) { Rectangle b = Bar(); return b.X + (int)Math.Round(b.Width * (v - Minimum) / (double)(Maximum - Minimum)); }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            Rectangle b = Bar();
            Color on = Enabled ? Fill : Off;
            int x = X(number), usual = X(Usual), r = Px(Focused ? 7 : 6);
            using (var p = new SolidBrush(Track)) g.FillRectangle(p, b);
            using (var p = new SolidBrush(on))
            {
                g.FillRectangle(p, usual - Math.Max(1, Px(2)) / 2, b.Y - Px(4), Math.Max(1, Px(2)), b.Height + Px(8));
                g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                g.FillEllipse(p, x - r, b.Y + b.Height / 2f - r, 2 * r, 2 * r);
            }
            TextRenderer.DrawText(g, number.ToString(), Font, new Rectangle(0, 0, Width, Height), Enabled ? ForeColor : Off, TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
        }

        void Follow(int x) { Rectangle b = Bar(); Value = Minimum + (int)Math.Round((x - b.X) / (double)b.Width * (Maximum - Minimum)); }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); if (e.Button == MouseButtons.Left) { Focus(); Follow(e.X); } }
        protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); if (e.Button == MouseButtons.Left) Follow(e.X); }
        protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Invalidate(); }
        protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Invalidate(); }
        protected override void OnEnabledChanged(EventArgs e) { base.OnEnabledChanged(e); Invalidate(); }
        protected override bool IsInputKey(Keys k) { return k == Keys.Left || k == Keys.Right || base.IsInputKey(k); }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            if (e.KeyCode == Keys.Left || e.KeyCode == Keys.Right) { e.Handled = true; Value += e.KeyCode == Keys.Left ? -1 : 1; }
        }
    }

    // The folder dialog of Windows Vista and later, which .NET Framework does not offer. Falls back to the old one.
    static class FolderDialog
    {
        [ComImport, Guid("DC1C5A9C-E88A-4DDE-A5A1-60F82A20AEF7")] class OpenDialog { }

        [ComImport, Guid("D57C7288-D4AD-4768-BE02-9D969532D960"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IFileOpenDialog
        {
            [PreserveSig] int Show(IntPtr owner);
            void SetFileTypes(uint n, IntPtr types); void SetFileTypeIndex(uint i); void GetFileTypeIndex(out uint i);
            void Advise(IntPtr events, out uint cookie); void Unadvise(uint cookie);
            void SetOptions(uint options); void GetOptions(out uint options);
            void SetDefaultFolder(IShellItem item); void SetFolder(IShellItem item); void GetFolder(out IShellItem item); void GetCurrentSelection(out IShellItem item);
            void SetFileName([MarshalAs(UnmanagedType.LPWStr)] string name); void GetFileName([MarshalAs(UnmanagedType.LPWStr)] out string name);
            void SetTitle([MarshalAs(UnmanagedType.LPWStr)] string title); void SetOkButtonLabel([MarshalAs(UnmanagedType.LPWStr)] string text);
            void SetFileNameLabel([MarshalAs(UnmanagedType.LPWStr)] string text); void GetResult(out IShellItem item); void AddPlace(IShellItem item, int where);
            void SetDefaultExtension([MarshalAs(UnmanagedType.LPWStr)] string extension); void Close(int result); void SetClientGuid(ref Guid id); void ClearClientData();
            void SetFilter(IntPtr filter); void GetResults(out IShellItemArray items); void GetSelectedItems(out IShellItemArray items);
        }
        [ComImport, Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IShellItem
        {
            void BindToHandler(IntPtr context, ref Guid handler, ref Guid id, out IntPtr result); void GetParent(out IShellItem item);
            void GetDisplayName(uint kind, [MarshalAs(UnmanagedType.LPWStr)] out string name);
            void GetAttributes(uint mask, out uint attributes); void Compare(IShellItem item, uint hint, out int order);
        }
        [ComImport, Guid("B63EA76D-1F85-456F-A19C-48159EFA858B"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IShellItemArray
        {
            void BindToHandler(IntPtr context, ref Guid handler, ref Guid id, out IntPtr result); void GetPropertyStore(int flags, ref Guid id, out IntPtr store);
            void GetPropertyDescriptionList(IntPtr key, ref Guid id, out IntPtr list); void GetAttributes(int flags, uint mask, out uint attributes);
            void GetCount(out uint count); void GetItemAt(uint index, out IShellItem item);
        }
        [DllImport("shell32.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
        static extern void SHCreateItemFromParsingName(string path, IntPtr context, ref Guid id, out IShellItem item);

        // An empty list means cancelled.
        public static string[] Show(IWin32Window owner, string title, string start, bool several)
        {
            try
            {
                var d = (IFileOpenDialog)new OpenDialog();
                try
                {
                    uint options;
                    d.GetOptions(out options);
                    d.SetOptions(options | 0x20 /* folders */ | 0x40 /* real ones */ | 0x800 /* must exist */ | (several ? 0x200u : 0));
                    d.SetTitle(title);
                    if (!string.IsNullOrEmpty(start))
                        try { Guid id = typeof(IShellItem).GUID; IShellItem item; SHCreateItemFromParsingName(start, IntPtr.Zero, ref id, out item); d.SetFolder(item); } catch (Exception) { }
                    if (d.Show(owner.Handle) != 0) return new string[0];
                    IShellItemArray items; uint n;
                    d.GetResults(out items); items.GetCount(out n);
                    var r = new List<string>();
                    for (uint i = 0; i < n; i++) { IShellItem item; string path; items.GetItemAt(i, out item); item.GetDisplayName(0x80058000, out path); r.Add(path); }
                    return r.ToArray();
                }
                finally { Marshal.ReleaseComObject(d); }
            }
            catch (Exception)
            {
                using (var d = new FolderBrowserDialog { SelectedPath = start, Description = title })
                    return d.ShowDialog(owner) == DialogResult.OK ? new[] { d.SelectedPath } : new string[0];
            }
        }
    }
}
