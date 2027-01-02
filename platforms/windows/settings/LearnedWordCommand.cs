using System;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;

namespace Finput
{
    internal static class LearnedWordCommand
    {
        internal static void WithEngine(string profile, Action<Func<string, string, string>> action)
        {
            var type = Type.GetTypeFromCLSID(new Guid("14ef425a-bccd-4140-a304-1569ab7d28e1"), true);
            var broker = Activator.CreateInstance(type);
            try
            {
                action((lang, request) => (string)type.InvokeMember("[DispID=17]", BindingFlags.InvokeMethod,
                    null, broker, new object[] { profile, lang, request }));
            }
            finally { Marshal.FinalReleaseComObject(broker); }
        }

        internal static int Run(string[] args)
        {
            using (var output = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true })
            using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true })
            {
                try
                {
                    if (args.Length != 4 || (args[2] != "zh" && args[2] != "ja") ||
                        (args[3] != "list" && args[3] != "-"))
                        throw new ArgumentException("Invalid learned word command.");
                    string profile = Path.GetFullPath(args[1]);
                    string lang = args[2];
                    if (args[3] == "list")
                    {
                        WithEngine(profile, manage => {
                            string cursor = "";
                            do
                            {
                                string reply = manage(lang, "list\t" + cursor);
                                int newline = reply.IndexOf('\n');
                                string next = newline < 0 ? reply : reply.Substring(0, newline);
                                if (next.Length != 0 && (next.Length > 80 || String.CompareOrdinal(next, cursor) <= 0))
                                    throw new InvalidDataException("Invalid learned word list cursor.");
                                if (newline >= 0) output.WriteLine(reply.Substring(newline + 1));
                                cursor = next;
                            } while (cursor.Length != 0);
                        });
                    }
                    else
                    {
                        string request;
                        using (var input = new StreamReader(Console.OpenStandardInput(), Encoding.UTF8))
                            request = input.ReadToEnd();
                        if (!request.StartsWith("delete_batch\n", StringComparison.Ordinal))
                            throw new ArgumentException("Invalid learned word deletion request.");
                        WithEngine(profile, manage => output.WriteLine(manage(lang, request)));
                    }
                    return 0;
                }
                catch (Exception ex)
                {
                    error.WriteLine(ex.GetBaseException().Message);
                    return 1;
                }
            }
        }
    }
}
