using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security;
using System.Security.AccessControl;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;

internal static class InstallEngine
{
    const string Tip = "{792CD9C4-3DBD-4764-A872-9FA47A638A1C}";
    const string Broker = "{14EF425A-BCCD-4140-A304-1569AB7D28E1}";
    const string TipKey = @"SOFTWARE\Microsoft\CTF\TIP\" + Tip;
    static readonly string[] CategoryKeys = new[] {
        "{34745C63-B2F0-4784-8B67-5E12C8701A31}", // GUID_TFCAT_TIP_KEYBOARD
        "{046B8C80-1647-40F7-9B21-B93B81AABC1B}", // GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER
        "{25504FB4-7BAB-4BC1-9C69-CF81890F0EF5}", // GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT
        "{13A016DF-560B-46CD-947A-4C3AF1E0E35D}", // GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT
        "{49D2F9CE-1F5E-11D7-A6D3-00065B84435C}", // GUID_TFCAT_TIPCAP_SECUREMODE
        "{49D2F9CF-1F5E-11D7-A6D3-00065B84435C}", // GUID_TFCAT_TIPCAP_UIELEMENTENABLED
        "{364215D9-75BC-11D7-A6EF-00065B84435C}" // GUID_TFCAT_TIPCAP_COMLESS
    }.SelectMany(category => new[] {
        TipKey + @"\Category\Category\" + category + "\\" + Tip,
        TipKey + @"\Category\Item\" + Tip + "\\" + category
    }).ToArray();
    static readonly string[] ProfileKeys = {
        TipKey + @"\LanguageProfile\0x00000804\{BF67812A-0D45-456A-A2ED-582A68A381BB}",
        TipKey + @"\LanguageProfile\0x00000411\{FED60347-4472-43D5-A832-3E35F483FB42}"
    };
    const string Classes = @"Software\Classes\CLSID\";
    const string TipServerKey = Classes + Tip + @"\InprocServer32";
    const string RunKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
    const string EngineFile = "FinputEngine.exe";
    const string ChineseDictionary = @"data\luna_pinyin.dict.yaml";
    const string StockDictionaryRecord = "finput-stock-luna-pinyin.sha256";
    internal static string Destination { get { return InstallLocation.InitialDestination; } }
    static readonly string SharedTip = InstallLocation.SharedTip;
    internal static readonly string[] SharedIcons = { "finput.ico", "zh-mode.ico", "ja.ico", "en.ico" };

    internal sealed class StagedFile
    {
        public string Path { get; set; }
        public long Size { get; set; }
        public string Sha256 { get; set; }
    }

    // The previous settings executable may have staged a newer updater.
    // Its verified module archives remain next to plan.json until success.
    internal static StagedFile[] LegacyStagedFiles(string archives)
    {
        var files = new List<StagedFile>();
        foreach (string path in Directory.GetFiles(archives, "*.zip")) {
            if (Regex.IsMatch(Path.GetFileName(path), @"^tip-(x64|arm64)-", RegexOptions.IgnoreCase))
                continue;
            using (var stream = File.OpenRead(path))
            using (var zip = new ZipArchive(stream, ZipArchiveMode.Read))
                foreach (var entry in zip.Entries) {
                    if (String.IsNullOrEmpty(entry.Name)) continue;
                    using (var input = entry.Open())
                        files.Add(new StagedFile { Path = entry.FullName, Size = entry.Length, Sha256 = Hash(input) });
                }
        }
        return files.ToArray();
    }

    internal sealed class StagedUpdatePlan
    {
        internal StagedFile[] StagedFiles { get; set; }
        internal string InstallDir { get; set; }
        internal string StageDir { get; set; }
        internal string TargetVersion { get; set; }
        internal string TipVersion { get; set; }
        internal string TipArchivePath { get; set; }
        internal string TipArchiveSha256 { get; set; }
        internal int ParentPid { get; set; }
        internal bool ReopenSettings { get; set; }
        internal string[] RetiredFiles { get; set; }
    }

