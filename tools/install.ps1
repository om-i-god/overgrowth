# Install Overgrowth for OBS on Windows (run in an administrator PowerShell from the unzipped release folder,
# or after a build). Copies overgrowth\ into C:\ProgramData\obs-studio\plugins\. Restart OBS afterwards,
# then Sources > + > Overgrowth.
param([string]$From = "")
$ErrorActionPreference = "Stop"
if (-not $From) {
  $here = Split-Path -Parent $MyInvocation.MyCommand.Path
  foreach ($c in @("$here\overgrowth", "$here\..\build\stage\overgrowth")) {
    if (Test-Path "$c\overgrowth.dll") { $From = $c; break }
  }
}
if (-not $From -or -not (Test-Path "$From\overgrowth.dll")) { throw "could not find overgrowth\overgrowth.dll" }
$dest = "$env:ProgramData\obs-studio\plugins\overgrowth"
if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
Copy-Item -Recurse $From $dest
Write-Host "installed -> $dest  (restart OBS, then Sources > + > Overgrowth)"
