using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace Finput
{
    internal static class NativeThemeValidation
    {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern IntPtr LoadLibraryExW(string path, IntPtr file, uint flags);

        [DllImport("FinputTheme.dll", CallingConvention = CallingConvention.StdCall)]
        static extern int finput_theme_validate(byte[] data, int length, byte[] error, int capacity);

        internal static void Initialize(string directory)
        {
            string library = Path.Combine(directory, "FinputTheme.dll");
            if (File.Exists(library) && LoadLibraryExW(library, IntPtr.Zero, 0x00000900) != IntPtr.Zero)
                ThemeManager.NativePackValidator = Validate;
        }

        static string Validate(byte[] pack)
        {
            var error = new byte[1024];
            if (finput_theme_validate(pack, pack.Length, error, error.Length) != 0)
                return "";
            int end = Array.IndexOf(error, (byte)0);
            return Encoding.UTF8.GetString(error, 0, end < 0 ? error.Length : end);
        }
    }
}
