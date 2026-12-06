[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Take,
    [Parameter(Mandatory)][string]$GameRoot,
    [Parameter(Mandatory)][string]$MapZone,
    [Parameter(Mandatory)][string]$MapAsset,
    [Parameter(Mandatory)][string]$Blender,
    [Parameter(Mandatory)][string]$BuildScene,
    [Parameter(Mandatory)][ValidateSet('CYCLES', 'OCTANE')][string]$Renderer
)

$ErrorActionPreference = 'Stop'
$folder = Split-Path -Parent $Take
$status = Join-Path $folder 'blender-build.txt'
$log = Join-Path $folder 'blender-build.log'
try {
    if ($MapZone -notmatch '^[a-zA-Z0-9_]+$') { throw 'Invalid BO2 map zone name.' }
    $zone = Join-Path $GameRoot ('zone\all\' + $MapZone + '.ff')
    $helper = Join-Path $PSScriptRoot 'oat\Unlinker.exe'
    $cache = Join-Path $GameRoot 'iris\t6gr-cache'
    foreach ($file in $Take,$zone,$helper,$Blender,$BuildScene) {
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Required file is missing: $file" }
    }
    Set-Content -LiteralPath $status -Value 'Extracting local BO2 assets and building the T6GR Blender scene...'
    # Windows PowerShell 5.1 turns the first stderr line of a native program into a terminating error while
    # $ErrorActionPreference is 'Stop'. Blender writes warnings there (its glTF importer reports a texture that is
    # not on disk this way and carries on), so only Blender's exit code says whether the build worked.
    $ErrorActionPreference = 'Continue'
    & $Blender --background --factory-startup --python-exit-code 1 --python $BuildScene -- $Take $zone $helper $cache $Renderer *> $log
    $blenderExit = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($blenderExit -ne 0) { throw "Blender exited with code $blenderExit. See blender-build.log." }
    $message = 'Saved scene.blend with the BO2 map and recorded T6GR models.'
    # build_scene.py names the recorded models no zone of the game has a mesh for (a gun a client or server mod adds)
    # and builds the rest; say so here, where the plugin shows it, so a gun that is not in the scene is not a mystery.
    $left = Select-String -LiteralPath $log -ErrorAction SilentlyContinue `
        -Pattern '^T6GR: left out \(no zone of the game has them\): (.+)$' | Select-Object -First 1
    if ($left) {
        $names = @($left.Matches[0].Groups[1].Value.Trim() -split ',\s*' | Where-Object { $_ })
        $shown = ($names | Select-Object -First 4) -join ', '
        if ($names.Count -gt 4) { $shown += " and $($names.Count - 4) more" }
        $message += " Left out, since no zone of the game has them: $shown."
    }
    Set-Content -LiteralPath $status -Value $message
} catch {
    Set-Content -LiteralPath $status -Value ('Blender build failed: ' + $_.Exception.Message)
    exit 1
}
