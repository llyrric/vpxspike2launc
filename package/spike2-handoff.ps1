# SPIKE 2 Launch handoff, started by the SPIKE 2 Launch plugin when a SPIKE 2 table
# is picked in the VPX 10.9 front end. Meanwhile the front end shows a loading message.
#   1. start the game at once through the SPIKE 2 VPX app's own launcher (Play-Spike2Vpx.ps1),
#      writing its progress to handoff.status ("step|text") for the front end to show;
#   2. once SPIKE 2's VPX window is up, write "ready|": the front end closes itself
#      (forced after 8 s);
#   3. after the game, start VPX again with its original arguments (the front end returns
#      to the table). If SPIKE 2 fails before step 2, write "failed|why" and leave the
#      front end running.
# Text arguments arrive base64 (UTF-8). Log: spike2launch.log next to this script.
param(
    [int]$VpxPid,
    [string]$Game,
    [string]$Table,
    [string]$VpxExe,
    [string]$VpxArgs = '',
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$log = Join-Path $PSScriptRoot 'spike2launch.log'
$marker = Join-Path $PSScriptRoot 'handoff.pending'
$status = Join-Path $PSScriptRoot 'handoff.status'
$readyTimeout = 240   # seconds for SPIKE 2's VPX window to appear

function Write-Log([string]$text) {
    $line = '{0:yyyy-MM-dd HH:mm:ss} {1}' -f (Get-Date), $text
    Add-Content -LiteralPath $log -Value $line -Encoding UTF8
}
function Write-Status([string]$state, [string]$text = '') {
    $tmp = "$status.tmp"
    [IO.File]::WriteAllText($tmp, "$state|$text", (New-Object Text.UTF8Encoding $false))
    Move-Item -LiteralPath $tmp -Destination $status -Force
}
function From-Base64([string]$text) {
    if (-not $text) { return '' }
    [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($text))
}
# Last non-empty line of a file another process is still writing
function Get-LastLine([string]$path) {
    try {
        $fs = [IO.File]::Open($path, 'Open', 'Read', 'ReadWrite')
        try { $text = (New-Object IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() }
        $lines = @($text -split "`r?`n" | Where-Object { $_.Trim() })
        if ($lines.Count) { return $lines[-1].Trim() }
    } catch { }
    return ''
}

$windowsApi = @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class S2LWindows {
    delegate bool EnumProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr hWnd, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    // A visible VPX player window that is not in process 'exceptPid'
    public static IntPtr FindPlayer(uint exceptPid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            if (!IsWindowVisible(h)) return true;
            var sb = new StringBuilder(256);
            GetWindowText(h, sb, sb.Capacity);
            if (sb.ToString() != "Visual Pinball Player") return true;
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (pid == exceptPid) return true;
            found = h; return false;
        }, IntPtr.Zero);
        return found;
    }
}
'@

# Keep the log short
if ((Test-Path -LiteralPath $log) -and (Get-Item -LiteralPath $log).Length -gt 512KB) {
    Move-Item -LiteralPath $log -Destination "$log.old" -Force
}

$Game = From-Base64 $Game
$Table = From-Base64 $Table
$VpxExe = From-Base64 $VpxExe
$VpxArgs = From-Base64 $VpxArgs
$restart = $false

