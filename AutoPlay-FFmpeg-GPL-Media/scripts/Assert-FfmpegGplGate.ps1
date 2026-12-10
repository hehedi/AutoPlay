#requires -Version 5.1
<#
.SYNOPSIS
校验 LGPL-3.0-or-later 共享核心组与独立 GPL-3.0-or-later 命令行组的合规门禁（A1/A2/A4/A10）。
.DESCRIPTION
按严格正则将目录内 FFmpeg 及光盘二进制拆分为 LGPL 组与 GPL 组，分别核验：
1. A1：LGPL 组 -buildconf 不含 gpl/nonfree 且 -L 为 LGPL v3+；GPL 组 -L 为 GPL v3+；
2. A4：两组 PE 依赖闭包各自完整；LGPL 组绝对零导入 GPL DLL；GPL 组绝对零导入无后缀 LGPL av*/sw* DLL；
3. A2：LGPL 组具备 h264_mf/hevc_mf/libuavs3d/libzvbi_teletext/libaribcaption/libbluray/libplacebo/lutyuv 且不含 libx264/libx265/libdavs2/dvdvideo/libcdio/eq；
       GPL 组具备 libx264/libx265/libdavs2/dvdvideo/libcdio 及 autocard-optical-gpl.exe；
4. A10（可选 -VerifyStandaloneGpl）：将 GPL 组及其 PE 闭包复制到全新空目录后，独立完成 x264 编码及 autocard-optical-gpl.exe --version。
#>
param(
    [Parameter(Mandatory)][string]$Directory,
    [switch]$AllowGplAbsent,
    [switch]$VerifyStandaloneGpl,
    [string]$ReportPath = ''
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = (Resolve-Path -LiteralPath $Directory).ProviderPath
$files = @(Get-ChildItem -LiteralPath $root -File)
$localFiles = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($f in $files) { [void]$localFiles.Add($f.Name) }

function Read-PeImports([string]$Path) {
    [byte[]]$bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 256 -or [BitConverter]::ToUInt16($bytes, 0) -ne 0x5A4D) { throw "GPL_GATE_BAD_PE: $Path" }
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($pe -lt 0 -or $pe + 256 -gt $bytes.Length -or [BitConverter]::ToUInt32($bytes, $pe) -ne 0x4550) { throw "GPL_GATE_BAD_PE: $Path" }
    $secCount = [BitConverter]::ToUInt16($bytes, $pe + 6)
    $optSize = [BitConverter]::ToUInt16($bytes, $pe + 20)
    $opt = $pe + 24
    $magic = [BitConverter]::ToUInt16($bytes, $opt)
    $dirs = switch ($magic) { 0x20B { $opt + 112 } 0x10B { $opt + 96 } default { throw "GPL_GATE_BAD_PE: $Path" } }
    $secs = $opt + $optSize
    function RvaToOffset([uint32]$rva) {
        for ($i = 0; $i -lt $secCount; $i++) {
            $at = $secs + $i * 40
            $va = [BitConverter]::ToUInt32($bytes, $at + 12)
            $rs = [BitConverter]::ToUInt32($bytes, $at + 16)
            if ($rva -ge $va -and [long]$rva -lt [long]$va + $rs) {
                return [int]([long][BitConverter]::ToUInt32($bytes, $at + 20) + $rva - $va)
            }
        }
        throw "GPL_GATE_BAD_RVA: $Path"
    }
    $impRva = [BitConverter]::ToUInt32($bytes, $dirs + 8)
    if ($impRva -eq 0) { return @() }
    $at = RvaToOffset $impRva
    $list = [Collections.Generic.List[string]]::new()
    for ($e = 0; $e -lt 1024; $e++) {
        $nameRva = [BitConverter]::ToUInt32($bytes, $at + 12)
        if ($nameRva -eq 0) { break }
        $start = RvaToOffset $nameRva
        $end = $start
        while ($end -lt $bytes.Length -and $bytes[$end] -ne 0) { $end++ }
        $list.Add([Text.Encoding]::ASCII.GetString($bytes, $start, $end - $start))
        $at += 20
    }
    return $list.ToArray()
}

