using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using System.Xml;
using Microsoft.Win32;

namespace Finput
{
    public sealed class UpdateFileEntry
    {
        public string Path { get; set; }
        public string Sha256 { get; set; }
        public long Size { get; set; }
    }

    public sealed class UpdateModuleInfo
    {
        public string Id { get; set; }
        public string ArchiveName { get; set; }
        public string Sha256 { get; set; }
        public long Size { get; set; }
        public string Url { get; set; }
        public bool RequiresTipRegistration { get; set; }
        public UpdateFileEntry[] Files { get; set; }
    }

    public sealed class UpdateManifest
    {
        public int SchemaVersion { get; set; }
        public string Version { get; set; }
        public string Arch { get; set; }
        public string MinUpdaterVersion { get; set; }
        public string ReleasedAt { get; set; }
        public string ReleaseNotes { get; set; }
        public string TipVersion { get; set; }
        public string FullInstallerUrl { get; set; }
        public UpdateModuleInfo[] Modules { get; set; }
        public string[] RetiredFiles { get; set; }
    }

    public sealed class UpdateCheckResult
    {
        public bool HasUpdate { get; set; }
        public string CurrentVersion { get; set; }
        public string LatestVersion { get; set; }
        public string ReleaseName { get; set; }
        public string ReleaseNotes { get; set; }
        public string ReleasePageUrl { get; set; }
        public string FullInstallerUrl { get; set; }
        public UpdateManifest Manifest { get; set; }
        public bool RequiresFullInstaller { get; set; }
        public UpdateModuleInfo[] ModulesToDownload { get; set; }
        public long TotalDownloadBytes { get; set; }
        public bool RequiresElevation { get; set; }
    }

    public sealed class UpdateProgress
    {
        public string Phase { get; set; }
        public string CurrentModuleId { get; set; }
        public long CompletedBytes { get; set; }
        public long TotalBytes { get; set; }
        public int Percentage { get; set; }
    }

    public sealed class PreparedUpdate
    {
        public string PlanDir { get; set; }
        public string UpdaterExePath { get; set; }
        public string TargetVersion { get; set; }
        public bool RequiresElevation { get; set; }
    }

    public static class UpdateService
    {
        public const string DefaultBaseUrl = "";
        public const string DefaultProjectPath = "panjie/finput-universal";
        public const string TempPrefix = "FinputUpdate-";
#if FINPUT_ARM64
        public const string CurrentArch = "arm64";
#else
        public const string CurrentArch = "x64";
#endif
        const string TipGuid = "{792CD9C4-3DBD-4764-A872-9FA47A638A1C}";
        const string TipServerKey = @"Software\Classes\CLSID\" + TipGuid + @"\InprocServer32";
        const string TipKey = @"SOFTWARE\Microsoft\CTF\TIP\" + TipGuid;
        static readonly string[] TipCategoryKeys = new[] {
            "{34745C63-B2F0-4784-8B67-5E12C8701A31}",
            "{046B8C80-1647-40F7-9B21-B93B81AABC1B}",
            "{25504FB4-7BAB-4BC1-9C69-CF81890F0EF5}",
            "{13A016DF-560B-46CD-947A-4C3AF1E0E35D}",
            "{49D2F9CE-1F5E-11D7-A6D3-00065B84435C}",
            "{49D2F9CF-1F5E-11D7-A6D3-00065B84435C}",
            "{364215D9-75BC-11D7-A6EF-00065B84435C}"
        }.SelectMany(cat => new[] {
            TipKey + @"\Category\Category\" + cat + "\\" + TipGuid,
            TipKey + @"\Category\Item\" + TipGuid + "\\" + cat
        }).ToArray();
        static readonly string[] TipProfileKeys = {
            TipKey + @"\LanguageProfile\0x00000804\{BF67812A-0D45-456A-A2ED-582A68A381BB}",
            TipKey + @"\LanguageProfile\0x00000411\{FED60347-4472-43D5-A832-3E35F483FB42}"
        };

        static readonly Regex HexSha256 = new Regex("^[0-9a-fA-F]{64}$", RegexOptions.Compiled);
        static readonly Regex SafeArchiveName = new Regex(@"^[A-Za-z0-9][A-Za-z0-9._-]{0,127}\.zip$", RegexOptions.Compiled);

        public static string CurrentVersion
        {
            get
            {
                var attr = typeof(UpdateService).Assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>();
                return attr != null && !String.IsNullOrWhiteSpace(attr.InformationalVersion)
                    ? attr.InformationalVersion.Trim()
                    : "0.0.0";
            }
        }

        public static string EffectiveBaseUrl(string overrideUrl = null)
        {
            string url = !String.IsNullOrWhiteSpace(overrideUrl)
                ? overrideUrl
                : Environment.GetEnvironmentVariable("FINPUT_UPDATE_BASE_URL");
            if (String.IsNullOrWhiteSpace(url)) url = DefaultBaseUrl;
            return url.Trim().TrimEnd('/');
        }

        public static bool IsAutoCheckDisabled()
        {
            string val = Environment.GetEnvironmentVariable("FINPUT_DISABLE_UPDATE_CHECK");
            return val == "1" || String.Equals(val, "true", StringComparison.OrdinalIgnoreCase);
        }

        public static string NormalizeVersion(string raw)
        {
            if (String.IsNullOrWhiteSpace(raw)) return "";
            string s = raw.Trim();
            if ((s.StartsWith("v", StringComparison.OrdinalIgnoreCase)) && s.Length > 1 && Char.IsDigit(s[1]))
                s = s.Substring(1);
            return s;
        }

