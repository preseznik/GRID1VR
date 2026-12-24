using System.Globalization;
using System.Windows;

namespace GRID1VR.Wpf;

// The picture in the headset: how sharp, how detailed, and what is left out of it.
internal sealed partial class GraphicsPage : SettingsPage
{
    private static readonly Choice[] qualities = [new("", "GRID's own"), .. GraphicsQuality.Presets.Select(p => new Choice(p.Id, p.Label))],
        mirrors = [new("1", "Left eye"), new("0", "Right eye"), new("2", "Both eyes"), new("3", "Nothing")];
    private string reason = "", reasonFor = "";

    public GraphicsPage(Shell shell)
    {
        InitializeComponent();
        Attach(shell);
        NearCm.Words = value => value >= 10 ? "GRID's own" : null;
        Bind(EyePercent, s => s.EyePercent, (s, v) => s.EyePercent = v);
        Bind(Quality, qualities, s => s.VrQuality, (s, v) => s.VrQuality = v);
        Bind(Msaa, DrivePage.Antialiasing, s => s.Msaa.ToString(CultureInfo.InvariantCulture), (s, v) => s.Msaa = int.Parse(v, CultureInfo.InvariantCulture));
        Bind(SharpVr, s => s.SharpVr, (s, v) => s.SharpVr = v);
        Bind(NoBloom, s => s.NoBloomVr, (s, v) => s.NoBloomVr = v);
        Bind(Detail, s => s.DetailAllAround, (s, v) => s.DetailAllAround = v);
        Bind(FovPercent, s => s.FovPercent, (s, v) => s.FovPercent = v);
        Bind(FovFullWidth, s => s.FovFullWidth, (s, v) => s.FovFullWidth = v);
        Bind(NearCm, s => s.NearCm, (s, v) => s.NearCm = v);
        Bind(Mirror, mirrors, s => s.Mirror.ToString(CultureInfo.InvariantCulture), (s, v) => s.Mirror = int.Parse(v, CultureInfo.InvariantCulture));
        Ui.Tip(Recommend, "Sets the resolution and quality from the frame rate of your last VR drive. Undo puts yours back.");
    }

    protected override void Draw(LauncherNow now)
    {
        var value = Value;
        Ui.Set(EyeText, SessionPanel.EyeSize(Shell.HeadsetSize, value) is { } size
            ? $"{size} pixels for each eye. 100% is what your headset asks for. Higher is sharper and slower."
            : "100% is what your headset asks for. Higher is sharper and slower. The size in pixels shows here after the first VR session.");
        Ui.Set(QualityText, GraphicsQuality.Find(value.VrQuality) is { } preset ? $"{preset.Note} For VR only: GRID's own settings come back when it closes."
            : "What is chosen in GRID's own options.");
        // The reason stands as long as the settings it speaks of.
        if (reasonFor != GraphicsQuality.Key(value)) reason = "";
        Ui.Show(RecommendText, reason);
        UndoRecommend.Visibility = Ui.Shown(Shell.Undo is { } undo && (undo.Quality, undo.EyePercent) != (value.VrQuality, value.EyePercent));
        QualitySection.Summary = $"{value.EyePercent}%, {qualities.FirstOrDefault(q => q.Id == value.VrQuality)?.Label ?? qualities[0].Label}";
        MirrorSection.Summary = mirrors.FirstOrDefault(m => m.Id == value.Mirror.ToString(CultureInfo.InvariantCulture))?.Label ?? "";
        ViewSection.Summary = value.FovPercent.ToString(CultureInfo.CurrentCulture) + "%" + (value is { FovFullWidth: true, FovPercent: < 100 } ? ", full width" : "");
    }

    private void RecommendClick(object sender, RoutedEventArgs e)
    {
        var value = Value;
        var advice = Recommendation.For(Shell.Report, value);
        if (advice.Changes) Shell.Undo = (value.VrQuality, value.EyePercent);
        Shell.Edit(s =>
        {
            if (advice.Changes) (s.VrQuality, s.EyePercent) = (advice.Quality, advice.EyePercent);
            (reason, reasonFor) = (advice.Reason, GraphicsQuality.Key(s));
        });
    }
    private void UndoClick(object sender, RoutedEventArgs e)
    {
        if (Shell.Undo is not { } undo) return;
        Shell.Undo = null;
        Shell.Edit(s => (s.VrQuality, s.EyePercent) = undo);
    }
}
