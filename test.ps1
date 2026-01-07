param(
  [string]$Video = ".\demo.mp4",
  [string]$BuildDir = ".\build",
  [ValidateSet("Release","Debug")]
  [string]$Config = "Release",
  [ValidateSet("file","udp","both")]
  [string]$Mode = "both",

  [int]$Port = 12345,
  [int]$IntervalMs = 200,
  [int]$Warmup = 2,
  [int]$Measure = 10,
  [switch]$WarmupNoSave = $true,

  [string]$OutDir = ".\test_out"
)

$ErrorActionPreference = "Stop"

function Assert-Exists([string]$Path, [string]$Hint) {
  if (!(Test-Path $Path)) {
    throw "Not found: $Path`nHint: $Hint"
  }
}

function Ensure-Dir([string]$Path) {
  if (!(Test-Path $Path)) { New-Item -ItemType Directory -Path $Path | Out-Null }
}

function Count-Jpg([string]$Path) {
  if (!(Test-Path $Path)) { return 0 }
  return (Get-ChildItem -Path $Path -Recurse -Filter *.jpg -ErrorAction SilentlyContinue | Measure-Object).Count
}

function Merge-Logs([string]$OutMerged, [string]$StdoutLog, [string]$StderrLog) {
  $sep1 = "----- STDOUT ($StdoutLog) -----"
  $sep2 = "----- STDERR ($StderrLog) -----"
  $content = @()
  if (Test-Path $StdoutLog) { $content += $sep1; $content += Get-Content $StdoutLog }
  if (Test-Path $StderrLog) { $content += ""; $content += $sep2; $content += Get-Content $StderrLog }
  $content | Set-Content -Encoding UTF8 $OutMerged
}

function Tail-ImportantLines([string]$MergedLog) {
  if (!(Test-Path $MergedLog)) { return }
  $lines = Get-Content $MergedLog -Tail 250
  $keep = $lines | Where-Object {
    $_ -match 'Init timings' -or
    $_ -match 'Summary' -or
    $_ -match 'avg=' -or
    $_ -match 'min=' -or
    $_ -match 'max=' -or
    $_ -match 'Saved' -or
    $_ -match 'warmup' -or
    $_ -match 'measure' -or
    $_ -match 'Done\.' -or
    $_ -match 'Video packets' -or
    $_ -match 'decoded_frames' -or
    $_ -match 'error' -or
    $_ -match 'ERROR'
  }
  if ($keep.Count -gt 0) {
    Write-Host ""
    Write-Host "---- Key lines from $MergedLog ----"
    $keep | ForEach-Object { Write-Host $_ }
    Write-Host "----------------------------------"
  }
}

# Resolve inputs/exes
$VideoPath = (Resolve-Path $Video).Path
$ExeGrab   = (Resolve-Path (Join-Path $BuildDir "$Config\grab_frames.exe")).Path
$ExePush   = (Resolve-Path (Join-Path $BuildDir "$Config\file2udp.exe")).Path

Assert-Exists $VideoPath "Put demo.mp4 next to test.ps1 or pass -Video <path>"
Assert-Exists $ExeGrab   "Build first: cmake --build build --config $Config"
Assert-Exists $ExePush   "Build first: cmake --build build --config $Config"

Ensure-Dir $OutDir
$LogsDir = Join-Path $OutDir "logs"
Ensure-Dir $LogsDir

$warmupNoSaveArg = @()
if ($WarmupNoSave) { $warmupNoSaveArg = @("--warmup-no-save","1") }

function Run-Proc([string]$Exe, [string[]]$ArgList, [string]$Tag) {
  if ($null -eq $ArgList -or $ArgList.Count -eq 0) {
    throw "Run-Proc ArgList is null/empty for tag=$Tag"
  }
  if ($ArgList | Where-Object { $null -eq $_ }) {
    throw "Run-Proc ArgList contains null element for tag=$Tag"
  }

  $ts = (Get-Date).ToString("yyyyMMdd_HHmmss")
  $stdoutLog = Join-Path $LogsDir ("{0}_{1}.out.log" -f $Tag, $ts)
  $stderrLog = Join-Path $LogsDir ("{0}_{1}.err.log" -f $Tag, $ts)
  $mergedLog = Join-Path $LogsDir ("{0}_{1}.merged.log" -f $Tag, $ts)

  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  $p = Start-Process -FilePath $Exe -ArgumentList $ArgList -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $stdoutLog -RedirectStandardError $stderrLog
  $sw.Stop()

  Merge-Logs $mergedLog $stdoutLog $stderrLog

  return @{
    ExitCode  = $p.ExitCode
    WallMs    = $sw.ElapsedMilliseconds
    MergedLog = $mergedLog
  }
}

