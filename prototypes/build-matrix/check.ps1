# Builds and runs every probe of the build matrix, one target at a time, on Windows with MSVC.
# Usage: pwsh -NoProfile -File check.ps1 [build folder]. It prints one line per probe and a count at the end.
param([string]$Build = (Join-Path $PSScriptRoot 'build'))

$ErrorActionPreference = 'Stop'
$logs = Join-Path $Build 'logs'
New-Item -ItemType Directory -Force -Path $logs | Out-Null

# The default generator on Windows is the newest Visual Studio, so the compiler is MSVC.
& cmake -S $PSScriptRoot -B $Build *> (Join-Path $logs 'configure.log')
if ($LASTEXITCODE -ne 0) { Write-Output "FAIL  configure  see $logs\configure.log"; exit 1 }
Get-Content (Join-Path $logs 'configure.log') | Where-Object { $_ -like '-- matrix: *' } | ForEach-Object { $_.Substring(3) }

& cmake --build $Build --config Release --target about *> (Join-Path $logs 'about.build.log')
if ($LASTEXITCODE -eq 0) { & (Join-Path $Build 'Release\about.exe') } else { Write-Output 'FAIL  about  did not build' }

$passed = 0
$failed = 0
foreach ($source in Get-ChildItem (Join-Path $PSScriptRoot 'features') -Filter *.cpp | Sort-Object Name) {
  $name = $source.BaseName
  $log = Join-Path $logs "$name.build.log"
  & cmake --build $Build --config Release --target "f_$name" *> $log
  if ($LASTEXITCODE -ne 0) {
    $first = (Select-String -Path $log -Pattern ': error ' | Select-Object -First 1).Line
    if ($first) { $first = ($first -replace [regex]::Escape($PSScriptRoot + '\'), '').Trim() }
    if ($first.Length -gt 160) { $first = $first.Substring(0, 160) }
    Write-Output ('FAIL  {0,-20} compile  {1}' -f $name, $first)
    $failed++
    continue
  }
  $warnings = @(Select-String -Path $log -Pattern ': warning C' | ForEach-Object { $_.Line.Trim() } | Sort-Object -Unique).Count
  $exe = Join-Path $Build "Release\f_$name.exe"
  & $exe *> (Join-Path $logs "$name.run.log")
  if ($LASTEXITCODE -eq 0) {
    Write-Output ('PASS  {0,-20} warnings={1}' -f $name, $warnings)
    $passed++
  } else {
    Write-Output ('FAIL  {0,-20} run  exit={1}' -f $name, $LASTEXITCODE)
    $failed++
  }
}

Write-Output ''
Write-Output "$passed passed, $failed failed"
