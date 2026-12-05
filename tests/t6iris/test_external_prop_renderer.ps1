[CmdletBinding()]
param(
    [switch]$Hardware,
    [switch]$SingleThreaded
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$job = Join-Path ([IO.Path]::GetTempPath()) ('T6IrisPropRender-' + [guid]::NewGuid().ToString('N'))
$compiler = (Get-Command cl.exe -ErrorAction Stop).Source
New-Item -Path $job -ItemType Directory | Out-Null
Push-Location $job
try {
    # Compile the actual geometry and rendering units independently of the game's PCH.
    Set-Content -Path (Join-Path $job 'StdInclude.hpp') -Value @('#pragma once', '#include <cstdio>', '#include <format>', '#define LOG_WARN(...) std::fputs(std::format(__VA_ARGS__).c_str(), stderr)') -Encoding ASCII
    $cpp = Join-Path $root 'core/src'
    $vendor = Join-Path $root 'core/third-party'
    $flags = @('/nologo', '/std:c++20', '/EHsc', '/O2', '/MT', '/utf-8', "/I$job", "/I$cpp",
               "/I$vendor/glm", "/I$vendor/tinyobjloader")
    & $compiler @flags "$PSScriptRoot/external_prop_renderer_warp.cpp" "$cpp/Components/ExternalPropRenderer.cpp" `
        "$cpp/Components/ExternalMesh.cpp" "$vendor/tinyobjloader/tiny_obj_loader.cc" /Fe:render-test.exe
    if ($LASTEXITCODE -ne 0) { throw 'The D3D11 test did not compile.' }
    $adapter = if ($Hardware) { '--hardware' } else { '--warp' }
    $extra = @()
    if ($SingleThreaded) { $extra += '--singlethreaded' }
    & .\render-test.exe $adapter @extra
    if ($LASTEXITCODE -ne 0) { throw 'The D3D11 render test failed.' }
} finally {
    Pop-Location
    Remove-Item -LiteralPath $job -Recurse -Force
}
