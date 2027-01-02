using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

namespace Finput
{
    internal static class ImmersiveCommit
    {
        const int SW_RESTORE = 9;
        const uint CF_TEXT = 1;
        const uint CF_BITMAP = 2;
        const uint CF_OEMTEXT = 7;
        const uint CF_DIB = 8;
        const uint CF_UNICODETEXT = 13;
        const uint CF_HDROP = 15;
        const uint CF_LOCALE = 16;
        const uint CF_DIBV5 = 17;
        const uint GMEM_MOVEABLE = 0x0002;
        const int MaxClipboardFormatBytes = 32 * 1024 * 1024;
        const uint INPUT_KEYBOARD = 1;
        const uint KEYEVENTF_KEYUP = 0x0002;
        const ushort VK_ESCAPE = 0x1B;
        const ushort VK_SHIFT = 0x10;
        const ushort VK_CONTROL = 0x11;
        const ushort VK_MENU = 0x12;
        const ushort VK_LWIN = 0x5B;
        const ushort VK_RWIN = 0x5C;
        const ushort VK_V = 0x56;
        const uint PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;
        const uint TOKEN_QUERY = 0x0008;
        const int TokenIntegrityLevel = 25;

        [StructLayout(LayoutKind.Sequential)]
        struct RECT { public int Left, Top, Right, Bottom; }
        [StructLayout(LayoutKind.Sequential)]
        struct INPUT
        {
            public uint type;
            public InputUnion U;
        }

