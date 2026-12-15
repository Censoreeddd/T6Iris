# Builds the Ray Tracing addon's package for the Addons tab: rthelper.exe (a 64-bit program that does the ray tracing on
# the graphics card, through DXR) and its compute shaders, from this folder's source, into one zip with a manifest (addon.json)
# that lists every file with its size and SHA-256. The plugin checks each file against it before it uses any of them.
#
# It also writes addons.json, the list of addons the Addons tab's Download button looks at. Both files are what a GitHub
# release called "addons" on the mod's repository holds (see README.md); to try the package first, use the Addons tab's
# "Install from file..." and pick the zip.
#
# It needs Visual Studio 2022's C++ tools (the x64 compiler) and the Windows SDK (its dxc.exe compiles the shaders).
# PACK-ADDON-RT.bat runs this. Everything is written to pack-addon.log beside the zip.

param([string]$Source = $PSScriptRoot,
      [string]$Output = (Join-Path (Get-Location) 'addons'),
      # the package's version: raise it whenever the helper or its shaders change, so the Addons tab shows an update
      [string]$Version = '1.0.0')

$ErrorActionPreference = 'Stop'

# What the plugin expects of the package (AddonsLogic.hpp, Addons.cpp):
$id        = 'rt'
$name      = 'Ray Tracing'
$program   = 'rthelper.exe'
# the number of the way the plugin and the helper talk (the version of their shared memory: RtShared's, RtHelper.inl's
# rtSh->version and helper.cpp's): a package of another one isn't used
$protocol  = 2
# the first plugin that has the Addons tab
$minPlugin = '1.4.3'
$summary   = 'Path-traced lighting and shadows, with a denoiser and controls for lights, LED screens and materials.'

$vsRoot  = 'C:\Program Files\Microsoft Visual Studio\2022\Professional'
$vcvars  = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
$null = New-Item -ItemType Directory -Force -Path $Output
$Output  = (Resolve-Path $Output).Path
$log     = Join-Path $Output 'pack-addon.log'

Set-Content -Path $log -Value "T6iris Ray Tracing addon package, $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')" -Encoding UTF8

function Log([string]$text) {
    Write-Host $text
    Add-Content -Path $log -Value $text -Encoding UTF8
}

function Find-Dxc {
    foreach ($kits in @("${env:ProgramFiles(x86)}\Windows Kits\10\bin", "$env:ProgramFiles\Windows Kits\10\bin")) {
        if (-not (Test-Path $kits)) { continue }
        # the newest SDK's first
        $versions = Get-ChildItem -Path $kits -Directory | Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
            Sort-Object { [version]$_.Name } -Descending
        foreach ($sdk in $versions) {
            $dxc = Join-Path $sdk.FullName 'x64\dxc.exe'
            if (Test-Path $dxc) { return $dxc }
        }
        $plain = Join-Path $kits 'x64\dxc.exe'
        if (Test-Path $plain) { return $plain }
    }
    $onPath = Get-Command dxc.exe -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    return $null
}

# Runs a native command, writing its output to the console and the log; stops if it fails
function Step([string]$title, [scriptblock]$command) {
    Log ""
    Log "== $title"
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'   # a native program's stderr isn't a failure; its exit code is
    & $command 2>&1 | ForEach-Object { Log "$_" }
    $code = $LASTEXITCODE
    $ErrorActionPreference = $previous
    if ($code -ne 0) { throw "$title failed (exit code $code)" }
}

# (output name, file, entry point, defines): the passes of the path tracer's filter are one entry point compiled four ways
$shaders = @(
    @{ Name = 'helper';        File = 'helper.hlsl';    Entry = 'main';         Defines = @() },
    @{ Name = 'probes';        File = 'helper.hlsl';    Entry = 'probeUpdate';  Defines = @() },
    @{ Name = 'fog_scatter';   File = 'helper.hlsl';    Entry = 'fogScatter';   Defines = @() },
    @{ Name = 'fog_integrate'; File = 'helper.hlsl';    Entry = 'fogIntegrate'; Defines = @() },
    @{ Name = 'pt_trace';      File = 'pathtrace.hlsl'; Entry = 'ptTrace';      Defines = @() },
    @{ Name = 'pt_temporal';   File = 'pathtrace.hlsl'; Entry = 'ptTemporal';   Defines = @() },
    @{ Name = 'pt_filter0';    File = 'pathtrace.hlsl'; Entry = 'ptFilter';     Defines = @('STEP=1', 'FROM=0', 'TO=0') },
    @{ Name = 'pt_filter1';    File = 'pathtrace.hlsl'; Entry = 'ptFilter';     Defines = @('STEP=2', 'FROM=1', 'TO=1') },
    @{ Name = 'pt_filter2';    File = 'pathtrace.hlsl'; Entry = 'ptFilter';     Defines = @('STEP=4', 'FROM=2', 'TO=0') },
    @{ Name = 'pt_filter3';    File = 'pathtrace.hlsl'; Entry = 'ptFilter';     Defines = @('STEP=8', 'FROM=1', 'TO=1') },
    @{ Name = 'pt_expose';     File = 'pathtrace.hlsl'; Entry = 'ptExpose';     Defines = @() },
    @{ Name = 'pt_final';      File = 'pathtrace.hlsl'; Entry = 'ptFinal';      Defines = @() }
)

