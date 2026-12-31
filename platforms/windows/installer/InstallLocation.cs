using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

internal static class InstallLocation
{
    static readonly string LocalData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
    internal static readonly string DefaultDestination = Path.Combine(LocalData, "Finput");
    internal static readonly string Destination = DefaultDestination;
    // The old name is needed only to find existing installations and cached COM paths.
    internal static readonly string Legacy = Path.Combine(LocalData, "FinputNative");
    internal static readonly string SharedTip = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Finput Text Service");
    internal const string UninstallKey = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\Finput";
    internal const string BrokerServerKey = @"Software\Classes\CLSID\{14EF425A-BCCD-4140-A304-1569AB7D28E1}\LocalServer32";
    internal const string MigrationRecord = "finput-directory-migration.pending";
    internal const string RelocationRecord = "finput-relocation.pending";
    const string RelocationRecordMagic = "FinputRelocationV2";
    const int MaxDestinationLength = 180;
    const uint OpenDirectory = 0x02000000, OpenReparsePoint = 0x00200000, MountPoint = 0xA0000003;
    const string NtPathPrefix = @"\??\";
    static readonly Regex RelocatedProgramPattern = new Regex(
        @"^(broker(-[0-9a-f]{12})?|register-[0-9a-f]{12}|FinputEngine|FinputRegister|Finput\.Settings|Finput\.Updater|Finput\.Unregister|Finput\.Uninstall)\.exe$|^(tip(32|64)(-[0-9a-f]{12})?|tip64-(x64|arm64)(-[0-9a-f]{12})?|FinputTip(32|64)?(-[0-9]+)?|FinputTheme|rime)\.dll$|^(finput|ja|zh|en|zh-mode)\.ico$",
        RegexOptions.IgnoreCase);
    static readonly HashSet<string> RelocatedRootFiles = new HashSet<string>(new[] {
        "Uninstall.ps1", "finput-stock-luna-pinyin.sha256", "finput-installed-data.sha256",
        "LICENSE", "THIRD-PARTY-NOTICES", "librime-LICENSE", "Rime-runtime-LICENSES",
        "GPL-3.0-LICENSE", "LGPL-3.0-LICENSE", "Native-runtime-LICENSES", "CC-BY-4.0-LICENSE",
        "Wanxiang-dictionary-NOTICE", "Mozc-LICENSE", "Mozc-dictionary-NOTICE",
        "CC-BY-SA-4.0-LICENSE", "EDRDG-dictionary-NOTICE", "KANJIDIC2-DTD.html",
        "Unicode-LICENSE", "ChineseLM-LICENSE", "ChineseLM-NOTICE",
        "Shuntelligence-LICENSE", "ODbL-1.0-LICENSE"
    }, StringComparer.OrdinalIgnoreCase);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern SafeFileHandle CreateFileW(string path, uint access, uint share, IntPtr security,
        uint creation, uint flags, IntPtr template);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(SafeFileHandle handle, uint code, byte[] input, int inputSize,
        [Out] byte[] output, int outputSize, out int returned, IntPtr overlapped);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern uint GetFinalPathNameByHandleW(SafeFileHandle handle, StringBuilder path, uint size, uint flags);

    static FileAttributes? Attributes(string path)
    {
        try { return File.GetAttributes(path); }
        catch (FileNotFoundException) { return null; }
        catch (DirectoryNotFoundException) { return null; }
    }

    static bool IsDirectory(FileAttributes? attributes)
    {
        return (attributes & (FileAttributes.Directory | FileAttributes.ReparsePoint)) == FileAttributes.Directory;
    }

