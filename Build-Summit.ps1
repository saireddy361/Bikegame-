param(
    [string]$EngineRoot = $env:UE_ROOT,
    [string]$JavaHome = 'C:\Program Files\Java\jdk-21.0.10',
    [string]$Sdk = "$env:LOCALAPPDATA\Android\Sdk",
    [switch]$Preflight
)
$ErrorActionPreference = 'Stop'
function Require-File([string]$Path) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Missing $Path" }
}
function Invoke-SummitTool([string]$File, [string[]]$Arguments) {
    & $File @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$File failed with code $LASTEXITCODE" }
}
$env:JAVA_HOME = $JavaHome
$env:ANDROID_HOME = $Sdk
$env:ANDROID_SDK_ROOT = $Sdk
$env:NDKROOT = "$Sdk\ndk\27.2.12479018"
$env:NDK_ROOT = $env:NDKROOT
$tools = "$Sdk\build-tools\36.0.0"
$project = "$PSScriptRoot\Summit.uproject"
Require-File $project
$association = (Get-Content -Raw $project | ConvertFrom-Json).EngineAssociation
foreach ($file in @($project,"$JavaHome\bin\javac.exe","$Sdk\platforms\android-36\android.jar",
    "$tools\apksigner.bat","$tools\aapt.exe","$env:NDKROOT\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe")) {
    Require-File $file
}
Invoke-SummitTool "$JavaHome\bin\javac.exe" @('-version')
if (!$EngineRoot) {
    $manifest = "$env:ProgramData\Epic\UnrealEngineLauncher\LauncherInstalled.dat"
    if (Test-Path $manifest) {
        $EngineRoot = (Get-Content -Raw $manifest | ConvertFrom-Json).InstallationList |
            Where-Object AppName -eq "UE_$association" | Select-Object -First 1 -ExpandProperty InstallLocation
    }
    if (!$EngineRoot) { $EngineRoot = "$env:ProgramFiles\Epic Games\UE_$association" }
}
$engine = "$EngineRoot\Engine"
Require-File "$engine\Build\Build.version"
$version = Get-Content -Raw "$engine\Build\Build.version" | ConvertFrom-Json
if ("$($version.MajorVersion).$($version.MinorVersion)" -ne $association) { throw "Expected Unreal $association" }
$batch = "$engine\Build\BatchFiles"
foreach ($file in @("$batch\Build.bat","$batch\RunUAT.bat","$engine\Binaries\Win64\UnrealEditor-Cmd.exe")) {
    Require-File $file
}
if (!(Test-Path "$engine\Build\Android\Java")) { throw 'Missing Unreal Android platform files' }
if ($Preflight) { return }
$out = "$PSScriptRoot\Builds\$(Get-Date -Format yyyyMMdd-HHmmss)"
Push-Location $PSScriptRoot
try {
    Invoke-SummitTool "$batch\Build.bat" @('SummitEditor','Win64','Development',"-Project=$project",'-WaitMutex','-MaxParallelActions=3')
    Invoke-SummitTool "$batch\RunUAT.bat" @('BuildCookRun',"-project=$project",'-platform=Android',
        '-cookflavor=ASTC','-clientconfig=Development','-build','-cook','-stage','-pak','-package',
        '-archive',"-archivedirectory=$out",'-unattended','-utf8output')
    $apk = @(Get-ChildItem $out -Recurse -Filter '*.apk' | Where-Object Name -NotMatch 'Uninstall|AFS_')
    if ($apk.Count -ne 1) { throw "Expected one game APK in $out" }
    Invoke-SummitTool "$tools\apksigner.bat" @('verify','--verbose',$apk[0].FullName)
    $info = Invoke-SummitTool "$tools\aapt.exe" @('dump','badging',$apk[0].FullName)
    if (!($info -match "^package: name='com\.summitride\.sim'") -or !($info -match '^launchable-activity:')) {
        throw 'Unexpected Android package or missing launch activity'
    }
    Get-FileHash $apk[0].FullName
} finally { Pop-Location }