        public static int CompareVersions(string left, string right)
        {
            string a = NormalizeVersion(left);
            string b = NormalizeVersion(right);
            int[] numsA; string preA;
            int[] numsB; string preB;
            bool okA = TryParseVersion(a, out numsA, out preA);
            bool okB = TryParseVersion(b, out numsB, out preB);
            if (!okA && !okB) return String.Compare(a, b, StringComparison.OrdinalIgnoreCase);
            if (!okA) return -1;
            if (!okB) return 1;
            int len = Math.Max(numsA.Length, numsB.Length);
            for (int i = 0; i < len; ++i)
            {
                int va = i < numsA.Length ? numsA[i] : 0;
                int vb = i < numsB.Length ? numsB[i] : 0;
                if (va != vb) return va < vb ? -1 : 1;
            }
            bool hasPreA = !String.IsNullOrEmpty(preA);
            bool hasPreB = !String.IsNullOrEmpty(preB);
            if (!hasPreA && !hasPreB) return 0;
            if (!hasPreA) return 1;
            if (!hasPreB) return -1;
            return String.Compare(preA, preB, StringComparison.OrdinalIgnoreCase);
        }

        static bool TryParseVersion(string version, out int[] parts, out string prerelease)
        {
            parts = null;
            prerelease = "";
            if (String.IsNullOrWhiteSpace(version)) return false;
            int plus = version.IndexOf('+');
            if (plus >= 0) version = version.Substring(0, plus);
            int dash = version.IndexOf('-');
            if (dash >= 0)
            {
                prerelease = version.Substring(dash + 1);
                version = version.Substring(0, dash);
            }
            string[] tokens = version.Split('.');
            if (tokens.Length == 0 || tokens.Length > 4) return false;
            var result = new int[tokens.Length];
            for (int i = 0; i < tokens.Length; ++i)
            {
                int v;
                if (!Int32.TryParse(tokens[i], out v) || v < 0) return false;
                result[i] = v;
            }
            parts = result;
            return true;
        }

        public static bool IsAllowedUrl(string url, string allowedBaseUrl)
        {
            Uri target, baseUri;
            if (String.IsNullOrWhiteSpace(url) || String.IsNullOrWhiteSpace(allowedBaseUrl)) return false;
            if (!Uri.TryCreate(url, UriKind.Absolute, out target)) return false;
            if (!Uri.TryCreate(allowedBaseUrl, UriKind.Absolute, out baseUri)) return false;
            if (!String.Equals(target.Scheme, "http", StringComparison.OrdinalIgnoreCase) &&
                !String.Equals(target.Scheme, "https", StringComparison.OrdinalIgnoreCase))
                return false;
            return String.Equals(target.Scheme, baseUri.Scheme, StringComparison.OrdinalIgnoreCase) &&
                String.Equals(target.Host, baseUri.Host, StringComparison.OrdinalIgnoreCase) &&
                target.Port == baseUri.Port;
        }

        public static bool IsSafeRelativePath(string relative)
        {
            if (String.IsNullOrWhiteSpace(relative) || Path.IsPathRooted(relative)) return false;
            string normalized = relative.Replace('/', '\\');
            if (normalized.StartsWith("\\", StringComparison.Ordinal) || normalized.Contains(":")) return false;
            foreach (string part in normalized.Split('\\'))
            {
                if (part.Length == 0 || part == "." || part == "..") return false;
            }
            return true;
        }

