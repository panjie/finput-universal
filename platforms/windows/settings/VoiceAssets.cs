using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

namespace Finput
{
    public sealed class VoiceModelInfo
    {
        public string Id { get; private set; }
        public string Name { get; private set; }
        public string SpecTag { get; private set; }
        public string TierKey { get; private set; }
        public string LanguagesKey { get; private set; }
        public int DownloadSizeMb { get; private set; }
        public double InstalledSizeMb { get; private set; }

        public VoiceModelInfo(string id, string name, string specTag, string tierKey,
            string languagesKey, int downloadSizeMb, double installedSizeMb)
        {
            Id = id;
            Name = name;
            SpecTag = specTag;
            TierKey = tierKey;
            LanguagesKey = languagesKey;
            DownloadSizeMb = downloadSizeMb;
            InstalledSizeMb = installedSizeMb;
        }
    }

    public sealed class VoiceModelStatus
    {
        public string ModelId { get; private set; }
        public bool Installed { get; private set; }
        public bool Active { get; private set; }
        public double SizeMb { get; private set; }
        public string Version { get; private set; }

        public VoiceModelStatus(bool installed, double sizeMb, string version)
            : this(VoiceAssets.DefaultModelId, installed, installed, sizeMb, version)
        {
        }

        public VoiceModelStatus(string modelId, bool installed, bool active, double sizeMb, string version)
        {
            ModelId = modelId ?? "";
            Installed = installed;
            Active = active;
            SizeMb = sizeMb;
            Version = version;
        }
    }

    public static class VoiceAssets
    {
        public const string DefaultModelId = "sense-voice-small-int8";
        public const string Qwen3AsrModelId = "qwen3-asr-0.6b-int8";
        public const string RuntimeVersion = "v2.0.4";
        const string ReleaseUrl = "https://github.com/k2-fsa/sherpa-onnx/releases/download/";
#if FINPUT_ARM64
        const string RuntimeArchive = "sherpa-onnx-v2.0.4-win-arm64-shared-MT-Release-lib.tar.bz2";
        const string RuntimeHash = "E8DA283ED187FAA322FE2037822E1CB91F37A78D83E31ADB1D1961B8AB52A528";
#else
        const string RuntimeArchive = "sherpa-onnx-v2.0.4-win-x64-shared-MT-Release-lib.tar.bz2";
        const string RuntimeHash = "895A0160132486804490370626028FC97EAC9C2FA3FCF6284B838EBBE4D15050";
#endif
        const string VadFile = "silero_vad.onnx";
        const string VadHash = "9E2449E1087496D8D4CABA907F23E0BD3F78D91FA552479BB9C23AC09CBB1FD6";
        const string ActiveFile = "active.txt";
        const string ModelsDirectory = "models";
        const string PackageDirectory = "packages";
        const string VersionFile = "version.txt";
        const string ModelMarkerFile = "model.txt";
        const string RetiredMarkerFile = "retired.txt";
        const uint MoveFileReplaceExisting = 0x1;
        const uint MoveFileWriteThrough = 0x8;

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        static extern bool MoveFileExW(string existingPath, string newPath, uint flags);

        sealed class Asset
        {
            public readonly string Path;
            public readonly string Hash;
            public readonly long Length;
            public Asset(string path, string hash, long length) { Path = path; Hash = hash; Length = length; }
        }

        sealed class ModelSpec
        {
            public readonly string Id;
            public readonly string Name;
            public readonly string SpecTag;
            public readonly string TierKey;
            public readonly string LanguagesKey;
            public readonly int DownloadSizeMb;
            public readonly string ArchiveName;
            public readonly string ArchiveHash;
            public readonly string[] SubdirHints;
            public readonly string[] ProbeFiles;
            public readonly Asset[] ModelAssets;
            public readonly Asset[] AllAssets;
            public readonly double InstalledSizeMb;

            public ModelSpec(string id, string name, string specTag, string tierKey,
                string languagesKey, int downloadSizeMb, string archiveName, string archiveHash,
                string[] subdirHints, string[] probeFiles, Asset[] modelAssets)
            {
                Id = id;
                Name = name;
                SpecTag = specTag;
                TierKey = tierKey;
                LanguagesKey = languagesKey;
                DownloadSizeMb = downloadSizeMb;
                ArchiveName = archiveName;
                ArchiveHash = archiveHash;
                SubdirHints = subdirHints;
                ProbeFiles = probeFiles;
                ModelAssets = modelAssets;
                AllAssets = RuntimeAssets.Concat(new[] { VadAsset }).Concat(modelAssets).ToArray();
                InstalledSizeMb = Math.Round(AllAssets.Sum(a => a.Length) / (1024.0 * 1024.0), 1);
            }
        }

        // Extracted from digest-verified upstream archives. Pin loose offline
        // imports too, including the ONNX dependency DLLs and tokenizers.
        static readonly Asset[] RuntimeAssets = {
#if FINPUT_ARM64
            new Asset("sherpa-onnx-c-api.dll", "E5F294ADF0EBBF12792D07CAB130425D59DBC720CB5DA6D36C3D3E16334BD918", 5853184),
            new Asset("onnxruntime.dll", "968D081836CAD9AF537105F59E34D4997BCA2CE6D78FF39D3E47660620E8A642", 17635328),
            new Asset("onnxruntime_providers_shared.dll", "05FB0CC694B0671DB544E77C55C3736D13BE850B8B4045145E982E072E6F938F", 104448),
#else
            new Asset("sherpa-onnx-c-api.dll", "31E8F5556639C8688DEE865499F7684F40751BF4B7FFBC506BFDD5D1181991E4", 5864960),
            new Asset("onnxruntime.dll", "7F66F939A881BAF4F46A2216496798EDF4A1429878B646D12674AA62F27D8A25", 17799168),
            new Asset("onnxruntime_providers_shared.dll", "551D0E1FE4C227D8542314BA718D52F4379E0C7BFE729A37C59833A884E27B4D", 104960),
#endif
        };

