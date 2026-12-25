#Requires -Version 7
<#
.SYNOPSIS
  LA_IndoorCulling harness tests without starting Gothic. Reads Gothic2.exe READ-ONLY, writes logs to -OutDir.
.PARAMETER Test
  fingerprint : per-range code hashes vs. the plugin's values (+ byte spot checks)
  patchcheck  : both patch sites original -> patched -> restored, foreign bytes refused
  names       : visual name list and decal names
  logic       : room logic on a hand-built world (engine pass, camera room, neighbours, save, vob leaving, references)
  modes       : Mode=alpha / all / list, never NPCs / items / mobs / lights / physics / children of moving vobs / models
  stubs       : render / save assembler stubs (registers, stack, fs:[0])
  channel     : change channel for other modules (publish, generation, overflow, thread stress)
  all         : everything
.PARAMETER GameDir  Gothic II folder with System\Gothic2.exe (Steam 2.6 fix). Mandatory, only read.
.PARAMETER OutDir   logs (default: test\out next to this script)
.EXAMPLE
  pwsh -NoProfile -File test\run_tests.ps1 -GameDir '<Gothic II folder>'
#>
param([Parameter(Mandatory = $true)][string]$GameDir,
    [ValidateSet('fingerprint', 'patchcheck', 'names', 'logic', 'modes', 'edge', 'stubs', 'channel', 'all')][string]$Test = 'all', [string]$OutDir = '')
$ErrorActionPreference = 'Stop'
$out = if ($OutDir) { $OutDir } else { Join-Path $PSScriptRoot 'out' }
New-Item -ItemType Directory -Force $out | Out-Null
$harness = Join-Path $PSScriptRoot '..\build\laic_harness.exe'
if (-not (Test-Path $harness)) { & cmd /c (Join-Path $PSScriptRoot '..\build.bat'); if ($LASTEXITCODE) { exit 1 } }
$exe = Join-Path $GameDir 'System\Gothic2.exe'
$fail = 0
foreach ($t in @('fingerprint', 'patchcheck', 'names', 'logic', 'modes', 'edge', 'stubs', 'channel')) {
    if ($Test -ne 'all' -and $Test -ne $t) { continue }
    $log = Join-Path $out "test_$t.log"
    Write-Host "== $t -> $log"
    & $harness $exe $t *> $log
    $code = $LASTEXITCODE
    Get-Content $log | Select-String '^RESULT|FATAL|FAIL' | ForEach-Object { Write-Host "   $_" }
    if ($code -ne 0) { Write-Host "   exit $code"; $fail++ }
}
exit $fail