function Resolve-PeClosure([string[]]$Roots) {
    $q = [Collections.Generic.Queue[string]]::new()
    foreach ($r in $Roots) { $q.Enqueue($r) }
    $visited = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $graph = [ordered]@{}
    $next = ''
    while ($q.Count -gt 0) {
        $next = $q.Dequeue()
        if (-not $visited.Add($next)) { continue }
        $full = Join-Path $root $next
        if (!(Test-Path -LiteralPath $full -PathType Leaf)) { throw "GPL_GATE_MISSING_FILE: $next" }
        $imps = @(Read-PeImports $full)
        $graph[$next] = $imps
        foreach ($imp in $imps) {
            if ($localFiles.Contains($imp)) {
                $q.Enqueue($imp)
            } elseif ($imp -notmatch '^(?i)(api-ms-win-|ext-ms-)') {
                $sys = Join-Path ([Environment]::SystemDirectory) $imp
                if (!(Test-Path -LiteralPath $sys -PathType Leaf)) {
                    throw "GPL_GATE_MISSING_PE_DEP: $next -> $imp"
                }
            }
        }
    }
    return @{ Visited = $visited; Graph = $graph }
}

# 1. Strict regex separation: LGPL group vs GPL group
$lgplExes = @($files | Where-Object { $_.Name -cmatch '^(ffmpeg|ffprobe)\.exe$' } | ForEach-Object Name)
$gplExes  = @($files | Where-Object { $_.Name -cmatch '^(ffmpeg|ffprobe)-gpl\.exe$|^autocard-optical-gpl\.exe$' } | ForEach-Object Name)
if ($lgplExes.Count -ne 2) { throw "GPL_GATE_LGPL_EXES: expected ffmpeg.exe + ffprobe.exe, found: $($lgplExes -join ', ')" }

$avModules = @('avcodec', 'avdevice', 'avfilter', 'avformat', 'avutil', 'swresample', 'swscale')
$lgplAvDlls = [ordered]@{}
$gplAvDlls  = [ordered]@{}
foreach ($m in $avModules) {
    $l = @($files | Where-Object { $_.Name -cmatch "^$m-\d+\.dll$" } | ForEach-Object Name)
    if ($l.Count -ne 1) { throw "GPL_GATE_LGPL_AV: expected exactly 1 $m-<major>.dll, found $($l.Count)" }
    $lgplAvDlls[$m] = $l[0]

    $g = @($files | Where-Object { $_.Name -cmatch "^$m-gpl-\d+\.dll$" } | ForEach-Object Name)
    if ($g.Count -gt 1) { throw "GPL_GATE_GPL_AV: duplicate $m-gpl-<major>.dll" }
    if ($g.Count -eq 1) { $gplAvDlls[$m] = $g[0] }
}

$hasGplGroup = $gplExes.Count -gt 0 -or $gplAvDlls.Count -gt 0
if (-not $hasGplGroup -and -not $AllowGplAbsent) {
    throw 'GPL_GATE_MISSING_GPL_GROUP: GPL group binaries are absent (pass -AllowGplAbsent for LGPL-only validation).'
}
if ($hasGplGroup) {
    if ($gplExes.Count -ne 3) { throw "GPL_GATE_GPL_EXES: expected ffmpeg-gpl.exe + ffprobe-gpl.exe + autocard-optical-gpl.exe, found: $($gplExes -join ', ')" }
    if ($gplAvDlls.Count -ne 7) { throw "GPL_GATE_GPL_AV_COUNT: expected all 7 *-gpl-*.dll libraries, found $($gplAvDlls.Count)" }
}

# 2. A4: PE closure + strict zero-cross-contamination
$gplForbiddenPattern = '(?i)(-gpl-\d+\.dll$|libx264|libx265|libdavs2|libdvdread|libdvdnav|libcdio)'
$lgplRoots = @($lgplExes) + @($lgplAvDlls.Values)
$lgplClosure = Resolve-PeClosure -Roots $lgplRoots
$lgplGplHits = @($lgplClosure.Visited | Where-Object { $_ -match $gplForbiddenPattern })
if ($lgplGplHits.Count -gt 0) {
    throw "GPL_GATE_A4_CONTAMINATION: LGPL closure imported GPL modules: $($lgplGplHits -join ', ')"
}

