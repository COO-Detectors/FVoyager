# Checks an installed or unpacked Windows package as a user would meet it:
#   - every DLL its programs, plugins and DLLs need is inside it or part of
#     Windows (the MSVC runtime must be inside);
#   - fvoyager.exe and fvoyager-server.exe run with only Windows on PATH, and
#     every bundled plugin loads.
#
#   packaging/check-windows-package.ps1 <folder that holds bin\>
param([Parameter(Mandatory)][string]$Folder)
$ErrorActionPreference = 'Stop'

$root = (Resolve-Path $Folder).Path
$bin = Join-Path $root 'bin'
$system32 = Join-Path $env:SystemRoot 'System32'
$script:failed = $false
function Fail($message) { Write-Host "::error::$message"; $script:failed = $true }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$dumpbin = & $vswhere -latest -products * -find 'VC\Tools\MSVC\**\bin\Hostx64\x64\dumpbin.exe' | Select-Object -Last 1
if (-not $dumpbin) { throw 'dumpbin.exe not found (Visual Studio C++ tools)' }

# A build machine's System32 also has DLLs that other programs put there; only
# Microsoft's count as Windows, and not the MSVC runtime. Some of Windows' own
# name another company (icuuc.dll, which Qt uses, the ICU project), so files
# signed as part of Windows count too.
function Test-WindowsDll($name) {
  if ($name -match '^(api|ext)-ms-') { return $true }
  if ($name -match '^(msvcp|vcruntime|vcomp|concrt)\d') { return $false }
  $path = Join-Path $system32 $name
  if (-not (Test-Path $path)) { return $false }
  return ((Get-Item $path).VersionInfo.CompanyName -match 'Microsoft') -or (Get-AuthenticodeSignature $path).IsOSBinary
}

$files = @(Get-ChildItem $root -Recurse -File -Include *.exe, *.dll)
foreach ($file in $files) {
  $imports = & $dumpbin /nologo /dependents $file.FullName |
    Select-String '^    (\S+\.(dll|drv))\s*$' | ForEach-Object { $_.Matches[0].Groups[1].Value }
  foreach ($name in $imports) {
    if (-not (Test-Path (Join-Path $bin $name)) -and -not (Test-WindowsDll $name)) {
      Fail "$($file.Name) needs $name, which is neither in the package nor part of Windows"
    }
  }
}
Write-Host "$($files.Count) programs and DLLs looked at"

# fvoyager.exe is a GUI program, which PowerShell would not wait for.
$env:PATH = "$system32;$env:SystemRoot"
Get-ChildItem env: | Where-Object Name -match '^(QT_|FV_|FVOYAGER_)' | ForEach-Object { Remove-Item "env:$($_.Name)" }
function Invoke-Program($name, $argument) {
  $out = New-TemporaryFile
  $err = New-TemporaryFile
  $process = Start-Process (Join-Path $bin $name) $argument -PassThru -WorkingDirectory $env:TEMP `
    -RedirectStandardOutput $out -RedirectStandardError $err
  $null = $process.Handle   # keeps the exit code readable
  if (-not $process.WaitForExit(120000)) { $process.Kill(); Fail "$name $argument did not finish" }
  elseif ($process.ExitCode -ne 0) { Fail "$name $argument failed with exit code $($process.ExitCode)" }
  $text = Get-Content $out -Raw
  Write-Host "> $name $argument`n$text$(Get-Content $err -Raw)"
  if (-not $text) { Fail "$name $argument printed nothing" }
  return $text
}
foreach ($name in 'fvoyager.exe', 'fvoyager-server.exe') {
  $null = Invoke-Program $name '--version'
  $null = Invoke-Program $name '--self-test'
}

$expected = @(Get-ChildItem (Join-Path $bin 'plugins') -Filter *.dll).Count
$loaded = @((Invoke-Program 'fvoyager.exe' '--list-plugins') -split "`n" | Where-Object { $_ -match '^loaded ' }).Count
if ($expected -eq 0 -or $loaded -ne $expected) { Fail "$loaded of $expected plugins loaded" }

if (-not (Get-ChildItem (Join-Path $bin 'profiles') -Recurse -Filter *.toml)) { Fail 'no instrument profiles in the package' }

if ($script:failed) { exit 1 }
Write-Host "${root}: passed"
exit 0
