using System.Runtime.InteropServices;

internal sealed class SetupText
{
    [DllImport("kernel32.dll")]
    static extern ushort GetUserDefaultUILanguage();

    internal static readonly SetupText System = new SetupText(GetUserDefaultUILanguage());
    readonly bool japanese;

    internal SetupText(ushort language)
    {
        japanese = (language & 0x3ff) == 0x11;
    }

    internal string Pick(string chinese, string japaneseText)
    {
        return japanese ? japaneseText : chinese;
    }
}
