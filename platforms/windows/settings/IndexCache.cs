using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Threading.Tasks;

namespace Finput
{
    // The settings window shows a localized message for this case.
    internal sealed class IncompleteException : IOException
    {
        internal IncompleteException(string message) : base(message) { }
    }

    internal sealed class DeploymentBusyException : IOException
    {
        internal DeploymentBusyException() : base("Finput has an active composition.") { }
    }

    internal static class IndexCache
    {
        const string Record = "finput-index-v2.sha256", OptionsFile = "finput_options.yaml";
        static readonly string[] Required = {
            "default.yaml", "finput_ja.schema.yaml", "finput_zh.schema.yaml",
            "finput_ja.prism.bin", "finput_zh.prism.bin", "finput_japanese.table.bin",
            "finput_japanese.reverse.bin", "finput_zh.table.bin", "finput_zh.reverse.bin"
        };

        static string Digest(string root, IEnumerable<string> files)
        {
            return DigestFiles(root, files, null);
        }

        // A config-only deployment replaces schema YAML, never dictionary
        // binaries. Keep those files open without write/delete sharing between
        // the two manifests. No timestamp-only trust or cross-deploy cache.
        sealed class VerifiedBinaries : IDisposable
        {
            readonly Dictionary<string, string> hashes = new Dictionary<string, string>(StringComparer.Ordinal);
            readonly List<FileStream> streams = new List<FileStream>();

            public string Hash(string path)
            {
                string hash;
                lock (streams) if (hashes.TryGetValue(path, out hash)) return hash;
                var stream = File.OpenRead(path);
                lock (streams) streams.Add(stream);
                using (var sha = SHA256.Create())
                    hash = Convert.ToBase64String(sha.ComputeHash(stream));
                lock (streams) hashes[path] = hash;
                return hash;
            }

            public void Dispose()
            {
                foreach (var stream in streams) stream.Dispose();
                streams.Clear();
                hashes.Clear();
            }
        }

        static string DigestFiles(string root, IEnumerable<string> files, VerifiedBinaries binaries)
        {
            var paths = files.OrderBy(p => p, StringComparer.Ordinal).ToArray();
            var hashes = new string[paths.Length];
            // Hash independent files in parallel, preserving the v2 manifest order.
            // Bound concurrency so a deployment does not occupy every core.
            Parallel.For(0, paths.Length, new ParallelOptions { MaxDegreeOfParallelism = 4 }, i => {
                if (binaries != null && paths[i].EndsWith(".bin", StringComparison.OrdinalIgnoreCase) &&
                    Required.Contains(Path.GetFileName(paths[i])) && Path.GetDirectoryName(paths[i]) == root) {
                    hashes[i] = binaries.Hash(paths[i]);
                    return;
                }
                using (var sha = SHA256.Create())
                using (var stream = File.OpenRead(paths[i]))
                    hashes[i] = Convert.ToBase64String(sha.ComputeHash(stream));
            });
            var manifest = new StringBuilder();
            for (int i = 0; i < paths.Length; ++i)
                manifest.Append(paths[i].Substring(root.Length + 1)).Append('\0').AppendLine(hashes[i]);
            using (var sha = SHA256.Create())
                return Convert.ToBase64String(sha.ComputeHash(Encoding.UTF8.GetBytes(manifest.ToString())));
        }

        static bool IsLink(FileSystemInfo item)
        {
            var attributes = item.Attributes;
            return attributes != (FileAttributes)(-1) && (attributes & FileAttributes.ReparsePoint) != 0;
        }

        static IEnumerable<string> Files(DirectoryInfo directory)
        {
            foreach (var item in directory.EnumerateFileSystemInfos())
            {
                if (IsLink(item)) continue;
                var child = item as DirectoryInfo;
                if (child == null) yield return item.FullName;
                else foreach (var file in Files(child)) yield return file;
            }
        }