$gplClosure = $null
if ($hasGplGroup) {
    $gplRoots = @($gplExes) + @($gplAvDlls.Values)
    $gplClosure = Resolve-PeClosure -Roots $gplRoots
    $lgplAvPattern = '^(?i)(avcodec|avdevice|avfilter|avformat|avutil|swresample|swscale)-\d+\.dll$'
    $gplCrossHits = @($gplClosure.Visited | Where-Object { $_ -match $lgplAvPattern })
    if ($gplCrossHits.Count -gt 0) {
        throw "GPL_GATE_ISOLATION_FAIL: GPL group imported unsuffixed LGPL av*/sw* DLLs: $($gplCrossHits -join ', ')"
    }
    $optImps = $gplClosure.Graph['autocard-optical-gpl.exe']
    foreach ($req in @('libdvdnav-4.dll', 'libdvdread-8.dll', 'libcdio_cdda-2.dll', 'libcdio-21.dll')) {
        if ($req -notin $optImps) { throw "GPL_GATE_OPTICAL_GPL: autocard-optical-gpl.exe missing $req" }
    }
}

# 3. A1 & A2: Runtime license and capability checks
$ffLgpl = Join-Path $root 'ffmpeg.exe'
$lgplBuildconf = (& $ffLgpl -hide_banner -buildconf) -join "`n"
$lgplLicense   = (& $ffLgpl -hide_banner -L) -join "`n"
if ($lgplBuildconf -match '--enable-gpl|--enable-nonfree') { throw 'GPL_GATE_A1_FAIL: LGPL buildconf contains --enable-gpl or --enable-nonfree' }
if ($lgplLicense -notmatch '(?s)GNU Lesser General Public License.*version 3') { throw 'GPL_GATE_A1_FAIL: LGPL -L does not declare LGPL v3+' }

$lgplEnc = (& $ffLgpl -hide_banner -encoders) -join "`n"
$lgplDec = (& $ffLgpl -hide_banner -decoders) -join "`n"
$lgplFlt = (& $ffLgpl -hide_banner -filters) -join "`n"
$lgplDmx = (& $ffLgpl -hide_banner -demuxers) -join "`n"
foreach ($forbid in @(
    @{Name='libx264'; Text=$lgplEnc}, @{Name='libx265'; Text=$lgplEnc},
    @{Name='libdavs2'; Text=$lgplDec}, @{Name='dvdvideo'; Text=$lgplDmx}, @{Name='libcdio'; Text=$lgplDmx}
)) {
    if ($forbid.Text -match "\b$([regex]::Escape($forbid.Name))\b") { throw "GPL_GATE_A2_FAIL: LGPL build still exposes $($forbid.Name)" }
}
if ($lgplFlt -match '(?m)^\s*[T.][S.][C.]?\s+eq\s+') { throw 'GPL_GATE_A2_FAIL: LGPL build still exposes GPL filter eq' }
foreach ($req in @(
    @{Name='h264_mf'; Text=$lgplEnc}, @{Name='hevc_mf'; Text=$lgplEnc},
    @{Name='libuavs3d'; Text=$lgplDec}, @{Name='libzvbi_teletextdec'; Text=$lgplDec}, @{Name='libaribcaption'; Text=$lgplDec},
    @{Name='lutyuv'; Text=$lgplFlt}, @{Name='libplacebo'; Text=$lgplFlt}, @{Name='zscale'; Text=$lgplFlt}
)) {
    if ($req.Text -notmatch "\b$([regex]::Escape($req.Name))\b") { throw "GPL_GATE_A2_FAIL: LGPL build missing required capability $($req.Name)" }
}