    static string JunctionTarget(string path)
    {
        // Read the junction's substitute name, not its display name or resolved
        // path. This also works when the target no longer exists.
        var buffer = new byte[16384];
        using (var handle = CreateFileW(path, 0, 7, IntPtr.Zero, 3, OpenDirectory | OpenReparsePoint, IntPtr.Zero))
        {
            if (handle.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
            int returned;
            if (!DeviceIoControl(handle, 0x000900A8, null, 0, buffer, buffer.Length, out returned, IntPtr.Zero))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            if (returned < 16 || BitConverter.ToUInt32(buffer, 0) != MountPoint) return null;
            int offset = 16 + BitConverter.ToUInt16(buffer, 8);
            int length = BitConverter.ToUInt16(buffer, 10);
            if ((offset % 2) != 0 || (length % 2) != 0 || offset + length > returned) return null;
            var target = Encoding.Unicode.GetString(buffer, offset, length);
            return target.StartsWith(NtPathPrefix, StringComparison.Ordinal) ?
                target.Substring(NtPathPrefix.Length).TrimEnd('\\') : null;
        }
    }

    static string ResolvedPath(string path)
    {
        using (var handle = CreateFileW(path, 0, 7, IntPtr.Zero, 3, OpenDirectory, IntPtr.Zero)) {
            if (handle.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
            var result = new StringBuilder(32768);
            uint size = GetFinalPathNameByHandleW(handle, result, (uint)result.Capacity, 0);
            if (size == 0 || size >= result.Capacity) throw new Win32Exception(Marshal.GetLastWin32Error());
            return result.ToString();
        }
    }

    internal static bool SamePath(string left, string right)
    {
        return String.Equals(Path.GetFullPath(left), Path.GetFullPath(right), StringComparison.OrdinalIgnoreCase) ||
            String.Equals(ResolvedPath(left), ResolvedPath(right), StringComparison.OrdinalIgnoreCase);
    }

    // A junction needs no administrator rights. It keeps cached DLL/COM paths usable
    // while all applications share the one migrated profile, including learned words.
    static void CreateLink(string source, string target)
    {
        Directory.CreateDirectory(source);
        try {
            using (var buffer = new MemoryStream())
            using (var writer = new BinaryWriter(buffer, Encoding.Unicode)) {
                string substitute = NtPathPrefix + Path.GetFullPath(target);
                int substituteSize = Encoding.Unicode.GetByteCount(substitute);
                int targetSize = Encoding.Unicode.GetByteCount(target);
                writer.Write(MountPoint);
                writer.Write(checked((ushort)(8 + substituteSize + 2 + targetSize + 2)));
                writer.Write((ushort)0);
                writer.Write((ushort)0);
                writer.Write(checked((ushort)substituteSize));
                writer.Write(checked((ushort)(substituteSize + 2)));
                writer.Write(checked((ushort)targetSize));
                writer.Write(Encoding.Unicode.GetBytes(substitute + "\0" + target + "\0"));
                writer.Flush();
                using (var handle = CreateFileW(source, 0x40000000, 7, IntPtr.Zero, 3, OpenDirectory | OpenReparsePoint, IntPtr.Zero)) {
                    if (handle.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
                    int returned;
                    var bytes = buffer.ToArray();
                    if (!DeviceIoControl(handle, 0x000900A4, bytes, bytes.Length, null, 0, out returned, IntPtr.Zero))
                        throw new Win32Exception(Marshal.GetLastWin32Error());
                }
            }
        } catch {
            Directory.Delete(source); // Never recurse through the compatibility link.
            throw;
        }
    }

    static void CheckProfile(string path)
    {
        if (!IsDirectory(Attributes(path))) return;
        foreach (var file in Directory.GetFiles(path))
            if ((File.GetAttributes(file) & FileAttributes.ReparsePoint) == 0)
                using (File.Open(file, FileMode.Open, FileAccess.Read, FileShare.None)) { }
        foreach (var child in Directory.GetDirectories(path)) CheckProfile(child);
    }

    internal static bool NeedsMigration { get { return IsDirectory(Attributes(Legacy)); } }

    static string NormalizePath(string path)
    {
        if (String.IsNullOrWhiteSpace(path)) return null;
        string trimmed = path.Trim();
        if (trimmed.Length >= 2 && trimmed[0] == '"' && trimmed[trimmed.Length - 1] == '"')
            trimmed = trimmed.Substring(1, trimmed.Length - 2).Trim();
        if (trimmed.Length == 0) return null;
        string full = Path.GetFullPath(trimmed);
        string root = Path.GetPathRoot(full);
        if (!String.IsNullOrEmpty(root) && String.Equals(full, root, StringComparison.OrdinalIgnoreCase))
            return full;
        return full.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
    }

    internal static bool SameNormalizedPath(string left, string right)
    {
        try {
            string a = NormalizePath(left), b = NormalizePath(right);
            return a != null && b != null && String.Equals(a, b, StringComparison.OrdinalIgnoreCase);
        } catch { return false; }
    }

    internal static bool SamePathOrNormalized(string left, string right)
    {
        if (SameNormalizedPath(left, right)) return true;
        try {
            return Attributes(left).HasValue && Attributes(right).HasValue && SamePath(left, right);
        } catch { return false; }
    }

    static bool IsEqualOrSubPath(string candidate, string parent)
    {
        if (String.IsNullOrEmpty(candidate) || String.IsNullOrEmpty(parent)) return false;
        string normalizedParent = NormalizePath(parent);
        if (String.IsNullOrEmpty(normalizedParent)) return false;
        if (String.Equals(candidate, normalizedParent, StringComparison.OrdinalIgnoreCase)) return true;
        string prefix = normalizedParent.EndsWith("\\", StringComparison.Ordinal) ? normalizedParent : normalizedParent + "\\";
        return candidate.StartsWith(prefix, StringComparison.OrdinalIgnoreCase);
    }

    internal static bool IsFinputInstallation(string path)
    {
        if (!IsDirectory(Attributes(path))) return false;
        return File.Exists(Path.Combine(path, "Finput.Settings.exe")) ||
            File.Exists(Path.Combine(path, "FinputEngine.exe")) ||
            File.Exists(Path.Combine(path, "Uninstall.ps1"));
    }

    static bool ContainsOnlyFinputTipDlls(string path)
    {
        bool any = false;
        foreach (var entry in Directory.EnumerateFileSystemEntries(path)) {
            any = true;
            var attrs = Attributes(entry);
            if (!attrs.HasValue || (attrs.Value & (FileAttributes.Directory | FileAttributes.ReparsePoint)) != 0)
                return false;
            if (!Regex.IsMatch(Path.GetFileName(entry),
                @"^(tip(32|64)(-[0-9a-f]{12})?|tip64-(x64|arm64)(-[0-9a-f]{12})?|FinputTip(32|64)?(-[0-9]+)?)\.dll$",
                RegexOptions.IgnoreCase))
                return false;
        }
        return any;
    }

    internal static bool IsFinputDataDirectory(string path)
    {
        if (IsFinputInstallation(path)) return true;
        if (!IsDirectory(Attributes(path))) return false;
        return File.Exists(Path.Combine(path, @"profile\finput_settings.json")) ||
            File.Exists(Path.Combine(path, @"profile\appearance.ini")) ||
            File.Exists(Path.Combine(path, @"profile\finput_options.yaml")) ||
            File.Exists(Path.Combine(path, @"data\finput_zh.schema.yaml")) ||
            File.Exists(Path.Combine(path, @"voice\version.txt")) ||
            ContainsOnlyFinputTipDlls(path);
    }

    static string ReadCurrentUserValue(string subKey, string valueName)
    {
        try {
            using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64))
            using (var key = root.OpenSubKey(subKey))
                return key == null ? null : key.GetValue(valueName) as string;
        } catch { return null; }
    }

    internal static string FindExisting(string registeredLocation, string brokerServerPath,
        string defaultDestination, string legacyPath)
    {
        var candidates = new List<string>();
        if (!String.IsNullOrWhiteSpace(registeredLocation)) candidates.Add(registeredLocation);
        if (!String.IsNullOrWhiteSpace(brokerServerPath)) {
            string cleaned = brokerServerPath.Trim().Trim('"');
            try {
                string dir = Path.GetDirectoryName(cleaned);
                if (!String.IsNullOrWhiteSpace(dir)) candidates.Add(dir);
            } catch { }
        }
        if (!String.IsNullOrWhiteSpace(defaultDestination)) candidates.Add(defaultDestination);
        if (!String.IsNullOrWhiteSpace(legacyPath)) candidates.Add(legacyPath);

        foreach (var candidate in candidates) {
            string normalized;
            try { normalized = NormalizePath(candidate); }
            catch { continue; }
            if (String.IsNullOrEmpty(normalized)) continue;
            if (IsFinputInstallation(normalized)) return normalized;
        }
        return null;
    }

    internal static string FindExisting()
    {
        return FindExisting(
            ReadCurrentUserValue(UninstallKey, "InstallLocation"),
            ReadCurrentUserValue(BrokerServerKey, ""),
            DefaultDestination,
            Legacy);
    }

    internal static string InitialDestination
    {
        get
        {
            string existing = FindExisting();
            if (!String.IsNullOrEmpty(existing) && !SameNormalizedPath(existing, Legacy))
                return existing;
            return DefaultDestination;
        }
    }

    internal static bool HasSettings
    {
        get { return FindExisting() != null; }
    }

    internal static string ResolvePickedFolder(string picked)
    {
        string normalized = NormalizePath(picked);
        if (String.IsNullOrEmpty(normalized)) return picked;
        string root = Path.GetPathRoot(normalized);
        bool isRoot = !String.IsNullOrEmpty(root) && String.Equals(normalized, root, StringComparison.OrdinalIgnoreCase);
        if (!isRoot &&
            (String.Equals(Path.GetFileName(normalized), "Finput", StringComparison.OrdinalIgnoreCase) ||
             IsFinputDataDirectory(normalized)))
            return normalized;
        return Path.Combine(normalized, "Finput");
    }

    internal static string NearestExistingDirectory(string path)
    {
        try {
            string current = NormalizePath(path);
            while (!String.IsNullOrEmpty(current)) {
                if (IsDirectory(Attributes(current))) return current;
                string parent = Path.GetDirectoryName(current);
                if (String.IsNullOrEmpty(parent) || String.Equals(parent, current, StringComparison.OrdinalIgnoreCase))
                    break;
                current = parent;
            }
        } catch { }
        return IsDirectory(Attributes(LocalData)) ? LocalData : Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
    }

    internal static string ValidateDestination(string path, SetupText text, string existingInstall = null)
    {
        if (String.IsNullOrWhiteSpace(path))
            throw new IOException(text.Pick("请选择安装目录。", "インストール先フォルダーを指定してください。"));

        string trimmed = path.Trim();
        if (trimmed.Length >= 2 && trimmed[0] == '"' && trimmed[trimmed.Length - 1] == '"')
            trimmed = trimmed.Substring(1, trimmed.Length - 2).Trim();
        if (trimmed.Length < 3 || !Char.IsLetter(trimmed[0]) || trimmed[1] != ':' ||
            (trimmed[2] != '\\' && trimmed[2] != '/'))
            throw new IOException(text.Pick(
                "请选择本机磁盘上的完整路径（例如 D:\\Finput）。",
                "ローカルドライブ上の完全なパスを指定してください（例: D:\\Finput）。"));

        string full;
        try { full = NormalizePath(trimmed); }
        catch (Exception) {
            throw new IOException(text.Pick(
                "安装路径格式无效，请重新选择。",
                "インストール先のパスが無効です。別のフォルダーを指定してください。"));
        }
        if (String.IsNullOrEmpty(full) || full.Length < 3 || !Char.IsLetter(full[0]) || full[1] != ':' || full[2] != '\\')
            throw new IOException(text.Pick(
                "请选择本机磁盘上的完整路径（例如 D:\\Finput）。",
                "ローカルドライブ上の完全なパスを指定してください（例: D:\\Finput）。"));

        string root = Path.GetPathRoot(full);
        if (String.Equals(full, root, StringComparison.OrdinalIgnoreCase))
            throw new IOException(text.Pick(
                "不能直接安装到磁盘根目录，请选择子目录（例如 " + root + "Finput）。",
                "ドライブのルートに直接インストールできません。サブフォルダーを指定してください（例: " + root + "Finput）。"));

        if (full.Length > MaxDestinationLength)
            throw new IOException(text.Pick(
                "安装路径过长，请选择更短的目录路径。",
                "インストール先のパスが長すぎます。より短いパスを指定してください。"));

        if (IsEqualOrSubPath(full, Legacy))
            throw new IOException(text.Pick(
                "不能安装到旧版兼容目录，请选择其他目录。",
                "旧バージョンの互換フォルダーにはインストールできません。別のフォルダーを指定してください。"));

        var protectedRoots = new[] {
            Environment.GetFolderPath(Environment.SpecialFolder.Windows),
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),
            SharedTip
        };
        foreach (var blocked in protectedRoots) {
            if (!String.IsNullOrEmpty(blocked) &&
                (IsEqualOrSubPath(full, blocked) || IsEqualOrSubPath(blocked, full)))
                throw new IOException(text.Pick(
                    "请勿安装到系统目录或 Program Files，请选择当前用户可写入的目录。",
                    "システムフォルダーや Program Files にはインストールできません。現在のユーザーが書き込み可能なフォルダーを選択してください。"));
        }

        var reservedExact = new[] {
            Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
            Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData),
            Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory),
            Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments)
        };
        foreach (var reserved in reservedExact) {
            if (!String.IsNullOrEmpty(reserved) && SameNormalizedPath(full, reserved))
                throw new IOException(text.Pick(
                    "请为 Finput 指定单独的子目录，不要直接安装到系统个人目录。",
                    "システムフォルダー直下ではなく、Finput 専用のサブフォルダーを指定してください。"));
        }

        if (!Directory.Exists(root))
            throw new IOException(text.Pick(
                "目标驱动器不存在或无法访问：",
                "指定されたドライブが見つからないか、アクセスできません: ") + root);

        string probe = Path.GetDirectoryName(full);
        while (!String.IsNullOrEmpty(probe)) {
            var parentAttrs = Attributes(probe);
            if (parentAttrs.HasValue) {
                if ((parentAttrs.Value & FileAttributes.Directory) == 0)
                    throw new IOException(text.Pick(
                        "安装路径的上级位置不是文件夹：",
                        "指定されたパスの上位フォルダーが無効です: ") + probe);
                break;
            }
            string next = Path.GetDirectoryName(probe);
            if (String.Equals(next, probe, StringComparison.OrdinalIgnoreCase)) break;
            probe = next;
        }

        string normalizedExisting = null;
        if (!String.IsNullOrWhiteSpace(existingInstall)) {
            try { normalizedExisting = NormalizePath(existingInstall); }
            catch { normalizedExisting = null; }
        }
        bool relocating = !String.IsNullOrEmpty(normalizedExisting) &&
            !SamePathOrNormalized(normalizedExisting, full);
        if (relocating && (IsEqualOrSubPath(full, normalizedExisting) || IsEqualOrSubPath(normalizedExisting, full)))
            throw new IOException(text.Pick(
                "新安装目录不能位于现有安装目录内部，也不能包含现有安装目录。",
                "新しいインストール先は既存のインストール先の内部または上位フォルダーにできません。"));

        var attrs = Attributes(full);
        if (attrs.HasValue) {
            if (!IsDirectory(attrs))
                throw new IOException(text.Pick(
                    "安装目录是链接或不是文件夹：",
                    "インストール先がリンクであるか、フォルダーではありません: ") + full);
            bool hasEntries = Directory.EnumerateFileSystemEntries(full).Any();
            if (relocating && hasEntries && !CanResumeRelocation(full, normalizedExisting))
                throw new IOException(text.Pick(
                    "新旧安装目录同时存在文件。为避免覆盖用户数据，请先备份并移开目标目录中的文件，或选择空目录：",
                    "移行元と移行先の両方にファイルが存在します。ユーザーデータの上書きを防ぐため、移行先のファイルを退避するか空のフォルダーを指定してください: ") + full);
            if (!relocating && hasEntries && !IsFinputDataDirectory(full))
                throw new IOException(text.Pick(
                    "所选目录非空且不是 Finput 安装目录，请选择空目录或新建子目录。",
                    "選択したフォルダーは空ではなく、既存の Finput フォルダーでもありません。空のフォルダーまたは新しいサブフォルダーを指定してください。"));
        }

        return full;
    }

    sealed class RelocationFile
    {
        public long Size;
        public string Digest;
    }

    sealed class PendingRelocation
    {
        public bool Legacy;
        public string Source;
        public readonly HashSet<string> Directories = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        public readonly Dictionary<string, RelocationFile> Files = new Dictionary<string, RelocationFile>(StringComparer.OrdinalIgnoreCase);
    }

    sealed class RelocationManifest : IDisposable
    {
        readonly string destination, recordPath;
        readonly StreamWriter writer;

        public RelocationManifest(string destination, string source)
        {
            this.destination = NormalizePath(destination);
            recordPath = Path.Combine(this.destination, RelocationRecord);
            writer = new StreamWriter(recordPath, false, new UTF8Encoding(false)) { AutoFlush = true };
            writer.WriteLine(RelocationRecordMagic);
            writer.WriteLine(Convert.ToBase64String(Encoding.UTF8.GetBytes(NormalizePath(source))));
        }

        public void AddDirectory(string path)
        {
            string relative = RelativePath(destination, path);
            if (!ValidRelativePath(relative)) throw new IOException("Invalid relocation directory.");
            writer.WriteLine("D\t" + Convert.ToBase64String(Encoding.UTF8.GetBytes(relative)));
        }

        public void AddFile(string path, string source)
        {
            string relative = RelativePath(destination, path);
            if (!ValidRelativePath(relative)) throw new IOException("Invalid relocation file.");
            var info = new FileInfo(source);
            string digest = FileDigest(source);
            writer.WriteLine("F\t" + Convert.ToBase64String(Encoding.UTF8.GetBytes(relative)) + "\t" +
                info.Length + "\t" + digest);
        }

        public void Dispose()
        {
            writer.Dispose();
        }
    }

    static string FileDigest(string path)
    {
        using (var sha = SHA256.Create())
        using (var stream = File.OpenRead(path))
            return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-", "");
    }

    static string RelativePath(string root, string path)
    {
        string normalizedRoot = NormalizePath(root);
        string normalizedPath = NormalizePath(path);
        string prefix = normalizedRoot + Path.DirectorySeparatorChar;
        if (normalizedPath == null || !normalizedPath.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
            throw new IOException("Relocation path escaped its destination.");
        return normalizedPath.Substring(prefix.Length);
    }

    static bool ValidRelativePath(string relative)
    {
        if (String.IsNullOrEmpty(relative) || Path.IsPathRooted(relative)) return false;
        foreach (var part in relative.Split(new[] { '\\', '/' }, StringSplitOptions.RemoveEmptyEntries))
            if (part == "." || part == "..") return false;
        return true;
    }

    static PendingRelocation ReadRelocationRecord(string directory, string source)
    {
        if (String.IsNullOrWhiteSpace(directory) || String.IsNullOrWhiteSpace(source)) return null;
        string path = Path.Combine(directory, RelocationRecord);
        var attrs = Attributes(path);
        if (!attrs.HasValue || (attrs.Value & (FileAttributes.Directory | FileAttributes.ReparsePoint)) != 0)
            return null;
        string expected = NormalizePath(source);
        if (String.IsNullOrEmpty(expected)) return null;
        try {
            string[] lines = File.ReadAllLines(path, Encoding.UTF8);
            if (lines.Length == 0) return null;
            if (lines[0] != RelocationRecordMagic) {
                string legacy = NormalizePath(String.Join("\n", lines).Trim());
                if (!SameNormalizedPath(legacy, expected)) return null;
                return new PendingRelocation { Legacy = true, Source = expected };
            }
            if (lines.Length < 2) return null;
            string recorded = Encoding.UTF8.GetString(Convert.FromBase64String(lines[1]));
            if (!SameNormalizedPath(recorded, expected)) return null;
            var pending = new PendingRelocation { Source = expected };
            for (int i = 2; i < lines.Length; ++i) {
                string[] fields = lines[i].Split('\t');
                if (fields.Length == 2 && fields[0] == "D") {
                    string relative = Encoding.UTF8.GetString(Convert.FromBase64String(fields[1]));
                    if (!ValidRelativePath(relative) || !pending.Directories.Add(relative)) return null;
                } else if (fields.Length == 4 && fields[0] == "F") {
                    string relative = Encoding.UTF8.GetString(Convert.FromBase64String(fields[1]));
                    long size;
                    if (!ValidRelativePath(relative) || !Int64.TryParse(fields[2], out size) ||
                        size < 0 || fields[3].Length != 64 || pending.Files.ContainsKey(relative)) return null;
                    pending.Files[relative] = new RelocationFile { Size = size, Digest = fields[3] };
                } else {
                    return null;
                }
            }
            return pending;
        } catch {
            return null;
        }
    }

    static bool RelocationContentsOwned(string directory, PendingRelocation pending)
    {
        string recordPath = Path.Combine(directory, RelocationRecord);
        var stack = new Stack<string>();
        stack.Push(directory);
        while (stack.Count > 0) {
            string parent = stack.Pop();
            foreach (var entry in Directory.EnumerateFileSystemEntries(parent)) {
                var attrs = Attributes(entry);
                if (!attrs.HasValue || (attrs.Value & FileAttributes.ReparsePoint) != 0)
                    return false;
                if (String.Equals(NormalizePath(entry), NormalizePath(recordPath), StringComparison.OrdinalIgnoreCase))
                    continue;
                string relative = RelativePath(directory, entry);
                if ((attrs.Value & FileAttributes.Directory) != 0) {
                    if (!pending.Directories.Contains(relative)) return false;
                    stack.Push(entry);
                    continue;
                }
                var info = new FileInfo(entry);
                RelocationFile expected;
                if (!pending.Files.TryGetValue(relative, out expected) || info.Length != expected.Size ||
                    !String.Equals(FileDigest(entry), expected.Digest, StringComparison.OrdinalIgnoreCase))
                    return false;
            }
        }
        return true;
    }

    static PendingRelocation ResumableRelocation(string directory, string source)
    {
        var pending = ReadRelocationRecord(directory, source);
        if (pending == null) return null;
        if (pending.Legacy)
            return Directory.GetFileSystemEntries(directory).Length == 1 ? pending : null;
        return RelocationContentsOwned(directory, pending) ? pending : null;
    }

    static bool CanResumeRelocation(string directory, string source)
    {
        return ResumableRelocation(directory, source) != null;
    }

    static void RemoveOwnedRelocation(string directory, PendingRelocation pending)
    {
        if (pending.Legacy) {
            foreach (var entry in Directory.GetFileSystemEntries(directory))
                if (!String.Equals(Path.GetFileName(entry), RelocationRecord, StringComparison.OrdinalIgnoreCase))
                    throw new IOException("Legacy relocation has unowned files.");
            return;
        }
        foreach (var entry in pending.Files.Keys) {
            string path = Path.Combine(directory, entry);
            if (File.Exists(path)) File.Delete(path);
        }
        foreach (var entry in pending.Directories.OrderByDescending(p => p.Length)) {
            string path = Path.Combine(directory, entry);
            if (Directory.Exists(path)) Directory.Delete(path, false);
        }
    }

    static void CopyDirectoryTree(string sourceDir, string targetDir, RelocationManifest manifest)
    {
        if (!IsDirectory(Attributes(sourceDir))) return;
        if (manifest != null) manifest.AddDirectory(targetDir);
        Directory.CreateDirectory(targetDir);
        foreach (var file in Directory.GetFiles(sourceDir)) {
            if ((File.GetAttributes(file) & FileAttributes.ReparsePoint) != 0) continue;
            string targetFile = Path.Combine(targetDir, Path.GetFileName(file));
            if (manifest != null) manifest.AddFile(targetFile, file);
            File.Copy(file, targetFile, true);
        }
        foreach (var child in Directory.GetDirectories(sourceDir)) {
            if ((File.GetAttributes(child) & FileAttributes.ReparsePoint) != 0) continue;
            CopyDirectoryTree(child, Path.Combine(targetDir, Path.GetFileName(child)), manifest);
        }
    }

    static void CopyDirectoryTree(string sourceDir, string targetDir)
    {
        CopyDirectoryTree(sourceDir, targetDir, null);
    }

    static void RemoveTreeBestEffort(string path)
    {
        var attrs = Attributes(path);
        if (!attrs.HasValue) return;
        if ((attrs.Value & FileAttributes.ReparsePoint) != 0) {
            try {
                if ((attrs.Value & FileAttributes.Directory) != 0) Directory.Delete(path);
                else File.Delete(path);
            } catch { }
            return;
        }
        if ((attrs.Value & FileAttributes.Directory) != 0) {
            try {
                foreach (var child in Directory.GetFileSystemEntries(path))
                    RemoveTreeBestEffort(child);
                Directory.Delete(path);
            } catch { }
        } else {
            try { File.Delete(path); } catch { }
        }
    }

    internal static bool HasRelocationRecord(string directory, string source)
    {
        return ReadRelocationRecord(directory, source) != null;
    }

    internal static void ClearRelocationRecord(string directory)
    {
        if (String.IsNullOrWhiteSpace(directory)) return;
        RemoveTreeBestEffort(Path.Combine(directory, RelocationRecord));
    }

    internal static void CopyUserDataForRelocation(string source, string destination, SetupText text)
    {
        source = NormalizePath(source);
        destination = NormalizePath(destination);
        if (String.IsNullOrEmpty(source) || String.IsNullOrEmpty(destination) ||
            SamePathOrNormalized(source, destination) ||
            IsEqualOrSubPath(destination, source) || IsEqualOrSubPath(source, destination))
            throw new ArgumentException("Relocation paths must be distinct non-nested directories.");
        if (!IsDirectory(Attributes(source))) return;

        var destAttrs = Attributes(destination);
        if (destAttrs.HasValue && !IsDirectory(destAttrs))
            throw new IOException(text.Pick("安装目录是链接或不是文件夹：", "インストール先がリンクであるか、フォルダーではありません: ") + destination);
        var pending = destAttrs.HasValue ? ResumableRelocation(destination, source) : null;
        bool resuming = pending != null;
        if (destAttrs.HasValue && Directory.EnumerateFileSystemEntries(destination).Any() && !resuming)
            throw new IOException(text.Pick(
                "新旧安装目录同时存在文件。为避免覆盖用户数据，请先备份并移开目标目录中的文件，或选择空目录：",
                "移行元と移行先の両方にファイルが存在します。ユーザーデータの上書きを防ぐため、移行先のファイルを退避するか空のフォルダーを指定してください: ") + destination);

        try { CheckProfile(Path.Combine(source, "profile")); }
        catch (IOException ex) {
            throw new IOException(text.Pick("请关闭 Finput 设置和使用 Finput 的应用后重试迁移。", "Finput の設定と Finput を使用中のアプリを閉じてから、移行を再試行してください。"), ex);
        }

        Directory.CreateDirectory(destination);
        if (resuming) RemoveOwnedRelocation(destination, pending);
        using (var manifest = new RelocationManifest(destination, source)) {
            foreach (var sub in new[] { "profile", "data", "voice" })
                CopyDirectoryTree(Path.Combine(source, sub), Path.Combine(destination, sub), manifest);
            string stockRecord = Path.Combine(source, "finput-stock-luna-pinyin.sha256");
            if (File.Exists(stockRecord) && (File.GetAttributes(stockRecord) & FileAttributes.ReparsePoint) == 0) {
                string target = Path.Combine(destination, "finput-stock-luna-pinyin.sha256");
                manifest.AddFile(target, stockRecord);
                File.Copy(stockRecord, target, true);
            }
        }
    }

    static void MovePreservedEntry(string sourceEntry, string targetEntry)
    {
        var attrs = Attributes(sourceEntry);
        if (!attrs.HasValue || (attrs.Value & FileAttributes.ReparsePoint) != 0) return;
        if (Attributes(targetEntry).HasValue) return;
        if ((attrs.Value & FileAttributes.Directory) != 0) {
            try {
                Directory.Move(sourceEntry, targetEntry);
            } catch (IOException) {
                CopyDirectoryTree(sourceEntry, targetEntry);
                RemoveTreeBestEffort(sourceEntry);
            }
        } else {
            try {
                File.Move(sourceEntry, targetEntry);
            } catch (IOException) {
                File.Copy(sourceEntry, targetEntry, false);
                File.Delete(sourceEntry);
            }
        }
    }

    internal static void CleanupRelocatedSource(string source, string destination, string legacyPath = null)
    {
        source = NormalizePath(source);
        destination = NormalizePath(destination);
        string legacy = NormalizePath(String.IsNullOrEmpty(legacyPath) ? Legacy : legacyPath);
        if (String.IsNullOrEmpty(source) || String.IsNullOrEmpty(destination) || SamePathOrNormalized(source, destination))
            return;
        if (IsDirectory(Attributes(source))) {
            foreach (var sub in new[] { "profile", "data", "voice" })
                RemoveTreeBestEffort(Path.Combine(source, sub));
            var qtUi = Path.Combine(source, "qt-ui");
            if (IsDirectory(Attributes(qtUi)) && File.Exists(Path.Combine(qtUi, "finput-settings.exe")))
                RemoveTreeBestEffort(qtUi);
            // Legacy settings were never copied. Preserve unknown files here.
            var settings = Path.Combine(source, "settings");
            if (IsDirectory(Attributes(settings))) {
                foreach (var name in new[] { "Settings.ps1", "Settings.xaml", "Profile.ps1" }) {
                    string path = Path.Combine(settings, name);
                    if (File.Exists(path)) RemoveTreeBestEffort(path);
                }
                try { Directory.Delete(settings, false); } catch (IOException) { } catch (UnauthorizedAccessException) { }
            }
            try {
                foreach (var file in Directory.GetFiles(source)) {
                    string name = Path.GetFileName(file);
                    string original = Regex.Replace(name, @"(?:~RF[0-9a-f]+|\.[0-9a-f]{32})\.tmp$", "", RegexOptions.IgnoreCase);
                    if (RelocatedProgramPattern.IsMatch(original) || RelocatedRootFiles.Contains(original))
                        RemoveTreeBestEffort(file);
                }
            } catch { }
            // When migrating directly out of the legacy directory, move any remaining
            // non-conflicting user entries into destination so the legacy compatibility
            // junction can still be created without losing user files.
            if (!String.IsNullOrEmpty(legacy) && SameNormalizedPath(source, legacy)) {
                try {
                    foreach (var entry in Directory.GetFileSystemEntries(source)) {
                        string target = Path.Combine(destination, Path.GetFileName(entry));
                        MovePreservedEntry(entry, target);
                    }
                } catch { }
            }
            try {
                if (!Directory.EnumerateFileSystemEntries(source).Any())
                    Directory.Delete(source);
            } catch { }
        }
        if (String.IsNullOrEmpty(legacy)) return;
        try {
            var legacyAttrs = Attributes(legacy);
            if (!legacyAttrs.HasValue && SameNormalizedPath(source, legacy)) {
                CreateLink(legacy, destination);
            } else if (legacyAttrs.HasValue && (legacyAttrs.Value & FileAttributes.ReparsePoint) != 0) {
                string target = JunctionTarget(legacy);
                if (!String.IsNullOrEmpty(target) && SameNormalizedPath(target, source)) {
                    Directory.Delete(legacy);
                    CreateLink(legacy, destination);
                }
            }
        } catch { }
    }

    static bool HasRecord(string directory, string source)
    {
        string path = Path.Combine(directory, MigrationRecord);
        var attributes = Attributes(path);
        if (!attributes.HasValue) return false;
        if ((attributes & (FileAttributes.Directory | FileAttributes.ReparsePoint)) != 0 ||
            !String.Equals(File.ReadAllText(path), source, StringComparison.OrdinalIgnoreCase))
            throw new IOException("Unexpected migration record: " + path);
        return true;
    }

    internal static void Migrate(string source, string destination, SetupText text)
    {
        source = Path.GetFullPath(source).TrimEnd(Path.DirectorySeparatorChar);
        destination = Path.GetFullPath(destination).TrimEnd(Path.DirectorySeparatorChar);
        if (String.Equals(source, destination, StringComparison.OrdinalIgnoreCase) ||
            !String.Equals(Path.GetDirectoryName(source), Path.GetDirectoryName(destination), StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Migration paths must be distinct sibling directories.");
        var destinationAttributes = Attributes(destination);
        if (destinationAttributes.HasValue && !IsDirectory(destinationAttributes))
            throw new IOException(text.Pick("安装目录是链接或不是文件夹：", "インストール先がリンクであるか、フォルダーではありません: ") + destination);
        var sourceAttributes = Attributes(source);
        if (!sourceAttributes.HasValue) {
            // Resume if setup was interrupted between the rename and link creation.
            if (destinationAttributes.HasValue && HasRecord(destination, source)) {
                CreateLink(source, destination);
                File.Delete(Path.Combine(destination, MigrationRecord));
            }
            return;
        }
        if (!IsDirectory(sourceAttributes)) {
            string target = (sourceAttributes & FileAttributes.ReparsePoint) != 0 ? JunctionTarget(source) : null;
            if (String.Equals(target, destination, StringComparison.OrdinalIgnoreCase)) {
                // Older uninstallers could leave this junction dangling. Setup
                // will recreate the target, restoring the cached compatibility path.
                if (destinationAttributes.HasValue && HasRecord(destination, source))
                    File.Delete(Path.Combine(destination, MigrationRecord));
                return;
            }
            throw new IOException(text.Pick(
                "旧安装目录链接指向了其他位置。请检查并备份现有配置后重试。",
                "旧インストール先のリンクが別の場所を参照しています。既存の設定を確認・バックアップしてから再試行してください。") +
                Environment.NewLine + text.Pick("旧目录链接：", "旧フォルダーのリンク: ") + source +
                Environment.NewLine + text.Pick("实际目标：", "リンク先: ") + (target ?? text.Pick("未知", "不明")) +
                Environment.NewLine + text.Pick("本次安装目录：", "今回のインストール先: ") + destination);
        }
        if (destinationAttributes.HasValue && Directory.EnumerateFileSystemEntries(destination).Any())
            throw new IOException(text.Pick("新旧安装目录同时存在。为避免覆盖用户数据，请先备份并移开新目录后重试：",
                "新旧のインストール先が両方存在します。ユーザーデータの上書きを防ぐため、新しいフォルダーをバックアップして別の場所に移動してから再試行してください：") + destination);

        // Do not move a live settings file or Rime database. The caller has already
        // stopped the broker gracefully; other open handles require the user to retry.
        try { CheckProfile(Path.Combine(source, "profile")); }
        catch (IOException ex) {
            throw new IOException(text.Pick("请关闭 Finput 设置和使用 Finput 的应用后重试迁移。", "Finput の設定と Finput を使用中のアプリを閉じてから、移行を再試行してください。"), ex);
        }
        if (destinationAttributes.HasValue) Directory.Delete(destination);
        HasRecord(source, source);
        File.WriteAllText(Path.Combine(source, MigrationRecord), source);
        try {
            for (int attempt = 0; ; attempt++) {
                try { Directory.Move(source, destination); break; }
                catch (IOException) { if (attempt >= 10) throw; System.Threading.Thread.Sleep(50); }
                catch (UnauthorizedAccessException) { if (attempt >= 10) throw; System.Threading.Thread.Sleep(50); }
            }
        }
        catch {
            File.Delete(Path.Combine(source, MigrationRecord));
            throw;
        }
        try { CreateLink(source, destination); }
        catch {
            Directory.Move(destination, source);
            File.Delete(Path.Combine(source, MigrationRecord));
            throw;
        }
        File.Delete(Path.Combine(destination, MigrationRecord));
    }
}