    // The elevated entry point takes neither a DLL path nor a staging directory.
    // It only publishes TIP binaries from the installer it is already running.
    internal static void Register()
    {
        using (var zip = Payload())
        using (var root = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
            InstallTextService(root, SharedTip, zip, NativeArm64, true);
    }

    // Elevated entry point for incremental updates: copies the TIP archive into
    // an administrator-only directory BEFORE hashing and extracting to eliminate TOCTOU.
    internal static void RegisterTipArchive(string archivePath, string expectedSha256)
    {
        if (String.IsNullOrWhiteSpace(archivePath) || !File.Exists(archivePath))
            throw new IOException("TIP update archive not found.");
        if (String.IsNullOrWhiteSpace(expectedSha256) || !Regex.IsMatch(expectedSha256, "^[0-9a-fA-F]{64}$"))
            throw new IOException("Invalid TIP update archive digest.");
        string fullArchive = Path.GetFullPath(archivePath);
        if ((File.GetAttributes(fullArchive) & FileAttributes.ReparsePoint) != 0)
            throw new IOException("TIP update archive cannot be a symbolic link.");
        string parent = Path.GetDirectoryName(fullArchive);
        if (!String.IsNullOrEmpty(parent) && Directory.Exists(parent) &&
            (File.GetAttributes(parent) & FileAttributes.ReparsePoint) != 0)
            throw new IOException("TIP update directory cannot be a symbolic link.");

        EnsureProtectedDirectory(SharedTip);
        string stagingDir = Path.Combine(SharedTip, ".staging-" + Guid.NewGuid().ToString("N"));
        EnsureProtectedDirectory(stagingDir);
        try {
            string safeCopy = Path.Combine(stagingDir, "tip.zip");
            File.Copy(fullArchive, safeCopy, false);
            string actual = Hash(safeCopy);
            if (!String.Equals(actual, expectedSha256, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("TIP update archive hash mismatch.");
            using (var stream = File.OpenRead(safeCopy))
            using (var zip = new ZipArchive(stream, ZipArchiveMode.Read))
            using (var root = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
                InstallTextService(root, SharedTip, zip, NativeArm64, true);
        } finally {
            try { if (Directory.Exists(stagingDir)) Directory.Delete(stagingDir, true); }
            catch (IOException) { } catch (UnauthorizedAccessException) { }
        }
    }

    static bool NeedsHotTargets(RegistryKey root, string dir, TextServiceBundle bundle)
    {
        using (var key = root.OpenSubKey(TipServerKey)) {
            if (key == null) return true;
            foreach (var file in bundle.Files.Where(e => e.Name.StartsWith("tip64-"))) {
                string name = file.Name.StartsWith("tip64-arm64-") ? "HotArm64" : "HotX64";
                if (!String.Equals(key.GetValue(name) as string, bundle.PathFor(dir, file), StringComparison.OrdinalIgnoreCase))
                    return true;
            }
        }
        return false;
    }

    internal static bool NeedsTipRegistration(string tipArchivePath, out string bundleVersion)
    {
        using (var stream = File.OpenRead(tipArchivePath))
        using (var zip = new ZipArchive(stream, ZipArchiveMode.Read))
        using (var root = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64)) {
            var bundle = new TextServiceBundle(zip, NativeArm64);
            bundleVersion = bundle.Version;
            var dir = Path.Combine(SharedTip, bundle.Version);
            return NeedsRegistration(root, Path.Combine(dir, "finput.ico"), bundle.PathFor(dir, bundle.Main)) ||
                NeedsHotTargets(root, dir, bundle) ||
                bundle.Files.Any(file => !File.Exists(bundle.PathFor(dir, file)));
        }
    }

    internal static void Register(RegistryKey root, string icon, string tip)
    {
        foreach (var path in CategoryKeys)
            root.CreateSubKey(path).Dispose();
        foreach (var path in ProfileKeys)
        using (var key = root.CreateSubKey(path)) {
            key.SetValue("Description", "Finput");
            key.SetValue("IconFile", icon);
            key.SetValue("IconIndex", 0);
            if (key.GetValue("Enable") == null) key.SetValue("Enable", 0);
        }
        using (var key = root.CreateSubKey(TipServerKey)) {
            key.SetValue("", tip);
            key.SetValue("ThreadingModel", "Apartment");
        }
    }

    internal static bool NeedsRegistration(RegistryKey root, string icon, string tip)
    {
        using (var key = root.OpenSubKey(TipServerKey))
            if (key == null || !Equals(key.GetValue("ThreadingModel"), "Apartment") ||
                !String.Equals(key.GetValue("") as string, tip, StringComparison.OrdinalIgnoreCase)) return true;
        return CategoryKeys.Any(path => {
            using (var key = root.OpenSubKey(path)) return key == null;
        }) || ProfileKeys.Any(path => {
            using (var key = root.OpenSubKey(path))
                return key == null || !Equals(key.GetValue("Description"), "Finput") ||
                    !String.Equals(key.GetValue("IconFile") as string, icon, StringComparison.OrdinalIgnoreCase);
        });
    }

    static string Hash(string path)
    {
        using (var input = File.OpenRead(path))
            return Hash(input);
    }

    static string Hash(Stream input)
    {
        using (var sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(input)).Replace("-", "");
    }

    static void DeletePackagedCopy(string installed, string packaged)
    {
        if (File.Exists(installed) && File.Exists(packaged) &&
            (File.GetAttributes(installed) & FileAttributes.ReparsePoint) == 0 &&
            Hash(installed) == Hash(packaged))
            File.Delete(installed);
    }

    // Only remove the retired bundled script (LF or CRLF), never a user override.
    static void DeleteRetiredLua(string root, string name, params string[] stockHashes)
    {
        var lua = Path.Combine(root, "lua");
        var file = Path.Combine(lua, name);
        if (!Directory.Exists(root) || (File.GetAttributes(root) & FileAttributes.ReparsePoint) != 0 ||
            !Directory.Exists(lua) || (File.GetAttributes(lua) & FileAttributes.ReparsePoint) != 0 ||
            !File.Exists(file) || (File.GetAttributes(file) & FileAttributes.ReparsePoint) != 0)
            return;
        if (stockHashes.Contains(Hash(file)))
            File.Delete(file);
    }

    static void CleanupLegacyCompletion(string root)
    {
        DeleteRetiredLua(root, "finput_zh_prediction.lua",
            "898E73D1C0BFDDE5658BF0D882FD3EC0CF974176FD4A46D8FBD7DB41DBE80897",
            "59DCDF7EA30C27D5A373B01BE0ABF5F7F5FE566B5883FF697FF5CB66D6F34F89");
        DeleteRetiredLua(root, "finput_completion_entries.lua",
            "F388A0498519328763BED78E112CA08B0A47A7DCFE4D4FE02056C9D611C276D1",
            "7D9909D32BBC96A1CFDDC05B9C8A2EE8742DB94B6116493D2113AE9DB914EA9C",
            "5F68CC6D69859513BFF55C867FB08F2749D5787426117D5329B3CE230A92844E",
            "94BECB6223B9F7B8D94752C06F597A8A5BFA0E078749381CDBEA3AAA0513E140");
    }

    internal static void CleanupLegacyBuiltins(string destination, string stagedData)
    {
        var dataDir = Path.Combine(destination, "data");
        CleanupLegacyCompletion(dataDir);
        // Clean up retired Chinese data while preserving user-modified dictionaries.
        if (Directory.Exists(dataDir) && (File.GetAttributes(dataDir) & FileAttributes.ReparsePoint) == 0) {
            foreach (var obsolete in new[] { "essay.txt", "zh-hant-t-essay-bgw.gram", "zh-hans-t-essay-bgw.gram" }) {
                var path = Path.Combine(dataDir, obsolete);
                if (File.Exists(path) && (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0)
                    File.Delete(path);
            }
            var stockRecord = Path.Combine(destination, StockDictionaryRecord);
            var legacyLuna = Path.Combine(destination, ChineseDictionary);
            if (File.Exists(stockRecord) && File.Exists(legacyLuna) &&
                (File.GetAttributes(stockRecord) & FileAttributes.ReparsePoint) == 0 &&
                (File.GetAttributes(legacyLuna) & FileAttributes.ReparsePoint) == 0) {
                var expected = File.ReadAllText(stockRecord).Trim();
                if (Regex.IsMatch(expected, "^[0-9a-fA-F]{64}$") &&
                    String.Equals(expected, Hash(legacyLuna), StringComparison.OrdinalIgnoreCase))
                    File.Delete(legacyLuna);
                File.Delete(stockRecord);
            }
            // Remove retired bundled theme directories under data\themes (user plugins live in profile\themes).
            var installedThemes = Path.Combine(dataDir, "themes");
            var stagedThemes = Path.Combine(stagedData, "themes");
            if (Directory.Exists(installedThemes) && Directory.Exists(stagedThemes) &&
                (File.GetAttributes(installedThemes) & FileAttributes.ReparsePoint) == 0) {
                var validIds = new HashSet<string>(
                    Directory.GetDirectories(stagedThemes).Select(Path.GetFileName),
                    StringComparer.OrdinalIgnoreCase);
                foreach (var dir in Directory.GetDirectories(installedThemes)) {
                    if ((File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0) continue;
                    if (!validIds.Contains(Path.GetFileName(dir)))
                        Directory.Delete(dir, true);
                }
            }
        }

        var profile = Path.Combine(destination, "profile");
        CleanupLegacyCompletion(profile);
        if (!Directory.Exists(profile) || (File.GetAttributes(profile) & FileAttributes.ReparsePoint) != 0)
            return;
        // A matching filename does not prove a profile override is stock.
        // Preserve modified files and older copies we cannot identify.
        foreach (var schema in new[] { "finput_zh.schema.yaml", "finput_ja.schema.yaml" })
            DeletePackagedCopy(Path.Combine(profile, schema), Path.Combine(stagedData, schema));
        var profileLua = Path.Combine(profile, "lua");
        var stagedLua = Path.Combine(stagedData, "lua");
        if (Directory.Exists(profileLua) && Directory.Exists(stagedLua) &&
            (File.GetAttributes(profileLua) & FileAttributes.ReparsePoint) == 0) {
            foreach (var file in Directory.GetFiles(stagedLua, "*.lua"))
                DeletePackagedCopy(Path.Combine(profileLua, Path.GetFileName(file)), file);
            if (!Directory.EnumerateFileSystemEntries(profileLua).Any())
                Directory.Delete(profileLua);
        }
        var legacyDefaultCustom = Path.Combine(profile, "default.custom.yaml");
        if (File.Exists(legacyDefaultCustom) &&
            (File.GetAttributes(legacyDefaultCustom) & FileAttributes.ReparsePoint) == 0) {
            var content = File.ReadAllText(legacyDefaultCustom).Replace("\r\n", "\n");
            if (content == "patch:\n  schema_list:\n    - {schema: finput_zh}\n    - {schema: finput_ja}\n  switcher/hotkeys: []\n")
                File.Delete(legacyDefaultCustom);
        }
    }

    static ZipArchive Payload()
    {
        return new ZipArchive(Assembly.GetExecutingAssembly().GetManifestResourceStream("payload.zip"), ZipArchiveMode.Read);
    }

    internal static bool IsTextService(string name)
    {
        return name == "tip64.dll" ||
            Regex.IsMatch(name, @"^tip64-(x64|arm64)-[0-9a-f]{12}\.dll$", RegexOptions.IgnoreCase);
    }

    sealed class TextServiceBundle
    {
        internal readonly ZipArchiveEntry Main;
        internal readonly string MainName;
        internal readonly ZipArchiveEntry[] Files;
        internal readonly string Version;

        internal TextServiceBundle(ZipArchive zip, bool arm64)
        {
            var x64 = zip.Entries.Single(e => Regex.IsMatch(e.FullName, @"^tip64-x64-[0-9a-f]{12}\.dll$", RegexOptions.IgnoreCase));
            var arm = arm64 ? zip.Entries.SingleOrDefault(e => Regex.IsMatch(e.FullName, @"^tip64-arm64-[0-9a-f]{12}\.dll$", RegexOptions.IgnoreCase)) : null;
            Main = arm == null ? x64 : zip.GetEntry("tip64.dll");
            if (Main == null) throw new IOException("Missing ARM64X input component");
            using (var stream = Main.Open()) MainName = arm == null ? x64.Name : "tip64-" + Hash(stream).Substring(0, 12) + ".dll";
            Files = (arm == null ? new[] { x64 } : new[] { Main, x64, arm }).Concat(
                SharedIcons.Select(name => zip.GetEntry(name))).ToArray();
            if (Files.Any(e => e == null)) throw new IOException("Missing Finput input component resources");
            var digest = String.Concat(Files.Select(file => {
                using (var stream = file.Open()) return Hash(stream);
            }));
            using (var manifest = new MemoryStream(System.Text.Encoding.ASCII.GetBytes(digest)))
                Version = Hash(manifest).Substring(0, 20);
        }

        internal string PathFor(string dir, ZipArchiveEntry entry)
        {
            return Path.Combine(dir, entry == Main ? MainName : entry.Name);
        }
    }

    static readonly SecurityIdentifier Administrators = new SecurityIdentifier(WellKnownSidType.BuiltinAdministratorsSid, null);
    static readonly SecurityIdentifier SystemAccount = new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null);

    static void Protect(FileSystemSecurity security, InheritanceFlags inherit)
    {
        security.SetOwner(Administrators);
        security.SetAccessRuleProtection(true, false);
        foreach (var sid in new[] { Administrators, SystemAccount })
            security.AddAccessRule(new FileSystemAccessRule(sid, FileSystemRights.FullControl,
                inherit, PropagationFlags.None, AccessControlType.Allow));
        foreach (var sid in new[] { "S-1-5-32-545", "S-1-15-2-1", "S-1-15-2-2" })
            security.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(sid),
                FileSystemRights.ReadAndExecute | FileSystemRights.Synchronize,
                inherit, PropagationFlags.None, AccessControlType.Allow));
    }

    static void EnsureProtectedDirectory(string path)
    {
        var wanted = new DirectorySecurity();
        Protect(wanted, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit);
        var directory = Directory.CreateDirectory(path, wanted);
        if ((directory.Attributes & FileAttributes.ReparsePoint) != 0)
            throw new IOException("The shared Finput component directory cannot be a link.");
        var actual = directory.GetAccessControl(AccessControlSections.Owner | AccessControlSections.Access);
        const AccessControlSections sections = AccessControlSections.Owner | AccessControlSections.Access;
        var actualRules = new RawSecurityDescriptor(actual.GetSecurityDescriptorSddlForm(sections)).DiscretionaryAcl;
        var wantedRules = new RawSecurityDescriptor(wanted.GetSecurityDescriptorSddlForm(sections)).DiscretionaryAcl;
        // Windows may reorder the allow entries, but no other owner or ACE is
        // safe here: the DLL is loaded by processes in other security contexts.
        Func<GenericAcl, string[]> rules = acl => acl.Cast<CommonAce>().Select(
            ace => ace.SecurityIdentifier.Value + ":" + ace.AccessMask + ":" + (int)ace.AceFlags + ":" + (int)ace.AceQualifier)
            .OrderBy(s => s, StringComparer.Ordinal).ToArray();
        if (!actual.GetOwner(typeof(SecurityIdentifier)).Equals(Administrators) ||
            !actual.AreAccessRulesProtected || actualRules == null || !rules(actualRules).SequenceEqual(rules(wantedRules)))
            throw new IOException("The shared Finput component directory must be writable only by administrators.");
    }

    static void CopyShared(ZipArchiveEntry entry, string target)
    {
        var temp = target + "." + Guid.NewGuid() + ".tmp";
        try {
            using (var input = entry.Open())
            using (var output = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                input.CopyTo(output);
            if (File.Exists(target)) {
                if ((File.GetAttributes(target) & FileAttributes.ReparsePoint) != 0)
                    throw new IOException("The shared Finput component cannot be a link.");
                if (Hash(target) != Hash(temp))
                    throw new IOException("Unexpected contents of a shared Finput component: " + target);
            } else File.Move(temp, target);
        } finally { File.Delete(temp); }
    }

    internal static void InstallTextService(RegistryKey root, string baseDirectory, ZipArchive zip, bool arm64, bool protect)
    {
        var bundle = new TextServiceBundle(zip, arm64);
        // A new component build or resource set gets its own path. Other
        // sessions may still have the old DLLs mapped.
        var dir = Path.Combine(baseDirectory, bundle.Version);
        if (protect) {
            EnsureProtectedDirectory(baseDirectory);
            EnsureProtectedDirectory(dir);
        } else Directory.CreateDirectory(dir);
        foreach (var file in bundle.Files)
            CopyShared(file, bundle.PathFor(dir, file));
        Register(root, Path.Combine(dir, "finput.ico"), bundle.PathFor(dir, bundle.Main));
        using (var key = root.CreateSubKey(TipServerKey))
            foreach (var file in bundle.Files.Where(e => e.Name.StartsWith("tip64-")))
                key.SetValue(file.Name.StartsWith("tip64-arm64-") ? "HotArm64" : "HotX64",
                    bundle.PathFor(dir, file));
    }

    const int CopyRetryAttempts = 8;

    static bool IsTransientCopyError(IOException error)
    {
        int code = error.HResult & 0xFFFF;
        return code == 32 || code == 33 || code == 1175;
    }

    internal static void Copy(string source, string target)
    {
        if (File.Exists(target) && new FileInfo(source).Length == new FileInfo(target).Length &&
            Hash(source) == Hash(target)) return;
        Directory.CreateDirectory(Path.GetDirectoryName(target));
        for (int attempt = 0; ; attempt++) {
            var temp = target + "." + Guid.NewGuid() + ".tmp";
            try {
                File.Copy(source, temp);
                if (File.Exists(target)) File.Replace(temp, target, null);
                else File.Move(temp, target);
                return;
            } catch (IOException error) {
                // Another process can briefly open a target while ReplaceFile is
                // switching it (ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION or
                // ERROR_UNABLE_TO_REMOVE_REPLACED). Retry before failing the update.
                if (attempt + 1 >= CopyRetryAttempts || !IsTransientCopyError(error))
                    throw new IOException(target + Environment.NewLine + error.Message, error);
            } finally {
                try { File.Delete(temp); } catch (IOException) { } catch (UnauthorizedAccessException) { }
            }
            System.Threading.Thread.Sleep(Math.Min(800, 50 << Math.Min(attempt, 4)));
        }
    }

    static string Binary(string stage, string destination, string name, UpdateJournal journal = null)
    {
        var source = Path.Combine(stage, name);
        var target = Path.Combine(destination, Path.GetFileNameWithoutExtension(name) + "-" + Hash(source).Substring(0, 12) + Path.GetExtension(name));
        if (journal != null) journal.Remember(target);
        Copy(source, target);
        return target;
    }

    internal static void Run(SetupText text, string path, string args, bool elevate = false)
    {
        string registerErrorPath = elevate ? Path.Combine(Path.GetTempPath(), "finput-register-error.txt") : null;
        if (registerErrorPath != null) {
            try { File.Delete(registerErrorPath); } catch { }
        }
        var start = new ProcessStartInfo(path, args) {
            WorkingDirectory = elevate ? Environment.SystemDirectory : Path.GetDirectoryName(path),
            UseShellExecute = elevate, CreateNoWindow = true,
            RedirectStandardError = !elevate
        };
        if (elevate) start.Verb = "runas";
        else start.StandardErrorEncoding = Encoding.UTF8;
        using (var p = Process.Start(start)) {
            string error = elevate ? "" : p.StandardError.ReadToEnd().Trim();
            p.WaitForExit();
            if (p.ExitCode != 0) {
                if (elevate && registerErrorPath != null && File.Exists(registerErrorPath)) {
                    try {
                        error = File.ReadAllText(registerErrorPath, Encoding.UTF8).Trim();
                        File.Delete(registerErrorPath);
                    } catch { }
                }
                throw new IOException(Path.GetFileName(path) +
                    text.Pick(" 退出码 ", " 終了コード ") + p.ExitCode +
                    (error.Length == 0 ? "" : ": " + error));
            }
        }
    }

    [DllImport("user32.dll")]
    static extern bool PostThreadMessageW(uint thread, uint message, UIntPtr w, IntPtr l);

    [DllImport("kernel32.dll")]
    static extern IntPtr GetCurrentProcess();

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool IsWow64Process2(IntPtr process, out ushort processMachine, out ushort nativeMachine);

    const ushort MachineArm64 = 0xAA64;

    static bool NativeArm64
    {
        get
        {
            try {
                ushort process, native;
                return IsWow64Process2(GetCurrentProcess(), out process, out native) && native == MachineArm64;
            } catch (EntryPointNotFoundException) {
                return false;
            }
        }
    }

    // The 32-bit component is optional: an older or x64-only build may not
    // contain one. It is installed in the user directory and talks to the same
    // x64 broker through the 32-bit COM view.
    internal static string LogonTaskName(string sid)
    {
        return "Finput-" + sid;
    }

    internal static string BuildLogonTaskXml(string sid, string enginePath)
    {
        var escapedSid = SecurityElement.Escape(sid);
        var escapedEngine = SecurityElement.Escape(enginePath);
        var escapedDir = SecurityElement.Escape(Path.GetDirectoryName(enginePath));
        return "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n" +
            "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n" +
            "  <RegistrationInfo>\r\n" +
            "    <Description>Start Finput input engine at user logon</Description>\r\n" +
            "  </RegistrationInfo>\r\n" +
            "  <Triggers>\r\n" +
            "    <LogonTrigger>\r\n" +
            "      <Enabled>true</Enabled>\r\n" +
            "      <UserId>" + escapedSid + "</UserId>\r\n" +
            "    </LogonTrigger>\r\n" +
            "  </Triggers>\r\n" +
            "  <Principals>\r\n" +
            "    <Principal id=\"Author\">\r\n" +
            "      <UserId>" + escapedSid + "</UserId>\r\n" +
            "      <LogonType>InteractiveToken</LogonType>\r\n" +
            "      <RunLevel>LeastPrivilege</RunLevel>\r\n" +
            "    </Principal>\r\n" +
            "  </Principals>\r\n" +
            "  <Settings>\r\n" +
            "    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n" +
            "    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n" +
            "    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n" +
            "    <AllowHardTerminate>false</AllowHardTerminate>\r\n" +
            "    <StartWhenAvailable>false</StartWhenAvailable>\r\n" +
            "    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n" +
            "    <IdleSettings>\r\n" +
            "      <StopOnIdleEnd>false</StopOnIdleEnd>\r\n" +
            "      <RestartOnIdle>false</RestartOnIdle>\r\n" +
            "    </IdleSettings>\r\n" +
            "    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n" +
            "    <Enabled>true</Enabled>\r\n" +
            "    <Hidden>false</Hidden>\r\n" +
            "    <RunOnlyIfIdle>false</RunOnlyIfIdle>\r\n" +
            "    <WakeToRun>false</WakeToRun>\r\n" +
            "    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n" +
            "    <Priority>5</Priority>\r\n" +
            "  </Settings>\r\n" +
            "  <Actions Context=\"Author\">\r\n" +
            "    <Exec>\r\n" +
            "      <Command>" + escapedEngine + "</Command>\r\n" +
            "      <WorkingDirectory>" + escapedDir + "</WorkingDirectory>\r\n" +
            "    </Exec>\r\n" +
            "  </Actions>\r\n" +
            "</Task>\r\n";
    }

    internal static bool RegisterLogonTask(string enginePath, string taskName = null, string userSid = null)
    {
        object service = null, folder = null, task = null;
        try {
            var sid = userSid;
            if (string.IsNullOrEmpty(sid)) {
                using (var identity = WindowsIdentity.GetCurrent())
                    sid = identity.User.Value;
            }
            var name = string.IsNullOrEmpty(taskName) ? LogonTaskName(sid) : taskName;
            var type = Type.GetTypeFromProgID("Schedule.Service");
            if (type == null) return false;
            service = Activator.CreateInstance(type);
            type.InvokeMember("Connect", BindingFlags.InvokeMethod, null, service,
                new object[] { null, null, null, null });
            folder = service.GetType().InvokeMember("GetFolder", BindingFlags.InvokeMethod, null, service,
                new object[] { @"\" });
            var xml = BuildLogonTaskXml(sid, enginePath);
            // TASK_CREATE_OR_UPDATE (6), TASK_LOGON_INTERACTIVE_TOKEN (3).
            task = folder.GetType().InvokeMember("RegisterTask", BindingFlags.InvokeMethod, null, folder,
                new object[] { name, xml, 6, null, null, 3, null });
            return task != null;
        } catch {
            return false;
        } finally {
            if (task != null) Marshal.FinalReleaseComObject(task);
            if (folder != null) Marshal.FinalReleaseComObject(folder);
            if (service != null) Marshal.FinalReleaseComObject(service);
        }
    }

    internal static void RemoveLogonTask(string taskName = null)
    {
        object service = null, folder = null;
        try {
            var name = taskName;
            if (string.IsNullOrEmpty(name)) {
                using (var identity = WindowsIdentity.GetCurrent())
                    name = LogonTaskName(identity.User.Value);
            }
            var type = Type.GetTypeFromProgID("Schedule.Service");
            if (type == null) return;
            service = Activator.CreateInstance(type);
            type.InvokeMember("Connect", BindingFlags.InvokeMethod, null, service,
                new object[] { null, null, null, null });
            folder = service.GetType().InvokeMember("GetFolder", BindingFlags.InvokeMethod, null, service,
                new object[] { @"\" });
            folder.GetType().InvokeMember("DeleteTask", BindingFlags.InvokeMethod, null, folder,
                new object[] { name, 0 });
        } catch {
        } finally {
            if (folder != null) Marshal.FinalReleaseComObject(folder);
            if (service != null) Marshal.FinalReleaseComObject(service);
        }
    }

    internal static void CleanupStaleTip32(string destination, string currentTip32, string tempDirectory = null)
    {
        if (Directory.Exists(destination) && (File.GetAttributes(destination) & FileAttributes.ReparsePoint) == 0) {
            foreach (var dll in Directory.GetFiles(destination, "*.dll").Where(p =>
                (currentTip32 == null || !String.Equals(p, currentTip32, StringComparison.OrdinalIgnoreCase)) &&
                Regex.IsMatch(Path.GetFileName(p), @"^(FinputTip32|tip32(-[0-9a-f]{12})?)\.dll$", RegexOptions.IgnoreCase))) {
                if ((File.GetAttributes(dll) & FileAttributes.ReparsePoint) != 0) continue;
                try { File.Delete(dll); } catch (IOException) { } catch (UnauthorizedAccessException) { }
            }
        }
        string tempRoot = String.IsNullOrEmpty(tempDirectory) ? Path.GetTempPath() : tempDirectory;
        if (Directory.Exists(tempRoot) && (File.GetAttributes(tempRoot) & FileAttributes.ReparsePoint) == 0) {
            foreach (var retired in Directory.GetFiles(tempRoot, "finput-retired-*.dll")) {
                if ((File.GetAttributes(retired) & FileAttributes.ReparsePoint) != 0) continue;
                try { File.Delete(retired); } catch (IOException) { } catch (UnauthorizedAccessException) { }
            }
        }
    }

    static string Tip32Path(string stage, string destination, UpdateJournal journal = null)
    {
        var matches = Directory.GetFiles(stage, "tip32-*.dll").Where(p =>
            Regex.IsMatch(Path.GetFileName(p), @"^tip32-[0-9a-f]{12}\.dll$", RegexOptions.IgnoreCase)).ToArray();
        if (matches.Length == 0) return null;
        if (matches.Length != 1) throw new IOException("Multiple 32-bit input components");
        var target = Path.Combine(destination, Path.GetFileName(matches[0]));
        if (journal != null) journal.Remember(target);
        Copy(matches[0], target);
        return target;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string cls, string title);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeoutW(IntPtr window, uint msg, UIntPtr w, IntPtr l,
        uint flags, uint timeout, out UIntPtr result);

    delegate bool EnumWindowsProc(IntPtr hwnd, IntPtr lParam);

    [DllImport("user32.dll")]
    static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);

    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);

    [DllImport("user32.dll")]
    static extern bool IsWindowVisible(IntPtr hwnd);

    internal static bool HasVisibleWindow(int pid)
    {
        if (pid <= 0) return false;
        bool visible = false;
        uint target = (uint)pid;
        EnumWindowsProc callback = (hwnd, lParam) => {
            uint ownerPid;
            GetWindowThreadProcessId(hwnd, out ownerPid);
            if (ownerPid == target && IsWindowVisible(hwnd)) {
                visible = true;
                return false;
            }
            return true;
        };
        bool enumerated = EnumWindows(callback, IntPtr.Zero);
        GC.KeepAlive(callback);
        // Stopping early returns false from EnumWindows while `visible` is true.
        // If EnumWindows failed without finding a window, stay conservative.
        return visible || !enumerated;
    }

    static bool IsSettingsProcess(Process process, string directory)
    {
        if (process == null || String.IsNullOrWhiteSpace(directory)) return false;
        if (process.SessionId != Process.GetCurrentProcess().SessionId) return false;
        string module = process.MainModule.FileName;
        foreach (var candidate in new[] {
            Path.Combine(directory, "Finput.Settings.exe"),
            Path.Combine(directory, @"qt-ui\finput-settings.exe")
        }) {
            if (File.Exists(candidate) && InstallLocation.SamePath(module, candidate))
                return true;
        }
        return false;
    }

    // Only ask for a busy bit. Older TIPs ignore the message. Bound both
    // individual calls and the total wait, including unresponsive hosts.
    static void WaitForInput(Action<int,string> report, SetupText text)
    {
        var clock = Stopwatch.StartNew();
        bool announced = false;
        while (clock.ElapsedMilliseconds < 15000) {
            IntPtr window = IntPtr.Zero;
            bool busy = false;
            while (clock.ElapsedMilliseconds < 15000 &&
                   (window = FindWindowExW(new IntPtr(-3), window, "Finput.ProfileSwitch", null)) != IntPtr.Zero) {
                UIntPtr result;
                if (SendMessageTimeoutW(window, 0x8008, UIntPtr.Zero, IntPtr.Zero, 3, 80, out result)
                        != IntPtr.Zero && result == new UIntPtr(1)) {
                    busy = true;
                    break;
                }
            }
            if (!busy) return;
            if (!announced) report(10, text.Pick("正在等待当前输入结束…", "入力の完了を待っています…"));
            announced = true;
            System.Threading.Thread.Sleep(250);
        }
    }

    static void StopOldEngine(string path, SetupText text)
    {
        foreach (var p in Process.GetProcessesByName(Path.GetFileNameWithoutExtension(path))) {
            using (p) {
                try {
                    if (p.SessionId != Process.GetCurrentProcess().SessionId ||
                        !InstallLocation.SamePath(p.MainModule.FileName, path)) continue;
                    var main = p.Threads.Cast<ProcessThread>().OrderBy(t => t.StartTime).First();
                    bool posted = PostThreadMessageW((uint)main.Id, 0x12, UIntPtr.Zero, IntPtr.Zero);
                    // An engine woken just before its executable was parked may
                    // not have created its message queue yet.
                    for (int wait = 0; !posted && wait < 40 && !p.HasExited; wait++) {
                        System.Threading.Thread.Sleep(50);
                        posted = PostThreadMessageW((uint)main.Id, 0x12, UIntPtr.Zero, IntPtr.Zero);
                    }
                    if (!p.WaitForExit(10000)) throw new IOException(text.Pick("请关闭使用 Finput 的应用后重试。", "Finput を使用しているアプリを閉じてから、もう一度お試しください。"));
                } catch (InvalidOperationException) { if (!p.HasExited) throw; }
                  catch (Win32Exception) { }
            }
        }
    }

    static void EnsureSettingsClosed(string directory, SetupText text)
    {
        foreach (var processName in new[] { "Finput.Settings", "finput-settings" }) {
            foreach (var process in Process.GetProcessesByName(processName))
                using (process) {
                    try {
                        if (IsSettingsProcess(process, directory))
                            throw new IOException(text.Pick("请先关闭 Finput 设置窗口，再重试安装或更新。", "Finput の設定画面を閉じてから、もう一度お試しください。"));
                    } catch (InvalidOperationException) { if (!process.HasExited) throw; }
                      catch (Win32Exception) { }
                }
        }
    }

    internal sealed class ParkedEngineFile
    {
        internal readonly string Path;
        internal readonly string BackupPath;

        internal ParkedEngineFile(string path, string backupPath)
        {
            Path = path;
            BackupPath = backupPath;
        }
    }

    static bool IsEngineExecutable(string path)
    {
        return Regex.IsMatch(Path.GetFileName(path),
            @"^(FinputEngine|broker(-[0-9a-f]{12})?)\.exe$", RegexOptions.IgnoreCase);
    }

    static string[] FindEngineExecutables(string directory)
    {
        if (!Directory.Exists(directory)) return new string[0];
        return Directory.GetFiles(directory, "*.exe").Where(IsEngineExecutable).ToArray();
    }

    static void StopEnginesIn(string directory, SetupText text)
    {
        foreach (var path in FindEngineExecutables(directory))
            StopOldEngine(path, text);
    }

    // Text-service DLLs in already running applications still use their
    // installed COM registration to wake the engine. That route ignores the
    // setup mutex. Move the executables out of their launch paths while files
    // are being replaced, so an old TIP cannot start the engine again.
    internal static List<ParkedEngineFile> ParkEngineExecutables(string directory)
    {
        var parked = new List<ParkedEngineFile>();
        try {
            foreach (var path in FindEngineExecutables(directory)) {
                var backup = path + ".finput-update-" + Guid.NewGuid().ToString("N") + ".old";
                File.Move(path, backup);
                parked.Add(new ParkedEngineFile(path, backup));
            }
        } catch {
            FinishParkedEngineFiles(parked, true);
            throw;
        }
        return parked;
    }

    // Put the old executables back only where no new one was written. A
    // completed replacement makes the parked copy obsolete.
    internal static void FinishParkedEngineFiles(List<ParkedEngineFile> parked, bool restoreMissing)
    {
        foreach (var file in parked) {
            if (!File.Exists(file.BackupPath)) continue;
            if (restoreMissing && !File.Exists(file.Path)) File.Move(file.BackupPath, file.Path);
            else File.Delete(file.BackupPath);
        }
        parked.Clear();
    }

    static void StopEnginesForUpdate(string directory, SetupText text, List<ParkedEngineFile> parked)
    {
        StopEnginesIn(directory, text);
        var moved = ParkEngineExecutables(directory);
        parked.AddRange(moved);
        // The engine may have been woken once more between the first stop and
        // the rename. Its image name and module path still identify it.
        foreach (var file in moved) StopOldEngine(file.Path, text);
    }

    internal static void Install(Action<int,string> report, SetupText text)
    {
        Install(InstallLocation.InitialDestination, report, text);
    }

    internal static void Install(string destination, Action<int,string> report, SetupText text)
    {
        Install(destination, report, text, () => {
            using (var zip = Payload())
            using (var root = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
            {
                var bundle = new TextServiceBundle(zip, NativeArm64);
                var dir = Path.Combine(SharedTip, bundle.Version);
                if (NeedsRegistration(root, Path.Combine(dir, "finput.ico"), bundle.PathFor(dir, bundle.Main)) ||
                    NeedsHotTargets(root, dir, bundle) ||
                    bundle.Files.Any(file => !File.Exists(bundle.PathFor(dir, file))))
                    Run(text, Assembly.GetExecutingAssembly().Location, "--register-components", true);
            }
        });
    }

    internal static void Install(Action<int,string> report, SetupText text, Action ensureRegistration)
    {
        Install(InstallLocation.InitialDestination, report, text, ensureRegistration);
    }

    internal static void Install(string destination, Action<int,string> report, SetupText text, Action ensureRegistration)
    {
        string existing = InstallLocation.FindExisting();
        destination = InstallLocation.ValidateDestination(
            String.IsNullOrWhiteSpace(destination) ? InstallLocation.InitialDestination : destination,
            text, existing);
        // A declined UAC prompt must leave the existing installation untouched
        // and must not create a fresh installation without an uninstall entry.
        report(2, text.Pick("正在检查 Windows 输入法注册…", "Windows の入力機能の登録を確認しています…"));
        ensureRegistration();
        var stage = Path.Combine(Path.GetTempPath(), "Finput-" + Guid.NewGuid());
        Directory.CreateDirectory(stage);
        var sourceParked = new List<ParkedEngineFile>();
        var destinationParked = new List<ParkedEngineFile>();
        try {
            report(5, text.Pick("正在解包输入引擎和词库…", "入力エンジンと辞書を展開しています…"));
            string readyVersion;
            using (var zip = Payload()) {
                readyVersion = new TextServiceBundle(zip, NativeArm64).Version;
                zip.ExtractToDirectory(stage);
            }
            if (!String.IsNullOrEmpty(existing)) WaitForInput(report, text);

            bool legacyDefaultMigration = InstallLocation.SameNormalizedPath(destination, InstallLocation.DefaultDestination);
            bool relocating = !String.IsNullOrEmpty(existing) && !InstallLocation.SamePathOrNormalized(existing, destination);
            if (legacyDefaultMigration &&
                (String.IsNullOrEmpty(existing) ||
                 InstallLocation.SamePathOrNormalized(existing, destination) ||
                 InstallLocation.SamePathOrNormalized(existing, InstallLocation.Legacy))) {
                if (InstallLocation.NeedsMigration) {
                    report(15, text.Pick("正在迁移已有设置、词库和学习记录…", "既存の設定・辞書・学習履歴を移行しています…"));
                    EnsureSettingsClosed(InstallLocation.Legacy, text);
                    StopEnginesIn(InstallLocation.Legacy, text);
                }
                InstallLocation.Migrate(InstallLocation.Legacy, destination, text);
                relocating = false;
            } else if (relocating) {
                report(15, text.Pick("正在迁移已有设置、词库和学习记录…", "既存の設定・辞書・学習履歴を移行しています…"));
                EnsureSettingsClosed(existing, text);
                StopEnginesForUpdate(existing, text, sourceParked);
                EnsureSettingsClosed(destination, text);
                StopEnginesIn(destination, text);
                InstallLocation.CopyUserDataForRelocation(existing, destination, text);
            }
            // Always close settings and flush/stop any running engine before
            // replacing runtime libraries, Lua scripts or dictionary data so
            // updates take effect even when the engine itself is unchanged.
            EnsureSettingsClosed(destination, text);
            StopEnginesForUpdate(destination, text, destinationParked);
            Directory.CreateDirectory(destination);
            report(25, text.Pick("正在准备程序文件…", "プログラムファイルを準備しています…"));
            InstallPayload(destination, stage, null, null);
            CleanupLegacyBuiltins(destination, Path.Combine(stage, "data"));
            var tip32 = Tip32Path(stage, destination);
            var engineSource = Path.Combine(stage, EngineFile);
            var engine = Path.Combine(destination, EngineFile);
            var registrar = Binary(stage, destination, "register.exe");
            report(45, text.Pick("正在配置中文和日文输入方案…", "中国語と日本語の入力設定を構成しています…"));
            Run(text, Path.Combine(destination, "Finput.Settings.exe"), "--prepare-profile");

            // Snapshot per-user activation entries so a failed relocation does
            // not leave LocalServer32 or startup entries pointing at the incomplete
            // destination while the previous installation is still in place.
            string prevBroker64 = null, prevBroker32 = null, prevTip32 = null, prevRun = null;
            using (var root64 = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64)) {
                using (var k = root64.OpenSubKey(Classes + Broker + @"\LocalServer32"))
                    prevBroker64 = k == null ? null : k.GetValue("") as string;
                using (var k = root64.OpenSubKey(RunKey))
                    prevRun = k == null ? null : k.GetValue("Finput") as string;
            }
            using (var root32 = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32)) {
                using (var k = root32.OpenSubKey(Classes + Broker + @"\LocalServer32"))
                    prevBroker32 = k == null ? null : k.GetValue("") as string;
                using (var k = root32.OpenSubKey(Classes + Tip + @"\InprocServer32"))
                    prevTip32 = k == null ? null : k.GetValue("") as string;
            }
            bool registrySwitched = false;
            try {
                using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64)) {
                    bool upgrading = prevBroker64 != null;
                    // Windows can cache LocalServer32 after its registry value changes.
                    // Refresh the old broker.exe aliases that an existing installation
                    // left behind, then register the product-named engine.
                    var legacyEngines = destinationParked.Select(file => file.Path).Where(p =>
                        Regex.IsMatch(Path.GetFileName(p), @"^broker(-[0-9a-f]{12})?\.exe$", RegexOptions.IgnoreCase)).ToArray();
                    foreach (var path in legacyEngines.Concat(new[] { engine })) {
                        Copy(engineSource, path);
                    }
                    var settingsExe = Path.Combine(destination, "Finput.Settings.exe");
                    if (!upgrading) Run(text, settingsExe, "--initialize-index \"" + engine + "\"");
                    using (var key = root.CreateSubKey(Classes + Broker + @"\LocalServer32")) key.SetValue("", "\"" + engine + "\"");
                    registrySwitched = true;
                    // Older installations shadow the machine TIP with a per-user class.
                    root.DeleteSubKeyTree(Classes + Tip, false);
                    if (upgrading) {
                        report(55, text.Pick("正在校验已有词库索引，必要时重新部署…", "既存の辞書インデックスを確認し、必要に応じて再構築しています…"));
                        Run(text, settingsExe, "--update-index \"" + engine + "\"");
                    }
                }
                using (var root32 = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32)) {
                    if (tip32 != null) {
                        using (var key = root32.CreateSubKey(Classes + Broker + @"\LocalServer32")) key.SetValue("", "\"" + engine + "\"");
                        using (var key = root32.CreateSubKey(Classes + Tip + @"\InprocServer32")) {
                            key.SetValue("", tip32);
                            key.SetValue("ThreadingModel", "Apartment");
                        }
                    } else {
                        // An x64-only package must not leave a registration that
                        // points at a removed 32-bit component.
                        root32.DeleteSubKeyTree(Classes + Tip, false);
                        root32.DeleteSubKeyTree(Classes + Broker, false);
                    }
                }

                report(85, text.Pick("正在为当前账户启用输入法…", "現在のアカウントで入力機能を有効にしています…"));
                Run(text, registrar, "--enable");
                // Search and packaged apps cannot COM-start the desktop engine, and
                // Explorer delays HKCU\Run entries by minutes behind heavy startup
                // apps. Register an immediate per-user logon task (also used to wake
                // the engine on demand from packaged/elevated apps) while keeping
                // HKCU\Run\Finput as a fallback so StartupApproved state survives.
                using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64))
                using (var key = root.CreateSubKey(RunKey))
                    key.SetValue("Finput", "\"" + engine + "\"");
                RegisterLogonTask(engine);
                using (Process.Start(new ProcessStartInfo(engine) {
                    WorkingDirectory = destination, UseShellExecute = false, CreateNoWindow = true
                })) { }
                // Taskbar search stays resident in the background with the old TIP
                // DLL mapped; let Windows respawn it on demand with the new build.
                int session = Process.GetCurrentProcess().SessionId;
                foreach (var search in Process.GetProcessesByName("SearchHost"))
                    using (search) {
                        try { if (search.SessionId == session) search.Kill(); }
                        catch (Win32Exception) { } catch (InvalidOperationException) { }
                    }
                var settings = Path.Combine(destination, "settings");
                if (Directory.Exists(settings)) {
                    foreach (var file in new[] { "Settings.ps1", "Settings.xaml", "Profile.ps1" }) File.Delete(Path.Combine(settings, file));
                    if (!Directory.EnumerateFileSystemEntries(settings).Any()) Directory.Delete(settings);
                }
                // Remove un-hashed names from earlier releases and stale hashed
                // tip32 builds no longer referenced by the 32-bit COM view.
                // DLLs still mapped in running 32-bit apps are skipped safely.
                CleanupStaleTip32(destination, tip32);

                Copy(registrar, Path.Combine(destination, "Finput.Unregister.exe"));
                foreach (var oldRegistrar in Directory.GetFiles(destination, "register-*.exe").Where(p =>
                    !String.Equals(p, registrar, StringComparison.OrdinalIgnoreCase) &&
                    Regex.IsMatch(Path.GetFileName(p), @"^register-[0-9a-f]{12}\.exe$", RegexOptions.IgnoreCase))) {
                    try { File.Delete(oldRegistrar); } catch (IOException) { } catch (UnauthorizedAccessException) { }
                }
                using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64)) {
                    var infoVersion = Assembly.GetExecutingAssembly().GetCustomAttribute<AssemblyInformationalVersionAttribute>();
                    using (var entry = root.CreateSubKey(InstallLocation.UninstallKey)) {
                        entry.SetValue("DisplayName", "Finput");
                        if (infoVersion != null && !String.IsNullOrWhiteSpace(infoVersion.InformationalVersion))
                            entry.SetValue("DisplayVersion", infoVersion.InformationalVersion);
                        entry.SetValue("DisplayIcon", Path.Combine(destination, "finput.ico"));
                        entry.SetValue("InstallLocation", destination);
                        entry.SetValue("UninstallString", "\"" + Path.Combine(destination, "Finput.Uninstall.exe") + "\"");
                        entry.SetValue("NoModify", 1);
                        entry.SetValue("NoRepair", 1);
                        entry.SetValue("HotVersion", readyVersion);
                        entry.SetValue("Hot32", tip32 ?? "");
                    }
                    // Register per-user .finput-theme file association for double-click theme installation.
                    using (var ext = root.CreateSubKey(@"Software\Classes\.finput-theme"))
                        ext.SetValue("", "Finput.ThemePackage");
                    using (var progId = root.CreateSubKey(@"Software\Classes\Finput.ThemePackage")) {
                        progId.SetValue("", "Finput Theme Package");
                        using (var icon = progId.CreateSubKey("DefaultIcon"))
                            icon.SetValue("", "\"" + Path.Combine(destination, "finput.ico") + "\",0");
                        using (var cmd = progId.CreateSubKey(@"shell\open\command"))
                            cmd.SetValue("", "\"" + Path.Combine(destination, "Finput.Settings.exe") + "\" --install-theme \"%1\"");
                    }
                }
                registrySwitched = false;
            } catch {
                if (relocating && registrySwitched) {
                    try { StopEnginesIn(destination, text); } catch { }
                    try {
                        using (var root64 = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64)) {
                            if (prevBroker64 != null) {
                                using (var key = root64.CreateSubKey(Classes + Broker + @"\LocalServer32"))
                                    key.SetValue("", prevBroker64);
                            } else {
                                root64.DeleteSubKeyTree(Classes + Broker, false);
                            }
                            if (prevRun != null) {
                                using (var key = root64.CreateSubKey(RunKey))
                                    key.SetValue("Finput", prevRun);
                            }
                        }
                        using (var root32 = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32)) {
                            if (prevBroker32 != null) {
                                using (var key = root32.CreateSubKey(Classes + Broker + @"\LocalServer32"))
                                    key.SetValue("", prevBroker32);
                            } else {
                                root32.DeleteSubKeyTree(Classes + Broker, false);
                            }
                            if (prevTip32 != null) {
                                using (var key = root32.CreateSubKey(Classes + Tip + @"\InprocServer32")) {
                                    key.SetValue("", prevTip32);
                                    key.SetValue("ThreadingModel", "Apartment");
                                }
                            } else {
                                root32.DeleteSubKeyTree(Classes + Tip, false);
                            }
                        }
                    } catch { }
                }
                throw;
            }
            if (relocating) {
                // The old directory is about to become a compatibility link.
                // Discard its parked executables instead of restoring them.
                FinishParkedEngineFiles(sourceParked, false);
                InstallLocation.ClearRelocationRecord(destination);
                InstallLocation.CleanupRelocatedSource(existing, destination);
            }
            FinishParkedEngineFiles(destinationParked, true);
        } catch {
            try { FinishParkedEngineFiles(destinationParked, true); } catch { }
            try { FinishParkedEngineFiles(sourceParked, true); } catch { }
            throw;
        } finally {
            try { Directory.Delete(stage, true); } catch (IOException) { } catch (UnauthorizedAccessException) { }
        }
    }

    internal static void WaitForParentSettingsExit(int pid, string destination, int timeoutMs = 10000, int windowlessGraceMs = 2500)
    {
        if (pid <= 0 || pid == Process.GetCurrentProcess().Id) return;
        try {
            using (var proc = Process.GetProcessById(pid)) {
                if (proc.HasExited || !IsSettingsProcess(proc, destination)) return;
                var total = Stopwatch.StartNew();
                var windowless = new Stopwatch();
                int maxWaitMs = timeoutMs + Math.Max(0, windowlessGraceMs) + 500;
                while (!proc.HasExited && total.ElapsedMilliseconds < maxWaitMs) {
                    if (HasVisibleWindow(pid)) {
                        windowless.Reset();
                        if (total.ElapsedMilliseconds >= timeoutMs) return;
                    } else {
                        if (!windowless.IsRunning) windowless.Start();
                        if (windowless.ElapsedMilliseconds >= windowlessGraceMs) {
                            // Earlier builds closed the owner Settings window inside a nested
                            // UpdateDialog.ShowDialog(), leaving a windowless zombie process.
                            // Re-verify identity and window state before terminating it.
                            if (!proc.HasExited && IsSettingsProcess(proc, destination) && !HasVisibleWindow(pid)) {
                                try { proc.Kill(); } catch (InvalidOperationException) { } catch (Win32Exception) { }
                                proc.WaitForExit(5000);
                            }
                            return;
                        }
                    }
                    long remaining = windowless.IsRunning
                        ? windowlessGraceMs - windowless.ElapsedMilliseconds
                        : timeoutMs - total.ElapsedMilliseconds;
                    if (proc.WaitForExit((int)Math.Max(1, Math.Min(200, remaining)))) return;
                }
            }
        } catch (ArgumentException) {
        } catch (InvalidOperationException) {
        } catch (Win32Exception) { }
    }

    static bool IsSafeRelativePath(string relative)
    {
        if (String.IsNullOrWhiteSpace(relative) || Path.IsPathRooted(relative)) return false;
        string normalized = relative.Replace('/', '\\');
        if (normalized.StartsWith("\\", StringComparison.Ordinal) || normalized.Contains(":")) return false;
        foreach (string part in normalized.Split('\\')) {
            if (part == "..") return false;
        }
        return true;
    }

    // Only the installer can establish ownership. A retirement request alone
    // is never evidence that a file belongs to a shipped payload.
    const string Inventory = "finput-installed-data.sha256";
    static void InstallPayload(string destination, string stage, string[] retired, UpdateJournal journal)
    {
        var record = Path.Combine(destination, Inventory);
        var files = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (File.Exists(record))
            foreach (var line in File.ReadLines(record))
                if (line.Length > 65 && line[64] == '\t')
                    files[line.Substring(65)] = line.Substring(0, 64);
        // Both install paths must make the same ownership decision. Do not
        // adopt an existing user override merely because its contents match.
        foreach (var source in Directory.GetFiles(stage, "*", SearchOption.AllDirectories)) {
            var rel = source.Substring(stage.Length + 1);
            if (rel.StartsWith(@"profile\", StringComparison.OrdinalIgnoreCase) ||
                rel.Equals(Inventory, StringComparison.OrdinalIgnoreCase))
                throw new IOException("Reserved update path: " + rel);
            if (IsTextService(rel) || rel == EngineFile || rel == "register.exe" ||
                rel == StockDictionaryRecord ||
                Regex.IsMatch(rel, @"^tip32-[0-9a-f]{12}\.dll$", RegexOptions.IgnoreCase)) continue;
            var target = Path.Combine(destination, rel);
            if (File.Exists(target) && (rel.EndsWith(".custom.yaml", StringComparison.OrdinalIgnoreCase) ||
                (rel.EndsWith(".dict.yaml", StringComparison.OrdinalIgnoreCase) &&
                 rel != @"data\finput_japanese.dict.yaml" && rel != @"data\finput_zh.dict.yaml" &&
                 rel != @"data\finput_zh_zi.dict.yaml" && rel != @"data\finput_zh_wanxiang.dict.yaml" &&
                 rel != @"data\finput_zh_it.dict.yaml"))) continue;
            if (journal == null) Copy(source, target);
            else journal.Replace(source, target);
            if (rel.StartsWith(@"data\", StringComparison.OrdinalIgnoreCase)) files[rel] = Hash(source);
        }
        var installedQt = Path.Combine(destination, "qt-ui");
        var stagedQt = Path.Combine(stage, "qt-ui");
        bool hasInstalledQt = Directory.Exists(installedQt) &&
            (File.GetAttributes(installedQt) & FileAttributes.ReparsePoint) == 0 &&
            File.Exists(Path.Combine(installedQt, "finput-settings.exe"));
        bool hasStagedQt = Directory.Exists(stagedQt) &&
            (File.GetAttributes(stagedQt) & FileAttributes.ReparsePoint) == 0;
        if (hasInstalledQt && (hasStagedQt || journal == null)) {
            if (!hasStagedQt) {
                Directory.Delete(installedQt, true);
            } else {
                foreach (var existingFile in Directory.GetFiles(installedQt, "*", SearchOption.AllDirectories)) {
                    if ((File.GetAttributes(existingFile) & FileAttributes.ReparsePoint) != 0) continue;
                    var relQt = existingFile.Substring(installedQt.Length + 1);
                    if (File.Exists(Path.Combine(stagedQt, relQt))) continue;
                    if (journal != null) journal.Remember(existingFile);
                    File.Delete(existingFile);
                }
                if (journal == null) {
                    foreach (var dir in Directory.GetDirectories(installedQt, "*", SearchOption.AllDirectories)
                        .OrderByDescending(p => p.Length)) {
                        if ((File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0) continue;
                        if (!Directory.EnumerateFileSystemEntries(dir).Any())
                            Directory.Delete(dir, false);
                    }
                }
            }
        }
        foreach (var item in retired ?? new string[0]) {
            if (!IsSafeRelativePath(item)) continue;
            var rel = item.Replace('/', '\\');
            string expected;
            if (!rel.StartsWith(@"data\", StringComparison.OrdinalIgnoreCase) ||
                !files.TryGetValue(rel, out expected) || File.Exists(Path.Combine(stage, rel))) continue;
            var target = destination;
            bool safe = true;
            foreach (var part in rel.Split('\\')) {
                target = Path.Combine(target, part);
                if (part.Length == 0 || part.TrimEnd(' ', '.') != part ||
                    (!File.Exists(target) && !Directory.Exists(target)) ||
                    (File.GetAttributes(target) & FileAttributes.ReparsePoint) != 0) {
                    safe = false;
                    break;
                }
            }
            if (safe && File.Exists(target) && Hash(target) == expected) {
                if (journal != null) journal.Remember(target);
                File.Delete(target);
                files.Remove(rel);
            }
        }
        if (journal != null) journal.Remember(record);
        var temp = record + "." + Guid.NewGuid().ToString("N");
        try {
            File.WriteAllLines(temp, files.Select(p => p.Value + "\t" + p.Key));
            Copy(temp, record);
        } finally { File.Delete(temp); }
    }

    // Keep rollback data next to each target (including newly created paths).
    // Failed restores leave their backups intact for manual recovery.
    sealed class UpdateJournal
    {
        readonly Dictionary<string, string> originals = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        readonly Stack<Action> undo = new Stack<Action>();

        internal void Remember(string path)
        {
            if (originals.ContainsKey(path)) return;
            string backup = null;
            if (File.Exists(path)) {
                backup = path + ".finput-update-" + Guid.NewGuid().ToString("N") + ".old";
                File.Copy(path, backup);
            }
            originals.Add(path, backup);
            undo.Push(() => {
                if (backup == null) {
                    if (File.Exists(path)) File.Delete(path);
                } else { Copy(backup, path); File.Delete(backup); }
            });
        }

        internal void Replace(string source, string target)
        {
            if (File.Exists(target) && Hash(source) == Hash(target)) return;
            Remember(target);
            Copy(source, target);
        }

        internal void SaveValues(RegistryView view, string path, params string[] names)
        {
            using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, view))
            using (var key = root.OpenSubKey(path)) {
                var values = names.Select(name => key == null ? null : key.GetValue(name)).ToArray();
                undo.Push(() => {
                    using (var hive = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, view))
                    using (var restore = hive.CreateSubKey(path))
                        for (int i = 0; i < names.Length; i++)
                            if (values[i] == null) restore.DeleteValue(names[i], false);
                            else restore.SetValue(names[i], values[i]);
                });
            }
        }

        internal void Rollback(List<ParkedEngineFile> parked)
        {
            var failures = new List<Exception>();
            while (undo.Count != 0)
                try { undo.Pop()(); } catch (Exception ex) { failures.Add(ex); }
            foreach (var file in parked)
                try {
                    if (!File.Exists(file.BackupPath)) continue;
                    Copy(file.BackupPath, file.Path);
                    File.Delete(file.BackupPath);
                } catch (Exception ex) { failures.Add(ex); }
            if (failures.Count != 0) throw new AggregateException("Incomplete update rollback", failures);
        }

        internal void Commit()
        {
            foreach (var backup in originals.Values)
                if (backup != null) try { File.Delete(backup); } catch (IOException) { } catch (UnauthorizedAccessException) { }
        }
    }

    static string FindExistingRegistrar(string destination)
    {
        if (!Directory.Exists(destination)) return null;
        var hashed = Directory.GetFiles(destination, "register-*.exe")
            .Where(p => Regex.IsMatch(Path.GetFileName(p), @"^register-[0-9a-f]{12}\.exe$", RegexOptions.IgnoreCase))
            .OrderByDescending(File.GetLastWriteTimeUtc)
            .FirstOrDefault();
        if (hashed != null) return hashed;
        string fallback = Path.Combine(destination, "Finput.Unregister.exe");
        return File.Exists(fallback) ? fallback : null;
    }

    internal static void ApplyStagedUpdate(StagedUpdatePlan plan, Action<int,string> report,
        SetupText text, Action ensureTipRegistration = null, bool skipSystemHooks = false)
    {
        if (plan == null) throw new ArgumentNullException("plan");
        if (String.IsNullOrWhiteSpace(plan.StageDir) || !Directory.Exists(plan.StageDir))
            throw new IOException(text.Pick("更新暂存目录不存在。", "更新用の一時フォルダーが見つかりません。"));
        string destination = InstallLocation.ValidateDestination(
            String.IsNullOrWhiteSpace(plan.InstallDir) ? InstallLocation.InitialDestination : plan.InstallDir,
            text, plan.InstallDir);
        // FileShare.Read pins verified sources against replacement until all copies finish.
        var sources = new List<FileStream>();
        try {
            bool hasTipUpdate = !String.IsNullOrWhiteSpace(plan.TipArchivePath);
            if (hasTipUpdate || !String.IsNullOrWhiteSpace(plan.TipArchiveSha256)) {
                if (!hasTipUpdate || !File.Exists(plan.TipArchivePath))
                    throw new InvalidDataException("TIP update archive not found.");
                var archive = File.OpenRead(plan.TipArchivePath);
                sources.Add(archive);
                if (!String.Equals(Hash(archive), plan.TipArchiveSha256, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("TIP update archive hash mismatch.");
            }

            var remaining = new HashSet<string>(Directory.GetFiles(plan.StageDir, "*", SearchOption.AllDirectories),
                StringComparer.OrdinalIgnoreCase);
            foreach (var spec in plan.StagedFiles) {
                if (spec == null || !IsSafeRelativePath(spec.Path))
                    throw new InvalidDataException("Invalid staged path.");
                string path = Path.Combine(plan.StageDir, spec.Path.Replace('/', '\\'));
                if (!remaining.Remove(path))
                    throw new InvalidDataException("Missing or duplicate staged file: " + spec.Path);
                var input = File.OpenRead(path);
                sources.Add(input);
                if (input.Length != spec.Size || !String.Equals(Hash(input), spec.Sha256, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("Staged file mismatch: " + spec.Path);
            }
            if (remaining.Count != 0) throw new InvalidDataException("Unexpected staged file: " + remaining.First());
            ApplyVerifiedUpdate(plan, destination, report, text, ensureTipRegistration, skipSystemHooks, hasTipUpdate);
        } finally {
            foreach (var source in sources) source.Dispose();
        }
    }

    static void ApplyVerifiedUpdate(StagedUpdatePlan plan, string destination, Action<int,string> report,
        SetupText text, Action ensureTipRegistration, bool skipSystemHooks, bool hasTipUpdate)
    {

        // Register machine-level TIP first when changed so a cancelled UAC prompt
        // leaves the existing user installation completely untouched.
        if (ensureTipRegistration != null) {
            report(5, text.Pick("正在更新 Windows 输入法组件…", "Windows の入力コンポーネントを更新しています…"));
            ensureTipRegistration();
        } else if (hasTipUpdate && !skipSystemHooks) {
            report(5, text.Pick("正在检查 Windows 输入法注册…", "Windows の入力機能の登録を確認しています…"));
            string bundleVersion;
            if (NeedsTipRegistration(plan.TipArchivePath, out bundleVersion)) {
                string args = "--register-tip-archive \"" + plan.TipArchivePath + "\" " + plan.TipArchiveSha256;
                Run(text, Assembly.GetExecutingAssembly().Location, args, true);
            }
            if (!String.IsNullOrEmpty(bundleVersion)) plan.TipVersion = bundleVersion;
        }

        if (plan.ParentPid > 0) {
            report(10, text.Pick("正在等待设置窗口关闭…", "設定画面が閉じるのを待っています…"));
            WaitForParentSettingsExit(plan.ParentPid, destination, 10000);
        }
        if (!skipSystemHooks) WaitForInput(report, text);

        var journal = new UpdateJournal();
        var parked = new List<ParkedEngineFile>();
        string engine = Path.Combine(destination, EngineFile);
        string newTip32 = null, registrar = null;
        string settingsExe = Path.Combine(destination, "Finput.Settings.exe");
        bool stageHasEngine = false, stageHasRegistrar = false, indexStarted = false;
        try {
            EnsureSettingsClosed(destination, text);
            StopEnginesForUpdate(destination, text, parked);
            Directory.CreateDirectory(destination);

            report(25, text.Pick("正在更新程序和词库文件…", "プログラムと辞書ファイルを更新しています…"));
            string stage = plan.StageDir;
            InstallPayload(destination, stage, plan.RetiredFiles, journal);
            newTip32 = Tip32Path(stage, destination, journal);
            string engineSource = Path.Combine(stage, EngineFile);
            stageHasEngine = File.Exists(engineSource);
            if (stageHasEngine) {
                var legacyEngines = parked.Select(file => file.Path).Where(p =>
                    Regex.IsMatch(Path.GetFileName(p), @"^broker(-[0-9a-f]{12})?\.exe$", RegexOptions.IgnoreCase)).ToArray();
                foreach (var path in legacyEngines.Concat(new[] { engine }))
                    journal.Replace(engineSource, path);
            }

            stageHasRegistrar = File.Exists(Path.Combine(stage, "register.exe"));
            if (stageHasRegistrar) {
                registrar = Binary(stage, destination, "register.exe", journal);
                journal.Replace(registrar, Path.Combine(destination, "Finput.Unregister.exe"));
            } else {
                registrar = FindExistingRegistrar(destination);
            }

            if (File.Exists(settingsExe)) {
                report(50, text.Pick("正在刷新输入法配置…", "入力設定を更新しています…"));
                foreach (var name in new[] { "finput_settings.json", "finput_options.yaml", "appearance.ini", "active_theme.fpack", "deployment.pending" })
                    journal.Remember(Path.Combine(destination, "profile", name));
                Run(text, settingsExe, "--prepare-profile");
            }

            // Restore unchanged parked engine executables only after profile preparation
            // succeeds, right before index validation or isolated completion.
            if (!stageHasEngine)
                FinishParkedEngineFiles(parked, true);

            if (!skipSystemHooks) {
                journal.SaveValues(RegistryView.Registry64, Classes + Broker + @"\LocalServer32", "");
                journal.SaveValues(RegistryView.Registry64, RunKey, "Finput");
                journal.SaveValues(RegistryView.Registry64, InstallLocation.UninstallKey, "DisplayName", "DisplayVersion",
                    "DisplayIcon", "InstallLocation", "UninstallString", "NoModify", "NoRepair", "HotVersion", "Hot32");
                if (newTip32 != null) {
                    journal.SaveValues(RegistryView.Registry32, Classes + Broker + @"\LocalServer32", "");
                    journal.SaveValues(RegistryView.Registry32, TipServerKey, "", "ThreadingModel");
                }
                using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64)) {
                    using (var key = root.CreateSubKey(Classes + Broker + @"\LocalServer32"))
                        key.SetValue("", "\"" + engine + "\"");
                }
                if (File.Exists(settingsExe) && File.Exists(engine)) {
                    report(65, text.Pick("正在校验词库索引…", "辞書インデックスを確認しています…"));
                    indexStarted = true;
                    Run(text, settingsExe, "--update-index \"" + engine + "\"");
                }
                if (newTip32 != null) {
                    using (var root32 = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32)) {
                        using (var key = root32.CreateSubKey(Classes + Broker + @"\LocalServer32"))
                            key.SetValue("", "\"" + engine + "\"");
                        using (var key = root32.CreateSubKey(Classes + Tip + @"\InprocServer32")) {
                            key.SetValue("", newTip32);
                            key.SetValue("ThreadingModel", "Apartment");
                        }
                    }
                }

                if (stageHasRegistrar && registrar != null) {
                    report(82, text.Pick("正在确认输入法启用状态…", "入力機能の有効状態を確認しています…"));
                    Run(text, registrar, "--enable");
                }

                report(90, text.Pick("正在重启输入引擎…", "入力エンジンを再起動しています…"));
                using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64))
                using (var key = root.CreateSubKey(RunKey))
                    key.SetValue("Finput", "\"" + engine + "\"");
                RegisterLogonTask(engine);
                if (hasTipUpdate) {
                    int session = Process.GetCurrentProcess().SessionId;
                    foreach (var search in Process.GetProcessesByName("SearchHost"))
                        using (search) {
                            try { if (search.SessionId == session) search.Kill(); }
                            catch (Win32Exception) { } catch (InvalidOperationException) { }
                        }
                }

                using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64))
                using (var entry = root.CreateSubKey(InstallLocation.UninstallKey)) {
                    entry.SetValue("DisplayName", "Finput");
                    if (!String.IsNullOrWhiteSpace(plan.TargetVersion))
                        entry.SetValue("DisplayVersion", plan.TargetVersion);
                    entry.SetValue("DisplayIcon", Path.Combine(destination, "finput.ico"));
                    entry.SetValue("InstallLocation", destination);
                    entry.SetValue("UninstallString", "\"" + Path.Combine(destination, "Finput.Uninstall.exe") + "\"");
                    entry.SetValue("NoModify", 1);
                    entry.SetValue("NoRepair", 1);
                    if (!String.IsNullOrWhiteSpace(plan.TipVersion))
                        entry.SetValue("HotVersion", plan.TipVersion);
                    if (newTip32 != null)
                        entry.SetValue("Hot32", newTip32);
                }
                if (File.Exists(engine)) {
                    using (Process.Start(new ProcessStartInfo(engine) {
                        WorkingDirectory = destination, UseShellExecute = false, CreateNoWindow = true
                    })) { }
                }

            }
        } catch (Exception failure) {
            // An application or index deployment may have woken the COM server.
            // Release mapped files before rollback. Revalidate derived indexes
            // with the restored binaries rather than copying a live learning DB.
            var errors = new List<Exception> { failure };
            if (!skipSystemHooks)
                try { StopEnginesIn(destination, text); } catch (Exception stop) { errors.Add(stop); }
            try {
                journal.Rollback(parked);
                if (indexStarted && File.Exists(settingsExe) && File.Exists(engine))
                    Run(text, settingsExe, "--update-index \"" + engine + "\"");
            } catch (Exception rollback) { errors.Add(rollback); }
            if (errors.Count > 1) throw new AggregateException("Update recovery failed", errors);
            if (!skipSystemHooks && File.Exists(engine)) {
                try {
                    using (Process.Start(new ProcessStartInfo(engine) {
                        WorkingDirectory = destination, UseShellExecute = false, CreateNoWindow = true
                    })) { }
                } catch { }
            }
            throw;
        }
        journal.Commit();
        try {
            FinishParkedEngineFiles(parked, false);
            if (!skipSystemHooks) {
                if (newTip32 != null) CleanupStaleTip32(destination, newTip32);
                if (stageHasRegistrar)
                    foreach (var path in Directory.GetFiles(destination, "register-*.exe"))
                        if (!String.Equals(path, registrar, StringComparison.OrdinalIgnoreCase) &&
                            Regex.IsMatch(Path.GetFileName(path), @"^register-[0-9a-f]{12}\.exe$", RegexOptions.IgnoreCase))
                            File.Delete(path);
                using (var root = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry64))
                    root.DeleteSubKeyTree(Classes + Tip, false);
            }
        } catch (IOException) { } catch (UnauthorizedAccessException) { }
        report(100, text.Pick("更新完成。", "更新が完了しました。"));
    }
}
