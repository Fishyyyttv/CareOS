# qa/next/vbox-drive.ps1 -- boot an ISO in the VirtualBox VM "CareOS-gpu-test"
# (hardware virtualization: about real speed, unlike QEMU's TCG) and drive it
# by keyboard. The VM's DVD and serial log are put back as they were after.
#   powershell -File qa\next\vbox-drive.ps1 -Iso D:\careos_work\vbox-test.iso -Prefix vb1 -Steps "sleep:40;key:super;type:browser;key:ret;sleep:5;shot:b"
# Steps: sleep:<s>  shot:<name>  type:<text>  key:ret|esc|super|space|tab|bs|<letter>
param([string]$Iso, [string]$Prefix = "vb", [string]$Steps = "sleep:40;shot:desk", [string]$OutDir = "D:\careos_work\yt\vbox")
$vb = "C:\Program Files\Oracle\VirtualBox\VBoxManage.exe"
$vm = "CareOS-gpu-test"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$info = & $vb showvminfo $vm --machinereadable
if (-not (Test-Path $Iso)) { Write-Output "FAILED: no image $Iso"; exit 1 }
$oldIso = (($info | Select-String '^"IDE-1-0"=') -replace '^"IDE-1-0"="(.*)"$', '$1') -replace '\\\\', '\'
$oldUart = (($info | Select-String '^uartmode1=') -replace '^uartmode1="file,(.*)"$', '$1')
$serial = Join-Path $OutDir "$Prefix.serial.log"
if (Test-Path $serial) { Remove-Item $serial -Force }
& $vb storageattach $vm --storagectl IDE --port 1 --device 0 --type dvddrive --medium $Iso | Out-Null
& $vb modifyvm $vm --uartmode1 file $serial | Out-Null
& $vb startvm $vm --type headless | Out-Null
$codes = @{ ret = "1c 9c"; esc = "01 81"; space = "39 b9"; tab = "0f 8f"; bs = "0e 8e"; super = "e0 5b e0 db"; k = "25 a5"; f = "21 a1"; m = "32 b2"; ctrlspace = "1d 39 b9 9d"; ctrll = "1d 26 a6 9d"; ctrlright = "1d e0 4d e0 cd 9d"; ctrlleft = "1d e0 4b e0 cb 9d"; kk = "25 a5"; max = "e0 5b e0 48 e0 c8 e0 db" }
try {
  foreach ($s in ($Steps -split ";")) {
    $k, $v = $s -split ":", 2
    switch ($k) {
      "sleep" { Start-Sleep -Seconds ([double]$v) }
      "shot"  { & $vb controlvm $vm screenshotpng (Join-Path $OutDir "$Prefix-$v.png") | Out-Null; Write-Output "shot $Prefix-$v" }
      "type"  { & $vb controlvm $vm keyboardputstring $v | Out-Null; Start-Sleep -Milliseconds 300 }
      "key"   { & $vb controlvm $vm keyboardputscancode ($codes[$v] -split " ") | Out-Null; Start-Sleep -Milliseconds 300 }
    }
  }
} finally {
  & $vb controlvm $vm poweroff 2>$null | Out-Null
  Start-Sleep -Seconds 3
  & $vb storageattach $vm --storagectl IDE --port 1 --device 0 --type dvddrive --medium $oldIso | Out-Null
  & $vb modifyvm $vm --uartmode1 file $oldUart | Out-Null
  Write-Output "restored DVD $oldIso and serial $oldUart"
}
