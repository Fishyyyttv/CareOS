# gpu-bench.ps1 -- A/B the CPU framebuffer path against the VMSVGA present path
# on a dedicated VirtualBox test VM (never touches the user's "CareOS" VM).
#
#   .\tools\qa\gpu-bench.ps1 -IsoDir ..\qa-vmsvga -OutDir ..\qa-vmsvga -Runs 5
#
# Needs bench-cpu.iso and bench-gpu.iso in -IsoDir (built with
# PERF_BENCH=1 QA_AUTOLOGIN=1, the second also GPU_PRESENT=1).
#
# Per run it reads the guest's serial log ([perf-bench] RESULT, [gpu-bench])
# and, while the benchmark animates, samples host screenshots to count how
# many distinct frames the HOST display actually showed (host-observed update
# rate). A path that queues updates but never reaches the screen shows few
# distinct frames even if the guest-side flip time looks great.
param(
    [string]$IsoDir = "..\qa-vmsvga",
    [string]$OutDir = "..\qa-vmsvga",
    [int]$Runs = 5,
    [string]$Vm = "CareOS-gpu-test",
    [int]$Vram = 128,
    [int]$TimeoutSec = 300,
    [string[]]$Paths = @("cpu", "gpu")   # "cpu-on-vmsvga" = CPU-present ISO on the vmsvga controller
)
$ErrorActionPreference = "Continue"   # VBoxManage prints progress on stderr; we check exit codes instead
$vbm = "C:\Program Files\Oracle\VirtualBox\VBoxManage.exe"
$IsoDir = (Resolve-Path $IsoDir).Path
$OutDir = (Resolve-Path $OutDir).Path
$base = Join-Path $OutDir "vbox"
New-Item -ItemType Directory -Force $base | Out-Null

function VBM { & $vbm @args; if ($LASTEXITCODE -ne 0) { throw "VBoxManage $args failed ($LASTEXITCODE)" } }

function Ensure-Vm {
    $exists = (& $vbm list vms) -match [regex]::Escape("`"$Vm`"")
    if ($exists) { return }
    VBM createvm --name $Vm --ostype Other_64 --register --basefolder $base
    VBM setextradata $Vm CustomVideoMode1 1920x1080x32     # match the real CareOS VM resolution
    VBM modifyvm $Vm --memory 4096 --cpus 2 --ioapic on --chipset piix3 --nic1 none `
        --boot1 dvd --boot2 disk --boot3 none --boot4 none --uart1 0x3F8 4 --uartmode1 disconnected
    VBM storagectl $Vm --name IDE --add ide --controller PIIX4
    $vdi = Join-Path $base "$Vm.vdi"
    VBM createmedium disk --filename $vdi --size 4096 --variant Standard
    VBM storageattach $Vm --storagectl IDE --port 0 --device 0 --type hdd --medium $vdi
}

function Set-Path($path) {
    $ctl = if ($path -eq "gpu" -or $path -match "vmsvga") { "vmsvga" } else { "vboxvga" }
    $iso = Join-Path $IsoDir ("bench-" + ($path -split "-")[0] + ".iso")
    VBM modifyvm $Vm --graphicscontroller $ctl --vram $Vram --accelerate3d off
    VBM storageattach $Vm --storagectl IDE --port 1 --device 0 --type dvddrive --medium $iso
}

function Median($xs) {
    $s = @($xs | Sort-Object); if ($s.Count -eq 0) { return $null }
    $m = [int][math]::Floor($s.Count / 2)
    if ($s.Count % 2) { return $s[$m] } else { return ($s[$m - 1] + $s[$m]) / 2 }
}

function Run-One($path, $i) {
    $log = Join-Path $base "serial-$path-$i.log"
    if (Test-Path $log) { Remove-Item $log -Force }
    VBM modifyvm $Vm --uartmode1 file $log
    VBM startvm $Vm --type headless | Out-Null
    $start = Get-Date; $hashes = @{}; $shots = 0; $sampling = $false; $sampleEnd = $null
    $text = ""
    while (((Get-Date) - $start).TotalSeconds -lt $TimeoutSec) {
        Start-Sleep -Milliseconds 150
        if (Test-Path $log) { $text = Get-Content $log -Raw -ErrorAction SilentlyContinue }
        if (-not $sampling -and $text -match "\[perf-bench\] START") { $sampling = $true; $sampleEnd = (Get-Date).AddSeconds(8) }
        if ($sampling -and (Get-Date) -lt $sampleEnd) {
            $png = Join-Path $base "shot.png"
            & $vbm controlvm $Vm screenshotpng $png 2>$null | Out-Null
            if (Test-Path $png) { $hashes[(Get-FileHash $png -Algorithm MD5).Hash] = 1; $shots++ }
        }
        if ($text -match "\[gpu-bench\]") { break }
    }
    & $vbm controlvm $Vm poweroff 2>$null | Out-Null
    Start-Sleep -Seconds 3
    $r = [ordered]@{ path = $path; run = $i; fps = $null; p95_ms = $null; flip_mean_us = $null; flip_worst_us = $null; shots = $shots; distinct = $hashes.Count; gpu_up = ($text -match "\[gpu\] vmsvga ok") }
    if ($text -match "RESULT elapsed_ms=\d+ fps=(\d+) p95_ms=(\d+)") { $r.fps = [int]$Matches[1]; $r.p95_ms = [int]$Matches[2] }
    if ($text -match "flip_mean_us=(\d+) flip_worst_us=(\d+)") { $r.flip_mean_us = [int]$Matches[1]; $r.flip_worst_us = [int]$Matches[2] }
    [pscustomobject]$r
}

Ensure-Vm
$vi = & $vbm showvminfo $Vm --machinereadable
$orig = $vi | Select-String -Pattern '^(graphicscontroller|vram|accelerate3d)='
$orig | Out-File (Join-Path $OutDir "vm-original.txt") -Encoding utf8

$rows = @()
foreach ($path in $Paths) {
    Set-Path $path
    for ($i = 1; $i -le $Runs; $i++) {
        $row = Run-One $path $i
        $rows += $row
        Write-Host ("{0} run {1}: fps={2} p95={3}ms flip_mean={4}us flip_worst={5}us distinct_host_frames={6}/{7} gpu_up={8}" -f `
            $row.path, $row.run, $row.fps, $row.p95_ms, $row.flip_mean_us, $row.flip_worst_us, $row.distinct, $row.shots, $row.gpu_up)
    }
}
$rows | Export-Csv (Join-Path $OutDir "gpu-bench.csv") -NoTypeInformation

"`n| path | median fps | median p95 ms | median flip mean us | median flip worst us | median distinct host frames |"
"|---|---|---|---|---|---|"
foreach ($path in $Paths) {
    $s = $rows | Where-Object { $_.path -eq $path }
    "| {0} | {1} | {2} | {3} | {4} | {5} |" -f $path, (Median ($s.fps | Where-Object { $_ -ne $null })), `
        (Median ($s.p95_ms | Where-Object { $_ -ne $null })), (Median ($s.flip_mean_us | Where-Object { $_ -ne $null })), `
        (Median ($s.flip_worst_us | Where-Object { $_ -ne $null })), (Median $s.distinct)
}