        static readonly Asset VadAsset = new Asset(VadFile, VadHash, 643854);

        static readonly ModelSpec SenseVoiceSpec = new ModelSpec(
            DefaultModelId,
            "SenseVoice-Small",
            "int8",
            "VoiceTierLight",
            "VoiceLangsSenseVoice",
            164,
            "sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17.tar.bz2",
            "7D1EFA2138A65B0B488DF37F8B89E3D91A60676E416F515B952358D83DFD347E",
            new[] { "sense-voice" },
            new[] { "model.int8.onnx" },
            new[] {
                new Asset(@"sense-voice\model.int8.onnx", "C71F0CE00BEC95B07744E116345E33D8CBBE08CEF896382CF907BF4B51A2CD51", 239233841),
                new Asset(@"sense-voice\tokens.txt", "F449EB28DC567533D7FA59BE34E2ABCA8784F771850C78A47FB731A31429A1DC", 315894)
            });

        static readonly ModelSpec Qwen3AsrSpec = new ModelSpec(
            Qwen3AsrModelId,
            "Qwen3-ASR-0.6B",
            "int8",
            "VoiceTierAccurate",
            "VoiceLangsQwen3Asr",
            847,
            "sherpa-onnx-qwen3-asr-0.6B-int8-2026-03-25.tar.bz2",
            "393F8A14E2F5FB96746AAAB342997A40641001FBD5BF9592A080A8329178EE96",
            new[] { "qwen3-asr", "tokenizer" },
            new[] { "decoder.int8.onnx", "conv_frontend.onnx" },
            new[] {
                new Asset(@"qwen3-asr\conv_frontend.onnx", "D22DC4423E0940E49884E903D2EA2F7E5567C14FC1AED97E4E26D6B8F208EF9E", 44148281),
                new Asset(@"qwen3-asr\encoder.int8.onnx", "60748D3E6744A57C9C91E1B17424A6C2990567E8ADCEB0783940C03ED98FA9D9", 182491662),
                new Asset(@"qwen3-asr\decoder.int8.onnx", "4F6885BE5959AE26AF3089D38EE7972C5FAFBEEB1CF8D5E76EAB6D8B61CA5771", 755914231),
                new Asset(@"qwen3-asr\tokenizer\merges.txt", "8831E4F1A044471340F7C0A83D7BD71306A5B867E95FD870F74D0C5308A904D5", 1671853),
                new Asset(@"qwen3-asr\tokenizer\tokenizer_config.json", "4942D005604266809309CABC9F4E9CB89CE855D59B14681FDC0E1CC62EA26C4C", 12487),
                new Asset(@"qwen3-asr\tokenizer\vocab.json", "CA10D7E9FB3ED18575DD1E277A2579C16D108E32F27439684AFA0E10B1440910", 2776833)
            });

        static readonly ModelSpec[] Specs = { SenseVoiceSpec, Qwen3AsrSpec };

        static readonly VoiceModelInfo[] Catalog = Specs.Select(s => new VoiceModelInfo(
            s.Id, s.Name, s.SpecTag, s.TierKey, s.LanguagesKey, s.DownloadSizeMb, s.InstalledSizeMb)).ToArray();

        public static VoiceModelInfo[] GetCatalog()
        {
            return (VoiceModelInfo[])Catalog.Clone();
        }

        static ModelSpec FindSpec(string modelId)
        {
            return Specs.FirstOrDefault(s => String.Equals(s.Id, modelId, StringComparison.OrdinalIgnoreCase));
        }

