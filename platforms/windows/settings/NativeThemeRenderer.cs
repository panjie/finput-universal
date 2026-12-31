using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Finput
{
    // Safe P/Invoke wrapper over FinputTheme.dll (compiled from native/theme_dll.cpp + Lua 5.4).
    // Gracefully degrades when FinputTheme.dll is absent (e.g. minimal standalone test runs).
    internal sealed class NativeThemeRenderer : IDisposable
    {
        const string DllName = "FinputTheme.dll";

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern IntPtr LoadLibraryExW(string lpFileName, IntPtr hFile, uint dwFlags);

        [DllImport("kernel32.dll", EntryPoint = "RtlZeroMemory")]
        static extern void ZeroMemory(IntPtr dest, IntPtr size);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_validate(byte[] data, int len, byte[] errBuf, int errCap);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern IntPtr finput_theme_create(byte[] data, int len, byte[] errBuf, int errCap);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern void finput_theme_destroy(IntPtr handle);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_has_surface(IntPtr handle);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_has_overlay(IntPtr handle,
            [MarshalAs(UnmanagedType.LPStr)] string layer);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_surface_fps(IntPtr handle);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_overlay_fps(IntPtr handle);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern float finput_theme_overhang_height(IntPtr handle);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_render_surface(IntPtr handle, IntPtr bgra,
            int width, int height, float time, int dark, float sheen, int useCanvasGradient);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_render_overlay_ex(IntPtr handle, IntPtr bgra,
            int width, int height, float dpiScale, float time, int dark, float alpha,
            [MarshalAs(UnmanagedType.LPStr)] string layer,
            [MarshalAs(UnmanagedType.LPStr)] string lang,
            float typingPulse, float voiceRms,
            float cardX, float cardY, float cardW, float cardH, float cornerRadius);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_render_overlay(IntPtr handle, IntPtr bgra,
            int width, int height, float dpiScale, float time, int dark, float alpha,
            [MarshalAs(UnmanagedType.LPStr)] string layer,
            [MarshalAs(UnmanagedType.LPStr)] string lang,
            float typingPulse, float voiceRms);

        [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_last_error(IntPtr handle, byte[] errBuf, int errCap);

        static readonly bool dllAvailable;

        static NativeThemeRenderer()
        {
            try
            {
                string path = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, DllName);
                if (!File.Exists(path))
                {
                    string asmDir = Path.GetDirectoryName(typeof(NativeThemeRenderer).Assembly.Location);
                    if (!String.IsNullOrEmpty(asmDir))
                        path = Path.Combine(asmDir, DllName);
                }
                if (File.Exists(path) && LoadLibraryExW(path, IntPtr.Zero, 0) != IntPtr.Zero)
                {
                    dllAvailable = true;
                    ThemeManager.NativePackValidator = ValidatePack;
                }
            }
            catch
            {
                dllAvailable = false;
            }
        }

        internal static bool IsAvailable { get { return dllAvailable; } }

        internal static void EnsureInitialized() { /* triggers static ctor */ }

        internal static string ValidatePack(byte[] packBytes)
        {
            if (!dllAvailable || packBytes == null || packBytes.Length == 0) return "";
            try
            {
                byte[] err = new byte[1024];
                int ok = finput_theme_validate(packBytes, packBytes.Length, err, err.Length);
                if (ok != 0) return "";
                return ReadUtf8Z(err);
            }
            catch
            {
                return "";
            }
        }

        IntPtr handle;
        public string LastError { get; private set; }

        internal NativeThemeRenderer(byte[] packBytes)
        {
            LastError = "";
            if (!dllAvailable || packBytes == null || packBytes.Length == 0) return;
            try
            {
                byte[] err = new byte[1024];
                handle = finput_theme_create(packBytes, packBytes.Length, err, err.Length);
                LastError = ReadUtf8Z(err);
            }
            catch (Exception ex)
            {
                LastError = ex.Message;
                handle = IntPtr.Zero;
            }
        }

        internal bool HasSurface
        {
            get { return handle != IntPtr.Zero && finput_theme_has_surface(handle) != 0; }
        }

        internal bool HasOverlay(string layer)
        {
            return handle != IntPtr.Zero && finput_theme_has_overlay(handle, layer ?? "") != 0;
        }

        internal int SurfaceFps
        {
            get
            {
                if (handle == IntPtr.Zero) return 30;
                try { return Math.Max(1, Math.Min(60, finput_theme_surface_fps(handle))); }
                catch (EntryPointNotFoundException) { return 30; }
            }
        }

        internal int OverlayFps
        {
            get
            {
                if (handle == IntPtr.Zero) return 30;
                try { return Math.Max(1, Math.Min(60, finput_theme_overlay_fps(handle))); }
                catch (EntryPointNotFoundException) { return 30; }
            }
        }

        internal float OverhangHeight
        {
            get
            {
                if (handle == IntPtr.Zero) return 0f;
                try { return Math.Max(0f, Math.Min(32f, finput_theme_overhang_height(handle))); }
                catch (EntryPointNotFoundException) { return 0f; }
            }
        }

        internal bool RenderSurface(WriteableBitmap bitmap, float time, bool dark, float sheen, bool useCanvasGradient)
        {
            if (handle == IntPtr.Zero || bitmap == null) return false;
            int w = bitmap.PixelWidth, h = bitmap.PixelHeight;
            bitmap.Lock();
            try
            {
                int ok = finput_theme_render_surface(handle, bitmap.BackBuffer, w, h, time,
                    dark ? 1 : 0, sheen, useCanvasGradient ? 1 : 0);
                if (ok != 0)
                    bitmap.AddDirtyRect(new Int32Rect(0, 0, w, h));
                else
                    RefreshError();
                return ok != 0;
            }
            finally
            {
                bitmap.Unlock();
            }
        }

        internal enum OverlayRenderStatus
        {
            Error = 0,
            Drawn = 1,
            Empty = 2
        }

        internal OverlayRenderStatus RenderOverlay(WriteableBitmap bitmap, float dpiScale, float time, bool dark,
            float alpha, string layer, string lang, bool clearIfEmpty,
            float cardX = 0f, float cardY = 0f, float cardW = 0f, float cardH = 0f, float cornerRadius = 0f)
        {
            if (handle == IntPtr.Zero || bitmap == null) return OverlayRenderStatus.Error;
            int w = bitmap.PixelWidth, h = bitmap.PixelHeight;
            bitmap.Lock();
            try
            {
                int res;
                try
                {
                    res = finput_theme_render_overlay_ex(handle, bitmap.BackBuffer, w, h, dpiScale,
                        time, dark ? 1 : 0, alpha, layer ?? "foreground", lang ?? "zh", 0f, 0f,
                        cardX, cardY, cardW, cardH, cornerRadius);
                }
                catch (EntryPointNotFoundException)
                {
                    res = finput_theme_render_overlay(handle, bitmap.BackBuffer, w, h, dpiScale,
                        time, dark ? 1 : 0, alpha, layer ?? "foreground", lang ?? "zh", 0f, 0f);
                }
                if (res == 1)
                {
                    bitmap.AddDirtyRect(new Int32Rect(0, 0, w, h));
                    return OverlayRenderStatus.Drawn;
                }
                if (res == 2)
                {
                    if (clearIfEmpty)
                    {
                        ZeroMemory(bitmap.BackBuffer, (IntPtr)(bitmap.BackBufferStride * h));
                        bitmap.AddDirtyRect(new Int32Rect(0, 0, w, h));
                    }
                    return OverlayRenderStatus.Empty;
                }
                RefreshError();
                return OverlayRenderStatus.Error;
            }
            finally
            {
                bitmap.Unlock();
            }
        }

        void RefreshError()
        {
            if (handle == IntPtr.Zero) return;
            byte[] err = new byte[1024];
            if (finput_theme_last_error(handle, err, err.Length) != 0)
                LastError = ReadUtf8Z(err);
        }

        static string ReadUtf8Z(byte[] buf)
        {
            int len = Array.IndexOf<byte>(buf, 0);
            if (len < 0) len = buf.Length;
            return len == 0 ? "" : Encoding.UTF8.GetString(buf, 0, len);
        }

        public void Dispose()
        {
            if (handle != IntPtr.Zero)
            {
                try { finput_theme_destroy(handle); } catch { }
                handle = IntPtr.Zero;
            }
        }
    }

    internal sealed class NativeSurfaceBrush
    {
        internal readonly WriteableBitmap Bitmap;
        internal readonly ImageBrush Brush;
        readonly bool dark, useCanvasGradient;
        readonly float sheen;

        internal NativeSurfaceBrush(int width, int height, bool dark, float sheen, bool useCanvasGradient)
        {
            this.dark = dark;
            this.sheen = sheen;
            this.useCanvasGradient = useCanvasGradient;
            Bitmap = new WriteableBitmap(width, height, 96, 96, PixelFormats.Bgra32, null);
            Brush = new ImageBrush(Bitmap) { Stretch = Stretch.Fill };
            RenderOptions.SetBitmapScalingMode(Brush, BitmapScalingMode.Linear);
        }

        internal bool Render(NativeThemeRenderer renderer, float time)
        {
            return renderer != null && renderer.RenderSurface(Bitmap, time, dark, sheen, useCanvasGradient);
        }
    }

    internal sealed class NativeOverlayElement : FrameworkElement
    {
        readonly Grid host;
        readonly string layer;
        readonly string fallbackLayer;
        readonly FrameworkElement cardElement;
        readonly bool offsetAbove;
        readonly bool forceClip;
        internal double CornerRadius;
        readonly float baseScale;
        readonly int maxPixelW, maxPixelH;
        WriteableBitmap bitmap;
        bool hasContent;
        string activeLayer;

        internal NativeOverlayElement(Grid host, string layer, double cornerRadius,
            FrameworkElement cardElement = null, bool offsetAbove = false,
            string fallbackLayer = null, bool forceClip = false)
        {
            this.host = host;
            this.layer = layer;
            this.fallbackLayer = fallbackLayer;
            this.CornerRadius = cornerRadius;
            this.cardElement = cardElement;
            this.offsetAbove = offsetAbove;
            this.forceClip = forceClip;
            this.activeLayer = layer;
            bool isWindow = String.Equals(layer, "window", StringComparison.OrdinalIgnoreCase);
            baseScale = isWindow ? 0.6f : 1.0f;
            maxPixelW = isWindow ? 640 : 800;
            maxPixelH = isWindow ? 480 : 600;
            IsHitTestVisible = false;
            RenderOptions.SetBitmapScalingMode(this, BitmapScalingMode.Linear);
        }

        internal bool Update(NativeThemeRenderer renderer, bool dark, float time, string lang)
        {
            string resolved = null;
            if (renderer != null)
            {
                if (renderer.HasOverlay(layer) && (layer != "overhang" || renderer.OverhangHeight > 0.1f))
                    resolved = layer;
                else if (!String.IsNullOrEmpty(fallbackLayer) && renderer.HasOverlay(fallbackLayer))
                    resolved = fallbackLayer;
            }
            if (resolved == null)
            {
                host.Visibility = Visibility.Collapsed;
                hasContent = false;
                activeLayer = layer;
                return false;
            }
            activeLayer = resolved;
            if (activeLayer == "overhang")
            {
                double oh = renderer.OverhangHeight;
                if (Math.Abs(host.Height - oh) > 0.1)
                {
                    host.Height = oh;
                    if (offsetAbove)
                        host.Margin = new Thickness(0, -oh, 0, 0);
                }
            }
            host.Visibility = Visibility.Visible;
            if (!host.IsVisible) return true;
            double dipW = host.ActualWidth;
            double dipH = host.ActualHeight;
            if (dipW <= 0 || dipH <= 0) return true;
            float scale = baseScale;
            // Thin overhangs have only a few DIPs for details such as rails and lights.
            if (activeLayer == "overhang")
            {
                var source = PresentationSource.FromVisual(host);
                if (source != null && source.CompositionTarget != null)
                    scale = (float)source.CompositionTarget.TransformToDevice.M11;
            }
            if (dipW * scale > maxPixelW) scale = (float)(maxPixelW / dipW);
            if (dipH * scale > maxPixelH) scale = Math.Min(scale, (float)(maxPixelH / dipH));
            scale = Math.Max(0.25f, scale);
            int w = Math.Max(1, Math.Min(maxPixelW, (int)Math.Ceiling(dipW * scale)));
            int h = Math.Max(1, Math.Min(maxPixelH, (int)Math.Ceiling(dipH * scale)));
            bool resized = bitmap == null || bitmap.PixelWidth != w || bitmap.PixelHeight != h;
            if (resized)
            {
                bitmap = new WriteableBitmap(w, h, 96, 96, PixelFormats.Pbgra32, null);
                hasContent = false;
            }
            float cardX = 0f, cardY = 0f, cardW = (float)dipW, cardH = (float)dipH;
            if (cardElement != null && cardElement.IsVisible && cardElement.ActualWidth > 0 && cardElement.ActualHeight > 0)
            {
                try
                {
                    var pt = cardElement.TranslatePoint(new Point(0, 0), host);
                    cardX = (float)pt.X;
                    cardY = (float)pt.Y;
                    cardW = (float)cardElement.ActualWidth;
                    cardH = (float)cardElement.ActualHeight;
                }
                catch { }
            }
            var status = renderer.RenderOverlay(bitmap, scale, time, dark, 1.0f, activeLayer, lang,
                clearIfEmpty: hasContent, cardX: cardX, cardY: cardY, cardW: cardW, cardH: cardH,
                cornerRadius: (float)CornerRadius);
            if (status == NativeThemeRenderer.OverlayRenderStatus.Drawn)
            {
                bool needsVisual = resized || !hasContent;
                hasContent = true;
                if (needsVisual) InvalidateVisual();
                return true;
            }
            if (status == NativeThemeRenderer.OverlayRenderStatus.Empty)
            {
                if (hasContent || resized)
                {
                    hasContent = false;
                    InvalidateVisual();
                }
                return true;
            }
            return false;
        }

        protected override void OnRender(DrawingContext dc)
        {
            if (bitmap == null || !hasContent || ActualWidth <= 0 || ActualHeight <= 0) return;
            bool clip = CornerRadius > 0 && (forceClip || (activeLayer != "overhang" && activeLayer != "ambient"));
            if (clip)
                dc.PushClip(new RectangleGeometry(new Rect(0, 0, ActualWidth, ActualHeight), CornerRadius, CornerRadius));
            dc.DrawImage(bitmap, new Rect(0, 0, ActualWidth, ActualHeight));
            if (clip) dc.Pop();
        }
    }
}
