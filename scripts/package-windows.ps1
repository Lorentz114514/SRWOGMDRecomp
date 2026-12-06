param(
    [string]$BuildDir = "",
    [string]$ToolchainBin = "",
    [string]$OutDir = "",
    [string]$ZipPath = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) { $BuildDir = Join-Path $RepoRoot "out\gpu" }
if (-not $OutDir) { $OutDir = Join-Path $RepoRoot "dist" }

if (-not $ToolchainBin) {
    $candidates = @(
        "W:\.toolchain\msys64\clang64\bin",
        (Join-Path (Split-Path -Parent $RepoRoot) ".toolchain\msys64\clang64\bin"),
        "C:\msys64\clang64\bin"
    )
    $clangCmd = Get-Command clang.exe -ErrorAction SilentlyContinue
    if ($clangCmd) {
        $candidates = @((Split-Path -Parent $clangCmd.Source)) + $candidates
    }
    foreach ($c in $candidates) {
        if ($c -and (Test-Path (Join-Path $c "llvm-objdump.exe"))) {
            $ToolchainBin = $c
            break
        }
    }
}
if (-not $ToolchainBin -or -not (Test-Path (Join-Path $ToolchainBin "llvm-objdump.exe"))) {
    throw "Could not locate CLANG64 toolchain bin directory containing llvm-objdump.exe."
}

$objdump = Join-Path $ToolchainBin "llvm-objdump.exe"
$launcherExe = Join-Path $BuildDir "SRWOGMDRecomp.exe"
$runtimeExe = Join-Path $BuildDir "srwogmd_runtime.exe"
foreach ($req in @($launcherExe, $runtimeExe, (Join-Path $RepoRoot "recomplauncher.json"))) {
    if (-not (Test-Path $req)) {
        throw "Required build artifact missing: $req"
    }
}

if (Test-Path $OutDir) {
    Remove-Item -Path $OutDir -Recurse -Force
}
$binDir = Join-Path $OutDir "bin"
New-Item -ItemType Directory -Path $binDir -Force | Out-Null

# Stage read-only {install} root
Copy-Item -Path $launcherExe -Destination (Join-Path $OutDir "SRWOGMDRecomp.exe") -Force
foreach ($doc in @("recomplauncher.json", "zhcn_glossary.tsv", "srwogmd_guide.tsv", "LICENSE", "README.md", "README.zh-CN.md", "CREDITS.md")) {
    $src = Join-Path $RepoRoot $doc
    if (Test-Path $src) {
        Copy-Item -Path $src -Destination (Join-Path $OutDir $doc) -Force
    }
}

# Stage internal worker + non-system CLANG64 DLL closure in bin/
$stagedRuntime = Join-Path $binDir "srwogmd_runtime.exe"
Copy-Item -Path $runtimeExe -Destination $stagedRuntime -Force

# Index available toolchain DLLs case-insensitively
$toolchainDlls = @{}
Get-ChildItem -Path $ToolchainBin -Filter "*.dll" -File | ForEach-Object {
    $toolchainDlls[$_.Name.ToLowerInvariant()] = $_.FullName
}

$visited = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
$queue = New-Object 'System.Collections.Generic.Queue[string]'
$queue.Enqueue($launcherExe)
$queue.Enqueue($stagedRuntime)

while ($queue.Count -gt 0) {
    $pe = $queue.Dequeue()
    $outLines = & $objdump -p $pe 2>$null
    foreach ($line in $outLines) {
        if ($line -match '^\s*DLL Name:\s*([^\s]+)\s*$') {
            $dll = $matches[1].Trim()
            $key = $dll.ToLowerInvariant()
            if ($toolchainDlls.ContainsKey($key) -and -not $visited.Contains($dll)) {
                [void]$visited.Add($dll)
                $dest = Join-Path $binDir $dll
                Copy-Item -Path $toolchainDlls[$key] -Destination $dest -Force
                $queue.Enqueue($dest)
            }
        }
    }
}

Write-Host ("Staged {0} with bin/runtime + {1} non-system runtime DLLs." -f $OutDir, $visited.Count)
if ($ZipPath) {
    $zipParent = Split-Path -Parent $ZipPath
    if ($zipParent -and -not (Test-Path $zipParent)) {
        New-Item -ItemType Directory -Path $zipParent -Force | Out-Null
    }
    if (Test-Path $ZipPath) { Remove-Item $ZipPath -Force }
    Compress-Archive -Path (Join-Path $OutDir "*") -DestinationPath $ZipPath -CompressionLevel Optimal
    Write-Host "Created archive: $ZipPath"
}