        static bool IsYaml(string path)
        {
            return path.EndsWith(".yaml", StringComparison.OrdinalIgnoreCase);
        }

        static bool IsRuntimeOnlyDataFile(string name, bool inDataLua)
        {
            if (inDataLua)
                return name.EndsWith(".lua", StringComparison.OrdinalIgnoreCase);
            return name.EndsWith(".safetensors", StringComparison.OrdinalIgnoreCase) ||
                name.EndsWith(".bin", StringComparison.OrdinalIgnoreCase) ||
                name.EndsWith(".tsv", StringComparison.OrdinalIgnoreCase) ||
                name.EndsWith(".txt", StringComparison.OrdinalIgnoreCase);
        }

        static bool CollectInputs(DirectoryInfo directory, List<string> files, bool allFiles,
            bool profileRoot = false, bool dataRoot = false, bool inDataLua = false)
        {
            // A linked input could contain an active include or Lua module.
            // Do not follow it or certify a cache that omits its contents.
            if (IsLink(directory)) return false;
            foreach (var item in directory.EnumerateFileSystemInfos())
            {
                string name = item.Name.ToLowerInvariant();
                var child = item as DirectoryInfo;
                if (child != null)
                {
                    if (profileRoot && (name == "build" || name == "sync" ||
                        name.EndsWith(".userdb", StringComparison.Ordinal))) continue;
                    bool childDataLua = (dataRoot && name == "lua") || inDataLua;
                    if (!CollectInputs(child, files, allFiles || (profileRoot && name == "lua"),
                        profileRoot: false, dataRoot: false, inDataLua: childDataLua)) return false;
                }
                else if (allFiles || (profileRoot && name == "rime.lua") ||
                    (IsYaml(name) && (!profileRoot || (name != OptionsFile &&
                        name != "user.yaml" && name != "installation.yaml"))))
                {
                    if (IsLink(item)) return false;
                    if ((dataRoot || inDataLua) && IsRuntimeOnlyDataFile(name, inDataLua)) continue;
                    files.Add(item.FullName);
                }
            }
            return true;
        }

        static string SnapshotMetadata(string root, IEnumerable<string> files)
        {
            var sb = new StringBuilder();
            foreach (var path in files.OrderBy(p => p, StringComparer.Ordinal))
            {
                var info = new FileInfo(path);
                if (!info.Exists || IsLink(info)) return null;
                sb.Append(path.Substring(root.Length + 1)).Append('\0')
                  .Append(info.Length).Append('\0')
                  .Append(info.LastWriteTimeUtc.Ticks).Append('\n');
            }
            return sb.ToString();
        }

        static bool CollectAllInputFiles(string profile, out List<string> files)
        {
            files = null;
            var home = Path.GetDirectoryName(profile);
            var runtime = new FileInfo(Path.Combine(home, "rime.dll"));
            if (IsLink(runtime)) return false;
            var list = new List<string> { runtime.FullName };
            if (!CollectInputs(new DirectoryInfo(Path.Combine(home, "data")), list, allFiles: true, dataRoot: true) ||
                !CollectInputs(new DirectoryInfo(profile), list, allFiles: false, profileRoot: true)) return false;
            files = list;
            return true;
        }

        static string Inputs(string profile, out string metaSnapshot)
        {
            metaSnapshot = null;
            List<string> files;
            if (!CollectAllInputFiles(profile, out files)) return null;
            var home = Path.GetDirectoryName(profile);
            metaSnapshot = SnapshotMetadata(home, files);
            return metaSnapshot == null ? null : Digest(home, files);
        }

        static string Inputs(string profile)
        {
            string ignored;
            return Inputs(profile, out ignored);
        }

        static string Outputs(string profile)
        {
            return OutputDigest(profile, null);
        }

