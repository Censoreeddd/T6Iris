[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Unlinker,
    [Parameter(Mandatory)][string]$Blender,
    [Parameter(Mandatory)][string]$MapZone,
    [Parameter(Mandatory)][string]$Take,
    [Parameter(Mandatory)][string]$WorkDirectory,
    [string[]]$AssetZone = @(),
    [string]$MapCache,
    [ValidateSet('CYCLES', 'OCTANE')][string]$Renderer = 'CYCLES'
)

$ErrorActionPreference = 'Stop'
$Unlinker = (Resolve-Path -LiteralPath $Unlinker).Path
$Blender = (Resolve-Path -LiteralPath $Blender).Path
$MapZone = (Resolve-Path -LiteralPath $MapZone).Path
$Take = (Resolve-Path -LiteralPath $Take).Path
$WorkDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($WorkDirectory)
New-Item -ItemType Directory -Path $WorkDirectory -ErrorAction Stop | Out-Null
$assets = Join-Path $WorkDirectory 'assets'
$output = Join-Path $WorkDirectory 'scene.blend'
$builder = Join-Path $PSScriptRoot 'build_scene.py'

& $Unlinker --no-color --include-assets 'gfxworld,xmodel,image' --model-format GLB --image-format DDS -o $assets $MapZone *> (Join-Path $WorkDirectory 'extract.log')
if ($LASTEXITCODE -ne 0) { throw "BO2 extraction failed ($LASTEXITCODE). See extract.log." }
$worlds = @(Get-ChildItem -LiteralPath $assets -Recurse -File -Filter '*.gfxworld.json')
if ($worlds.Count -ne 1) { throw "Expected one patched GfxWorld dump, found $($worlds.Count). See extract.log." }

$glbRoot = $assets
if ($AssetZone.Count -gt 0) {
    $zones = @($AssetZone | ForEach-Object { (Resolve-Path -LiteralPath $_).Path })
    $glbRoot = Join-Path $WorkDirectory 'shared'
    & $Unlinker --no-color --include-assets 'xmodel,image' --model-format GLB --image-format DDS -o (Join-Path $glbRoot '?zone?') @zones *> (Join-Path $WorkDirectory 'shared.log')
    if ($LASTEXITCODE -ne 0) { throw "BO2 shared asset extraction failed ($LASTEXITCODE). See shared.log." }
}

$buildArgs = @('--background', '--factory-startup', '--python-exit-code', '1', '--python', $builder, '--',
    $Take, $worlds[0].FullName, $output, '--glb-root', $glbRoot, '--texture-root', $assets, '--renderer', $Renderer)
if ($MapCache) { $buildArgs += @('--map-cache', $MapCache) }
& $Blender @buildArgs *> (Join-Path $WorkDirectory 'blender.log')
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $output -PathType Leaf)) {
    throw "Blender did not produce scene.blend. See blender.log."
}
Get-Item -LiteralPath $output
