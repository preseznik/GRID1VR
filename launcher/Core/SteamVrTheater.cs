// SteamVR shows a game that Steam starts on its theater screen ("Present Non-VR Applications on Theater
// Screen Upon Launch", under Dashboard in its settings). To Steam GRID is such a game, so that screen
// would open over the race. It is switched off while GRID runs in VR with SteamVR, through SteamVR's own
// interface; the session's journal knows of it, and it goes back with the rest.
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;

namespace GRID1VR;

// Folder: SteamVR's. Own: the player's settings name the switch, else it stands at SteamVR's default.
internal sealed partial record SteamVrTheater(string Folder, bool Own)
{
    public const string Label = "Present Non-VR Applications on Theater Screen Upon Launch";
    private const string Section = "dashboard", Key = "autoShowGameTheater";
    private static readonly TimeSpan Patience = TimeSpan.FromSeconds(8);
    // A SteamVR that is closing does not answer any more: as long it may take until it has closed.
    internal static TimeSpan Closing { get; set; } = TimeSpan.FromSeconds(15);

    // The switch in a SteamVR that runs. The tests have one of their own.
    internal interface ISwitch : IDisposable
    {
        bool On { get; set; }
        void Default(); // no choice of the player's
    }
    internal static Func<string, ISwitch> Connect { get; set; } = folder => new OpenVrSwitch(folder);
    internal static Func<bool> Running { get; set; } = SteamVrStart.Running;
    // The player's SteamVR settings, which SteamVR keeps in Steam's folder.
    internal static Func<string?> SettingsFile { get; set; } = () =>
        SteamLibrary.SteamClient() is { } client ? Path.Combine(Path.GetDirectoryName(client)!, "config", "steamvr.vrsettings") : null;

    [GeneratedRegex("(\"" + Key + "\"\\s*:\\s*)(true|false)")]
    private static partial Regex Entry();

    // What a session with this runtime has to switch off. Null: nothing, with a note if SteamVR does not say.
    public static SteamVrTheater? Find(string runtime, Action<string> note)
    {
        if (OpenXrRuntimes.SteamVrFolder(OpenXrRuntimes.EffectiveManifest(runtime)) is not { } folder || !Running()) return null;
        var on = false;
        if (Problem(() => Ask(folder, it => on = it.On)) is { } problem) note("SteamVR's theater screen for games stays as it is: " + problem);
        if (!on) return null;
        var own = true; // also when the settings cannot be read just now: it is on again then, too
        _ = Problem(() => own = Text() is { } text && Entry().IsMatch(text));
        return new(folder, own);
    }

    // Null when it is off, else why not.
    public string? Off() => Problem(() => Ask(Folder, it =>
    {
        it.On = false;
        if (it.On) throw new IOException("it stays on.");
    }));

    // As it was before the session: null, or why not. One that the player has switched on meanwhile stays on.
    public string? Back()
    {
        string? problem;
        for (var clock = Stopwatch.StartNew(); (problem = Problem(PutBack)) is not null && clock.Elapsed < Closing;) Thread.Sleep(500);
        return problem is null ? null : $"SteamVR's theater screen for games is still off: {problem} In SteamVR's settings it is under Dashboard: {Label}.";
    }

    private void PutBack()
    {
        if (Running())
            Ask(Folder, it =>
            {
                if (it.On) return;
                if (Own) it.On = true; else it.Default();
                if (!it.On) throw new IOException("it stays off.");
            });
        else if (Text() is { } text && Entry().Replace(text, "$1true") is var back && back != text)
            SessionJournal.WriteAtomically(SettingsFile()!, Encoding.Latin1.GetBytes(back));
    }

    // Byte for byte: only the switch's own word is ever changed in it.
    private static string? Text() => SettingsFile() is { } file && File.Exists(file) ? Encoding.Latin1.GetString(SessionJournal.Patiently(() => File.ReadAllBytes(file))) : null;

    // SteamVR may just be closing, and then does not answer.
    private static void Ask(string folder, Action<ISwitch> act)
    {
        var asked = Task.Run(() =>
        {
            using var it = Connect(folder);
            act(it);
        });
        if (!((IAsyncResult)asked).AsyncWaitHandle.WaitOne(Patience)) throw new IOException("SteamVR does not answer.");
        asked.GetAwaiter().GetResult();
    }

    private static string? Problem(Action act)
    {
        try { act(); return null; }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or DllNotFoundException or BadImageFormatException or EntryPointNotFoundException) { return error.Message; }
    }

    // OpenVR's settings, from SteamVR's own openvr_api.dll. As a background program: it never starts SteamVR.
    private sealed class OpenVrSwitch : ISwitch
    {
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate uint InitInternal(out int error, int kind);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate void ShutdownInternal();
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate nint GetGenericInterface([MarshalAs(UnmanagedType.LPStr)] string name, out int error);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] private delegate void SetBool([MarshalAs(UnmanagedType.LPStr)] string section, [MarshalAs(UnmanagedType.LPStr)] string key, [MarshalAs(UnmanagedType.I1)] bool value, out int error);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] [return: MarshalAs(UnmanagedType.I1)] private delegate bool GetBool([MarshalAs(UnmanagedType.LPStr)] string section, [MarshalAs(UnmanagedType.LPStr)] string key, out int error);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] private delegate void RemoveKeyInSection([MarshalAs(UnmanagedType.LPStr)] string section, [MarshalAs(UnmanagedType.LPStr)] string key, out int error);

        private const int Background = 3; // VRApplication_Background
        private nint library;
        private readonly ShutdownInternal? shutdown;
        private readonly SetBool set = null!;
        private readonly GetBool get = null!;
        private readonly RemoveKeyInSection remove = null!;

        public OpenVrSwitch(string folder)
        {
            library = NativeLibrary.Load(Path.Combine(folder, @"bin\win64\openvr_api.dll"));
            try
            {
                T Export<T>(string name) where T : Delegate => Marshal.GetDelegateForFunctionPointer<T>(NativeLibrary.GetExport(library, name));
                Export<InitInternal>("VR_InitInternal")(out var error, Background);
                if (error != 0) throw new IOException($"SteamVR does not answer (OpenVR error {error}).");
                shutdown = Export<ShutdownInternal>("VR_ShutdownInternal");
                var table = Export<GetGenericInterface>("VR_GetGenericInterface")("FnTable:IVRSettings_003", out error);
                if (error != 0 || table == 0) throw new IOException($"this SteamVR has other settings (OpenVR error {error}).");
                // IVRSettings_003's functions: 1 SetBool, 5 GetBool, 10 RemoveKeyInSection.
                T Function<T>(int index) where T : Delegate => Marshal.GetDelegateForFunctionPointer<T>(Marshal.ReadIntPtr(table, index * IntPtr.Size));
                (set, get, remove) = (Function<SetBool>(1), Function<GetBool>(5), Function<RemoveKeyInSection>(10));
            }
            catch { Dispose(); throw; }
        }

        private static void Check(int error) { if (error != 0) throw new IOException($"SteamVR refused (OpenVR settings error {error})."); }

        public bool On
        {
            get { var value = get(Section, Key, out var error); Check(error); return value; }
            set { set(Section, Key, value, out var error); Check(error); }
        }
        public void Default() { remove(Section, Key, out var error); Check(error); }

        // Lets go of SteamVR, which goes on.
        public void Dispose()
        {
            if (library == 0) return;
            shutdown?.Invoke();
            NativeLibrary.Free(library);
            library = 0;
        }
    }
}
