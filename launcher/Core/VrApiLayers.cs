using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace GRID1VR;

// An implicit OpenXR API layer (an add-on such as ReShade, OBS Mirror, OpenKneeboard, a capture or
// tracking tool) that the OpenXR loader puts into every 32-bit OpenXR program, GRID included.
// Its manifest names the environment variable that turns it off for one program.
internal sealed record VrApiLayer(string Name, string Description, string DisableVariable, string ManifestPath, bool Missing)
{
    // Layers other VR mods' players found to stop a session or break the picture in older D3D games.
    private static readonly string[] Troublesome =
        ["reshade", "obsmirror", "obs_mirror", "openkneeboard", "vrcapture", "xrneck", "fpsvr", "mbucchia_toolkit", "fholger", "ultraleap", "varjo_foveated", "quadviews"];

    public bool KnownTrouble => Troublesome.Any(word => Name.Contains(word, StringComparison.OrdinalIgnoreCase));

    public string DisplayName => Name switch
    {
        "XR_APILAYER_reshade" => "ReShade",
        "XR_APILAYER_NOVENDOR_OBSMirror" => "OpenXR OBS Mirror",
        _ => string.IsNullOrWhiteSpace(Description) ? Name : Description.Length > 44 ? Description[..42].TrimEnd() + "…" : Description,
    };

    // Never let a manifest set anything but a DISABLE_ variable.
    public static bool SafeVariable(string? value) => value is not null && Regex.IsMatch(value, @"\ADISABLE_[A-Za-z0-9_]{1,180}\z");
}

internal static class VrApiLayers
{
    private const string Key = @"SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit";

    // The enabled implicit layers a 32-bit program loads (the 32-bit registry view, machine and user).
    public static List<VrApiLayer> Installed32()
    {
        var layers = new List<VrApiLayer>();
        foreach (var hive in new[] { RegistryHive.LocalMachine, RegistryHive.CurrentUser })
        {
            try
            {
                using var root = RegistryKey.OpenBaseKey(hive, RegistryView.Registry32);
                using var key = root.OpenSubKey(Key);
                if (key is null) continue;
                foreach (var manifest in key.GetValueNames())
                {
                    if (key.GetValue(manifest) is not int enabled || enabled != 0) continue; // 0 = enabled
                    if (Read(manifest) is { } layer && layers.All(l => l.Name != layer.Name)) layers.Add(layer);
                }
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Security.SecurityException) { }
        }
        return layers;
    }

    private static VrApiLayer? Read(string manifest)
    {
        try
        {
            if (!File.Exists(manifest) || new FileInfo(manifest).Length > 64 * 1024) return null;
            using var document = JsonDocument.Parse(File.ReadAllText(manifest));
            if (!document.RootElement.TryGetProperty("api_layer", out var layer)) return null;
            string Get(string name) => layer.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String ? value.GetString() ?? "" : "";
            var name = Get("name");
            var disable = Get("disable_environment");
            if (name.Length == 0 || !VrApiLayer.SafeVariable(disable)) return null;
            var library = Get("library_path");
            var full = Path.IsPathRooted(library) ? library : Path.GetFullPath(Path.Combine(Path.GetDirectoryName(manifest)!, library));
            return new VrApiLayer(name, Get("description"), disable, manifest, !File.Exists(full));
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException or ArgumentException or NotSupportedException) { return null; }
    }

    // DISABLE_ variables for the layers the player turned off for GRID.
    public static Dictionary<string, string> Environment(IEnumerable<string> turnedOff)
    {
        var off = turnedOff.ToHashSet(StringComparer.Ordinal);
        return Installed32().Where(layer => off.Contains(layer.Name)).ToDictionary(layer => layer.DisableVariable, _ => "1");
    }
}
