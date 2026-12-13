#Requires -Version 5.1
<#
.SYNOPSIS
  Builds the RoHeadless C++ core (roblox.exe), the Preact + Vite UI,
  and the standalone .NET 9 WPF + WebView2 desktop manager (RoFarm.exe)
  bundled with core\roblox.exe and all required MSYS2 UCRT64 runtime DLLs.
#>
param(
    [switch]$SkipCore,
    [switch]$SkipUi,
    [switch]$SkipTests,
    [string]$MsysBin = "C:\msys64\ucrt64\bin"
)

$ErrorActionPreference = "Stop"
$Root = $PSScriptRoot
$BuildDir = Join-Path $Root "build-win"
$UiDir = Join-Path $Root "gui\ui"
$AppProj = Join-Path $Root "gui\RoFarm.App\RoFarm.App.csproj"
$OutDir = Join-Path $Root "artifacts\RoFarm"
$CoreOut = Join-Path $OutDir "core"

if (Test-Path $MsysBin) {
    $env:PATH = "$MsysBin;$env:PATH"
}

Write-Host "=== [1/4] Building RoHeadless C++ Core (roblox.exe) ===" -ForegroundColor Cyan
if (-not $SkipCore) {
    if (-not (Test-Path (Join-Path $BuildDir "build.ninja"))) {
        cmake -S $Root -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=Release -DRBX_VIEWER=OFF -DNLOHMANN_JSON_INCLUDE_DIR="C:/msys64/ucrt64/include"
    }
    cmake --build $BuildDir --target roblox -j
    if ($LASTEXITCODE -ne 0) { throw "C++ core build failed." }

    if (-not $SkipTests) {
        Write-Host "=== Building & Running CTest Suite ===" -ForegroundColor Cyan
        cmake --build $BuildDir -j
        if ($LASTEXITCODE -ne 0) { throw "C++ test build failed." }
        ctest --test-dir $BuildDir --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw "CTest failed." }
    }
}

Write-Host "=== [2/4] Building Preact + Vite Single-File UI ===" -ForegroundColor Cyan
if (-not $SkipUi) {
    Push-Location $UiDir
    try {
        if (-not (Test-Path (Join-Path $UiDir "node_modules"))) {
            npm install
            if ($LASTEXITCODE -ne 0) { throw "npm install failed." }
        }
        npm run build
        if ($LASTEXITCODE -ne 0) { throw "UI build failed." }
    } finally {
        Pop-Location
    }
}

Write-Host "=== [3/4] Publishing .NET 9 Desktop GUI (RoFarm.exe) ===" -ForegroundColor Cyan
if (Test-Path $OutDir) {
    Remove-Item -Recurse -Force $OutDir
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
dotnet publish $AppProj -c Release -r win-x64 --no-self-contained -o $OutDir
if ($LASTEXITCODE -ne 0) { throw "dotnet publish failed." }

Write-Host "=== [4/4] Bundling Headless Core + Transitive MSYS2 DLLs ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Force -Path $CoreOut | Out-Null
$RobloxExe = Join-Path $BuildDir "client\roblox.exe"
if (-not (Test-Path $RobloxExe)) { throw "Missing $RobloxExe" }
Copy-Item $RobloxExe (Join-Path $CoreOut "roblox.exe") -Force

$CaBundle = Join-Path (Split-Path $MsysBin -Parent) "etc\ssl\certs\ca-bundle.crt"
if (Test-Path $CaBundle) {
    Copy-Item $CaBundle (Join-Path $CoreOut "ca-bundle.crt") -Force
}

# BFS transitive dependency scan using objdump -p so roblox.exe runs on any Windows PC without MSYS2 in PATH.
$Visited = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
$Queue = New-Object 'System.Collections.Generic.Queue[string]'
$Queue.Enqueue((Join-Path $CoreOut "roblox.exe"))
$CopiedCount = 0

while ($Queue.Count -gt 0) {
    $Bin = $Queue.Dequeue()
    $Lines = & objdump -p $Bin 2>$null | Select-String -Pattern "DLL Name:\s+(.+)"
    foreach ($Match in $Lines) {
        $DllName = $Match.Matches[0].Groups[1].Value.Trim()
        if ($Visited.Add($DllName)) {
            $SrcDll = Join-Path $MsysBin $DllName
            if (Test-Path $SrcDll) {
                $DstDll = Join-Path $CoreOut $DllName
                Copy-Item $SrcDll $DstDll -Force
                $Queue.Enqueue($DstDll)
                $CopiedCount++
            }
        }
    }
}

Write-Host "Bundled core\roblox.exe + $CopiedCount MSYS2 runtime DLLs." -ForegroundColor Green
Write-Host "Release ready at: $OutDir\RoFarm.exe" -ForegroundColor Green
