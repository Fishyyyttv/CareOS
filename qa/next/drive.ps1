# Boot careos.iso headless under QEMU, wait for the desktop, then run a list of
# steps and save screenshots as PNG.
#   powershell -File qa\next\drive.ps1 -Prefix shell -Steps "sleep:3","shot:home","key:esc","shot:desk"
# Steps:  down / up (left button, for drags)   sleep:<s>   shot:<name>   key:<qcode[+qcode...]>   type:<text>   click:<x>,<y>  move:<x>,<y>
# Build the ISO with QA_AUTOLOGIN=1 so the login gate does not block the run.
param([string[]]$Steps = @("sleep:3","shot:desk"), [string]$Prefix = "next", [string]$OutDir = "qa\next\shots",
      [int]$Port = 4477, [string]$WaitFor = "entering main loop", [int]$BootTimeout = 240, [int]$Tries = 6, [string]$Iso = "careos.iso", [string]$Audio = "", [string]$QemuLog = "", [string]$Accel = "", [string]$Extra = "")

Add-Type -AssemblyName System.Drawing
$qemu = "C:\Program Files\qemu\qemu-system-x86_64.exe"
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$out = Join-Path $root $OutDir
New-Item -ItemType Directory -Force -Path $out | Out-Null
$log = Join-Path $out "$Prefix.log"