try {
    Write-Log "Front end picked '$Table' (SPIKE 2 game '$Game')"
    Write-Status 'step' 'starting'

    # 1. Start the game through SPIKE 2 VPX, with the pairing made in its app
    $setupPath = Join-Path $env:LOCALAPPDATA 'Spike2Vpx\setup.json'
    $setup = [IO.File]::ReadAllText($setupPath, [Text.Encoding]::UTF8) | ConvertFrom-Json
    $pairing = @($setup.games | Where-Object { $_.title -eq $Game }) | Select-Object -First 1
    if (-not $pairing) { throw "no pairing for '$Game' in the SPIKE 2 app" }
    $launcher = Join-Path $env:LOCALAPPDATA 'Programs\SPIKE 2 VPX\Play-Spike2Vpx.ps1'
    if (-not (Test-Path -LiteralPath $launcher)) { throw "SPIKE 2 VPX launcher not found" }
    Write-Log "Starting SPIKE 2: $($pairing.table) with image $($pairing.image)"
    $started = Get-Date
    # Its own PowerShell, so the launcher's stderr lines are just output; quoted for Windows' command line
    function Quote([string]$s) { '"' + ($s -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"' }
    $out = Join-Path $PSScriptRoot 'spike2-last-run.txt'
    $err = Join-Path $PSScriptRoot 'spike2-last-run-errors.txt'
    $psExe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $argLine = '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File {0} -Card {1} -Table {2} -AppGame {3}' -f `
        (Quote $launcher), (Quote $pairing.image), (Quote $pairing.table), (Quote $pairing.title)
    if ($DryRun) { Write-Log "Dry run: $psExe $argLine"; Write-Status 'failed' 'dry run'; return }
    $proc = Start-Process -FilePath $psExe -ArgumentList $argLine -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput $out -RedirectStandardError $err
    Add-Type $windowsApi   # after the start: compiling it takes a second
    $null = $proc.Handle   # keeps the exit code readable after it ends

    # 2. Report progress until SPIKE 2's VPX window is up
    $lastStep = ''
    $player = [IntPtr]::Zero
    while ($true) {
        $player = [S2LWindows]::FindPlayer([uint32]$VpxPid)
        if ($player -ne [IntPtr]::Zero) { break }
        if ($proc.HasExited) {
            $why = Get-LastLine $err
            if (-not $why) { $why = Get-LastLine $out }
            if (-not $why) { $why = "exit code $($proc.ExitCode)" }
            throw "SPIKE 2 stopped: $why"
        }
        if (((Get-Date) - $started).TotalSeconds -gt $readyTimeout) {
            & taskkill.exe /PID $proc.Id /T /F 2>&1 | Out-Null
            throw "SPIKE 2 did not open VPX in $readyTimeout s"
        }
        $step = Get-LastLine $out
        if ($step -match '^Playing in') { $step = 'Opening VPX' }   # printed as soon as VPX starts loading
        if ($step -match '^Untested card build') { $step = $lastStep }   # a note, not a step
        if ($step -and $step -ne $lastStep) {
            $lastStep = $step
            Write-Status 'step' $step
            Write-Log ('  {0:n0} s: {1}' -f ((Get-Date) - $started).TotalSeconds, $step)
        }
        Start-Sleep -Milliseconds 250
    }
    Write-Log ('SPIKE 2 VPX window up after {0:n0} s: closing VPX' -f ((Get-Date) - $started).TotalSeconds)
    Write-Status 'ready'
    $restart = $true

    $vpx = Get-Process -Id $VpxPid -ErrorAction SilentlyContinue
    if ($vpx -and -not $vpx.WaitForExit(8000)) {
        Write-Log 'VPX did not close in 8 s: stopping it'
        Stop-Process -Id $VpxPid -Force -ErrorAction SilentlyContinue
        $vpx.WaitForExit(5000) | Out-Null
    }
    Remove-Item -LiteralPath $marker, $status -Force -ErrorAction SilentlyContinue
    [S2LWindows]::SetForegroundWindow($player) | Out-Null

    # 3. Wait for the game to end
    $proc.WaitForExit()
    foreach ($file in $out, $err) {
        if (Test-Path -LiteralPath $file) {
            foreach ($line in @(Get-Content -LiteralPath $file -Tail 10)) { Write-Log "  $line" }
        }
    }
    Write-Log ('SPIKE 2 finished (exit code {0}) after {1:n0} s' -f $proc.ExitCode, ((Get-Date) - $started).TotalSeconds)
}
catch {
    Write-Log "Error: $($_.Exception.Message)"
    if (-not $restart) {
        # The front end is still running: it shows this and carries on
        Write-Status 'failed' $_.Exception.Message
    }
}
finally {
    Remove-Item -LiteralPath $marker -Force -ErrorAction SilentlyContinue
    if ($restart) {
        Remove-Item -LiteralPath $status -Force -ErrorAction SilentlyContinue
        # Back to the front end
        if ($VpxExe -and (Test-Path -LiteralPath $VpxExe)) {
            Write-Log "Starting the front end again: $VpxExe $VpxArgs"
            $start = @{ FilePath = $VpxExe; WorkingDirectory = (Split-Path -Parent $VpxExe) }
            if ($VpxArgs) { $start.ArgumentList = $VpxArgs }
            Start-Process @start
        }
    }
}
