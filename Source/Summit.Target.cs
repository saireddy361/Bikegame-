using UnrealBuildTool;
public class SummitTarget : TargetRules
{
    public SummitTarget(TargetInfo target) : base(target)
    {
        Type = TargetType.Game;
        DefaultBuildSettings = BuildSettingsVersion.Latest;
        ExtraModuleNames.Add("Summit");
    }
}