function Write-Utf8([string]$path, [string]$text) {
    # (no byte order mark: the plugin reads the file as plain JSON)
    [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
}

$work = Join-Path ([IO.Path]::GetTempPath()) "t6iris-addon-$id"
try {
    if ($Version -notmatch '^\d+(\.\d+){1,3}$') { throw "The version '$Version' isn't numbers joined by dots (1.0.0)" }
    if (-not (Test-Path (Join-Path $Source 'helper.cpp'))) { throw "The helper's source isn't in $Source" }
    if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars (the C++ workload of Visual Studio 2022)" }
    $dxc = Find-Dxc
    if (-not $dxc) {
        throw "dxc.exe (the shader compiler) isn't installed. It comes with the Windows 10/11 SDK: in the Visual Studio Installer, add a Windows SDK (10.0.19041 or newer) to the C++ desktop workload, then run this again."
    }
    Log "dxc:     $dxc"
    Log "vcvars:  $vcvars"
    Log "source:  $Source"
    Log "output:  $Output"
    Log "package: $name $Version (protocol $protocol, for T6iris $minPlugin and newer)"

    if (Test-Path $work) { Remove-Item -Recurse -Force $work }
    $null = New-Item -ItemType Directory -Force -Path $work
    $files = New-Object System.Collections.Generic.List[string]

    Push-Location $Source
    try {
        foreach ($shader in $shaders) {
            $target = Join-Path $work ($shader.Name + '.dxil')
            $arguments = @('-T', 'cs_6_5', '-E', $shader.Entry, '-O3')
            foreach ($define in $shader.Defines) { $arguments += @('-D', $define) }
            $arguments += @($shader.File, '-Fo', $target)
            Step "$($shader.Name).dxil  ($($shader.File), $($shader.Entry) $($shader.Defines -join ' '))" { & $dxc @arguments }
            if (-not (Test-Path $target)) { throw "dxc reported success but $target doesn't exist" }
            $files.Add($shader.Name + '.dxil')
        }

        # the program: 64-bit, with the x64 compiler (vcvars64)
        $objects = Join-Path $work 'obj'
        $null = New-Item -ItemType Directory -Force -Path $objects
        $exe = Join-Path $work $program
        $cmdFile = Join-Path $work 'build.cmd'
        Set-Content -Path $cmdFile -Encoding ASCII -Value @(
            '@echo off',
            "call `"$vcvars`" >nul || exit /b 1",
            "cd /d `"$Source`"",
            "cl /nologo /EHsc /std:c++20 /O2 /W3 helper.cpp /Fo:`"$objects\helper.obj`" /Fe:`"$exe`" /link d3d12.lib dxgi.lib"
        )
        Step "$program (cl, x64)" { & cmd.exe /c $cmdFile }
        if (-not (Test-Path $exe)) { throw "cl reported success but $exe doesn't exist" }
        $files.Insert(0, $program)
    }
    finally {
        Pop-Location
    }

    # the manifest: every file with its size and SHA-256 (the plugin checks them as it unpacks, and again before it runs the program)
    $entries = @()
    foreach ($file in $files) {
        $path = Join-Path $work $file
        $hash = (Get-FileHash -Algorithm SHA256 -Path $path).Hash.ToLowerInvariant()
        $size = (Get-Item $path).Length
        $entries += "    { `"name`": `"$file`", `"size`": $size, `"sha256`": `"$hash`" }"
        Log ("{0,-18} {1,10:N0} bytes  {2}" -f $file, $size, $hash)
    }
    $manifest = @(
        '{',
        '  "schema": 1,',
        "  `"id`": `"$id`",",
        "  `"name`": `"$name`",",
        "  `"version`": `"$Version`",",
        "  `"protocol`": $protocol,",
        "  `"minPlugin`": `"$minPlugin`",",
        '  "files": [',
        ($entries -join ",`n"),
        '  ]',
        '}') -join "`n"
    Write-Utf8 (Join-Path $work 'addon.json') ($manifest + "`n")

    # the zip: the files at its top level, with forward slashes in their names
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zipName = "T6iris-addon-$id-$Version.zip"
    $zipPath = Join-Path $Output $zipName
    if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
    $zip = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($entry in @('addon.json') + $files) {
            $null = [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, (Join-Path $work $entry), $entry,
                [System.IO.Compression.CompressionLevel]::Optimal)
        }
    }
    finally {
        $zip.Dispose()
    }
    $zipSize = (Get-Item $zipPath).Length
    $zipHash = (Get-FileHash -Algorithm SHA256 -Path $zipPath).Hash.ToLowerInvariant()

    # the list of addons: what the Download button looks at (this package's entry; add the others' when there are others)
    $catalog = @(
        '{',
        '  "schema": 1,',
        '  "addons": [',
        '    {',
        "      `"id`": `"$id`",",
        "      `"name`": `"$name`",",
        "      `"version`": `"$Version`",",
        "      `"protocol`": $protocol,",
        "      `"minPlugin`": `"$minPlugin`",",
        "      `"summary`": `"$summary`",",
        "      `"url`": `"$zipName`",",
        "      `"size`": $zipSize,",
        "      `"sha256`": `"$zipHash`"",
        '    }',
        '  ]',
        '}') -join "`n"
    Write-Utf8 (Join-Path $Output 'addons.json') ($catalog + "`n")

    Log ""
    Log "PACKAGE BUILT: $zipPath ($zipSize bytes)"
    Log "LIST WRITTEN:  $(Join-Path $Output 'addons.json')"
    Log ""
    Log "To try it: in the game, the Addons tab, Ray Tracing, Install from file..., and pick the zip."
    Log "To let the Download button find it: attach both files to a GitHub release called ""addons"" on the mod's repository."
}
catch {
    Log ""
    Log "PACKAGE FAILED: $($_.Exception.Message)"
    exit 1
}
finally {
    if (Test-Path $work) { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }
}
