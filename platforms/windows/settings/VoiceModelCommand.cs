using System;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace Finput
{
    // Headless companion to the shared Qt voice settings page.
    internal static class VoiceModelCommand
    {
        internal static int Run(string installDirectory, string[] args)
        {
            using (var output = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true })
            using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true })
            {
                try
                {
                    if (args.SequenceEqual(new[] { "--status-json" }))
                    {
                        var models = VoiceAssets.GetCatalog().Select(model => {
                            var status = VoiceAssets.GetModelStatus(installDirectory, model.Id);
                            return new {
                                id = model.Id, installed = status.Installed, active = status.Active,
                                download_mb = model.DownloadSizeMb, installed_mb = status.SizeMb
                            };
                        }).ToArray();
                        output.WriteLine(new JavaScriptSerializer().Serialize(new { models = models }));
                        return 0;
                    }
                    if (args.Length == 2 && args[0] == "--inspect-import")
                    {
                        foreach (var id in VoiceAssets.GetImportModelIds(args[1]))
                            output.WriteLine(id);
                        return 0;
                    }
                    if (args.Length == 5 && args[0] == "--import-dir" && args[2] == "--model" && args[4] == "--progress")
                    {
                        VoiceAssets.ImportFromFolder(args[1], installDirectory, args[3]);
                        return 0;
                    }
                    if (args.Length == 2 && args[0] == "--select")
                        return VoiceAssets.SelectModel(installDirectory, args[1]) ? 0 : 1;
                    if (args.Length == 2 && args[0] == "--delete" &&
                        VoiceAssets.GetCatalog().Any(model => model.Id == args[1]))
                    {
                        if (VoiceAssets.Remove(installDirectory, args[1]))
                            output.WriteLine("REMOVAL_PENDING");
                        return 0;
                    }
                    if ((args.Length == 3 || (args.Length == 4 && args[3] == "--force")) &&
                        args[0] == "--install" && args[2] == "--progress")
                    {
                        // Finput's Windows installer replaces a model only after validating its new package.
                        // Closing Qt's stdin pipe also cancels an unfinished download.
                        var cancellation = new CancellationTokenSource();
                        var cancelOnInput = new Thread(() => {
                            try
                            {
                                Console.In.ReadLine();
                                cancellation.Cancel();
                            }
                            catch (IOException) { cancellation.Cancel(); }
                        }) { IsBackground = true };
                        cancelOnInput.Start();
                        VoiceAssets.DownloadAndInstallAsync(installDirectory, args[1],
                            (percent, stage) => output.WriteLine("PROGRESS {0} {1}", stage, percent),
                            cancellation.Token).GetAwaiter().GetResult();
                        return 0;
                    }
                    throw new ArgumentException("Invalid voice model command.");
                }
                catch (OperationCanceledException) { return 130; }
                catch (Exception ex)
                {
                    error.WriteLine(ex.GetBaseException().Message);
                    return 1;
                }
            }
        }
    }
}