        public static string HashFile(string path)
        {
            using (var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-", "");
        }

        static string GetString(Dictionary<string, object> dict, string key)
        {
            object value;
            return dict != null && dict.TryGetValue(key, out value) && value != null ? Convert.ToString(value) : null;
        }

        static long GetLong(Dictionary<string, object> dict, string key)
        {
            object value;
            if (dict == null || !dict.TryGetValue(key, out value) || value == null) return 0;
            long parsed;
            return Int64.TryParse(Convert.ToString(value), out parsed) ? parsed : 0;
        }

        static int GetInt(Dictionary<string, object> dict, string key)
        {
            object value;
            if (dict == null || !dict.TryGetValue(key, out value) || value == null) return 0;
            int parsed;
            return Int32.TryParse(Convert.ToString(value), out parsed) ? parsed : 0;
        }

        static bool GetBool(Dictionary<string, object> dict, string key)
        {
            object value;
            if (dict == null || !dict.TryGetValue(key, out value) || value == null) return false;
            bool parsed;
            return Boolean.TryParse(Convert.ToString(value), out parsed) && parsed;
        }

        static HttpWebRequest CreateRequest(string url, int timeoutMs)
        {
            var request = (HttpWebRequest)WebRequest.Create(url);
            request.Method = "GET";
            request.Timeout = timeoutMs;
            request.ReadWriteTimeout = timeoutMs;
            request.AllowAutoRedirect = true;
            request.MaximumAutomaticRedirections = 5;
            request.UserAgent = "Finput/" + CurrentVersion;
            return request;
        }

        static string FetchString(string url, string allowedBaseUrl, int timeoutMs, CancellationToken ct,
            out HttpStatusCode statusCode, bool allowHtml = false)
        {
            statusCode = HttpStatusCode.OK;
            if (!IsAllowedUrl(url, allowedBaseUrl))
                throw new InvalidOperationException("Disallowed update URL: " + url);
            var request = CreateRequest(url, timeoutMs);
            using (ct.Register(() => { try { request.Abort(); } catch { } }))
            {
                try
                {
                    using (var response = (HttpWebResponse)request.GetResponse())
                    {
                        statusCode = response.StatusCode;
                        if (response.ResponseUri != null && !IsAllowedUrl(response.ResponseUri.AbsoluteUri, allowedBaseUrl))
                            throw new InvalidOperationException("Update request redirected outside allowed host.");
                        string contentType = response.ContentType ?? "";
                        using (var stream = response.GetResponseStream())
                        using (var reader = new StreamReader(stream, Encoding.UTF8))
                        {
                            string body = reader.ReadToEnd();
                            string trimmed = body.TrimStart();
                            if (!allowHtml && (contentType.IndexOf("text/html", StringComparison.OrdinalIgnoreCase) >= 0 ||
                                trimmed.StartsWith("<!DOCTYPE", StringComparison.OrdinalIgnoreCase) ||
                                trimmed.StartsWith("<html", StringComparison.OrdinalIgnoreCase)))
                                throw new InvalidOperationException("The update source returned an HTML page instead of release data.");
                            return body;
                        }
                    }
                }
                catch (WebException ex)
                {
                    ct.ThrowIfCancellationRequested();
                    var http = ex.Response as HttpWebResponse;
                    if (http != null)
                    {
                        statusCode = http.StatusCode;
                        http.Dispose();
                        if (statusCode == HttpStatusCode.NotFound) return null;
                    }
                    throw;
                }
            }
        }

        static void DownloadFile(string url, string allowedBaseUrl, string targetPath, long expectedSize,
            Action<long> onDeltaBytes, CancellationToken ct)
        {
            if (!IsAllowedUrl(url, allowedBaseUrl))
                throw new InvalidOperationException("Disallowed module URL: " + url);
            var request = CreateRequest(url, 30000);
            using (ct.Register(() => { try { request.Abort(); } catch { } }))
            using (var response = (HttpWebResponse)request.GetResponse())
            {
                if (response.ResponseUri != null && !IsAllowedUrl(response.ResponseUri.AbsoluteUri, allowedBaseUrl))
                    throw new InvalidOperationException("Module download redirected outside allowed host.");
                using (var input = response.GetResponseStream())
                using (var output = new FileStream(targetPath, FileMode.Create, FileAccess.Write, FileShare.None))
                {
                    var buffer = new byte[65536];
                    long totalRead = 0;
                    int read;
                    while ((read = input.Read(buffer, 0, buffer.Length)) > 0)
                    {
                        ct.ThrowIfCancellationRequested();
                        totalRead += read;
                        if (expectedSize > 0 && totalRead > expectedSize)
                            throw new InvalidDataException("Downloaded module exceeded declared size.");
                        output.Write(buffer, 0, read);
                        if (onDeltaBytes != null) onDeltaBytes(read);
                    }
                }
            }
        }

        public static UpdateManifest ParseManifest(string json, string allowedBaseUrl)
        {
            var serializer = new JavaScriptSerializer { MaxJsonLength = 8 * 1024 * 1024 };
            var root = serializer.Deserialize<Dictionary<string, object>>(json);
            if (root == null) throw new InvalidDataException("Empty update manifest.");
            int schemaVersion = GetInt(root, "schemaVersion");
            if (schemaVersion != 1)
                throw new InvalidDataException("Unsupported update manifest schema version: " + schemaVersion);
            string version = NormalizeVersion(GetString(root, "version"));
            if (String.IsNullOrWhiteSpace(version))
                throw new InvalidDataException("Update manifest is missing version.");
            string arch = GetString(root, "arch");
            if (!String.Equals(arch, CurrentArch, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Update manifest architecture mismatch: " + arch);

            string fullInstallerUrl = GetString(root, "fullInstallerUrl");
            if (!String.IsNullOrEmpty(fullInstallerUrl) && !IsAllowedUrl(fullInstallerUrl, allowedBaseUrl))
                fullInstallerUrl = null;

            object rawModules;
            if (!root.TryGetValue("modules", out rawModules) || !(rawModules is IEnumerable) || rawModules is string)
                throw new InvalidDataException("Update manifest is missing modules list.");
            var modules = new List<UpdateModuleInfo>();
            var seenIds = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var item in (IEnumerable)rawModules)
            {
                var m = item as Dictionary<string, object>;
                if (m == null) throw new InvalidDataException("Invalid module entry in update manifest.");
                string id = GetString(m, "id");
                string archiveName = GetString(m, "archiveName");
                string sha256 = GetString(m, "sha256");
                long size = GetLong(m, "size");
                string url = GetString(m, "url");
                bool requiresTip = GetBool(m, "requiresTipRegistration");
                if (String.IsNullOrWhiteSpace(id) || !seenIds.Add(id))
                    throw new InvalidDataException("Invalid or duplicate module id: " + id);
                if (String.IsNullOrWhiteSpace(archiveName) || !SafeArchiveName.IsMatch(archiveName))
                    throw new InvalidDataException("Invalid module archive name: " + archiveName);
                if (String.IsNullOrWhiteSpace(sha256) || !HexSha256.IsMatch(sha256))
                    throw new InvalidDataException("Invalid SHA-256 for module: " + id);
                if (size <= 0)
                    throw new InvalidDataException("Invalid size for module: " + id);
                if (!IsAllowedUrl(url, allowedBaseUrl))
                    throw new InvalidDataException("Module URL outside allowed host: " + id);

                object rawFiles;
                if (!m.TryGetValue("files", out rawFiles) || !(rawFiles is IEnumerable) || rawFiles is string)
                    throw new InvalidDataException("Module missing files list: " + id);
                var files = new List<UpdateFileEntry>();
                foreach (var fItem in (IEnumerable)rawFiles)
                {
                    var f = fItem as Dictionary<string, object>;
                    if (f == null) throw new InvalidDataException("Invalid file entry in module: " + id);
                    string fPath = GetString(f, "path");
                    string fSha = GetString(f, "sha256");
                    long fSize = GetLong(f, "size");
                    if (!IsSafeRelativePath(fPath))
                        throw new InvalidDataException("Unsafe file path in manifest: " + fPath);
                    if (String.IsNullOrWhiteSpace(fSha) || !HexSha256.IsMatch(fSha))
                        throw new InvalidDataException("Invalid file SHA-256 in manifest: " + fPath);
                    if (fSize < 0)
                        throw new InvalidDataException("Invalid file size in manifest: " + fPath);
                    files.Add(new UpdateFileEntry {
                        Path = fPath.Replace('/', '\\'),
                        Sha256 = fSha.ToUpperInvariant(),
                        Size = fSize
                    });
                }
                if (files.Count == 0)
                    throw new InvalidDataException("Module has no files: " + id);

                modules.Add(new UpdateModuleInfo {
                    Id = id,
                    ArchiveName = archiveName,
                    Sha256 = sha256.ToUpperInvariant(),
                    Size = size,
                    Url = url,
                    RequiresTipRegistration = requiresTip,
                    Files = files.ToArray()
                });
            }
            if (modules.Count == 0)
                throw new InvalidDataException("Update manifest contains no modules.");

            var retired = new List<string>();
            object rawRetired;
            if (root.TryGetValue("retiredFiles", out rawRetired) && rawRetired is IEnumerable && !(rawRetired is string))
            {
                foreach (var r in (IEnumerable)rawRetired)
                {
                    string rp = r == null ? null : Convert.ToString(r);
                    if (IsSafeRelativePath(rp)) retired.Add(rp.Replace('/', '\\'));
                }
            }

            return new UpdateManifest {
                SchemaVersion = schemaVersion,
                Version = version,
                Arch = arch.ToLowerInvariant(),
                MinUpdaterVersion = NormalizeVersion(GetString(root, "minUpdaterVersion")),
                ReleasedAt = GetString(root, "releasedAt") ?? "",
                ReleaseNotes = GetString(root, "releaseNotes") ?? "",
                TipVersion = (GetString(root, "tipVersion") ?? "").Trim().ToUpperInvariant(),
                FullInstallerUrl = fullInstallerUrl,
                Modules = modules.ToArray(),
                RetiredFiles = retired.ToArray()
            };
        }

        static bool FileMatches(string path, long expectedSize, string expectedSha256)
        {
            try
            {
                if (!File.Exists(path)) return false;
                if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0) return false;
                var info = new FileInfo(path);
                if (info.Length != expectedSize) return false;
                return String.Equals(HashFile(path), expectedSha256, StringComparison.OrdinalIgnoreCase);
            }
            catch (IOException) { return false; }
            catch (UnauthorizedAccessException) { return false; }
        }

        static bool IsMachineTipCurrent(UpdateManifest manifest, UpdateModuleInfo tipModule)
        {
            if (String.IsNullOrWhiteSpace(manifest.TipVersion)) return false;
            string sharedRoot = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Finput Text Service");
            string dir = Path.Combine(sharedRoot, manifest.TipVersion);
            if (!Directory.Exists(dir)) return false;

            string mainDll = null;
            string hotX64 = null;
            string hotArm64 = null;
            foreach (var file in tipModule.Files)
            {
                string fileName = Path.GetFileName(file.Path);
                string expectedName = fileName;
                if (String.Equals(fileName, "tip64.dll", StringComparison.OrdinalIgnoreCase))
                {
                    expectedName = "tip64-" + file.Sha256.Substring(0, 12).ToLowerInvariant() + ".dll";
                    mainDll = Path.Combine(dir, expectedName);
                }
                else if (Regex.IsMatch(fileName, @"^tip64-x64-[0-9a-f]{12}\.dll$", RegexOptions.IgnoreCase))
                {
                    hotX64 = Path.Combine(dir, fileName);
                    if (mainDll == null) mainDll = hotX64;
                }
                else if (Regex.IsMatch(fileName, @"^tip64-arm64-[0-9a-f]{12}\.dll$", RegexOptions.IgnoreCase))
                {
                    hotArm64 = Path.Combine(dir, fileName);
                }
                if (!FileMatches(Path.Combine(dir, expectedName), file.Size, file.Sha256))
                    return false;
            }
            if (mainDll == null) return false;
            string iconPath = Path.Combine(dir, "finput.ico");
            try
            {
                using (var root = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
                {
                    using (var key = root.OpenSubKey(TipServerKey))
                    {
                        if (key == null || !Equals(key.GetValue("ThreadingModel"), "Apartment") ||
                            !String.Equals(key.GetValue("") as string, mainDll, StringComparison.OrdinalIgnoreCase))
                            return false;
                        if (hotX64 != null &&
                            !String.Equals(key.GetValue("HotX64") as string, hotX64, StringComparison.OrdinalIgnoreCase))
                            return false;
                        if (hotArm64 != null &&
                            !String.Equals(key.GetValue("HotArm64") as string, hotArm64, StringComparison.OrdinalIgnoreCase))
                            return false;
                    }
                    foreach (string catPath in TipCategoryKeys)
                    {
                        using (var key = root.OpenSubKey(catPath))
                            if (key == null) return false;
                    }
                    foreach (string profPath in TipProfileKeys)
                    {
                        using (var key = root.OpenSubKey(profPath))
                        {
                            if (key == null || !Equals(key.GetValue("Description"), "Finput") ||
                                !String.Equals(key.GetValue("IconFile") as string, iconPath, StringComparison.OrdinalIgnoreCase))
                                return false;
                        }
                    }
                }
                return true;
            }
            catch (UnauthorizedAccessException) { return false; }
            catch (IOException) { return false; }
        }

        static bool IsTip32Current(string installDir, UpdateModuleInfo tip32Module, bool skipRegistryCheck)
        {
            foreach (var file in tip32Module.Files)
            {
                string target = Path.Combine(installDir, file.Path);
                if (!FileMatches(target, file.Size, file.Sha256)) return false;
                if (!skipRegistryCheck)
                {
                    try
                    {
                        using (var root32 = RegistryKey.OpenBaseKey(RegistryHive.CurrentUser, RegistryView.Registry32))
                        using (var key = root32.OpenSubKey(TipServerKey))
                        {
                            if (key == null || !String.Equals(key.GetValue("") as string, target, StringComparison.OrdinalIgnoreCase))
                                return false;
                        }
                    }
                    catch { return false; }
                }
            }
            return true;
        }

        static bool IsRegularModuleCurrent(string installDir, UpdateModuleInfo module)
        {
            foreach (var file in module.Files)
            {
                if (String.Equals(file.Path, "register.exe", StringComparison.OrdinalIgnoreCase))
                {
                    string hashedName = "register-" + file.Sha256.Substring(0, 12).ToUpperInvariant() + ".exe";
                    if (!FileMatches(Path.Combine(installDir, hashedName), file.Size, file.Sha256) ||
                        !FileMatches(Path.Combine(installDir, "Finput.Unregister.exe"), file.Size, file.Sha256))
                        return false;
                    continue;
                }
                string target = Path.Combine(installDir, file.Path);
                if (!FileMatches(target, file.Size, file.Sha256))
                    return false;
            }
            return true;
        }

        public static UpdateModuleInfo[] PlanDelta(string installDir, UpdateManifest manifest, bool skipMachineTipCheck = false)
        {
            if (manifest == null || manifest.Modules == null) return new UpdateModuleInfo[0];
            var needed = new List<UpdateModuleInfo>();
            foreach (var module in manifest.Modules)
            {
                bool current;
                if (module.RequiresTipRegistration)
                {
                    current = skipMachineTipCheck ? true : IsMachineTipCurrent(manifest, module);
                }
                else if (String.Equals(module.Id, "tip-x86", StringComparison.OrdinalIgnoreCase))
                {
                    current = IsTip32Current(installDir, module, skipMachineTipCheck);
                }
                else
                {
                    current = IsRegularModuleCurrent(installDir, module);
                }
                if (!current) needed.Add(module);
            }
            return needed.ToArray();
        }

        public static UpdateCheckResult CheckForUpdate(string installDir, string currentVersion,
            CancellationToken ct, string baseUrlOverride = null, bool skipMachineTipCheck = false)
        {
            string baseUrl = EffectiveBaseUrl(baseUrlOverride);
            if (String.IsNullOrEmpty(baseUrl))
                return CheckGitHubRelease(currentVersion, ct);
            string encodedProject = Uri.EscapeDataString(DefaultProjectPath);
            string releasesUrl = baseUrl + "/api/v4/projects/" + encodedProject + "/releases?per_page=10";
            HttpStatusCode status;
            string releasesJson = FetchString(releasesUrl, baseUrl, 10000, ct, out status);
            if (String.IsNullOrWhiteSpace(releasesJson))
            {
                return new UpdateCheckResult {
                    HasUpdate = false,
                    CurrentVersion = NormalizeVersion(currentVersion),
                    ModulesToDownload = new UpdateModuleInfo[0]
                };
            }

            var serializer = new JavaScriptSerializer { MaxJsonLength = 8 * 1024 * 1024 };
            var releases = serializer.Deserialize<List<Dictionary<string, object>>>(releasesJson);
            if (releases == null || releases.Count == 0)
            {
                return new UpdateCheckResult {
                    HasUpdate = false,
                    CurrentVersion = NormalizeVersion(currentVersion),
                    ModulesToDownload = new UpdateModuleInfo[0]
                };
            }

            Dictionary<string, object> bestRelease = null;
            string bestVersion = null;
            foreach (var rel in releases)
            {
                if (rel == null || GetBool(rel, "upcoming_release")) continue;
                string tag = GetString(rel, "tag_name");
                string ver = NormalizeVersion(tag);
                int[] parsedParts; string pre;
                if (!TryParseVersion(ver, out parsedParts, out pre)) continue;
                if (bestVersion == null || CompareVersions(ver, bestVersion) > 0)
                {
                    bestVersion = ver;
                    bestRelease = rel;
                }
            }

            string normalizedCurrent = NormalizeVersion(currentVersion);
            if (bestRelease == null || CompareVersions(bestVersion, normalizedCurrent) <= 0)
            {
                return new UpdateCheckResult {
                    HasUpdate = false,
                    CurrentVersion = normalizedCurrent,
                    LatestVersion = bestVersion ?? normalizedCurrent,
                    ModulesToDownload = new UpdateModuleInfo[0]
                };
            }

            string manifestName = "update-manifest-" + CurrentArch + ".json";
            string manifestUrl = null;
            string fallbackFullUrl = null;
            object assetsObj;
            if (bestRelease.TryGetValue("assets", out assetsObj) && assetsObj is Dictionary<string, object>)
            {
                var assets = (Dictionary<string, object>)assetsObj;
                object linksObj;
                if (assets.TryGetValue("links", out linksObj) && linksObj is IEnumerable && !(linksObj is string))
                {
                    foreach (var lObj in (IEnumerable)linksObj)
                    {
                        var link = lObj as Dictionary<string, object>;
                        if (link == null) continue;
                        string name = GetString(link, "name") ?? "";
                        string linkUrl = GetString(link, "direct_asset_url") ?? GetString(link, "url");
                        if (!IsAllowedUrl(linkUrl, baseUrl)) continue;
                        if (String.Equals(name, manifestName, StringComparison.OrdinalIgnoreCase))
                            manifestUrl = linkUrl;
                        else if (fallbackFullUrl == null &&
                            (name.EndsWith("-" + CurrentArch + ".zip", StringComparison.OrdinalIgnoreCase) ||
                             name.EndsWith("-" + CurrentArch + ".exe", StringComparison.OrdinalIgnoreCase)))
                            fallbackFullUrl = linkUrl;
                    }
                }
            }
            if (manifestUrl == null)
            {
                manifestUrl = baseUrl + "/api/v4/projects/" + encodedProject +
                    "/packages/generic/finput/" + Uri.EscapeDataString(bestVersion) + "/" + manifestName;
            }

            string tagName = GetString(bestRelease, "tag_name") ?? ("v" + bestVersion);
            string releasePageUrl = baseUrl + "/" + DefaultProjectPath + "/-/releases/" + Uri.EscapeDataString(tagName);
            string releaseNotes = GetString(bestRelease, "description") ?? "";
            string releaseName = GetString(bestRelease, "name") ?? ("Finput v" + bestVersion);

            UpdateManifest manifest = null;
            HttpStatusCode manifestStatus;
            string manifestJson = FetchString(manifestUrl, baseUrl, 10000, ct, out manifestStatus);
            if (!String.IsNullOrWhiteSpace(manifestJson) && manifestStatus == HttpStatusCode.OK)
            {
                manifest = ParseManifest(manifestJson, baseUrl);
                if (CompareVersions(manifest.Version, bestVersion) != 0)
                    throw new InvalidDataException("Release and manifest versions differ.");
                if (!String.IsNullOrWhiteSpace(manifest.ReleaseNotes))
                    releaseNotes = manifest.ReleaseNotes;
                if (!String.IsNullOrWhiteSpace(manifest.FullInstallerUrl))
                    fallbackFullUrl = manifest.FullInstallerUrl;
            }

            bool requiresFull = manifest == null ||
                (!String.IsNullOrWhiteSpace(manifest.MinUpdaterVersion) &&
                 CompareVersions(normalizedCurrent, manifest.MinUpdaterVersion) < 0);

            UpdateModuleInfo[] needed = requiresFull
                ? new UpdateModuleInfo[0]
                : PlanDelta(installDir, manifest, skipMachineTipCheck);

            return new UpdateCheckResult {
                HasUpdate = true,
                CurrentVersion = normalizedCurrent,
                LatestVersion = bestVersion,
                ReleaseName = releaseName,
                ReleaseNotes = releaseNotes,
                ReleasePageUrl = releasePageUrl,
                FullInstallerUrl = fallbackFullUrl ?? releasePageUrl,
                Manifest = manifest,
                RequiresFullInstaller = requiresFull,
                ModulesToDownload = needed,
                TotalDownloadBytes = needed.Sum(m => m.Size),
                RequiresElevation = needed.Any(m => m.RequiresTipRegistration)
            };
        }

        static UpdateCheckResult CheckGitHubRelease(string currentVersion, CancellationToken ct)
        {
            return EvaluateGitHubReleases(currentVersion, (url, html) => {
                HttpStatusCode status;
                string body = FetchString(url, "https://github.com", 10000, ct, out status, html);
                if (status != HttpStatusCode.OK || String.IsNullOrWhiteSpace(body))
                    throw new IOException("GitHub Releases returned HTTP " + (int)status + ".");
                return body;
            });
        }

        internal static UpdateCheckResult EvaluateGitHubReleases(string currentVersion, Func<string, bool, string> fetch)
        {
            // Use the public Releases feed. It does not share the anonymous REST API quota.
            const string host = "https://github.com";
            const string path = "/" + DefaultProjectPath + "/releases";
            var feed = new XmlDocument { XmlResolver = null };
            var readerSettings = new XmlReaderSettings {
                DtdProcessing = DtdProcessing.Prohibit,
                XmlResolver = null,
                MaxCharactersInDocument = 8 * 1024 * 1024
            };
            using (var reader = XmlReader.Create(new StringReader(fetch(host + path + ".atom", false)), readerSettings))
                feed.Load(reader);
            var namespaces = new XmlNamespaceManager(feed.NameTable);
            namespaces.AddNamespace("atom", "http://www.w3.org/2005/Atom");
            var identity = feed.SelectSingleNode("/atom:feed/atom:id", namespaces);
            if (identity == null || identity.InnerText != "tag:github.com,2008:" + host + path)
                throw new InvalidDataException("Unexpected GitHub Releases feed.");

            string current = NormalizeVersion(currentVersion);
            var result = new UpdateCheckResult {
                CurrentVersion = current, LatestVersion = current,
                ModulesToDownload = new UpdateModuleInfo[0]
            };
            var candidates = new List<KeyValuePair<string, XmlNode>>();
            foreach (XmlNode entry in feed.SelectNodes("/atom:feed/atom:entry", namespaces)) {
                var link = entry.SelectSingleNode("atom:link[@rel='alternate']/@href", namespaces);
                Uri url;
                if (link == null || !Uri.TryCreate(link.Value, UriKind.Absolute, out url) ||
                    !IsAllowedUrl(url.AbsoluteUri, host) ||
                    !url.AbsolutePath.StartsWith(path + "/tag/", StringComparison.Ordinal)) continue;
                string tag = Uri.UnescapeDataString(url.AbsolutePath.Substring((path + "/tag/").Length));
                if (!Regex.IsMatch(tag, @"\Av?[0-9]+(?:\.[0-9]+){0,3}(?:\+[0-9A-Za-z.-]+)?\z")) continue;
                string version = NormalizeVersion(tag);
                if (CompareVersions(version, current) > 0)
                    candidates.Add(new KeyValuePair<string, XmlNode>(tag, entry));
            }
            candidates.Sort((a, b) => CompareVersions(b.Key, a.Key));
            foreach (var candidate in candidates) {
                string tag = candidate.Key;
                string encodedTag = Uri.EscapeDataString(tag);
                string assets = fetch(host + path + "/expanded_assets/" + encodedTag, true);
                if (!HasWindowsInstaller(assets, path, tag)) continue;
                string page = host + path + "/tag/" + encodedTag;
                // GitHub also lets publishers mark a numeric tag as a pre-release.
                string details = fetch(page, true);
                if (Regex.IsMatch(details, @"<span\b[^>]*\bLabel--warning\b[^>]*>\s*Pre-release\s*</span>",
                    RegexOptions.IgnoreCase | RegexOptions.CultureInvariant)) continue;
                var title = candidate.Value.SelectSingleNode("atom:title", namespaces);
                var notes = candidate.Value.SelectSingleNode("atom:content", namespaces);
                result.HasUpdate = true;
                result.RequiresFullInstaller = true;
                result.LatestVersion = NormalizeVersion(tag);
                result.ReleaseName = title == null ? tag : title.InnerText;
                result.ReleaseNotes = notes == null ? "" : WebUtility.HtmlDecode(
                    Regex.Replace(notes.InnerText, "<[^>]+>", "")).Trim();
                result.ReleasePageUrl = page;
                result.FullInstallerUrl = page;
                break;
            }
            return result;
        }

        static bool HasWindowsInstaller(string html, string releasePath, string tag)
        {
            string prefix = releasePath + "/download/" + tag + "/";
            string sourceZip = "/" + DefaultProjectPath + "/archive/refs/tags/" + tag + ".zip";
            bool recognized = false;
            foreach (Match link in Regex.Matches(html, @"\bhref\s*=\s*[""']([^""']+)[""']", RegexOptions.IgnoreCase)) {
                string url = Uri.UnescapeDataString(WebUtility.HtmlDecode(link.Groups[1].Value));
                if (url == sourceZip) recognized = true;
                if (!url.StartsWith(prefix, StringComparison.Ordinal)) continue;
                recognized = true;
                string name = url.Substring(prefix.Length);
                if (name.IndexOfAny(new[] { '/', '\\', '?', '#' }) >= 0) continue;
                if ((CurrentArch == "x64" && String.Equals(name, "FinputSetup.exe", StringComparison.OrdinalIgnoreCase)) ||
                    (name.IndexOf("windows", StringComparison.OrdinalIgnoreCase) >= 0 &&
                     name.IndexOf(CurrentArch, StringComparison.OrdinalIgnoreCase) >= 0 &&
                     (name.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) ||
                      name.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))))
                    return true;
            }
            if (!recognized) throw new InvalidDataException("GitHub did not return the release asset list.");
            return false;
        }

