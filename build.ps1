param(
    [string]$Zig = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $root "scripts\source_manifest.ps1")
. (Join-Path $root "scripts\toolchain.ps1")
Assert-FcsSourceManifest -Root $root
$Zig = Resolve-FcsZig -Root $root -Requested $Zig

$build = Join-Path $root "build"
$production = Join-Path $root "out\production"
$stageRoot = Join-Path $production "staging"
$stage = Join-Path $stageRoot ([Guid]::NewGuid().ToString("N"))
$minHook = Join-Path $root "third_party\minhook"
New-Item -ItemType Directory -Force -Path $build | Out-Null
New-Item -ItemType Directory -Force -Path $stageRoot | Out-Null
New-Item -ItemType Directory -Force -Path $stage | Out-Null

$runtimeArtifacts = @("FfxivCleanStream.exe", "FfxivCleanStreamHook64.dll")
$legacyNames = @(
    "BUILD-SHA256SUMS.txt", "FfxivCleanStream.pdb", "FfxivCleanStreamHook64.pdb",
    "FfxivCleanStreamHook64.lib", "GpuShareSelfTest.exe", "GpuShareSelfTest.pdb",
    "SyntheticD3D11Game.exe", "SyntheticD3D11Game.pdb", "PlainLegacyRingProtocolTest.exe",
    "PlainLegacyRingProtocolTest.pdb", "FcsStatusDump.exe", "FcsStatusDump.pdb", "header_check.o"
) + @($FcsCaptureTestTargets | ForEach-Object {
    $_.Output
    [System.IO.Path]::ChangeExtension($_.Output, ".pdb")
}) + @($FcsMinHookSources | ForEach-Object {
    "test_mh_$([System.IO.Path]::GetFileNameWithoutExtension($_)).o"
}) + @($FcsCaptureSupportSources | ForEach-Object {
    "$([System.IO.Path]::GetFileNameWithoutExtension($_)).o"
})
$legacyEntries = @(Get-ChildItem -LiteralPath $build -Force | Where-Object {
    $runtimeArtifacts -notcontains $_.Name
})
foreach ($entry in $legacyEntries) {
    if (($entry.PSIsContainer -and $entry.Name -notin @("staging", "package-staging")) -or
        (-not $entry.PSIsContainer -and $legacyNames -notcontains $entry.Name)) {
        throw "Build contains an unclassified file; move it before building: $($entry.FullName)"
    }
}
if ($legacyEntries.Count) {
    $archive = Join-Path $root ("out\legacy-build-" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Path $archive | Out-Null
    foreach ($entry in $legacyEntries) {
        $source = [System.IO.Path]::GetFullPath($entry.FullName)
        $destination = [System.IO.Path]::GetFullPath((Join-Path $archive $entry.Name))
        if ([System.IO.Path]::GetDirectoryName($source) -ne [System.IO.Path]::GetFullPath($build) -or
            [System.IO.Path]::GetDirectoryName($destination) -ne [System.IO.Path]::GetFullPath($archive)) {
            throw "Unexpected legacy build archive path."
        }
        Move-Item -LiteralPath $source -Destination $destination
    }
    Write-Host "Moved previous developer build files to $archive"
}

$cppFlags = @(
    "-target", "x86_64-windows-gnu", "-O2", "-std=c++17",
    "-fms-extensions", "-fno-exceptions", "-fno-rtti", "-nostdlib++",
    "-Wall", "-Wextra", "-Werror", "-Wno-nullability-completeness",
    "-DUNICODE", "-D_UNICODE"
)
$minHookIncludes = @(
    "-I$(Join-Path $minHook 'include')",
    "-I$(Join-Path $minHook 'src')"
)

# MinHook is C. Compile it as C rather than letting the C++ link command infer
# a language from neighboring first-party sources.
$minHookObjects = @()
foreach ($relativeSource in $FcsMinHook64Sources) {
    $source = Join-Path $root $relativeSource
    $stem = [System.IO.Path]::GetFileNameWithoutExtension($source)
    $object = Join-Path $stage "minhook_$stem.o"
    & $Zig cc -target x86_64-windows-gnu -std=c17 -O2 `
        @minHookIncludes -c $source -o $object
    if ($LASTEXITCODE -ne 0) {
        throw "MinHook build failed for $relativeSource ($LASTEXITCODE)."
    }
    $minHookObjects += $object
}

$hookSources = Resolve-FcsSourcePaths -Root $root `
    -RelativePaths @($FcsCommonSources + $FcsHookSources)
& $Zig c++ @cppFlags @minHookIncludes @hookSources @minHookObjects `
    -o (Join-Path $stage "FfxivCleanStreamHook64.dll") `
    "-Wl,--out-implib,$(Join-Path $stage 'FfxivCleanStreamHook64.lib')" `
    -shared -ld3d11 -ldxgi -luser32 -lkernel32 -lole32
if ($LASTEXITCODE -ne 0) { throw "Hook build failed ($LASTEXITCODE)." }

$hostSources = Resolve-FcsSourcePaths -Root $root `
    -RelativePaths @($FcsCommonSources + $FcsHostSources)
$resource = Join-Path $stage "fcs_resources.res"
& $Zig rc /I $root /I (Join-Path $root "host") /fo $resource (Join-Path $root "host\fcs_resources.rc")
if ($LASTEXITCODE -ne 0) { throw "Icon resource build failed ($LASTEXITCODE)." }
& $Zig c++ @cppFlags @hostSources $resource `
    -o (Join-Path $stage "FfxivCleanStream.exe") `
    "-Wl,--subsystem,windows" `
    -ld3d11 -ldxgi -luser32 -lgdi32 -lkernel32 -lole32 -lmmdevapi -luuid -lcomctl32 -lavrt -lshell32 -lversion -lcomdlg32
if ($LASTEXITCODE -ne 0) { throw "Host build failed ($LASTEXITCODE)." }

# Promote only after every target has built (and, when requested, the staged
# self-test has passed). BUILD-SHA256SUMS.txt is written last, so consumers can
# detect an interrupted promotion instead of trusting a mixed binary set.
# Developer self-tests now run only from tests/build_tests.ps1. Keep the
# integrity manifest in out/production, separate from the runnable app folder.
$requiredArtifacts = $runtimeArtifacts
foreach ($artifact in $requiredArtifacts) {
    $stagedArtifact = Join-Path $stage $artifact
    if (-not (Test-Path -LiteralPath $stagedArtifact -PathType Leaf)) {
        throw "Staged build artifact is missing: $stagedArtifact"
    }
}

foreach ($developerFile in Get-ChildItem -LiteralPath $stage -File | Where-Object {
    $runtimeArtifacts -notcontains $_.Name
}) {
    Copy-Item -LiteralPath $developerFile.FullName `
        -Destination (Join-Path $production $developerFile.Name) -Force
}
foreach ($artifact in $requiredArtifacts) {
    Copy-Item -LiteralPath (Join-Path $stage $artifact) `
        -Destination (Join-Path $build $artifact) -Force
}

$buildHashes = foreach ($artifact in $runtimeArtifacts) {
    $hash = (Get-FileHash -Algorithm SHA256 `
        -LiteralPath (Join-Path $build $artifact)).Hash.ToLowerInvariant()
    "$hash  $artifact"
}
$buildHashes | Set-Content -LiteralPath (Join-Path $production "BUILD-SHA256SUMS.txt") `
    -Encoding ascii

# A failed build keeps its uniquely named stage for diagnosis, but no later
# invocation reuses it. A successful build removes only its own stage.
$resolvedStage = [System.IO.Path]::GetFullPath($stage)
if ([System.IO.Path]::GetDirectoryName($resolvedStage) -ne [System.IO.Path]::GetFullPath($stageRoot)) {
    throw "Unexpected production staging path."
}
Remove-Item -LiteralPath $resolvedStage -Recurse -Force -ErrorAction SilentlyContinue

Write-Host "Built standalone clean-stream binaries in $build"
