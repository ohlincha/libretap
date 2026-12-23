# Runs Tick against real .NET (WCF) and socket programs on Windows 10/11; started by a scheduled task in the user's own
# session (windows are needed). Everything stays in the folder this file is in; results in out\. Ends only processes it
# started or that its own Tick started. The Linux side (tick-w11.sh) copies, builds, starts it and checks out\.
$ErrorActionPreference = 'Continue'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $here
$out = Join-Path $here 'out'
$url = 'net.tcp://127.0.0.1:5877/tick'
$stop = (Get-Date).AddSeconds(440)
$mine = @()
function Say($t) { Add-Content -Encoding ASCII (Join-Path $out 'driver.log') ("{0:HH:mm:ss} {1}" -f (Get-Date), $t) }
Add-Type -ReferencedAssemblies System.Drawing @'
using System; using System.Drawing; using System.Runtime.InteropServices;
public static class Shot {
  [StructLayout(LayoutKind.Sequential)] struct R { public int l, t, r, b; }
  [DllImport("user32.dll", CharSet = CharSet.Ansi)] static extern IntPtr FindWindowA(string c, string n);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  public static bool Window(string cls, string file) {
    IntPtr h = FindWindowA(cls, null); R r;
    if (h == IntPtr.Zero || !GetWindowRect(h, out r)) return false;
    SetForegroundWindow(h); System.Threading.Thread.Sleep(400);
    using (Bitmap b = new Bitmap(r.r - r.l, r.b - r.t)) {
      using (Graphics g = Graphics.FromImage(b)) {   // from the window itself: works with a locked screen, too
        IntPtr dc = g.GetHdc(); bool ok = PrintWindow(h, dc, 2); g.ReleaseHdc(dc);
        if (!ok) return false;
      }
      b.Save(file);
    }
    return true;
  }
}
'@
[void][Shot]::SetProcessDPIAware()
function Start-Mine($exe, $argv) {
    if ($argv) { $p = Start-Process -FilePath (Join-Path $here $exe) -ArgumentList $argv -WorkingDirectory $here -PassThru }
    else { $p = Start-Process -FilePath (Join-Path $here $exe) -WorkingDirectory $here -PassThru }
    $null = $p.Handle                               # keeps the exit code readable
    $script:mine += $p
    return $p
}
function Kids($id) { @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$id" | Where-Object { $_.ExecutablePath -like "$here\*" }) }
function Shut($p) {                                 # politely, then by its number
    if ($p -and -not $p.HasExited) { [void]$p.CloseMainWindow(); if (-not $p.WaitForExit(3000)) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
}
function End-Tick($t, $name) {
    & .\tickctl.exe status 2>&1 | Out-File -Encoding ASCII (Join-Path $out "$name.status.txt")
    try { [void][Shot]::Window('TickRecorder', (Join-Path $out "$name.png")) } catch { Say "$name no picture: $_" }
    & .\tickctl.exe close | Out-Null
    if (-not $t.WaitForExit(8000)) { Say "$name Tick did not close"; Stop-Process -Id $t.Id -Force -ErrorAction SilentlyContinue; Start-Sleep 1 }
    else { Say "$name Tick closed" }
    if (Test-Path TickSessions) { Move-Item TickSessions (Join-Path $out "$name.sessions") }
}
function Wait-End($log, $sec) {                     # the client writes its last line when it ends by itself
    for ($i = 0; $i -lt $sec * 5; $i++) {
        if ((Test-Path $log) -and (Select-String -Quiet -Path $log -Pattern '^end ')) { return $true }
        Start-Sleep -Milliseconds 200
    }
    return $false
}
function Alive($log) {                              # is the client's process still there after its last line?
    $m = Select-String -Path $log -Pattern '^pid (\d+)' | Select-Object -Last 1
    if (-not $m) { return 'unknown' }
    $id = [int]$m.Matches[0].Groups[1].Value
    for ($i = 0; $i -lt 25; $i++) {
        $p = Get-Process -Id $id -ErrorAction SilentlyContinue
        if (-not $p -or $p.Path -notlike "$here\*") { return 'ended' }
        Start-Sleep -Milliseconds 200
    }
    Stop-Process -Id $id -Force -ErrorAction SilentlyContinue
    return 'HANGS'
}
try {
    Say 'start'
    $server = Start-Mine 'pair64.exe' "server $url 295 out\server.log"
    Start-Sleep 3
    foreach ($b in 64, 32) {                        # without Tick
        $p = Start-Mine "pair$b.exe" "client $url 400 5 out\plain$b.log"
        [void](Wait-End "out\plain$b.log" 40); Say "plain$b $(Alive "out\plain$b.log")"
    }
    foreach ($b in 64, 32) {                        # Tick first
        $t = Start-Mine 'Tick.exe' "/run `"$here\pair$b.exe`" client $url 400 5 out\run$b.log"
        [void](Wait-End "out\run$b.log" 40); Say "run$b $(Alive "out\run$b.log")"
        Start-Sleep 1; End-Tick $t "run$b"
    }
    foreach ($b in 64, 32) {                        # the client first, Tick joins it, Tick leaves, the client goes on
        $c = Start-Mine "pair$b.exe" "client $url 500 40 out\join$b.log"
        Start-Sleep 3
        $t = Start-Mine 'Tick.exe' ''
        Start-Sleep 2
        & .\tickctl.exe find 'serial,net' | Out-Null
        & .\tickctl.exe close | Out-Null            # the boxes are kept in Tick.ini
        if (-not $t.WaitForExit(5000)) { Stop-Process -Id $t.Id -Force }
        $t = Start-Mine 'Tick.exe' "`"$here\pair$b.exe`""
        for ($i = 0; $i -lt 40; $i++) {             # the question "restart?" comes a moment after the window
            $a = (& .\tickctl.exe answer no 2>&1 | Out-String); $code = $LASTEXITCODE
            if ($code -eq 0) { break }
            Start-Sleep -Milliseconds 250
        }
        "$i $code $a" | Out-File -Encoding ASCII "out\join$b.answer.txt"
        Start-Sleep 2; & .\tickctl.exe answer ok 2>&1 | Out-File -Append -Encoding ASCII "out\join$b.answer.txt"   # an error box?
        [void](Wait-End "out\join$b.log" 45); Say "join$b $(Alive "out\join$b.log")"
        if ($c.HasExited) { Say "join$b exit code $($c.ExitCode)" }
        Start-Sleep 1; End-Tick $t "join$b"
    }
    Remove-Item Tick.ini -ErrorAction SilentlyContinue
    $k = 0
    foreach ($e in 'fakesocket.exe', 'fakesocket64.exe') { foreach ($m in 'std', 'raw') {
        if ((Get-Date) -gt $stop.AddSeconds(-45)) { Say 'no time for the rest of the socket programs'; continue }
        $k++
        $t = Start-Mine 'Tick.exe' "/run `"$here\$e`" 5811 $m"
        Start-Sleep 5; $run = Kids $t.Id
        for ($i = 0; $i -lt 60 -and (Kids $t.Id | Where-Object { $_.Name -eq $e }); $i++) { Start-Sleep -Milliseconds 250 }
        $left = @(Kids $t.Id | Where-Object { $_.Name -eq $e })
        Say "sock$k $e $m seen=$(@($run | Where-Object { $_.Name -eq $e }).Count) $(if ($left.Count) { 'HANGS' } else { 'ended' })"
        foreach ($x in $left) { Stop-Process -Id $x.ProcessId -Force -ErrorAction SilentlyContinue }
        End-Tick $t "sock$k"
    } }
    $t = Start-Mine 'Tick.exe' "/run `"$here\DemoMeter.exe`" /connect /gain4"
    Start-Sleep 12
    $kid = Kids $t.Id | Where-Object { $_.Name -eq 'DemoMeter.exe' } | Select-Object -First 1
    End-Tick $t 'demo'
    Start-Sleep 2
    $d = if ($kid) { Get-Process -Id $kid.ProcessId -ErrorAction SilentlyContinue }
    Say "demo $(if ($d -and $d.Responding) { 'still works' } else { 'GONE' }) after Tick closed"
    Shut $d
} catch { Say "ERROR $_" }
finally {
    foreach ($p in $mine) { if (-not $p.HasExited) { Shut $p } }
    Say 'end'
    Set-Content -Encoding ASCII (Join-Path $out 'done.txt') 'done'
}