$gplVerified = $false
if ($hasGplGroup) {
    $ffGpl = Join-Path $root 'ffmpeg-gpl.exe'
    $gplBuildconf = (& $ffGpl -hide_banner -buildconf) -join "`n"
    $gplLicense   = (& $ffGpl -hide_banner -L) -join "`n"
    if ($gplBuildconf -notmatch '--enable-gpl' -or $gplBuildconf -notmatch '--build-suffix=-gpl') {
        throw 'GPL_GATE_A1_GPL: ffmpeg-gpl.exe missing --enable-gpl or --build-suffix=-gpl'
    }
    if ($gplLicense -notmatch '(?s)GNU General Public License.*version 3') {
        throw 'GPL_GATE_A1_GPL: ffmpeg-gpl.exe -L does not declare GPL v3+'
    }
    $gplEnc = (& $ffGpl -hide_banner -encoders) -join "`n"
    $gplDec = (& $ffGpl -hide_banner -decoders) -join "`n"
    $gplDmx = (& $ffGpl -hide_banner -demuxers) -join "`n"
    foreach ($req in @(
        @{Name='libx264'; Text=$gplEnc}, @{Name='libx265'; Text=$gplEnc},
        @{Name='libdavs2'; Text=$gplDec}, @{Name='dvdvideo'; Text=$gplDmx}, @{Name='libcdio'; Text=$gplDmx}
    )) {
        if ($req.Text -notmatch "\b$([regex]::Escape($req.Name))\b") { throw "GPL_GATE_A2_GPL: ffmpeg-gpl.exe missing $($req.Name)" }
    }
    $optVer = (& (Join-Path $root 'autocard-optical-gpl.exe') --version) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $optVer -notmatch 'GPL-3\.0-or-later') {
        throw 'GPL_GATE_OPTICAL_VER: autocard-optical-gpl.exe --version failed'
    }
    $gplVerified = $true
}

# 4. A10: Optional standalone isolation check in an empty temp directory
$a10Passed = $false
if ($VerifyStandaloneGpl -and $hasGplGroup) {
    $isoDir = Join-Path ([IO.Path]::GetTempPath()) ('autocard-gpl-a10-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $isoDir -Force | Out-Null
    try {
        foreach ($f in $gplClosure.Visited) {
            Copy-Item -LiteralPath (Join-Path $root $f) -Destination (Join-Path $isoDir $f) -Force
        }
        $isoOut = Join-Path $isoDir 'a10-x264.mp4'
        & (Join-Path $isoDir 'ffmpeg-gpl.exe') -nostdin -hide_banner -v error -y -f lavfi -i 'testsrc2=size=320x180:rate=25:duration=1' -c:v libx264 -preset ultrafast -crf 23 $isoOut
        if ($LASTEXITCODE -ne 0 -or !(Test-Path $isoOut) -or (Get-Item $isoOut).Length -lt 512) {
            throw 'GPL_GATE_A10_FAIL: standalone ffmpeg-gpl.exe x264 encode failed'
        }
        $null = & (Join-Path $isoDir 'autocard-optical-gpl.exe') --version
        if ($LASTEXITCODE -ne 0) { throw 'GPL_GATE_A10_FAIL: standalone autocard-optical-gpl.exe failed' }
        $a10Passed = $true
    } finally {
        Remove-Item -LiteralPath $isoDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

$totalBytes = ($files | Measure-Object Length -Sum).Sum
$report = [ordered]@{
    Status              = 'Passed'
    Directory           = $root
    TotalFiles          = $files.Count
    TotalMB             = [math]::Round($totalBytes / 1MB, 2)
    LgplClosureCount    = $lgplClosure.Visited.Count
    LgplGplImportCount  = 0
    HasGplGroup         = $hasGplGroup
    GplClosureCount     = if ($gplClosure) { $gplClosure.Visited.Count } else { 0 }
    GplVerified         = $gplVerified
    StandaloneA10Passed = $a10Passed
    LgplAvDlls          = $lgplAvDlls
    GplAvDlls           = $gplAvDlls
}
if ($ReportPath) {
    New-Item -ItemType Directory -Path (Split-Path -Parent $ReportPath) -Force | Out-Null
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $ReportPath -Encoding utf8
}
Write-Output ("FFMPEG_GPL_GATE_OK: LGPL({0} PE, 0 GPL imports), GPL({1} PE, verified={2}, A10={3}), Total={4} MB" -f $report.LgplClosureCount, $report.GplClosureCount, $report.GplVerified, $report.StandaloneA10Passed, $report.TotalMB)
