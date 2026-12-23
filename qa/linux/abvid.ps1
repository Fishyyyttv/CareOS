# abvid.ps1 [ISO...]: the same 720p60 video in VirtualBox with one kernel after the other, under the same load.
Set-Location D:\careos_work\linux; $env:VBAUDIO = '1'
foreach ($i in $args) { $env:CAREOS_ISO = $i; "== $i, PC at $((Get-CimInstance Win32_Processor).LoadPercentage) %"; py qa\linux\vbox.py vid720 75 12288 6 | Select-String 'bench\]|lag|FAIL|never' | Select-Object -Last 7 | ForEach-Object { $_.Line.Substring(0, [Math]::Min(150, $_.Line.Length)) } }