        static bool IsPackageId(string id)
        {
            return id != null && id.Length == 32 && id.All(c =>
                (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
        }

        static string ReadMarker(string path, int length, FileShare share)
        {
            using (var file = new FileStream(path, FileMode.Open, FileAccess.Read, share))
            {
                if (file.Length != length + 1) return null;
                var bytes = new byte[length + 1];
                int read = 0;
                while (read < bytes.Length)
                {
                    int count = file.Read(bytes, read, bytes.Length - read);
                    if (count == 0) return null;
                    read += count;
                }
                return bytes[length] == '\n' ? Encoding.ASCII.GetString(bytes, 0, length) : null;
            }
        }

        static string ReadLineMarker(string path, int maxLength, FileShare share)
        {
            using (var file = new FileStream(path, FileMode.Open, FileAccess.Read, share))
            {
                if (file.Length <= 1 || file.Length > maxLength + 1) return null;
                var bytes = new byte[file.Length];
                int read = 0;
                while (read < bytes.Length)
                {
                    int count = file.Read(bytes, read, bytes.Length - read);
                    if (count == 0) return null;
                    read += count;
                }
                return bytes[bytes.Length - 1] == '\n'
                    ? Encoding.ASCII.GetString(bytes, 0, bytes.Length - 1)
                    : null;
            }
        }

        static string ModelPointerPath(string voiceDir, string modelId)
        {
            return Path.Combine(voiceDir, ModelsDirectory, modelId + ".txt");
        }

        static string ReadPackageId(string markerPath)
        {
            try
            {
                string id = ReadMarker(markerPath, 32, FileShare.Read | FileShare.Delete);
                return IsPackageId(id) ? id : null;
            }
            catch (FileNotFoundException) { return null; }
            catch (DirectoryNotFoundException) { return null; }
        }

        static string TryReadPackageId(string markerPath)
        {
            try { return ReadPackageId(markerPath); }
            catch (IOException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
        }

        static bool IsPackageValid(string dir, ModelSpec spec)
        {
            try
            {
                if (!Directory.Exists(dir) || (File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0)
                    return false;
                if (File.Exists(Path.Combine(dir, RetiredMarkerFile)))
                    return false;
                string version = ReadMarker(Path.Combine(dir, VersionFile), RuntimeVersion.Length, FileShare.Read);
                if (version != RuntimeVersion)
                    return false;
                string markerPath = Path.Combine(dir, ModelMarkerFile);
                if (File.Exists(markerPath))
                {
                    string marker = ReadLineMarker(markerPath, 64, FileShare.Read | FileShare.Delete);
                    if (!String.Equals(marker, spec.Id, StringComparison.Ordinal))
                        return false;
                }
                else if (!String.Equals(spec.Id, DefaultModelId, StringComparison.Ordinal))
                {
                    return false;
                }
                return spec.AllAssets.All(a => new FileInfo(Path.Combine(dir, a.Path)).Length == a.Length);
            }
            catch (IOException) { return false; }
            catch (UnauthorizedAccessException) { return false; }
        }

        static string GetInstalledPackageId(string voiceDir, ModelSpec spec, string activeId)
        {
            string pointerId = TryReadPackageId(ModelPointerPath(voiceDir, spec.Id));
            if (pointerId != null && IsPackageValid(Path.Combine(voiceDir, PackageDirectory, pointerId), spec))
                return pointerId;
            if (activeId != null && IsPackageValid(Path.Combine(voiceDir, PackageDirectory, activeId), spec))
                return activeId;
            return null;
        }

        static string FindReusableRuntimeDir(string voiceDir)
        {
            string activeId = TryReadPackageId(Path.Combine(voiceDir, ActiveFile));
            foreach (var spec in Specs)
            {
                string id = GetInstalledPackageId(voiceDir, spec, activeId);
                if (id != null)
                    return Path.Combine(voiceDir, PackageDirectory, id);
            }
            return null;
        }

        public static VoiceModelStatus GetStatus(string installDir)
        {
            if (!String.IsNullOrEmpty(installDir))
            {
                string voiceDir = Path.Combine(installDir, "voice");
                string activeId = TryReadPackageId(Path.Combine(voiceDir, ActiveFile));
                if (activeId != null)
                {
                    string dir = Path.Combine(voiceDir, PackageDirectory, activeId);
                    foreach (var spec in Specs)
                    {
                        if (IsPackageValid(dir, spec))
                            return new VoiceModelStatus(spec.Id, true, true, spec.InstalledSizeMb, RuntimeVersion);
                    }
                }
            }
            return new VoiceModelStatus(false, 0, "");
        }

        public static VoiceModelStatus GetModelStatus(string installDir, string modelId)
        {
            var spec = FindSpec(modelId);
            if (spec == null || String.IsNullOrEmpty(installDir))
                return new VoiceModelStatus(modelId ?? "", false, false, 0, "");
            string voiceDir = Path.Combine(installDir, "voice");
            string activeId = TryReadPackageId(Path.Combine(voiceDir, ActiveFile));
            string id = GetInstalledPackageId(voiceDir, spec, activeId);
            if (id != null)
                return new VoiceModelStatus(spec.Id, true, String.Equals(id, activeId, StringComparison.Ordinal),
                    spec.InstalledSizeMb, RuntimeVersion);
            return new VoiceModelStatus(spec.Id, false, false, 0, "");
        }

        public static bool SelectModel(string installDir, string modelId)
        {
            var spec = FindSpec(modelId);
            if (spec == null || String.IsNullOrEmpty(installDir))
                return false;
            string voiceDir = RequireVoiceDir(installDir);
            if (!Directory.Exists(voiceDir))
                return false;
            using (LockPublisher(voiceDir))
            {
                string activeId = TryReadPackageId(Path.Combine(voiceDir, ActiveFile));
                string id = GetInstalledPackageId(voiceDir, spec, activeId);
                if (id == null)
                    return false;
                // Installed models already have an index. A switch only changes active.txt.
                if (id != activeId)
                    WritePointerAtomic(voiceDir, Path.Combine(voiceDir, ActiveFile), id);
                return true;
            }
        }

        public static bool HasLegacyAssets(string installDir)
        {
            if (String.IsNullOrEmpty(installDir))
                return false;
            string voiceDir = Path.Combine(installDir, "voice");
            if (File.Exists(Path.Combine(voiceDir, VersionFile)))
                return true;
            // Also surface an outdated (e.g. pre-v2.0.4) active package for update/removal.
            string activeId = TryReadPackageId(Path.Combine(voiceDir, ActiveFile));
            if (activeId != null)
            {
                string dir = Path.Combine(voiceDir, PackageDirectory, activeId);
                if (File.Exists(Path.Combine(dir, VersionFile)) && !Specs.Any(s => IsPackageValid(dir, s)))
                    return true;
            }
            return false;
        }

        static string RequireVoiceDir(string installDir)
        {
            if (String.IsNullOrEmpty(installDir))
                throw new InvalidOperationException("Install directory is missing.");
            return Path.Combine(Path.GetFullPath(installDir), "voice");
        }

        // Copy and verify before reusing anything. Keep failed copies separate
        // from download destinations, including the VAD that failed validation.
        static string[] TryReuse(string source, string staging, IEnumerable<Asset> assets, CancellationToken ct)
        {
            if (source == null) return null;
            string dir = Path.Combine(staging, "reuse-" + Guid.NewGuid().ToString("N"));
            try
            {
                Directory.CreateDirectory(dir);
                var files = new List<string>();
                foreach (var asset in assets)
                {
                    ct.ThrowIfCancellationRequested();
                    string src = Path.Combine(source, asset.Path);
                    if ((File.GetAttributes(src) & FileAttributes.ReparsePoint) != 0 ||
                        new FileInfo(src).Length != asset.Length) throw new InvalidDataException();
                    string dest = Path.Combine(dir, Path.GetFileName(asset.Path));
                    File.Copy(src, dest);
                    VerifyHash(dest, asset.Hash, ct);
                    files.Add(dest);
                }
                return files.ToArray();
            }
            catch (Exception ex)
            {
                if (!(ex is IOException || ex is UnauthorizedAccessException || ex is InvalidDataException))
                    throw;
                TryDeleteDirectory(dir);
                return null;
            }
        }

        static string[] TryReuseLegacyModel(string voiceDir, string staging, CancellationToken ct)
        {
            string id = TryReadPackageId(Path.Combine(voiceDir, ActiveFile));
            string dir = id == null ? voiceDir : Path.Combine(voiceDir, PackageDirectory, id);
            try
            {
                if ((File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0 ||
                    ReadMarker(Path.Combine(dir, VersionFile), 6, FileShare.Read) != "v2.0.3")
                    return null;
            }
            catch (IOException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
            return TryReuse(dir, staging, SenseVoiceSpec.ModelAssets.Concat(new[] { VadAsset }), ct);
        }

        public static Task DownloadAndInstallAsync(
            string installDir, Action<int, string> onProgress, CancellationToken ct)
        {
            return DownloadAndInstallAsync(installDir, DefaultModelId, onProgress, ct);
        }

        public static Task DownloadAndInstallAsync(
            string installDir, string modelId, Action<int, string> onProgress, CancellationToken ct)
        {
            return InstallAsync(installDir, modelId, onProgress, ct, DownloadFileAsync);
        }

        static async Task InstallAsync(string installDir, string modelId, Action<int, string> onProgress,
            CancellationToken ct, Func<string, string, Action<int>, CancellationToken, Task> download)
        {
            var spec = FindSpec(modelId);
            if (spec == null)
                throw new ArgumentException("Unknown voice model: " + modelId, "modelId");
            string voiceDir = RequireVoiceDir(installDir);
            ct.ThrowIfCancellationRequested();
            ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
            string staging = Path.Combine(voiceDir, ".stage-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(staging);
            try
            {
                string runtimePath = null;
                string modelPath = null;
                var looseFiles = new List<string>();
                string[] legacy = null;
                var runtime = await Task.Run(() => TryReuse(FindReusableRuntimeDir(voiceDir), staging,
                    RuntimeAssets.Concat(new[] { VadAsset }), ct), ct).ConfigureAwait(false);
                if (runtime != null)
                    looseFiles.AddRange(runtime);
                else
                {
                    legacy = spec == SenseVoiceSpec
                        ? await Task.Run(() => TryReuseLegacyModel(voiceDir, staging, ct), ct).ConfigureAwait(false)
                        : null;
                    runtimePath = Path.Combine(staging, RuntimeArchive);
                    await download(ReleaseUrl + RuntimeVersion + "/" + RuntimeArchive, runtimePath, p => {
                        if (onProgress != null) onProgress((int)(p * (legacy == null ? 0.14 : 0.90)), "runtime");
                    }, ct).ConfigureAwait(false);
                    if (legacy != null) looseFiles.AddRange(legacy);
                }
                if (legacy == null)
                {
                    modelPath = Path.Combine(staging, spec.ArchiveName);
                    await download(ReleaseUrl + "asr-models/" + spec.ArchiveName, modelPath, p => {
                        if (onProgress != null) onProgress(runtime == null ? 14 + (int)(p * 0.74) : (int)(p * 0.90), "model");
                    }, ct).ConfigureAwait(false);
                }
                if (runtime == null && legacy == null)
                {
                    string vadPath = Path.Combine(staging, VadFile);
                    await download(ReleaseUrl + "asr-models/" + VadFile, vadPath, p => {
                        if (onProgress != null) onProgress(88 + (int)(p * 0.02), "vad");
                    }, ct).ConfigureAwait(false);
                    looseFiles.Add(vadPath);
                }

                if (onProgress != null) onProgress(92, "extract");
                await Task.Run(() => PrepareAndPublish(spec, looseFiles.ToArray(), runtimePath, modelPath, staging, voiceDir, ct),
                    ct).ConfigureAwait(false);
            }
            finally
            {
                TryDeleteDirectory(staging);
            }
        }

        public static bool TryMigrateLegacy(string installDir)
        {
            if (String.IsNullOrEmpty(installDir) || GetStatus(installDir).Installed)
                return false;
            string voiceDir = RequireVoiceDir(installDir);
            if (!File.Exists(Path.Combine(voiceDir, VersionFile)))
                return false;
            foreach (var asset in SenseVoiceSpec.AllAssets)
            {
                string path = Path.Combine(voiceDir, asset.Path);
                try
                {
                    if (!File.Exists(path) || (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
                        return false;
                    if (new FileInfo(path).Length != asset.Length)
                        return false;
                }
                catch (IOException) { return false; }
                catch (UnauthorizedAccessException) { return false; }
            }
            string staging = Path.Combine(voiceDir, ".stage-" + Guid.NewGuid().ToString("N"));
            try
            {
                Directory.CreateDirectory(staging);
                string package = Path.Combine(staging, "package");
                foreach (var asset in SenseVoiceSpec.AllAssets)
                {
                    string src = Path.Combine(voiceDir, asset.Path);
                    string dest = Path.Combine(package, asset.Path);
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    File.Copy(src, dest);
                    VerifyHash(dest, asset.Hash, CancellationToken.None);
                }
                File.WriteAllText(Path.Combine(package, VersionFile), RuntimeVersion + "\n", Encoding.ASCII);
                File.WriteAllText(Path.Combine(package, ModelMarkerFile), SenseVoiceSpec.Id + "\n", Encoding.ASCII);
                Publish(SenseVoiceSpec, voiceDir, staging, package, CancellationToken.None);
                return true;
            }
            catch (IOException) { return false; }
            catch (UnauthorizedAccessException) { return false; }
            catch (InvalidDataException) { return false; }
            finally
            {
                TryDeleteDirectory(staging);
            }
        }

        static string[] EnumerateImportFiles(string rootDir)
        {
            const int maxDepth = 6;
            var results = new List<string>();
            var queue = new Queue<Tuple<string, int>>();
            queue.Enqueue(Tuple.Create(rootDir, 0));
            while (queue.Count > 0)
            {
                var item = queue.Dequeue();
                string current = item.Item1;
                int depth = item.Item2;
                try
                {
                    foreach (string file in Directory.GetFiles(current))
                        results.Add(file);
                    if (depth >= maxDepth) continue;
                    foreach (string sub in Directory.GetDirectories(current))
                    {
                        string name = Path.GetFileName(sub);
                        if (name.StartsWith(".stage-", StringComparison.OrdinalIgnoreCase)) continue;
                        if ((File.GetAttributes(sub) & FileAttributes.ReparsePoint) != 0) continue;
                        queue.Enqueue(Tuple.Create(sub, depth + 1));
                    }
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
            return results.ToArray();
        }

        static ModelSpec[] DetectImportSpecs(string[] files)
        {
            var matches = Specs.Where(spec => FindFile(files, spec.ArchiveName) != null ||
                (spec == Qwen3AsrSpec && FindFile(files, "tokenizer_config.json") != null) ||
                spec.ProbeFiles.Any(p => FindFile(files, p) != null)).ToArray();
            return matches.Length == 0 ? new[] { SenseVoiceSpec } : matches;
        }

        public static string[] GetImportModelIds(string sourceDir)
        {
            return DetectImportSpecs(EnumerateImportFiles(Path.GetFullPath(sourceDir)))
                .Select(s => s.Id).ToArray();
        }

        public static string ImportFromFolder(string sourceDir, string installDir)
        {
            return ImportFromFolder(sourceDir, installDir, null);
        }

        public static string ImportFromFolder(string sourceDir, string installDir, string modelId)
        {
            if (String.IsNullOrEmpty(sourceDir) || !Directory.Exists(sourceDir))
                throw new DirectoryNotFoundException("Source folder not found.");
            ModelSpec explicitSpec = String.IsNullOrEmpty(modelId) ? null : FindSpec(modelId);
            if (!String.IsNullOrEmpty(modelId) && explicitSpec == null)
                throw new ArgumentException("Unknown voice model: " + modelId, "modelId");

            string voiceDir = RequireVoiceDir(installDir);
            var source = new DirectoryInfo(sourceDir);
            string fullSource = source.FullName;
            string[] files = EnumerateImportFiles(fullSource);
            var candidates = DetectImportSpecs(files);
            if (explicitSpec == null && candidates.Length > 1)
                throw new InvalidDataException("Multiple voice models found. Select a model to import.");
            ModelSpec spec = explicitSpec ?? candidates[0];
            // If the user picked a model subfolder (e.g. sense-voice, qwen3-asr, tokenizer),
            // check its ancestors when runtime DLLs or archives sit alongside it.
            if (FindFile(files, RuntimeArchive) == null && FindFile(files, "sherpa-onnx-c-api.dll") == null)
            {
                string folderName = source.Name;
                bool looksLikeSubdir = Specs.Any(s =>
                    s.SubdirHints.Any(h => String.Equals(folderName, h, StringComparison.OrdinalIgnoreCase)) ||
                    s.ProbeFiles.Any(p => FindFile(files, p) != null));
                if (looksLikeSubdir)
                {
                    var ancestor = source.Parent;
                    if (ancestor != null && String.Equals(folderName, "tokenizer", StringComparison.OrdinalIgnoreCase))
                        files = files.Concat(Directory.GetFiles(ancestor.FullName)).ToArray();
                    for (int up = 0; up < 2 && ancestor != null; ++up, ancestor = ancestor.Parent)
                    {
                        if (File.Exists(Path.Combine(ancestor.FullName, "sherpa-onnx-c-api.dll")) ||
                            File.Exists(Path.Combine(ancestor.FullName, RuntimeArchive)))
                        {
                            files = files.Concat(Directory.GetFiles(ancestor.FullName)).Distinct().ToArray();
                            break;
                        }
                    }
                }
            }

            string staging = Path.Combine(voiceDir, ".stage-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(staging);
            try
            {
                // Copy archives to private staging, then verify the exact bytes that tar will read.
                string rt = CopyArchiveIfPresent(files, RuntimeArchive, staging);
                string modelArchive = CopyArchiveIfPresent(files, spec.ArchiveName, staging);
                var looseFiles = new List<string>(files);
                if (spec == SenseVoiceSpec && rt != null && modelArchive == null &&
                    !spec.ProbeFiles.Any(p => FindFile(files, p) != null))
                {
                    var legacy = TryReuseLegacyModel(voiceDir, staging, CancellationToken.None);
                    if (legacy != null) looseFiles.AddRange(legacy);
                }
                // Reuse already-installed v2.0.4 runtime DLLs / VAD if the import folder only contains model files.
                bool hasRuntimeInSource = rt != null || FindFile(files, "sherpa-onnx-c-api.dll") != null;
                bool hasVadInSource = FindFile(files, VadFile) != null;
                if (!hasRuntimeInSource || !hasVadInSource)
                {
                    string reusable = FindReusableRuntimeDir(voiceDir);
                    if (reusable != null)
                    {
                        if (!hasRuntimeInSource)
                        {
                            foreach (var a in RuntimeAssets)
                                looseFiles.Add(Path.Combine(reusable, a.Path));
                        }
                        if (!hasVadInSource)
                            looseFiles.Add(Path.Combine(reusable, VadAsset.Path));
                    }
                }
                PrepareAndPublish(spec, looseFiles.ToArray(), rt, modelArchive, staging, voiceDir, CancellationToken.None);
                return spec.Id;
            }
            finally
            {
                TryDeleteDirectory(staging);
            }
        }

        static string FindFile(string[] files, string name)
        {
            return files.FirstOrDefault(f => String.Equals(Path.GetFileName(f), name, StringComparison.OrdinalIgnoreCase));
        }

        static string CopyArchiveIfPresent(string[] files, string name, string staging)
        {
            string source = FindFile(files, name);
            if (source == null) return null;
            string staged = Path.Combine(staging, name);
            File.Copy(source, staged);
            return staged;
        }

        static void VerifyHash(string path, string expectedHash, CancellationToken ct)
        {
            ct.ThrowIfCancellationRequested();
            using (var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var hash = SHA256.Create())
            {
                string actual = BitConverter.ToString(hash.ComputeHash(file)).Replace("-", "");
                if (actual != expectedHash)
                    throw new InvalidDataException("Voice asset does not match the official release: " + Path.GetFileName(path));
            }
            ct.ThrowIfCancellationRequested();
        }

        static string[] ExtractVerifiedArchive(string path, string hash, string output, CancellationToken ct)
        {
            VerifyHash(path, hash, ct);
            Directory.CreateDirectory(output);
            ExtractTarBz2(path, output, ct);
            return Directory.GetFiles(output, "*", SearchOption.AllDirectories);
        }

        static string[] FindAllFiles(string[] files, string name)
        {
            return files.Where(f => String.Equals(Path.GetFileName(f), name, StringComparison.OrdinalIgnoreCase)).ToArray();
        }

        static void PrepareAndPublish(ModelSpec spec, string[] looseFiles, string runtimePath, string modelPath,
            string staging, string voiceDir, CancellationToken ct)
        {
            string[] runtime = runtimePath == null ? looseFiles :
                ExtractVerifiedArchive(runtimePath, RuntimeHash, Path.Combine(staging, "runtime"), ct);
            string[] model = modelPath == null ? looseFiles :
                ExtractVerifiedArchive(modelPath, spec.ArchiveHash, Path.Combine(staging, "model"), ct);
            string package = Path.Combine(staging, "package");
            Directory.CreateDirectory(package);
            foreach (var asset in spec.AllAssets)
            {
                ct.ThrowIfCancellationRequested();
                string name = Path.GetFileName(asset.Path);
                bool isDll = name.EndsWith(".dll", StringComparison.OrdinalIgnoreCase);
                bool isVad = String.Equals(name, VadFile, StringComparison.OrdinalIgnoreCase);
                bool fromArchive = (isDll && runtimePath != null) || (!isVad && !isDll && modelPath != null);
                string[] files = isVad ? looseFiles : isDll ? runtime : model;
                string[] matches = FindAllFiles(files, name);
                if (matches.Length == 0) throw new FileNotFoundException("Missing voice asset: " + name, name);
                string dest = Path.Combine(package, asset.Path);
                Directory.CreateDirectory(Path.GetDirectoryName(dest));
                InvalidDataException lastMismatch = null;
                bool placed = false;
                foreach (string source in matches)
                {
                    if (File.Exists(dest)) File.Delete(dest);
                    if (fromArchive)
                        File.Move(source, dest);
                    else
                        File.Copy(source, dest);
                    try
                    {
                        VerifyHash(dest, asset.Hash, ct);
                        placed = true;
                        break;
                    }
                    catch (InvalidDataException ex)
                    {
                        lastMismatch = ex;
                        try { File.Delete(dest); } catch (IOException) { }
                    }
                }
                if (!placed)
                    throw lastMismatch ?? new InvalidDataException("Voice asset does not match the official release: " + name);
            }
            File.WriteAllText(Path.Combine(package, VersionFile), RuntimeVersion + "\n", Encoding.ASCII);
            File.WriteAllText(Path.Combine(package, ModelMarkerFile), spec.Id + "\n", Encoding.ASCII);
            Publish(spec, voiceDir, staging, package, ct);
        }

        // Serialize only publication/removal. Do not hold this while downloading or hashing.
        static FileStream LockPublisher(string voiceDir)
        {
            Directory.CreateDirectory(voiceDir);
            string lockPath = Path.Combine(voiceDir, ".publish.lock");
            int deadline = Environment.TickCount + 5000;
            for (;;)
            {
                try
                {
                    return new FileStream(lockPath, FileMode.OpenOrCreate,
                        FileAccess.ReadWrite, FileShare.None);
                }
                catch (IOException)
                {
                    if (Environment.TickCount - deadline >= 0) throw;
                    Thread.Sleep(50);
                }
            }
        }

        static void WritePointerAtomic(string voiceDir, string pointerPath, string id)
        {
            string temp = Path.Combine(voiceDir, ".ptr-" + Guid.NewGuid().ToString("N"));
            try
            {
                File.WriteAllText(temp, id + "\n", Encoding.ASCII);
                if (!MoveFileExW(temp, pointerPath, MoveFileReplaceExisting | MoveFileWriteThrough))
                {
                    var error = new Win32Exception(Marshal.GetLastWin32Error());
                    throw new IOException("Could not update voice pointer: " + error.Message, error);
                }
            }
            catch
            {
                TryDeleteFile(temp);
                throw;
            }
        }

        static HashSet<string> CollectReferencedPackages(string voiceDir)
        {
            var keep = new HashSet<string>(StringComparer.Ordinal);
            // A sharing violation is not evidence that a model is unreferenced.
            // Defer collection if any pointer cannot be inspected.
            try
            {
                foreach (string path in Specs.Select(s => ModelPointerPath(voiceDir, s.Id))
                    .Concat(new[] { Path.Combine(voiceDir, ActiveFile) }))
                {
                    string id = ReadPackageId(path);
                    if (id != null) keep.Add(id);
                }
                return keep;
            }
            catch (IOException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
        }

        static void CollectAbandonedStaging(string voiceDir, string keepStaging)
        {
            if (!Directory.Exists(voiceDir)) return;
            DateTime cutoff = DateTime.UtcNow.AddMinutes(-10);
            try
            {
                foreach (string dir in Directory.EnumerateDirectories(voiceDir, ".stage-*"))
                {
                    if (keepStaging != null &&
                        String.Equals(Path.GetFullPath(dir), Path.GetFullPath(keepStaging), StringComparison.OrdinalIgnoreCase))
                        continue;
                    if (keepStaging != null && Directory.GetLastWriteTimeUtc(dir) > cutoff)
                        continue;
                    TryDeleteDirectory(dir);
                }
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        static void MoveDirectoryWithRetry(string source, string destination, CancellationToken ct)
        {
            for (int attempt = 0; ; ++attempt)
            {
                ct.ThrowIfCancellationRequested();
                try
                {
                    Directory.Move(source, destination);
                    return;
                }
                catch (Exception ex)
                {
                    if ((!(ex is IOException) && !(ex is UnauthorizedAccessException)) || attempt >= 15)
                        throw;
                    Thread.Sleep(Math.Min(250, 40 * (attempt + 1)));
                }
            }
        }

        static void Publish(ModelSpec spec, string voiceDir, string staging, string package, CancellationToken ct)
        {
            string id = Guid.NewGuid().ToString("N");
            using (LockPublisher(voiceDir))
            {
                string packages = Path.Combine(voiceDir, PackageDirectory);
                Directory.CreateDirectory(packages);
                Directory.CreateDirectory(Path.Combine(voiceDir, ModelsDirectory));
                string target = Path.Combine(packages, id);
                string active = Path.Combine(voiceDir, ActiveFile);
                ct.ThrowIfCancellationRequested();
                MoveDirectoryWithRetry(package, target, ct);
                try
                {
                    ct.ThrowIfCancellationRequested();
                    ChangeIndexes(voiceDir, new[] { spec }, id, () => {
                        ct.ThrowIfCancellationRequested();
                        WritePointerAtomic(voiceDir, active, id);
                    });
                }
                catch
                {
                    var keep = CollectReferencedPackages(voiceDir);
                    if (keep != null && !keep.Contains(id)) TryDeleteDirectory(target);
                    throw;
                }
                CollectRetiredPackages(packages, CollectReferencedPackages(voiceDir));
                CollectLegacyAssets(voiceDir);
                CollectAbandonedStaging(voiceDir, staging);
            }
        }

        // Only active.txt is read by the broker. Commit it last, restoring exact
        // index bytes on any failure (including a sharing violation on active.txt).
        static void ChangeIndexes(string voiceDir, ModelSpec[] specs, string id, Action commit)
        {
            var undo = new Stack<Action>();
            var backups = new List<string>();
            try
            {
                foreach (var spec in specs)
                {
                    string path = ModelPointerPath(voiceDir, spec.Id);
                    string backup = Path.Combine(voiceDir, ".index-" + Guid.NewGuid().ToString("N"));
                    bool exists = File.Exists(path);
                    if (exists)
                    {
                        File.Copy(path, backup);
                        backups.Add(backup);
                    }
                    if (id != null) WritePointerAtomic(voiceDir, path, id);
                    else if (Directory.Exists(Path.GetDirectoryName(path))) File.Delete(path);
                    undo.Push(() => {
                        if (!exists) File.Delete(path);
                        else if (!MoveFileExW(backup, path, MoveFileReplaceExisting | MoveFileWriteThrough))
                            throw new IOException("Failed to restore voice index: " + backup,
                                new Win32Exception(Marshal.GetLastWin32Error()));
                    });
                }
                commit();
            }
            catch
            {
                while (undo.Count != 0) undo.Pop()();
                foreach (var backup in backups) TryDeleteFile(backup);
                throw;
            }
            foreach (var backup in backups) TryDeleteFile(backup);
        }

        public static void Remove(string installDir)
        {
            if (String.IsNullOrEmpty(installDir)) return;
            string voiceDir = RequireVoiceDir(installDir);
            if (!Directory.Exists(voiceDir)) return;
            using (LockPublisher(voiceDir))
            {
                ChangeIndexes(voiceDir, Specs, null, () => File.Delete(Path.Combine(voiceDir, ActiveFile)));
                CollectRetiredPackages(Path.Combine(voiceDir, PackageDirectory), new HashSet<string>(StringComparer.Ordinal));
                CollectLegacyAssets(voiceDir);
                CollectAbandonedStaging(voiceDir, null);
            }
        }

        public static bool Remove(string installDir, string modelId)
        {
            var spec = FindSpec(modelId);
            if (spec == null || String.IsNullOrEmpty(installDir)) return false;
            string voiceDir = RequireVoiceDir(installDir);
            if (!Directory.Exists(voiceDir)) return false;
            using (LockPublisher(voiceDir))
            {
                string activePath = Path.Combine(voiceDir, ActiveFile);
                string activeId = ReadPackageId(activePath);
                foreach (var model in Specs) ReadPackageId(ModelPointerPath(voiceDir, model.Id));
                string removedId = GetInstalledPackageId(voiceDir, spec, activeId);

                bool needReassignActive = activeId != null &&
                    (String.Equals(activeId, removedId, StringComparison.Ordinal) ||
                     !Specs.Any(s => !String.Equals(s.Id, spec.Id, StringComparison.Ordinal) &&
                                     IsPackageValid(Path.Combine(voiceDir, PackageDirectory, activeId), s)));
                string fallbackId = null;
                if (needReassignActive)
                {
                    foreach (var other in Specs)
                    {
                        if (String.Equals(other.Id, spec.Id, StringComparison.Ordinal))
                            continue;
                        string candidate = ReadPackageId(ModelPointerPath(voiceDir, other.Id));
                        if (candidate != null && IsPackageValid(Path.Combine(voiceDir, PackageDirectory, candidate), other))
                        {
                            fallbackId = candidate;
                            break;
                        }
                    }
                }
                ChangeIndexes(voiceDir, new[] { spec }, null, () => {
                    if (!needReassignActive) return;
                    if (fallbackId != null)
                        WritePointerAtomic(voiceDir, activePath, fallbackId);
                    else
                        File.Delete(activePath);
                });

                CollectRetiredPackages(Path.Combine(voiceDir, PackageDirectory), CollectReferencedPackages(voiceDir));
                if (String.Equals(spec.Id, DefaultModelId, StringComparison.Ordinal))
                    CollectLegacyAssets(voiceDir);
                string removed = removedId ?? (needReassignActive ? activeId : null);
                if (removed == null) return false;
                string dir = Path.Combine(voiceDir, PackageDirectory, removed);
                if (!Directory.Exists(dir)) return false;
                if (File.Exists(Path.Combine(dir, RetiredMarkerFile))) return true;
                throw new IOException("Could not remove voice package: " + dir);
            }
        }

        static void CollectRetiredPackages(string packages, HashSet<string> keepIds)
        {
            if (keepIds == null || !Directory.Exists(packages)) return;
            try
            {
                foreach (string dir in Directory.EnumerateDirectories(packages))
                {
                    string id = Path.GetFileName(dir);
                    if (!IsPackageId(id) || keepIds.Contains(id) ||
                        (File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0) continue;
                    // The broker holds version.txt with no delete sharing while its DLL
                    // is loaded. Removing this file first prevents a reader from acquiring
                    // a new lease; if leased, mark retired.txt so the broker cleans it up
                    // once it releases its handle.
                    if (TryDeleteFile(Path.Combine(dir, VersionFile)))
                    {
                        TryDeleteDirectory(dir);
                    }
                    else
                    {
                        try { File.WriteAllText(Path.Combine(dir, RetiredMarkerFile), "1\n", Encoding.ASCII); }
                        catch (IOException) { }
                        catch (UnauthorizedAccessException) { }
                    }
                }
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        static void CollectLegacyAssets(string voiceDir)
        {
            // Legacy files were never verified; they are not executable in the new broker.
            if (!TryDeleteFile(Path.Combine(voiceDir, VersionFile))) return;
            TryDeleteFile(Path.Combine(voiceDir, ModelMarkerFile));
            foreach (var asset in SenseVoiceSpec.AllAssets)
                TryDeleteFile(Path.Combine(voiceDir, asset.Path));
            try
            {
                string senseVoice = Path.Combine(voiceDir, "sense-voice");
                if (Directory.Exists(senseVoice)) Directory.Delete(senseVoice, false);
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        static bool TryDeleteFile(string path)
        {
            try { File.Delete(path); return true; }
            catch (IOException) { return false; }
            catch (UnauthorizedAccessException) { return false; }
        }

        static void ExtractTarBz2(string archive, string targetDir, CancellationToken ct)
        {
            var psi = new ProcessStartInfo {
                FileName = Path.Combine(Environment.SystemDirectory, "tar.exe"),
                // Windows tar may narrow argv using the system code page.
                // Both names are ASCII and direct children of private staging.
                WorkingDirectory = Path.GetDirectoryName(archive),
                Arguments = "-xjf \"" + Path.GetFileName(archive) + "\" -C \"" + Path.GetFileName(targetDir) + "\"",
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardError = true
            };
            using (var proc = Process.Start(psi))
            using (ct.Register(() => { try { if (!proc.HasExited) proc.Kill(); } catch { } }))
            {
                string err = proc.StandardError.ReadToEnd();
                proc.WaitForExit();
                ct.ThrowIfCancellationRequested();
                if (proc.ExitCode != 0)
                    throw new IOException("tar failed (" + proc.ExitCode + "): " + err.Trim());
            }
        }

        static async Task DownloadFileAsync(
            string url, string destination, Action<int> onPercent, CancellationToken ct)
        {
            const int idleTimeoutMs = 30000;
            var req = (HttpWebRequest)WebRequest.Create(url);
            req.UserAgent = "Finput-Settings/1.0";
            req.AllowAutoRedirect = true;
            req.Timeout = idleTimeoutMs;
            req.ReadWriteTimeout = idleTimeoutMs;
            using (var timeoutCts = CancellationTokenSource.CreateLinkedTokenSource(ct))
            {
                timeoutCts.CancelAfter(idleTimeoutMs);
                try
                {
                    using (timeoutCts.Token.Register(req.Abort))
                    using (var resp = (HttpWebResponse)await req.GetResponseAsync().ConfigureAwait(false))
                    using (var stream = resp.GetResponseStream())
                    using (var file = new FileStream(destination, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                    {
                        long total = resp.ContentLength;
                        var buffer = new byte[65536];
                        long received = 0;
                        int lastPct = -1;
                        for (;;)
                        {
                            ct.ThrowIfCancellationRequested();
                            timeoutCts.CancelAfter(idleTimeoutMs);
                            int read = await stream.ReadAsync(buffer, 0, buffer.Length, timeoutCts.Token).ConfigureAwait(false);
                            if (read <= 0) break;
                            await file.WriteAsync(buffer, 0, read, ct).ConfigureAwait(false);
                            received += read;
                            if (total > 0 && onPercent != null)
                            {
                                int pct = (int)Math.Min(100, (received * 100L) / total);
                                if (pct != lastPct) { lastPct = pct; onPercent(pct); }
                            }
                        }
                    }
                }
                catch (OperationCanceledException)
                {
                    if (!ct.IsCancellationRequested && timeoutCts.IsCancellationRequested)
                        throw new TimeoutException("Voice asset download timed out.");
                    throw;
                }
                catch (WebException)
                {
                    ct.ThrowIfCancellationRequested();
                    if (timeoutCts.IsCancellationRequested)
                        throw new TimeoutException("Voice asset download timed out.");
                    throw;
                }
            }
        }

        static void TryDeleteDirectory(string path)
        {
            try { if (Directory.Exists(path)) Directory.Delete(path, true); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
    }
}