function Save-Png([string]$ppm, [string]$png) {
  $b = [System.IO.File]::ReadAllBytes($ppm)
  $pos = 2; $tok = @()
  while ($tok.Count -lt 3) {
    while ([char]$b[$pos] -match '\s') { $pos++ }
    $s = ""; while (-not ([char]$b[$pos] -match '\s')) { $s += [char]$b[$pos]; $pos++ }
    $tok += $s
  }
  $pos++
  $w = [int]$tok[0]; $h = [int]$tok[1]
  $bmp = New-Object System.Drawing.Bitmap($w,$h,[System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
  $d = $bmp.LockBits((New-Object System.Drawing.Rectangle(0,0,$w,$h)),
        [System.Drawing.Imaging.ImageLockMode]::WriteOnly,[System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
  $row = New-Object byte[] $d.Stride
  for ($y=0; $y -lt $h; $y++) {
    $src = $pos + $y*$w*3
    for ($x=0; $x -lt $w; $x++) { $row[$x*3]=$b[$src+$x*3+2]; $row[$x*3+1]=$b[$src+$x*3+1]; $row[$x*3+2]=$b[$src+$x*3] }
    [System.Runtime.InteropServices.Marshal]::Copy($row,0,[IntPtr]::Add($d.Scan0,$y*$d.Stride),$d.Stride)
  }
  $bmp.UnlockBits($d); $bmp.Save($png,[System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
  Remove-Item $ppm -Force
}

$p = $null; $ready = $false
for ($try = 1; $try -le $Tries -and -not $ready; $try++) {
  if (Test-Path $log) { Remove-Item $log -Force }
  $p = Start-Process -FilePath $qemu -PassThru -ArgumentList (@(
    "-m","2048M","-smp","2","-cdrom",(Join-Path $root $Iso),"-no-reboot","-boot","d",
    "-serial","file:$log","-vga","std","-machine","pc,usb=off","-display","none",
    "-qmp","tcp:127.0.0.1:$Port,server,nowait") + $(if ($Accel) { @("-accel",$Accel) } else { @() }) + $(if ($Extra) { $Extra -split " " } else { @() }) + $(if ($Audio) { @("-audiodev","wav,id=snd,path=$Audio","-device","intel-hda","-device","hda-output,audiodev=snd") } else { @() }) + $(if ($QemuLog) { @("-d","int,cpu_reset,guest_errors","-D",$QemuLog) } else { @() }))
  $t0 = Get-Date
  while (((Get-Date) - $t0).TotalSeconds -lt $BootTimeout) {
    Start-Sleep -Milliseconds 700
    if ($p.HasExited) { break }
    if ((Test-Path $log) -and (Select-String -Path $log -Pattern $WaitFor -Quiet)) { $ready = $true; break }
  }
  if (-not $ready) { Write-Output "boot attempt $try did not reach the desktop"; if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } }
}
if (-not $ready) { Write-Output "FAILED: no desktop"; Get-Content $log -Tail 15; exit 1 }

$cli = New-Object System.Net.Sockets.TcpClient("127.0.0.1",$Port)
$ns = $cli.GetStream()
$sr = New-Object System.IO.StreamReader($ns)
$sw = New-Object System.IO.StreamWriter($ns); $sw.AutoFlush = $true
$sr.ReadLine() | Out-Null
$sw.WriteLine('{"execute":"qmp_capabilities"}'); $sr.ReadLine() | Out-Null
function Invoke-Qmp([string]$j) {
  $sw.WriteLine($j); $x = $sr.ReadLine()
  while ($x -match '"event"') { $x = $sr.ReadLine() }
  return $x
}
function Send-Keys([string[]]$codes) {
  $ks = ($codes | ForEach-Object { '{"type":"qcode","data":"' + $_ + '"}' }) -join ","
  Invoke-Qmp ('{"execute":"send-key","arguments":{"keys":[' + $ks + ']}}') | Out-Null
  Start-Sleep -Milliseconds 120
}
$map = @{ ' '='spc'; '.'='dot'; ','='comma'; '/'='slash'; '-'='minus'; '='='equal'; ';'='semicolon'; "'"='apostrophe' }
$smap = @{ ':'='semicolon'; '_'='minus'; '?'='slash'; '#'='3'; '&'='7'; '%'='5'; '('='9'; ')'='0'; '!'='1'; '@'='2'; '+'='equal'; '{'='bracket_left'; '}'='bracket_right'; '$'='4'; '>'='dot'; '"'='apostrophe'; '*'='8' }
$mx = 0; $my = 0
function Move-Rel([int]$dx, [int]$dy) {
  Invoke-Qmp ('{"execute":"input-send-event","arguments":{"events":[{"type":"rel","data":{"axis":"x","value":' + $dx + '}},{"type":"rel","data":{"axis":"y","value":' + $dy + '}}]}}') | Out-Null
  Start-Sleep -Milliseconds 30
}
foreach ($s in (($Steps -join ";") -split ";")) {
  $k, $v = $s -split ":", 2
  switch ($k) {
    "sleep" { Start-Sleep -Milliseconds ([int]([double]$v * 1000)) }
    "shot"  {
      $ppm = Join-Path $out "$Prefix-$v.ppm"
      Invoke-Qmp ('{"execute":"screendump","arguments":{"filename":"' + ($ppm -replace '\\','\\') + '"}}') | Out-Null
      Start-Sleep -Milliseconds 400
      Save-Png $ppm (Join-Path $out "$Prefix-$v.png")
      Write-Output "wrote $OutDir\$Prefix-$v.png"
    }
    "key"   { Send-Keys ($v -split "\+") }
    # Hold / let go of a key (e.g. kdown:alt;key:tab;key:tab;shot:x;kup:alt for the Alt+Tab switcher).
    "kdown" { Invoke-Qmp ('{"execute":"input-send-event","arguments":{"events":[{"type":"key","data":{"down":true,"key":{"type":"qcode","data":"' + $v + '"}}}]}}') | Out-Null; Start-Sleep -Milliseconds 120 }
    "kup"   { Invoke-Qmp ('{"execute":"input-send-event","arguments":{"events":[{"type":"key","data":{"down":false,"key":{"type":"qcode","data":"' + $v + '"}}}]}}') | Out-Null; Start-Sleep -Milliseconds 120 }
    "type"  {
      foreach ($ch in $v.ToCharArray()) {
        $c = [string]$ch
        if ($smap.ContainsKey($c)) { Send-Keys @("shift", $smap[$c]) }
        elseif ($map.ContainsKey($c)) { Send-Keys @($map[$c]) }
        elseif ($c -cmatch '[A-Z]') { Send-Keys @("shift", $c.ToLower()) }
        else { Send-Keys @($c) }
      }
    }
    "home"  { for ($i = 0; $i -lt 40; $i++) { Move-Rel -120 -120 }; $mx = 0; $my = 0 }   # park the pointer at 0,0
    "move"  {
      $xy = $v -split ","; $tx = [int]$xy[0]; $ty = [int]$xy[1]
      while ($mx -ne $tx -or $my -ne $ty) {
        $dx = [Math]::Max(-4, [Math]::Min(4, $tx - $mx)); $dy = [Math]::Max(-4, [Math]::Min(4, $ty - $my))
        Move-Rel $dx $dy; $mx += $dx; $my += $dy
      }
    }
    "down" { Invoke-Qmp ('{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":true,"button":"left"}}]}}') | Out-Null; Start-Sleep -Milliseconds 120 }
    "up"   { Invoke-Qmp ('{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":false,"button":"left"}}]}}') | Out-Null; Start-Sleep -Milliseconds 120 }
    # Wheel notches (wheel:3 up, wheel:-3 down) and the middle button.
    "wheel" {
      $b = if ([int]$v -gt 0) { "wheel-up" } else { "wheel-down" }
      for ($i = 0; $i -lt [Math]::Abs([int]$v); $i++) {
        foreach ($d in "true", "false") { Invoke-Qmp ('{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":' + $d + ',"button":"' + $b + '"}}]}}') | Out-Null }
        Start-Sleep -Milliseconds 60
      }
    }
    "mdown" { Invoke-Qmp '{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":true,"button":"middle"}}]}}' | Out-Null; Start-Sleep -Milliseconds 120 }
    "mup"   { Invoke-Qmp '{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":false,"button":"middle"}}]}}' | Out-Null; Start-Sleep -Milliseconds 120 }
    "rclick" {
      Invoke-Qmp '{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":true,"button":"right"}}]}}' | Out-Null
      Start-Sleep -Milliseconds 120
      Invoke-Qmp '{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":false,"button":"right"}}]}}' | Out-Null
      Start-Sleep -Milliseconds 200
    }
    "click" {
      Invoke-Qmp '{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":true,"button":"left"}}]}}' | Out-Null
      Start-Sleep -Milliseconds 120
      Invoke-Qmp '{"execute":"input-send-event","arguments":{"events":[{"type":"btn","data":{"down":false,"button":"left"}}]}}' | Out-Null
      Start-Sleep -Milliseconds 200
    }
  }
}
$cli.Close()
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
Write-Output "done"