        static string OutputDigest(string profile, VerifiedBinaries binaries)
        {
            var dir = new DirectoryInfo(Path.Combine(profile, "build"));
            if (!dir.Exists || IsLink(dir)) return null;
            foreach (var name in Required)
            {
                var file = new FileInfo(Path.Combine(dir.FullName, name));
                if (!file.Exists || IsLink(file) || file.Length == 0) return null;
            }
            return DigestFiles(dir.FullName, Files(dir), binaries);
        }

        static string Options(string profile)
        {
            var file = new FileInfo(Path.Combine(profile, OptionsFile));
            if (IsLink(file)) return null;
            return Digest(profile, file.Exists ? new[] { file.FullName } : new string[0]);
        }

        internal static void Deploy(string profile, string broker, bool initialize, bool allowReuse,
            bool full = true, Action beforeStart = null)
        {
            using (var binaries = full || initialize ? null : new VerifiedBinaries())
                DeployCore(profile, broker, initialize, allowReuse, full, beforeStart, binaries);
        }

        static void DeployCore(string profile, string broker, bool initialize, bool allowReuse,
            bool full, Action beforeStart, VerifiedBinaries binaries)
        {
            var record = Path.Combine(profile, Record);
            bool linkedProfile = IsLink(new DirectoryInfo(profile));
            string inputMeta = null;
            var inputs = linkedProfile ? null : Inputs(profile, out inputMeta);
            var options = inputs == null ? null : Options(profile);
            bool verifiable = inputs != null && options != null;
            var saved = verifiable && File.Exists(record) ? File.ReadAllLines(record) : new string[0];
            bool needPreVerify = allowReuse || !full;
            bool verified = needPreVerify && verifiable && saved.Length == 3 && saved[0] == inputs &&
                saved[2] == OutputDigest(profile, binaries);
            if (allowReuse && verified && saved[1] == options && !Profile.HasPendingDeployment(profile)) return;

            // Only finput_options.yaml may differ for a configuration-only deploy.
            if (!full && !verified) {
                full = true;
                if (binaries != null) binaries.Dispose();
                binaries = null;
            }
            var args = initialize ? "--initialize" : full ? "--apply" : "--apply-config";
            // The process waits for a separate COM server. Killing it would not
            // cancel that server's work. This is the last safe cancellation point.
            if (beforeStart != null) beforeStart();
            if (!linkedProfile) File.Delete(record);
            using (var process = Process.Start(new ProcessStartInfo(broker, args) { UseShellExecute = false, CreateNoWindow = true }))
            {
                process.WaitForExit();
                if (!initialize && process.ExitCode == 4)
                {
                    // The server rejected the rebuild before changing anything.
                    // Restore a still-valid cache record even when full=true skipped pre-verification.
                    bool restore = verified ||
                        (verifiable && saved.Length == 3 && saved[0] == inputs && saved[2] == Outputs(profile));
                    if (restore) Profile.Write(profile, Record, String.Join("\n", saved));
                    throw new DeploymentBusyException();
                }
                if (process.ExitCode != 0) throw new IOException("Broker " + args + " (" + process.ExitCode + ")");
            }
            // Rime can deploy into a linked profile, but the cache must not
            // read or change files reached through that link.
            if (linkedProfile || IsLink(new DirectoryInfo(profile))) return;
            var outputs = OutputDigest(profile, binaries);
            if (outputs == null) throw new IncompleteException("Finput index files are incomplete.");
            if (verifiable)
            {
                List<string> afterFiles;
                bool inputsStable = CollectAllInputFiles(profile, out afterFiles) &&
                    SnapshotMetadata(Path.GetDirectoryName(profile), afterFiles) == inputMeta;
                if (!inputsStable)
                    inputsStable = inputs == Inputs(profile);
                if (inputsStable && options == Options(profile))
                    Profile.Write(profile, Record, inputs + "\n" + options + "\n" + outputs);
            }
            if (allowReuse || initialize)
                Profile.ClearPendingDeployment(profile);
        }
    }
}
