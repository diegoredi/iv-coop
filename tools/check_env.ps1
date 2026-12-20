Write-Output "=== IV-COOP Environment Check ==="
foreach ($cmd in @("git", "python", "cmake", "cl", "ninja")) {
    $found = Get-Command $cmd -ErrorAction SilentlyContinue
    if ($found) {
        Write-Output "[OK]      $cmd -> $($found.Source)"
    } else {
        Write-Output "[MISSING] $cmd"
    }
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($vs) { Write-Output "[OK]      VS C++ Build Tools -> $vs" } else { Write-Output "[MISSING] VS C++ Build Tools (x86/x64)" }
} else {
    Write-Output "[MISSING] Visual Studio Installer (install Build Tools 2022 + Desktop C++ workload to compile ivcoop.asi)"
}

Write-Output ""
Write-Output "=== Read-only GTA IV Inspection ==="
python "$PSScriptRoot\..\src\installer\ivcoop_installer.py" --inspect
