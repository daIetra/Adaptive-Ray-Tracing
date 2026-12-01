#requires -Version 7.2
param(
    [Parameter(Mandatory)][string]$BinaryDir,
    [Parameter(Mandatory)][string]$Output,
    [string]$MsBuild,
    [string]$Toolset = 'v145',
    [string]$VCToolsVersion = '14.50.35717',
    [string]$VulkanHeaders,
    [string]$GeneratedHeaders
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot/../../../..").Path
$workspace = Split-Path -Parent $repo
if (!$VulkanHeaders) { $VulkanHeaders = Join-Path $workspace 'Vulkan-Headers/include' }
if (!$GeneratedHeaders) { $GeneratedHeaders = Join-Path $workspace 'cauldron-deps/include' }
$vk = (Resolve-Path -LiteralPath $VulkanHeaders).Path
$generated = (Resolve-Path -LiteralPath $GeneratedHeaders).Path
if (!$MsBuild) {
    $locator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $MsBuild = & $locator -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild\Current\Bin\amd64\MSBuild.exe' |
        Select-Object -First 1
}
if (!$MsBuild) { throw 'MSBuild x64 was not found. Pass -MsBuild.' }
$bin = (Resolve-Path -LiteralPath $BinaryDir).Path
$relative = [IO.Path]::GetRelativePath($PSScriptRoot, $bin)
if ($relative -notmatch '^x64[\\/][a-zA-Z0-9_-]+$') { throw 'Use an existing Vulkan x64 output directory under this sample.' }
$null = New-Item -ItemType Directory -Force -Path $Output
$log = Join-Path $Output 'Build.log'
$prior = $env:CL
try {
    $env:CL = "$prior /I`"$vk`" /I`"$generated`""
    $sln = Join-Path $PSScriptRoot 'FidelityFX_FSR_2022.sln'
    $flags = @('/m:4','/nologo','/v:minimal','/p:Configuration=Release','/p:Platform=x64',
        "/p:PlatformToolset=$Toolset", "/p:VCToolsVersion=$VCToolsVersion")
    # The sample links the framework library from the configuration directory even when staging elsewhere.
    & $MsBuild $sln /t:Cauldron @flags /p:RunPostBuildEvent=Never *> $log
    if ($LASTEXITCODE) {
        Get-Content -LiteralPath $log -Tail 16 | Write-Host
        throw "Cauldron framework build failed. See $log"
    }
    & $MsBuild $sln @flags "/p:OutDir=$relative\" *>> $log
    if ($LASTEXITCODE) {
        Get-Content -LiteralPath $log -Tail 16 | Write-Host
        throw "MSBuild failed. See $log"
    }
    "build completed log=$log"
} finally {
    $env:CL = $prior
}
