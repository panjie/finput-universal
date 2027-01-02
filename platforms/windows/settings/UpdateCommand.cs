using System;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace Finput
{
    internal static class UpdateCommand
    {
        sealed class ProgressOutput : IProgress<UpdateProgress>
        {
            readonly TextWriter writer;
            internal ProgressOutput(TextWriter writer) { this.writer = writer; }
            public void Report(UpdateProgress progress)
            {
                writer.WriteLine("PROGRESS {0} {1} {2} {3}", progress.Phase, progress.Percentage,
                    progress.CompletedBytes, progress.TotalBytes);
            }
        }

        internal static int Run(string installDir, string[] args)
        {
            using (var output = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true })
            using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true }) {
                try {
                    if (args.Length == 2 && args[0] == "check" && args[1] == "--json") {
                        var check = Check(installDir, CancellationToken.None);
                        output.WriteLine(new JavaScriptSerializer().Serialize(new {
                            has_update = check.HasUpdate,
                            can_self_update = check.HasUpdate && !check.RequiresFullInstaller,
                            current_version = check.CurrentVersion,
                            latest_version = check.LatestVersion,
                            release_notes = check.ReleaseNotes,
                            release_url = check.RequiresFullInstaller ? check.FullInstallerUrl : check.ReleasePageUrl,
                            asset_name = "Finput",
                            asset_size = check.TotalDownloadBytes
                        }));
                        return 0;
                    }
                    int parent;
                    if (args.Length == 4 && args[0] == "stage" && args[1] == "--progress" &&
                        args[2] == "--parent" && Int32.TryParse(args[3], out parent) && parent > 0) {
                        var cancellation = new CancellationTokenSource();
                        new Thread(() => {
                            try { Console.In.ReadLine(); }
                            catch (IOException) { }
                            cancellation.Cancel();
                        }) { IsBackground = true }.Start();

                        var check = Check(installDir, cancellation.Token);
                        var prepared = UpdateService.DownloadAndStageUpdate(installDir, check,
                            new ProgressOutput(output), cancellation.Token, parentPidOverride: parent);
                        try {
                            CopyUi(Path.Combine(installDir, "qt-ui"), Path.Combine(prepared.PlanDir, "qt-ui"), cancellation.Token);
                            cancellation.Token.ThrowIfCancellationRequested();
                            output.WriteLine("PROGRESS ready " + prepared.PlanDir);
                        } catch {
                            UpdateService.TryDeleteDirectory(prepared.PlanDir);
                            throw;
                        }
                        return 0;
                    }
                    throw new ArgumentException("Invalid update command.");
                } catch (OperationCanceledException) { return 130; }
                catch (Exception ex) {
                    error.WriteLine(ex.GetBaseException().Message);
                    return 1;
                }
            }
        }

        static UpdateCheckResult Check(string installDir, CancellationToken token)
        {
            System.Net.ServicePointManager.SecurityProtocol |= System.Net.SecurityProtocolType.Tls12;
            return UpdateService.CheckForUpdate(installDir, UpdateService.CurrentVersion, token);
        }

        static void CopyUi(string source, string destination, CancellationToken token)
        {
            Directory.CreateDirectory(destination);
            foreach (string name in new[] { "finput-settings.exe", "qt.conf" }) {
                token.ThrowIfCancellationRequested();
                File.Copy(Path.Combine(source, name), Path.Combine(destination, name));
            }
            foreach (string file in Directory.GetFiles(source, "*.dll")) {
                token.ThrowIfCancellationRequested();
                File.Copy(file, Path.Combine(destination, Path.GetFileName(file)));
            }
            Directory.CreateDirectory(Path.Combine(destination, "platforms"));
            File.Copy(Path.Combine(source, "platforms", "qwindows.dll"),
                Path.Combine(destination, "platforms", "qwindows.dll"));
        }
    }
}
