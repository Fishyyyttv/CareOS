# chirp.ps1: how long after CareOS thinks it is heard does a sound come out of this PC? (VirtualBox, the PC's own output)
param([string]$Mb = "4096", [int]$Sec = 50, [string]$Script = "chirp")
Set-Location D:\careos_work\linux; $env:VBAUDIO = 'was'; $o = 'D:\careos_work\vbox-qa\hear.txt'
$h = Start-Process powershell -ArgumentList '-NoProfile','-ExecutionPolicy','Bypass','-File',"$PWD\qa\linux\hear.ps1",'-Seconds',$Sec -RedirectStandardOutput $o -NoNewWindow -PassThru
$r = py qa\linux\vbox.py $Script $Sec $Mb 6; $h.WaitForExit(60000) | Out-Null
$b = @(Get-Content $o | Where-Object { $_ -match '^beep' } | ForEach-Object { [double]($_ -split ' ')[1] })
foreach ($l in $r) { if ($l -match '^(\S+) \[chirp\] (\d+) due in (-?\d+)') { $t = [double]$matches[1]; $d = [int]$matches[3]; $c = @($b | Where-Object { $_ -gt $t - 0.2 -and $_ -lt $t + 1.9 } | ForEach-Object { '{0:0.000}' -f ($_ - $t - $d / 1000) }); "beep $($matches[2]): due in $d ms, heard later than that by $($c -join ' or ') s" } }
$r | Select-String 'FAIL|never|done'
