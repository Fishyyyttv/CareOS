# syncvb.ps1: my VirtualBox test machine plays the video with beeps; when is each beep on this PC's output,
# against its picture? The machine keeps wall-clock times of both.
param([string]$Mb = "6144", [int]$Sec = 75)
Set-Location D:\careos_work\linux; $env:VBAUDIO = 'was'; $o = 'D:\careos_work\vbox-qa\hear.txt'
$h = Start-Process powershell -ArgumentList '-NoProfile','-ExecutionPolicy','Bypass','-File',"$PWD\qa\linux\hear.ps1",'-Seconds',$Sec -RedirectStandardOutput $o -NoNewWindow -PassThru
$r = py qa\linux\vbox.py syncvb $Sec $Mb 6; $h.WaitForExit(60000) | Out-Null
$b = Get-Content $o | Where-Object { $_ -match '^beep' } | ForEach-Object { [double]($_ -split ' ')[1] }; $late = @()
foreach ($l in $r) { if ($l -match '\[bench\] sync (\S+) \S+ (\d+) (\S+)') { $t = [double]$matches[1] - [double]$matches[3]; $n = $matches[2]; $say = "$say $n@$([Math]::Round($t % 1000, 2))"; if ([int]$n -gt 2) { $c = $b | Where-Object { $_ - $t -gt -0.45 -and $_ - $t -lt 1.6 } | ForEach-Object { '{0:+0.000;-0.000}' -f ($_ - $t + 0.033) }; "picture $n, beeps $c"; if ($c) { $late += [double]@($c)[0] } } } }
"pictures$say"; "beeps " + (($b | ForEach-Object { [Math]::Round(($_ + 0.033) % 1000, 2) }) -join ' '); $r | Select-String 'FAIL|never'; if ($late) { "$($b.Count) beeps; the first after each picture, in the middle: " + ($late | Sort-Object)[[int][Math]::Floor($late.Count / 2)] }
