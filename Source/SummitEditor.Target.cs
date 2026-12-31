using UnrealBuildTool;
public class SummitEditorTarget : TargetRules
{
    public SummitEditorTarget(TargetInfo target) : base(target)
    {
        Type = TargetType.Editor;
        DefaultBuildSettings = BuildSettingsVersion.Latest;
        ExtraModuleNames.Add("Summit");
    }
}
