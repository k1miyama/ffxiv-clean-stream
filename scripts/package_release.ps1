param(
    [string]$Zig = "",
    [string]$OutputDirectory = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "toolchain.ps1")
$Zig = Resolve-FcsZig -Root $root -Requested $Zig

# Packaging always starts from a fresh production build and complete black-box
# regression run. This prevents a valid checksum file from blessing stale code.
& (Join-Path $root "tests\build_tests.ps1") -Zig $Zig -Run
if ($LASTEXITCODE) { throw "Release verification failed ($LASTEXITCODE)." }

$build = Join-Path $root "build"
$release = if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    Join-Path $root "release"
} elseif ([System.IO.Path]::IsPathRooted($OutputDirectory)) {
    [System.IO.Path]::GetFullPath($OutputDirectory)
} else {
    [System.IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
}
$packageOutput = Join-Path $root "out\packages"
$stageRoot = Join-Path $packageOutput "staging"
$stage = Join-Path $stageRoot ([Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $stageRoot | Out-Null
New-Item -ItemType Directory -Force -Path $stage | Out-Null
New-Item -ItemType Directory -Force -Path $release | Out-Null

$packageFiles = @(
    [pscustomobject]@{ Source = "build\FfxivCleanStream.exe"; Destination = "FfxivCleanStream.exe" },
    [pscustomobject]@{ Source = "build\FfxivCleanStreamHook64.dll"; Destination = "FfxivCleanStreamHook64.dll" },
    [pscustomobject]@{ Source = "LICENSE.txt"; Destination = "LICENSE.txt" },
    [pscustomobject]@{ Source = "third_party\minhook\LICENSE.txt"; Destination = "MinHook-LICENSE.txt" },
    [pscustomobject]@{ Source = "third_party\dxvk\LICENSE"; Destination = "DXVK-LICENSE.txt" },
    [pscustomobject]@{ Source = "third_party\vulkan\LICENSE.txt"; Destination = "Vulkan-Headers-LICENSE.txt" },
    [pscustomobject]@{ Source = "README.md"; Destination = "README.md" },
    [pscustomobject]@{ Source = "README.zh-CN.md"; Destination = "README.zh-CN.md" },
    [pscustomobject]@{ Source = "THIRD-PARTY-NOTICES.txt"; Destination = "THIRD-PARTY-NOTICES.txt" }
)

foreach ($file in $packageFiles) {
    $source = Join-Path $root $file.Source
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Release input is missing: $source"
    }
    Copy-Item -LiteralPath $source `
        -Destination (Join-Path $stage $file.Destination) -Force
}

$checksumLines = foreach ($file in $packageFiles) {
    $hash = (Get-FileHash -Algorithm SHA256 `
        -LiteralPath (Join-Path $stage $file.Destination)).Hash.ToLowerInvariant()
    "$hash  $($file.Destination)"
}
$stagedManifest = Join-Path $stage "SHA256SUMS.txt"
$checksumLines | Set-Content -LiteralPath $stagedManifest -Encoding ascii

$expectedReleaseNames = @($packageFiles | ForEach-Object { $_.Destination })
$retiredReleaseNames = @("GpuShareSelfTest.exe", "RUN-FIRST.txt", "VERSION.txt", "SHA256SUMS.txt")
$existingReleaseEntries = @(Get-ChildItem -LiteralPath $release -Force)
$unexpectedReleaseFiles = @($existingReleaseEntries | Where-Object {
    $_.PSIsContainer -or ($expectedReleaseNames -notcontains $_.Name -and
        $retiredReleaseNames -notcontains $_.Name)
})
if ($unexpectedReleaseFiles.Count) {
    throw "Release contains unclassified files: $($unexpectedReleaseFiles.Name -join ', ')."
}
$retiredReleaseFiles = @($existingReleaseEntries | Where-Object {
    $retiredReleaseNames -contains $_.Name
})
if ($retiredReleaseFiles.Count) {
    $archive = Join-Path $root ("out\legacy-release-" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Path $archive | Out-Null
    foreach ($file in $retiredReleaseFiles) {
        $source = [System.IO.Path]::GetFullPath($file.FullName)
        $destination = [System.IO.Path]::GetFullPath((Join-Path $archive $file.Name))
        if ([System.IO.Path]::GetDirectoryName($source) -ne [System.IO.Path]::GetFullPath($release) -or
            [System.IO.Path]::GetDirectoryName($destination) -ne [System.IO.Path]::GetFullPath($archive)) {
            throw "Unexpected retired release archive path."
        }
        Move-Item -LiteralPath $source -Destination $destination
    }
    Write-Host "Moved retired release files to $archive"
}

# Copy the manifest last. If promotion is interrupted, the previous manifest
# will not match the mixed directory and verification will fail visibly.
# The manifest is developer verification output, not part of the user folder.
foreach ($file in $packageFiles) {
    Copy-Item -LiteralPath (Join-Path $stage $file.Destination) `
        -Destination (Join-Path $release $file.Destination) -Force
}
$manifest = Join-Path $packageOutput "SHA256SUMS.txt"
Copy-Item -LiteralPath $stagedManifest -Destination $manifest -Force

$seen = @()
foreach ($line in Get-Content -LiteralPath $manifest) {
    if ($line -notmatch '^([0-9a-f]{64})  (.+)$') {
        throw "Malformed release checksum entry: $line"
    }
    $name = $Matches[2]
    if (@($packageFiles | ForEach-Object { $_.Destination }) -notcontains $name) {
        throw "Unexpected release checksum entry: $name"
    }
    $actual = (Get-FileHash -Algorithm SHA256 `
        -LiteralPath (Join-Path $release $name)).Hash.ToLowerInvariant()
    if ($actual -ne $Matches[1]) {
        throw "Release checksum mismatch: $name"
    }
    $seen += $name
}
$missing = @($packageFiles | Where-Object { $seen -notcontains $_.Destination })
if ($missing.Count) {
    throw "Release checksum manifest is incomplete: $($missing.Destination -join ', ')."
}

# A successful package removes only its own unique staging directory. Failed
# stages remain available for diagnosis and are never reused by later runs.
$resolvedStage = [System.IO.Path]::GetFullPath($stage)
if ([System.IO.Path]::GetDirectoryName($resolvedStage) -ne [System.IO.Path]::GetFullPath($stageRoot)) {
    throw "Unexpected package staging path."
}
Remove-Item -LiteralPath $resolvedStage -Recurse -Force -ErrorAction SilentlyContinue

Write-Host "Packaged and verified release in $release"
