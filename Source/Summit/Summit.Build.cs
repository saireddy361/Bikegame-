using UnrealBuildTool;
public class Summit : ModuleRules
{
    public Summit(ReadOnlyTargetRules target) : base(target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[]{"Core","CoreUObject","Engine","InputCore","UMG","ProceduralMeshComponent","ControlRig","MetasoundEngine"});
        if(target.Platform == UnrealTargetPlatform.Android)
        {
            PrivateDependencyModuleNames.Add("Launch");
            AdditionalPropertiesForReceipt.Add("AndroidPlugin", System.IO.Path.Combine(ModuleDirectory,"Ride_UPL.xml"));
        }
    }
}
