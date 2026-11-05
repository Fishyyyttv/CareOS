param([string]$Iso, [string]$Out, [int]$Wait = 45, [string]$Keys = "", [int]$After = 5, [string]$Vm = "CareOS-gpu-test")
$ErrorActionPreference = "Continue"
$vbm = "C:\Program Files\Oracle\VirtualBox\VBoxManage.exe"
& $vbm controlvm $Vm poweroff 2>$null | Out-Null
Start-Sleep -Seconds 2
& $vbm modifyvm $Vm --graphicscontroller vmsvga --vram 128 --accelerate3d off 2>&1 | Out-Null
& $vbm storageattach $Vm --storagectl IDE --port 1 --device 0 --type dvddrive --medium $Iso 2>&1 | Out-Null
$log = [IO.Path]::ChangeExtension($Out, ".serial.log"); if (Test-Path $log) { Remove-Item $log -Force }
& $vbm modifyvm $Vm --uartmode1 file $log 2>&1 | Out-Null
& $vbm startvm $Vm --type headless 2>&1 | Out-Null
Start-Sleep -Seconds $Wait
if ($Keys) {
    # each space-separated group in $Keys is one keyboardputscancode call, groups separated by ';'
    foreach ($grp in $Keys.Split(";")) { & $vbm controlvm $Vm keyboardputscancode ($grp.Trim().Split(" ")) 2>&1 | Out-Null; Start-Sleep -Milliseconds 400 }
    Start-Sleep -Seconds $After
}
& $vbm controlvm $Vm screenshotpng $Out 2>&1 | Out-Null
"shot: $Out"