        static void ExtractVerifiedModule(string archivePath, UpdateModuleInfo module, string stageDir, CancellationToken ct)
        {
            var expectedByPath = new Dictionary<string, UpdateFileEntry>(StringComparer.OrdinalIgnoreCase);
            foreach (var f in module.Files) expectedByPath[f.Path] = f;
            var extracted = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            string fullStage = Path.GetFullPath(stageDir).TrimEnd('\\') + "\\";

            using (var stream = new FileStream(archivePath, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var zip = new ZipArchive(stream, ZipArchiveMode.Read))
            {
                foreach (var entry in zip.Entries)
                {
                    ct.ThrowIfCancellationRequested();
                    if (String.IsNullOrEmpty(entry.Name) && entry.FullName.EndsWith("/", StringComparison.Ordinal))
                        continue;
                    if (!IsSafeRelativePath(entry.FullName))
                        throw new InvalidDataException("Unsafe entry path in module archive: " + entry.FullName);
                    string rel = entry.FullName.Replace('/', '\\');
                    UpdateFileEntry spec;
                    if (!expectedByPath.TryGetValue(rel, out spec))
                        throw new InvalidDataException("Unexpected file in module archive: " + rel);

                    string dest = Path.GetFullPath(Path.Combine(stageDir, rel));
                    if (!dest.StartsWith(fullStage, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Zip-slip detected in module archive: " + rel);

                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    using (var input = entry.Open())
                    using (var output = new FileStream(dest, FileMode.Create, FileAccess.Write, FileShare.None))
                        input.CopyTo(output);

                    var info = new FileInfo(dest);
                    if (info.Length != spec.Size || !String.Equals(HashFile(dest), spec.Sha256, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Extracted file hash mismatch: " + rel);
                    extracted.Add(rel);
                }
            }

            if (extracted.Count != expectedByPath.Count)
                throw new InvalidDataException("Module archive is missing expected files: " + module.Id);
        }

        static void VerifyTipArchiveContents(string archivePath, UpdateModuleInfo tipModule, CancellationToken ct)
        {
            var expectedByPath = new Dictionary<string, UpdateFileEntry>(StringComparer.OrdinalIgnoreCase);
            foreach (var f in tipModule.Files) expectedByPath[f.Path] = f;
            var found = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            using (var stream = new FileStream(archivePath, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var zip = new ZipArchive(stream, ZipArchiveMode.Read))
            {
                foreach (var entry in zip.Entries)
                {
                    ct.ThrowIfCancellationRequested();
                    if (String.IsNullOrEmpty(entry.Name) && entry.FullName.EndsWith("/", StringComparison.Ordinal))
                        continue;
                    if (!IsSafeRelativePath(entry.FullName))
                        throw new InvalidDataException("Unsafe entry path in TIP archive: " + entry.FullName);
                    string rel = entry.FullName.Replace('/', '\\');
                    UpdateFileEntry spec;
                    if (!expectedByPath.TryGetValue(rel, out spec))
                        throw new InvalidDataException("Unexpected file in TIP archive: " + rel);
                    using (var input = entry.Open())
                    using (var sha = SHA256.Create())
                    using (var counter = new MemoryStream())
                    {
                        input.CopyTo(counter);
                        if (counter.Length != spec.Size)
                            throw new InvalidDataException("TIP entry size mismatch: " + rel);
                        string actual = BitConverter.ToString(sha.ComputeHash(counter.ToArray())).Replace("-", "");
                        if (!String.Equals(actual, spec.Sha256, StringComparison.OrdinalIgnoreCase))
                            throw new InvalidDataException("TIP entry hash mismatch: " + rel);
                    }
                    found.Add(rel);
                }
            }

            if (found.Count != expectedByPath.Count)
                throw new InvalidDataException("TIP archive is missing expected files.");
        }

        public static PreparedUpdate DownloadAndStageUpdate(string installDir, UpdateCheckResult check,
            IProgress<UpdateProgress> progress, CancellationToken ct,
            string baseUrlOverride = null, string tempRootOverride = null, int? parentPidOverride = null)
        {
            if (check == null || !check.HasUpdate || check.Manifest == null || check.RequiresFullInstaller)
                throw new InvalidOperationException("Dynamic update manifest is unavailable for this release.");

            ct.ThrowIfCancellationRequested();
            if (CompareVersions(check.Manifest.Version, check.LatestVersion) != 0 ||
                CompareVersions(check.LatestVersion, check.CurrentVersion) <= 0)
                throw new InvalidDataException("Invalid target version.");
            string baseUrl = EffectiveBaseUrl(baseUrlOverride);
            string tempRoot = String.IsNullOrWhiteSpace(tempRootOverride) ? Path.GetTempPath() : tempRootOverride;
            string planDir = Path.Combine(tempRoot, TempPrefix + Guid.NewGuid().ToString("N"));
            string archivesDir = Path.Combine(planDir, "archives");
            string stageDir = Path.Combine(planDir, "stage");
            Directory.CreateDirectory(archivesDir);
            Directory.CreateDirectory(stageDir);

            try
            {
                var modules = check.ModulesToDownload ?? new UpdateModuleInfo[0];
                long totalBytes = Math.Max(1, modules.Sum(m => m.Size));
                long completedBytes = 0;
                string tipArchivePath = null;
                string tipArchiveSha256 = null;

                foreach (var module in modules)
                {
                    ct.ThrowIfCancellationRequested();
                    string archivePath = Path.Combine(archivesDir, module.ArchiveName);
                    long moduleRead = 0;
                    if (progress != null)
                    {
                        progress.Report(new UpdateProgress {
                            Phase = "downloading",
                            CurrentModuleId = module.Id,
                            CompletedBytes = completedBytes,
                            TotalBytes = totalBytes,
                            Percentage = (int)Math.Min(85, completedBytes * 85 / totalBytes)
                        });
                    }
                    DownloadFile(module.Url, baseUrl, archivePath, module.Size, delta => {
                        moduleRead += delta;
                        long soFar = completedBytes + moduleRead;
                        if (progress != null)
                        {
                            progress.Report(new UpdateProgress {
                                Phase = "downloading",
                                CurrentModuleId = module.Id,
                                CompletedBytes = soFar,
                                TotalBytes = totalBytes,
                                Percentage = (int)Math.Min(85, soFar * 85 / totalBytes)
                            });
                        }
                    }, ct);

                    completedBytes += module.Size;
                    if (progress != null)
                    {
                        progress.Report(new UpdateProgress {
                            Phase = "verifying",
                            CurrentModuleId = module.Id,
                            CompletedBytes = completedBytes,
                            TotalBytes = totalBytes,
                            Percentage = (int)Math.Min(90, 85 + (completedBytes * 5 / totalBytes))
                        });
                    }

                    var info = new FileInfo(archivePath);
                    if (info.Length != module.Size || !String.Equals(HashFile(archivePath), module.Sha256, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Downloaded module checksum mismatch: " + module.Id);

                    if (module.RequiresTipRegistration)
                    {
                        VerifyTipArchiveContents(archivePath, module, ct);
                        tipArchivePath = Path.Combine(planDir, "tip.zip");
                        File.Copy(archivePath, tipArchivePath, true);
                        tipArchiveSha256 = module.Sha256;
                    }
                    else
                    {
                        if (progress != null)
                        {
                            progress.Report(new UpdateProgress {
                                Phase = "extracting",
                                CurrentModuleId = module.Id,
                                CompletedBytes = completedBytes,
                                TotalBytes = totalBytes,
                                Percentage = 92
                            });
                        }
                        ExtractVerifiedModule(archivePath, module, stageDir, ct);
                    }
                }

                if (progress != null)
                {
                    progress.Report(new UpdateProgress {
                        Phase = "preparing",
                        CurrentModuleId = "",
                        CompletedBytes = totalBytes,
                        TotalBytes = totalBytes,
                        Percentage = 96
                    });
                }

                ct.ThrowIfCancellationRequested();
                string stagedUpdater = Path.Combine(stageDir, "Finput.Updater.exe");
                string installedUpdater = Path.Combine(installDir, "Finput.Updater.exe");
                string sourceUpdater = File.Exists(installedUpdater) ? installedUpdater : stagedUpdater;
                if (!File.Exists(sourceUpdater))
                    throw new FileNotFoundException("Finput.Updater.exe not found.", sourceUpdater);
                string runnerUpdater = Path.Combine(planDir, "Finput.Updater.exe");
                File.Copy(sourceUpdater, runnerUpdater, true);

                var planPayload = new Dictionary<string, object> {
                    { "installDir", installDir },
                    { "stageDir", stageDir },
                    { "stagedFiles", modules.Where(m => !m.RequiresTipRegistration).SelectMany(m => m.Files).ToArray() },
                    { "targetVersion", check.LatestVersion },
                    { "tipVersion", check.Manifest.TipVersion ?? "" },
                    { "tipArchivePath", tipArchivePath ?? "" },
                    { "tipArchiveSha256", tipArchiveSha256 ?? "" },
                    { "parentPid", parentPidOverride.HasValue ? parentPidOverride.Value : Process.GetCurrentProcess().Id },
                    { "reopenSettings", true },
                    { "retiredFiles", check.Manifest.RetiredFiles ?? new string[0] }
                };
                var serializer = new JavaScriptSerializer();
                File.WriteAllText(Path.Combine(planDir, "plan.json"), serializer.Serialize(planPayload), new UTF8Encoding(false));

                if (progress != null)
                {
                    progress.Report(new UpdateProgress {
                        Phase = "preparing",
                        CurrentModuleId = "",
                        CompletedBytes = totalBytes,
                        TotalBytes = totalBytes,
                        Percentage = 100
                    });
                }

                ct.ThrowIfCancellationRequested();
                return new PreparedUpdate {
                    PlanDir = planDir,
                    UpdaterExePath = runnerUpdater,
                    TargetVersion = check.LatestVersion,
                    RequiresElevation = !String.IsNullOrEmpty(tipArchivePath)
                };
            }
            catch
            {
                TryDeleteDirectory(planDir);
                throw;
            }
        }

        public static void CleanupStaleTempUpdates(string tempRootOverride = null)
        {
            string tempRoot = String.IsNullOrWhiteSpace(tempRootOverride) ? Path.GetTempPath() : tempRootOverride;
            if (!Directory.Exists(tempRoot)) return;
            DateTime cutoff = DateTime.UtcNow.AddMinutes(-2);
            try
            {
                foreach (string dir in Directory.EnumerateDirectories(tempRoot, TempPrefix + "*"))
                {
                    if ((File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0) continue;
                    if (tempRootOverride == null && Directory.GetLastWriteTimeUtc(dir) > cutoff) continue;
                    TryDeleteDirectory(dir);
                }
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        public static string FormatBytes(long bytes)
        {
            if (bytes < 1024) return bytes + " B";
            if (bytes < 1024 * 1024) return (bytes / 1024.0).ToString("0.0") + " KB";
            return (bytes / (1024.0 * 1024.0)).ToString("0.0") + " MB";
        }

        internal static void TryDeleteDirectory(string path)
        {
            try
            {
                if (Directory.Exists(path) && (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0)
                    Directory.Delete(path, true);
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
    }
}