function Run-Grab([string]$InputUrl, [string]$OutSubdir, [string]$Tag) {
  $outPath = Join-Path $OutDir $OutSubdir
  Ensure-Dir $outPath

  $before = Count-Jpg $outPath

  # 注意：不要使用变量名 $args（它是 PowerShell 内置变量）
  $argList = @(
    "--in", $InputUrl,
    "--out", $outPath,
    "--interval-ms", "$IntervalMs",
    "--warmup", "$Warmup",
    "--measure", "$Measure"
  ) + $warmupNoSaveArg

  Write-Host ""
  Write-Host "==> grab_frames $Tag"
  Write-Host "    Input: $InputUrl"
  Write-Host "    Out:   $outPath"
  Write-Host "    Args:  $($argList -join ' ')"

  # 用命名参数，避免数组被展开导致 ArgumentList 为空
  $r = Run-Proc -Exe $ExeGrab -ArgList $argList -Tag ("grab_" + $Tag)

  $after = Count-Jpg $outPath
  $delta = $after - $before

  $expected = $Measure
  if (-not $WarmupNoSave) { $expected = $Warmup + $Measure }

  Write-Host ("    ExitCode={0}, WallTime={1}ms, NewJpg={2}, Expected>={3}" -f $r.ExitCode, $r.WallMs, $delta, $expected)
  Write-Host ("    Log: {0}" -f $r.MergedLog)

  if ($r.ExitCode -ne 0) {
    Tail-ImportantLines $r.MergedLog
    throw "grab_frames failed (exit code $($r.ExitCode))."
  }
  if ($delta -lt $expected) {
    Tail-ImportantLines $r.MergedLog
    throw "JPG count check failed: got $delta, expected >= $expected."
  }

  Tail-ImportantLines $r.MergedLog
}

function Run-Udp-Flow() {
  # 关键：${Port} 用来截断变量名，避免 $Port?xxx 被当成一个变量名
  $udpOut = "udp://127.0.0.1:${Port}?pkt_size=1316"
  $udpIn  = "udp://127.0.0.1:${Port}?fifo_size=5000000&overrun_nonfatal=1"

  Write-Host ""
  Write-Host "==> file2udp (start)"
  Write-Host "    In:  $VideoPath"
  Write-Host "    Out: $udpOut"

  $pushArgs = @("--in", $VideoPath, "--out", $udpOut, "--loop")

  $ts = (Get-Date).ToString("yyyyMMdd_HHmmss")
  $stdoutLog = Join-Path $LogsDir ("file2udp_{0}.out.log" -f $ts)
  $stderrLog = Join-Path $LogsDir ("file2udp_{0}.err.log" -f $ts)
  $mergedLog = Join-Path $LogsDir ("file2udp_{0}.merged.log" -f $ts)

  $push = Start-Process -FilePath $ExePush -ArgumentList $pushArgs -NoNewWindow -PassThru `
           -RedirectStandardOutput $stdoutLog -RedirectStandardError $stderrLog

  try {
    Start-Sleep -Seconds 1
    Run-Grab $udpIn "shots_udp" "udp"
  }
  finally {
    Write-Host ""
    Write-Host "==> file2udp (stop)"
    if ($push -and !$push.HasExited) {
      Stop-Process -Id $push.Id -Force
      Start-Sleep -Milliseconds 200
    }
    Merge-Logs $mergedLog $stdoutLog $stderrLog
    Write-Host ("    Log: {0}" -f $mergedLog)
    Tail-ImportantLines $mergedLog
  }
}

Write-Host "Video:   $VideoPath"
Write-Host "Config:  $Config"
Write-Host "Mode:    $Mode"
Write-Host "OutDir:  $OutDir"

if ($Mode -eq "file" -or $Mode -eq "both") {
  Run-Grab $VideoPath "shots_file" "file"
}
if ($Mode -eq "udp" -or $Mode -eq "both") {
  Run-Udp-Flow
}

Write-Host ""
Write-Host "ALL TESTS PASSED."
