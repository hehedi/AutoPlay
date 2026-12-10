param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [string]$OutputDirectory = ''
)
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../..'))
$toolchain = Join-Path $repoRoot 'artifacts/dev-tools/msys64/mingw64'
$optical = Join-Path $repoRoot 'artifacts/dev-tools/optical/install'
if (!$OutputDirectory) {
    $OutputDirectory = Join-Path $repoRoot ("artifacts/Windows/native/x64/optical-gpl/$Configuration")
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$env:PATH = (Join-Path $toolchain 'bin') + ';' + $env:PATH
$outExe = Join-Path $OutputDirectory 'autocard-optical-gpl.exe'
$gpp = Join-Path $toolchain 'bin/g++.exe'
$strip = Join-Path $toolchain 'bin/strip.exe'
$objdump = Join-Path $toolchain 'bin/objdump.exe'

$optFlag = if ($Configuration -eq 'Debug') { '-O0' } else { '-O2' }
$dbgFlag = if ($Configuration -eq 'Debug') { '-g' } else { '-g0' }
$args = @(
    '-std=c++20', $optFlag, $dbgFlag, '-Wall', '-Wextra', '-municode',
    '-I' + (Join-Path $optical 'include'),
    '-L' + (Join-Path $optical 'lib'),
    (Join-Path $PSScriptRoot 'main.cpp'),
    '-ldvdnav', '-ldvdread', '-lcdio_cdda', '-lcdio',
    '-o', $outExe
)

& $gpp @args
if ($LASTEXITCODE -ne 0) { throw "autocard-optical-gpl compile failed with exit $LASTEXITCODE" }
if ($Configuration -eq 'Release') {
    & $strip -s $outExe
    if ($LASTEXITCODE -ne 0) { throw "autocard-optical-gpl strip failed with exit $LASTEXITCODE" }
}

# Verify PE imports: ONLY GPL optical DLLs + MinGW runtime + Windows system DLLs (ZERO FFmpeg / libbluray / AutoCard)
$imports = & $objdump -p $outExe | Select-String 'DLL Name:' | ForEach-Object { ($_.Line -split 'DLL Name:')[1].Trim() }
$forbidden = $imports | Where-Object { $_ -match '(?i)^(avcodec|avformat|avutil|avfilter|avdevice|swscale|swresample|libbluray|autocard)' }
if ($forbidden) {
    throw "autocard-optical-gpl has forbidden imports: $($forbidden -join ', ')"
}
foreach ($req in @('libdvdnav-4.dll', 'libdvdread-8.dll', 'libcdio_cdda-2.dll', 'libcdio-21.dll')) {
    if ($req -notin $imports) { throw "autocard-optical-gpl missing expected shared import: $req" }
}
Write-Host "AUTOCARD_OPTICAL_GPL_OK: $outExe ($((Get-Item $outExe).Length) bytes)"
Write-Host "IMPORTS: $($imports -join ', ')"