        [StructLayout(LayoutKind.Explicit)]
        struct InputUnion
        {
            [FieldOffset(0)] public KEYBDINPUT ki;
            [FieldOffset(0)] public MOUSEINPUT mi;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct KEYBDINPUT
        {
            public ushort wVk;
            public ushort wScan;
            public uint dwFlags;
            public uint time;
            public IntPtr dwExtraInfo;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct MOUSEINPUT
        {
            public int dx, dy;
            public uint mouseData, dwFlags, time;
            public IntPtr dwExtraInfo;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct SID_AND_ATTRIBUTES
        {
            public IntPtr Sid;
            public uint Attributes;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct TOKEN_MANDATORY_LABEL
        {
            public SID_AND_ATTRIBUTES Label;
        }

        [DllImport("user32.dll")] static extern bool IsWindow(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool IsIconic(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr hwnd, int nCmdShow);
        [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
        [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] static extern bool BringWindowToTop(IntPtr hwnd);
        [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr hwnd, uint flags);
        [DllImport("user32.dll")] static extern IntPtr SetFocus(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool AttachThreadInput(uint thread, uint otherThread, bool attach);
        [DllImport("user32.dll")] static extern uint GetQueueStatus(uint flags);
        [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
        [DllImport("user32.dll")] static extern bool AllowSetForegroundWindow(uint dwProcessId);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
        [DllImport("user32.dll")] static extern short GetAsyncKeyState(int vKey);
        [DllImport("user32.dll")] static extern uint SendInput(uint nInputs, INPUT[] pInputs, int cbSize);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern uint RegisterClipboardFormat(string lpszFormat);
        [DllImport("user32.dll")] static extern bool OpenClipboard(IntPtr hWndNewOwner);
        [DllImport("user32.dll")] static extern bool CloseClipboard();
        [DllImport("user32.dll")] static extern bool EmptyClipboard();
        [DllImport("user32.dll")] static extern IntPtr GetClipboardData(uint uFormat);
        [DllImport("user32.dll")] static extern IntPtr SetClipboardData(uint uFormat, IntPtr hMem);
        [DllImport("user32.dll")] static extern int CountClipboardFormats();
        [DllImport("user32.dll")] static extern uint EnumClipboardFormats(uint format);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClipboardFormatName(uint format, StringBuilder lpszFormatName, int cchMaxCount);
        [DllImport("user32.dll")] static extern IntPtr GetClipboardOwner();
        [DllImport("user32.dll")] static extern IntPtr CopyImage(IntPtr image, uint type, int width, int height, uint flags);
        [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr handle);
        [DllImport("kernel32.dll")] static extern IntPtr GlobalAlloc(uint uFlags, UIntPtr dwBytes);
        [DllImport("kernel32.dll")] static extern UIntPtr GlobalSize(IntPtr hMem);
        [DllImport("kernel32.dll")] static extern IntPtr GlobalLock(IntPtr hMem);
        [DllImport("kernel32.dll")] static extern bool GlobalUnlock(IntPtr hMem);
        [DllImport("kernel32.dll")] static extern IntPtr GlobalFree(IntPtr hMem);
        [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
        [DllImport("advapi32.dll")] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
        [DllImport("advapi32.dll")] static extern bool GetTokenInformation(IntPtr token, int infoClass, IntPtr info, uint length, out uint returnLength);
        [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthorityCount(IntPtr pSid);
        [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthority(IntPtr pSid, uint subAuthority);

        static readonly uint cfHtmlFormat = RegisterClipboardFormat("HTML Format");
        static readonly uint cfRtfFormat = RegisterClipboardFormat("Rich Text Format");
        static readonly uint cfDataObject = RegisterClipboardFormat("DataObject");
        static readonly uint cfOlePrivateData = RegisterClipboardFormat("Ole Private Data");
        static readonly uint cfExcludeMonitor = RegisterClipboardFormat("ExcludeClipboardContentFromMonitorProcessing");
        static readonly uint cfCanIncludeHistory = RegisterClipboardFormat("CanIncludeInClipboardHistory");
        static readonly uint cfCanUploadCloud = RegisterClipboardFormat("CanUploadToCloudClipboard");
        static readonly uint cfImmersiveTransfer = RegisterClipboardFormat("Finput Immersive Transfer");

        sealed class ClipboardFormatEntry
        {
            public uint Format;
            public byte[] Data;
            public IntPtr Bitmap;
        }

        static bool RestoreTargetFocus(IntPtr targetForeground)
        {
            if (targetForeground == IntPtr.Zero || !IsWindow(targetForeground))
                return false;
            uint pid;
            if (GetWindowThreadProcessId(targetForeground, out pid) != 0 && pid != 0)
                AllowSetForegroundWindow(pid);
            if (IsIconic(targetForeground))
                ShowWindow(targetForeground, SW_RESTORE);
            SetForegroundWindow(targetForeground);
            if (GetForegroundWindow() != targetForeground) {
                uint foregroundPid;
                uint foregroundThread = GetWindowThreadProcessId(GetForegroundWindow(), out foregroundPid);
                uint thread = GetCurrentThreadId();
                GetQueueStatus(0x04FF); // Ensure this console-free worker has an input queue.
                bool attached = foregroundThread != 0 && foregroundThread != thread &&
                    AttachThreadInput(thread, foregroundThread, true);
                try {
                    BringWindowToTop(targetForeground);
                    SetForegroundWindow(targetForeground);
                } finally {
                    if (attached) AttachThreadInput(thread, foregroundThread, false);
                }
            }

            int deadline = Environment.TickCount + 360;
            while (Environment.TickCount < deadline)
            {
                if (GetForegroundWindow() == targetForeground)
                {
                    Thread.Sleep(45);
                    return GetForegroundWindow() == targetForeground;
                }
                Thread.Sleep(15);
            }
            return GetForegroundWindow() == targetForeground;
        }

        static bool WaitModifiersReleased()
        {
            // Never send Ctrl+V while Esc is still physically down (Ctrl+Esc opens Start Menu!).
            var timer = System.Diagnostics.Stopwatch.StartNew();
            while (timer.ElapsedMilliseconds < 260)
            {
                bool busy =
                    (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                if (!busy) return true;
                Thread.Sleep(10);
            }
            return false;
        }

        static bool IsTargetHigherIntegrity(IntPtr hwnd)
        {
            uint pid;
            if (GetWindowThreadProcessId(hwnd, out pid) == 0 || pid == 0) return false;
            uint selfRid = GetProcessIntegrityRid((uint)System.Diagnostics.Process.GetCurrentProcess().Id);
            bool accessDenied;
            uint targetRid = GetProcessIntegrityRid(pid, out accessDenied);
            // Medium IL cannot open a High/System IL process token (ERROR_ACCESS_DENIED).
            // Fail closed so UIPI never silently drops Ctrl+V and deletes the user's draft.
            if (accessDenied) return true;
            return selfRid != 0 && targetRid != 0 && targetRid > selfRid;
        }

        static uint GetProcessIntegrityRid(uint pid)
        {
            bool ignored;
            return GetProcessIntegrityRid(pid, out ignored);
        }

        static uint GetProcessIntegrityRid(uint pid, out bool accessDenied)
        {
            accessDenied = false;
            IntPtr proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
            if (proc == IntPtr.Zero)
            {
                accessDenied = Marshal.GetLastWin32Error() == 5; // ERROR_ACCESS_DENIED
                return 0;
            }
            try
            {
                IntPtr token;
                if (!OpenProcessToken(proc, TOKEN_QUERY, out token))
                {
                    accessDenied = Marshal.GetLastWin32Error() == 5; // ERROR_ACCESS_DENIED
                    return 0;
                }
                try
                {
                    uint len = 0;
                    GetTokenInformation(token, TokenIntegrityLevel, IntPtr.Zero, 0, out len);
                    if (len == 0) return 0;
                    IntPtr buf = Marshal.AllocHGlobal((int)len);
                    try
                    {
                        if (!GetTokenInformation(token, TokenIntegrityLevel, buf, len, out len)) return 0;
                        var label = (TOKEN_MANDATORY_LABEL)Marshal.PtrToStructure(buf, typeof(TOKEN_MANDATORY_LABEL));
                        IntPtr countPtr = GetSidSubAuthorityCount(label.Label.Sid);
                        byte count = Marshal.ReadByte(countPtr);
                        if (count == 0) return 0;
                        IntPtr ridPtr = GetSidSubAuthority(label.Label.Sid, (uint)(count - 1));
                        return (uint)Marshal.ReadInt32(ridPtr);
                    }
                    finally { Marshal.FreeHGlobal(buf); }
                }
                finally { CloseHandle(token); }
            }
            finally { CloseHandle(proc); }
        }

        static bool IsSnapshotSafeClipboardFormat(uint format)
        {
            if (format == CF_TEXT || format == CF_OEMTEXT || format == CF_DIB ||
                format == CF_UNICODETEXT || format == CF_HDROP || format == CF_LOCALE || format == CF_DIBV5)
                return true;
            if (format < 0xC000 || format > 0xFFFF)
                return false;
            if (format == cfExcludeMonitor || format == cfCanIncludeHistory || format == cfCanUploadCloud)
                return false;
            var nameBuf = new StringBuilder(128);
            int len = GetClipboardFormatName(format, nameBuf, nameBuf.Capacity);
            if (len <= 0) return false;
            string name = nameBuf.ToString();
            if (String.Equals(name, "Object Descriptor", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "Link Source Descriptor", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "Embed Source", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "Embedded Object", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "Native", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "OwnerLink", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "ObjectLink", StringComparison.OrdinalIgnoreCase))
                return false;
            return true;
        }

        static bool CanSnapshotFormat(uint format, ulong size)
        {
            return size > 0 && size <= (ulong)MaxClipboardFormatBytes &&
                (IsSnapshotSafeClipboardFormat(format) || format == cfExcludeMonitor ||
                 format == cfCanIncludeHistory || format == cfCanUploadCloud);
        }

        // After OleFlushClipboard, WPF leaves a null DataObject handle (4 bytes from
        // 32-bit apps, 8 bytes from 64-bit apps) and format metadata alongside the
        // materialized data. Never replay a live handle.
        static bool CanRestoreOleMetadata(byte[] dataObject, bool hasPrivateData)
        {
            if (dataObject == null) return !hasPrivateData;
            if (dataObject.Length != 4 && dataObject.Length != 8) return false;
            foreach (byte b in dataObject)
                if (b != 0) return false;
            return true;
        }

        // Keep the clipboard open across capture and replacement. A partial
        // snapshot is never permission to destroy the original object.
        static bool CaptureLocked(List<ClipboardFormatEntry> snapshot)
        {
            int count = CountClipboardFormats();
            byte[] dataObject = null;
            bool hasPrivateData = false;
            for (uint fmt = EnumClipboardFormats(0); fmt != 0; fmt = EnumClipboardFormats(fmt))
            {
                IntPtr handle = GetClipboardData(fmt);
                if (handle == IntPtr.Zero) return false;
                if (fmt == CF_BITMAP) {
                    var clone = CopyImage(handle, 0, 0, 0, 0x2000); // IMAGE_BITMAP, LR_CREATEDIBSECTION
                    if (clone == IntPtr.Zero) return false;
                    snapshot.Add(new ClipboardFormatEntry { Format = fmt, Bitmap = clone });
                    continue;
                }
                ulong size = GlobalSize(handle).ToUInt64();
                if (!CanSnapshotFormat(fmt, size)) return false;
                IntPtr ptr = GlobalLock(handle);
                if (ptr == IntPtr.Zero) return false;
                try
                {
                    var bytes = new byte[(int)size];
                    Marshal.Copy(ptr, bytes, 0, bytes.Length);
                    if (fmt == cfDataObject) dataObject = bytes;
                    if (fmt == cfOlePrivateData) hasPrivateData = true;
                    snapshot.Add(new ClipboardFormatEntry { Format = fmt, Data = bytes });
                }
                finally { GlobalUnlock(handle); }
            }
            return snapshot.Count == count && CanRestoreOleMetadata(dataObject, hasPrivateData);
        }

        static bool TrySetClipboardBytes(uint format, byte[] bytes)
        {
            if (format == 0 || bytes == null || bytes.Length == 0) return false;
            IntPtr hGlobal = GlobalAlloc(GMEM_MOVEABLE, (UIntPtr)bytes.Length);
            if (hGlobal == IntPtr.Zero) return false;
            IntPtr dst = GlobalLock(hGlobal);
            if (dst == IntPtr.Zero) { GlobalFree(hGlobal); return false; }
            try { Marshal.Copy(bytes, 0, dst, bytes.Length); }
            finally { GlobalUnlock(hGlobal); }
            if (SetClipboardData(format, hGlobal) == IntPtr.Zero)
            {
                GlobalFree(hGlobal);
                return false;
            }
            return true;
        }

        static void TryMarkClipboardTransient()
        {
            byte[] dwordZero = { 0, 0, 0, 0 };
            byte[] dwordOne = { 1, 0, 0, 0 };
            if (cfExcludeMonitor != 0) TrySetClipboardBytes(cfExcludeMonitor, dwordOne);
            if (cfCanIncludeHistory != 0) TrySetClipboardBytes(cfCanIncludeHistory, dwordZero);
            if (cfCanUploadCloud != 0) TrySetClipboardBytes(cfCanUploadCloud, dwordZero);
        }

        static bool RestoreLocked(List<ClipboardFormatEntry> snapshot)
        {
            if (!EmptyClipboard()) return false;
            bool ok = true;
            foreach (var item in snapshot)
            {
                if (item.Format == CF_BITMAP) {
                    if (SetClipboardData(item.Format, item.Bitmap) == IntPtr.Zero) ok = false;
                    else item.Bitmap = IntPtr.Zero; // Windows now owns the copy.
                } else {
                    ok &= TrySetClipboardBytes(item.Format, item.Data);
                }
            }
            return ok;
        }

        static bool OwnsTransfer(IntPtr owner, byte[] marker)
        {
            if (GetClipboardOwner() != owner) return false;
            IntPtr data = GetClipboardData(cfImmersiveTransfer);
            if (data == IntPtr.Zero || GlobalSize(data).ToUInt64() < (ulong)marker.Length) return false;
            IntPtr pointer = GlobalLock(data);
            if (pointer == IntPtr.Zero) return false;
            try {
                for (int i = 0; i < marker.Length; ++i)
                    if (Marshal.ReadByte(pointer, i) != marker[i]) return false;
                return true;
            } finally { GlobalUnlock(data); }
        }

        static bool TryRestoreClipboard(IntPtr owner, List<ClipboardFormatEntry> snapshot, byte[] marker)
        {
            for (int attempt = 0; attempt < 12; ++attempt)
            {
                if (OpenClipboard(owner))
                {
                    try { return !OwnsTransfer(owner, marker) || RestoreLocked(snapshot); }
                    finally { CloseClipboard(); }
                }
                Thread.Sleep(12);
            }
            return false;
        }

        static bool TryWriteClipboardContent(IntPtr owner, string text, List<ClipboardFormatEntry> snapshot, byte[] marker)
        {
            if (owner == IntPtr.Zero) return false;
            string normalizedPlain = (text ?? "").Replace("\r\n", "\n").Replace("\r", "\n").Replace("\n", "\r\n");
            byte[] unicodeBytes = Encoding.Unicode.GetBytes(normalizedPlain + "\0");
            bool hasMarkdown = ImmersiveMarkdown.HasMarkdownFormatting(text);
            byte[] htmlBytes = hasMarkdown ? ImmersiveMarkdown.BuildCfHtmlBytes(text) : null;
            byte[] rtfBytes = hasMarkdown ? ImmersiveMarkdown.BuildRtfBytes(text) : null;

            for (int attempt = 0; attempt < 12; ++attempt)
            {
                if (OpenClipboard(owner))
                {
                    bool emptied = false, complete = false;
                    try
                    {
                        if (!CaptureLocked(snapshot) || !EmptyClipboard()) return false;
                        emptied = true;
                        if (!TrySetClipboardBytes(CF_UNICODETEXT, unicodeBytes)) return false;
                        if (hasMarkdown)
                        {
                            if (cfHtmlFormat != 0) TrySetClipboardBytes(cfHtmlFormat, htmlBytes);
                            if (cfRtfFormat != 0) TrySetClipboardBytes(cfRtfFormat, rtfBytes);
                        }
                        TryMarkClipboardTransient();
                        if (!TrySetClipboardBytes(cfImmersiveTransfer, marker)) return false;
                        complete = true;
                        return true;
                    }
                    finally
                    {
                        try { if (emptied && !complete) RestoreLocked(snapshot); }
                        finally { CloseClipboard(); }
                    }
                }
                Thread.Sleep(12);
            }
            return false;
        }

        static bool SendCtrlV()
        {
            var inputs = new INPUT[4];
            inputs[0].type = INPUT_KEYBOARD;
            inputs[0].U.ki.wVk = VK_CONTROL;
            inputs[1].type = INPUT_KEYBOARD;
            inputs[1].U.ki.wVk = VK_V;
            inputs[2].type = INPUT_KEYBOARD;
            inputs[2].U.ki.wVk = VK_V;
            inputs[2].U.ki.dwFlags = KEYEVENTF_KEYUP;
            inputs[3].type = INPUT_KEYBOARD;
            inputs[3].U.ki.wVk = VK_CONTROL;
            inputs[3].U.ki.dwFlags = KEYEVENTF_KEYUP;
            return SendInput(4, inputs, Marshal.SizeOf(typeof(INPUT))) == 4;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct GuiThreadInfo
        {
            public uint size, flags;
            public IntPtr active, focus, capture, menuOwner, moveSize, caret;
            public RECT caretRect;
        }

        [DllImport("user32.dll")]
        static extern bool GetGUIThreadInfo(uint thread, ref GuiThreadInfo info);

        static bool MatchesTarget(IntPtr expectedWindow, IntPtr expectedFocus, IntPtr window, IntPtr focus)
        {
            return expectedWindow != IntPtr.Zero && expectedFocus != IntPtr.Zero &&
                expectedWindow == window && expectedFocus == focus;
        }

        static bool HasTargetFocus(IntPtr targetForeground, IntPtr targetFocus)
        {
            var info = new GuiThreadInfo { size = (uint)Marshal.SizeOf(typeof(GuiThreadInfo)) };
            return GetGUIThreadInfo(0, ref info) &&
                MatchesTarget(targetForeground, targetFocus, GetForegroundWindow(), info.focus);
        }

        static bool RestoreEditorFocus(IntPtr targetForeground, IntPtr targetFocus)
        {
            if (HasTargetFocus(targetForeground, targetFocus)) return true;
            var info = new GuiThreadInfo { size = (uint)Marshal.SizeOf(typeof(GuiThreadInfo)) };
            if (GetForegroundWindow() != targetForeground || !IsWindow(targetFocus) ||
                GetAncestor(targetFocus, 2) != targetForeground || !GetGUIThreadInfo(0, ref info) ||
                (info.focus != IntPtr.Zero && info.focus != targetForeground))
                return false;
            // A reactivated top-level window may be focused before its editor.
            // Restore only our captured child, never replace an already-focused field.
            uint pid;
            uint editorThread = GetWindowThreadProcessId(targetFocus, out pid);
            uint thread = GetCurrentThreadId();
            GetQueueStatus(0x04FF);
            if (editorThread == 0 || !AttachThreadInput(thread, editorThread, true)) return false;
            try { SetFocus(targetFocus); }
            finally { AttachThreadInput(thread, editorThread, false); }
            return HasTargetFocus(targetForeground, targetFocus);
        }

        internal static bool TryCommitToTarget(string text, IntPtr targetForeground, IntPtr targetFocus, IntPtr owner)
        {
            // Never place immersive text on the clipboard when there is no valid target window to paste into.
            if (targetForeground == IntPtr.Zero || !IsWindow(targetForeground))
                throw new InvalidOperationException("The original window is no longer available.");
            if (IsTargetHigherIntegrity(targetForeground))
                throw new InvalidOperationException("The original window has a higher integrity level.");
            if (!RestoreTargetFocus(targetForeground))
                throw new InvalidOperationException("Could not reactivate the original window.");
            if (!RestoreEditorFocus(targetForeground, targetFocus))
                throw new InvalidOperationException("Could not return focus to the original editor.");

            var previousClipboard = new List<ClipboardFormatEntry>();
            var marker = Guid.NewGuid().ToByteArray();
            try
            {
                if (!TryWriteClipboardContent(owner, text, previousClipboard, marker))
                    throw new InvalidOperationException("The clipboard could not be safely preserved.");
                try {
                    if (!WaitModifiersReleased())
                        throw new InvalidOperationException("A modifier key was still held down.");
                    if (!HasTargetFocus(targetForeground, targetFocus))
                        throw new InvalidOperationException("Focus changed before pasting.");
                    if (!OpenClipboard(owner))
                        throw new InvalidOperationException("The clipboard is currently busy.");
                    bool ownsTransfer;
                    try { ownsTransfer = OwnsTransfer(owner, marker); }
                    finally { CloseClipboard(); }
                    if (!ownsTransfer)
                        throw new InvalidOperationException("The clipboard changed before pasting.");
                    if (!SendCtrlV())
                        throw new InvalidOperationException("Windows could not send the paste shortcut.");

                    // Give the target application (including Electron / browsers / Office) time to read the paste payload.
                    Thread.Sleep(240);
                    return true;
                } finally {
                    // The target may request a synthesized clipboard format, advancing Windows'
                    // sequence number. The private marker still identifies our own payload.
                    TryRestoreClipboard(owner, previousClipboard, marker);
                }
            }
            finally
            {
                foreach (var item in previousClipboard)
                    if (item.Bitmap != IntPtr.Zero) DeleteObject(item.Bitmap);
            }
        }
    }
}
