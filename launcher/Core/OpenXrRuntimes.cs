// OpenXR runtime choice (from rFactor1VR): Default uses this PC's 32-bit OpenXR runtime; VDXR and
// SteamVR pick that runtime for the session only, as XR_RUNTIME_JSON in the game's environment. The
// system default is never changed. With Default, an XR_RUNTIME_JSON already in the launcher's
// environment (developer runs on xr-sim) is passed on unchanged.
using System.Text.Json;
using Microsoft.Win32;

namespace GRID1VR;

internal static class OpenXrRuntimes
{
    public const string Default = "Default", Vdxr = "VDXR", SteamVr = "SteamVR", Oculus = "Oculus", Other = "Other";
    public static readonly string[] Choices = [Default, Vdxr, SteamVr, Oculus, Other];
    public const string DefaultLabel = "OpenXR (system default)";
    public static bool Valid(string choice) => Choices.Contains(choice);

    // The manifest (.json) the Other choice uses, chosen in the launcher.
    public static string? OtherManifest { get; set; }

    public static string Label(string choice) => choice switch
    {
        Default => DefaultLabel,
        Oculus => "Meta Quest Link (Oculus)",
        Other => "Other OpenXR runtime (.json)",
        _ => choice,
    };

    // The manifest a choice uses, or null for Default (the loader then finds the system runtime).
    public static string? Manifest(string choice, bool x64 = false) => choice switch
    {
        Vdxr => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Virtual Desktop Streamer", "OpenXR",
            x64 ? "virtualdesktop-openxr.json" : "virtualdesktop-openxr-32.json"),
        SteamVr => SteamLibrary.SteamLibraries().Select(root => Path.Combine(root, "steamapps", "common", "SteamVR"))
                       .Concat(RegisteredSteamVr(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "openvr", "openvrpaths.vrpath")))
                       .Select(folder => Path.Combine(folder, x64 ? "steamxr_win64.json" : "steamxr_win32.json")).FirstOrDefault(File.Exists),
        Oculus => OculusManifest(x64),
        Other => string.IsNullOrWhiteSpace(OtherManifest) ? null : OtherManifest,
        _ => null,
    };

    // The folders SteamVR has registered itself in: it is there too when Windows still names an older Steam folder.
    internal static IReadOnlyList<string> RegisteredSteamVr(string file)
    {
        try
        {
            if (!File.Exists(file) || new FileInfo(file).Length > 65536) return [];
            using var document = JsonDocument.Parse(File.ReadAllText(file));
            return document.RootElement.ValueKind == JsonValueKind.Object && document.RootElement.TryGetProperty("runtime", out var folders) && folders.ValueKind == JsonValueKind.Array
                ? [.. folders.EnumerateArray().Where(f => f.ValueKind == JsonValueKind.String).Select(f => f.GetString()!).Where(Path.IsPathFullyQualified)] : [];
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException) { return []; }
    }

    // Meta's runtime: the Meta Horizon Link app installs it under Program Files\Meta Horizon (the
    // older Oculus app under Program Files\Oculus), on another drive too; the OpenXR runtimes
    // registered on this PC (AvailableRuntimes, and the default) name where it is.
    public static string? OculusManifest(bool x64 = false)
    {
        var file = x64 ? "oculus_openxr_64.json" : "oculus_openxr_32.json";
        var programFiles = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        var candidates = new List<string>
        {
            Path.Combine(programFiles, "Meta Horizon", "Support", "oculus-runtime", file),
            Path.Combine(programFiles, "Oculus", "Support", "oculus-runtime", file),
        };
        candidates.AddRange(RegisteredManifests(x64));
        if (SystemManifest(x64) is { } active) candidates.Add(active);
        candidates.AddRange(RegisteredManifests(!x64).Select(other => Path.Combine(Path.GetDirectoryName(other) ?? "", file)));
        var found = candidates.Where(path => string.Equals(Path.GetFileName(path), file, StringComparison.OrdinalIgnoreCase)).FirstOrDefault(File.Exists);
        return found ?? candidates[0];
    }

    // The runtime manifests registered under SOFTWARE\Khronos\OpenXR\1\AvailableRuntimes (32- or 64-bit view).
    private static IEnumerable<string> RegisteredManifests(bool x64)
    {
        try
        {
            using var registry = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, x64 ? RegistryView.Registry64 : RegistryView.Registry32);
            using var key = registry.OpenSubKey(@"SOFTWARE\Khronos\OpenXR\1\AvailableRuntimes");
            return key?.GetValueNames().Where(name => name.Length > 0).Select(name => Environment.ExpandEnvironmentVariables(name.Trim())).ToList() ?? [];
        }
        catch (Exception error) when (error is System.Security.SecurityException or UnauthorizedAccessException or IOException) { return []; }
    }

    public static string? SystemManifest(bool x64 = false)
    {
        try
        {
            using var registry = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, x64 ? RegistryView.Registry64 : RegistryView.Registry32);
            using var key = registry.OpenSubKey(@"SOFTWARE\Khronos\OpenXR\1");
            return key?.GetValue("ActiveRuntime") is string path ? Environment.ExpandEnvironmentVariables(path.Trim()) : null;
        }
        catch (Exception error) when (error is System.Security.SecurityException or UnauthorizedAccessException or IOException) { return null; }
    }

    // The manifest the game loads for a choice: Default's is an inherited XR_RUNTIME_JSON, else this PC's runtime.
    public static string? EffectiveManifest(string choice, bool x64 = false) =>
        choice == Default ? Environment.GetEnvironmentVariable("XR_RUNTIME_JSON") is { Length: > 0 } inherited ? inherited : SystemManifest(x64) : Manifest(choice, x64);

    // SteamVR's folder when a manifest is SteamVR's (steamxr_win32.json and steamxr_win64.json, in its
    // folder, or one that says VALVE_runtime_is_steamvr), else null.
    public static string? SteamVrFolder(string? manifest)
    {
        if (manifest is null || !File.Exists(manifest)) return null;
        var steamVr = Path.GetFileName(manifest).StartsWith("steamxr_", StringComparison.OrdinalIgnoreCase);
        if (!steamVr)
        {
            try
            {
                if (new FileInfo(manifest).Length > 65536) return null;
                using var document = JsonDocument.Parse(File.ReadAllText(manifest));
                steamVr = document.RootElement.TryGetProperty("runtime", out var runtime) &&
                    runtime.TryGetProperty("VALVE_runtime_is_steamvr", out var flag) && flag.ValueKind == JsonValueKind.True;
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException) { return null; }
        }
        return steamVr ? Path.GetDirectoryName(Path.GetFullPath(manifest)) : null;
    }

    // Why a choice cannot be used, or null when it can.
    public static string? Problem(string choice, bool x64 = false)
    {
        if (!Valid(choice)) return "Choose OpenXR (system default), VDXR or SteamVR as the VR runtime.";
        var bits = x64 ? 64 : 32;
        var manifest = EffectiveManifest(choice, x64);
        if (choice == Other && manifest is null) return "Choose the OpenXR runtime's .json manifest for Other OpenXR runtime.";
        if (choice == Default && manifest is null)
            return $"No {bits}-bit OpenXR runtime is set as this PC's default. Install or start your headset's PC software (Meta Quest Link, SteamVR or Virtual Desktop), or choose VDXR or SteamVR.";
        if (manifest is null || !File.Exists(manifest))
            return choice switch
            {
                Vdxr => $"Virtual Desktop Streamer's {bits}-bit OpenXR runtime was not found. Install Virtual Desktop Streamer or choose another VR runtime.",
                SteamVr => "SteamVR was not found. Install it from Steam, or choose another VR runtime.",
                Oculus => $"The Meta Quest Link (Oculus) {bits}-bit OpenXR runtime was not found ({manifest}). Install the Meta Horizon Link PC app or choose another VR runtime.",
                Other => $"The OpenXR runtime manifest was not found: {manifest}",
                _ => $"The default {bits}-bit OpenXR runtime manifest is missing at {manifest}.",
            };
        try
        {
            var file = new FileInfo(manifest);
            if (file.Length > 65536 || file.Attributes.HasFlag(FileAttributes.ReparsePoint)) return $"The {Label(choice)} runtime manifest is not usable: {manifest}";
            using var document = JsonDocument.Parse(File.ReadAllText(manifest));
            var library = document.RootElement.GetProperty("runtime").GetProperty("library_path").GetString() ?? "";
            if (!Path.IsPathRooted(library)) library = Path.Combine(file.DirectoryName!, library);
            if (!File.Exists(library)) return $"The {Label(choice)} runtime is incomplete; its library is missing: {library}";
            if (Machine(library) is { } machine && machine != (x64 ? (ushort)0x8664 : (ushort)0x14C))
                return $"{library} is not a {bits}-bit OpenXR runtime. GRID is a {bits}-bit game and needs the runtime's {bits}-bit manifest.";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException or KeyNotFoundException or InvalidOperationException)
        { return $"The {Label(choice)} runtime manifest could not be read: {error.Message}"; }
        return null;
    }

    // The PE machine type of a DLL (0x14C x86, 0x8664 x64), or null when it cannot be read.
    private static ushort? Machine(string library)
    {
        try
        {
            using var reader = new BinaryReader(File.OpenRead(library));
            if (reader.ReadUInt16() != 0x5A4D) return null;
            reader.BaseStream.Position = 0x3C;
            reader.BaseStream.Position = reader.ReadInt32();
            return reader.ReadUInt32() == 0x4550 ? reader.ReadUInt16() : null;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or ArgumentException) { return null; }
    }

    public static string Describe(string choice, bool x64 = false)
    {
        var text = choice switch
        {
            Default when Environment.GetEnvironmentVariable("XR_RUNTIME_JSON") is { Length: > 0 } inherited => $"XR_RUNTIME_JSON from the launcher's environment: {inherited}",
            Default => SystemManifest(x64) is { } system ? $"This PC's {(x64 ? 64 : 32)}-bit OpenXR runtime: {system}" : $"No {(x64 ? 64 : 32)}-bit OpenXR runtime is set as this PC's default.",
            _ => Problem(choice, x64) is { } problem ? problem : $"{Label(choice)}: {Manifest(choice, x64)}",
        };
        return !x64 && Problem(choice, x64) is null && IsMeta32(EffectiveManifest(choice, x64)) ? text + "\n" + Meta32Note : text;
    }

    // Meta's 32-bit OpenXR runtime (Meta Horizon Link 210) has closed 32-bit games while it starts the VR
    // session, inside its own RuntimeIPCServiceClient_32.dll, before GRID 1 VR draws anything.
    public const string Meta32Note = "Meta's 32-bit OpenXR runtime (Meta Horizon Link) has been seen to close 32-bit games as VR starts. "
        + "If that happens, choose SteamVR: it runs the headset over Quest Link or Air Link too.";

    public static bool IsMeta32(string? manifest) =>
        manifest is not null && string.Equals(Path.GetFileName(manifest), "oculus_openxr_32.json", StringComparison.OrdinalIgnoreCase);

    // The XR_RUNTIME_JSON the game gets for a choice; null for this PC's own default runtime.
    public static string? EnvironmentManifest(string choice) =>
        choice != Default ? Manifest(choice) : Environment.GetEnvironmentVariable("XR_RUNTIME_JSON") is { Length: > 0 } inherited ? inherited : null;
}
