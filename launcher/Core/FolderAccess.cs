using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Principal;

namespace GRID1VR;

// GRID's own setup puts it into Program Files, where Windows lets no program add files (Steam opens its folder there to
// everyone). The renderer has to be beside grid.exe while GRID runs, so the player can open that one folder to their
// Windows account, once.
internal static class FolderAccess
{
    // Whether this program may add files to the folder. Nothing is written to find out.
    public static bool CanAdd(string folder)
    {
        using var handle = GameInstall.CreateFileW(folder, 0x2 /* add file */, FileShare.ReadWrite | FileShare.Delete, 0, FileMode.Open, 0x02000000 /* backup semantics: folders too */, 0);
        return !handle.IsInvalid || Marshal.GetLastPInvokeError() != 5 /* access denied */;
    }

    // Has Windows ask the player and open the folder; the folders in it stay as they are. A line when it did not work.
    public static string? Open(string folder)
    {
        try
        {
            using (var tool = Process.Start(Tool(folder, ask: true))) tool?.WaitForExit();
            return CanAdd(folder) ? null : "Windows still lets GRID 1 VR add nothing to GRID's folder. If Controlled folder access is on in Windows Security, allow GRID1VR.exe there.";
        }
        catch (Win32Exception error) { return error.NativeErrorCode == 1223 /* the player said no */ ? "Nothing was changed." : "The folder could not be opened: " + error.Message; }
    }

    // Windows' own tool for this.
    internal static ProcessStartInfo Tool(string folder, bool ask) =>
        new(Path.Combine(Environment.SystemDirectory, "icacls.exe"), $"\"{folder.TrimEnd('\\')}\" /grant \"*{WindowsIdentity.GetCurrent().User}:(OI)(M)\"")
        {
            UseShellExecute = ask, Verb = ask ? "runas" : "", CreateNoWindow = true, WindowStyle = ProcessWindowStyle.Hidden,
        };
}
