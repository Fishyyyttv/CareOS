# qa/golden/golden.ps1 -- golden screenshots (v0.10 exact drawing).
#
# Boots careos.iso (build it with QA_AUTOLOGIN=1) headless in QEMU, opens Home,
# the desktop, Files, Settings and the quick panel, and compares every pixel with
# the approved reference in qa\golden\ref. Regions that change on their own (the
# clock, the greeting, the glance meters, Pip) are masked. Any other changed
# pixel fails the run until the new frame is approved:
#   powershell -File qa\golden\golden.ps1            # compare
#   powershell -File qa\golden\golden.ps1 -Approve   # take the current frames as reference
param([switch]$Approve, [int]$Port = 4561, [string]$Iso = "careos.iso", [switch]$NoBoot)

$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$ref  = Join-Path $root "qa\golden\ref"
$run  = Join-Path $root "qa\golden\run"
New-Item -ItemType Directory -Force -Path $ref, $run | Out-Null

# Masks per frame: x, y, w, h (1920 x 1080 QA screen).
$common = @(1680, 1028, 240, 52,   1660, 0, 260, 160)              # Shelf clock + Pip, glance card
$masks = [ordered]@{
  "home"     = $common + @(480, 110, 960, 80,  540, 48, 24, 34)     # greeting, the search caret
  "desk"     = $common
  "files"    = $common
  "settings" = $common + @(366, 182, 24, 32)                        # the search caret
  "panel"    = $common + @(1500, 600, 420, 430)                     # the panel shows live status
}
$steps = "sleep:4;shot:home;key:esc;sleep:3;shot:desk;key:ctrl+spc;sleep:2;type:files;key:ret;sleep:8;shot:files;" +
         "key:meta_l+w;sleep:2;key:ctrl+spc;sleep:2;type:settings;key:ret;sleep:8;shot:settings;key:meta_l+w;sleep:2;" +
         "home;move:1860,1053;sleep:1;click;sleep:3;shot:panel"

if (-not $NoBoot) {
  & powershell -ExecutionPolicy Bypass -File (Join-Path $root "qa\next\drive.ps1") -Prefix golden -OutDir "qa\golden\run" `
     -Extra "-nic none" -BootTimeout 300 -Tries 1 -Port $Port -Iso $Iso -Steps $steps | Out-Null
}

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @"
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class GoldenDiff {
  static int[] Px(string p, out int w, out int h) {
    using (var b = new Bitmap(p)) {
      w = b.Width; h = b.Height;
      var d = b.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format32bppRgb);
      var px = new int[w * h]; Marshal.Copy(d.Scan0, px, 0, px.Length); b.UnlockBits(d); return px;
    }
  }
  // "changed firstX firstY", or "size" when the frames differ in size. masks: x,y,w,h quads.
  public static string Compare(string cur, string want, int[] masks) {
    int w1, h1, w2, h2; var a = Px(cur, out w1, out h1); var b = Px(want, out w2, out h2);
    if (w1 != w2 || h1 != h2) return "size";
    var skip = new bool[a.Length];
    for (int m = 0; m + 3 < masks.Length; m += 4)
      for (int y = Math.Max(0, masks[m + 1]); y < Math.Min(h1, masks[m + 1] + masks[m + 3]); y++)
        for (int x = Math.Max(0, masks[m]); x < Math.Min(w1, masks[m] + masks[m + 2]); x++) skip[y * w1 + x] = true;
    int diff = 0, first = -1;
    for (int i = 0; i < a.Length; i++) if (!skip[i] && a[i] != b[i]) { diff++; if (first < 0) first = i; }
    return diff + " " + (first < 0 ? 0 : first % w1) + " " + (first < 0 ? 0 : first / w1);
  }
}
"@

$fail = 0
foreach ($name in $masks.Keys) {
  $cur = Join-Path $run "golden-$name.png"
  $want = Join-Path $ref "$name.png"
  if (-not (Test-Path $cur)) { Write-Output "MISSING $name (no frame captured)"; $fail++; continue }
  if ($Approve) { Copy-Item $cur $want -Force; Write-Output "approved $name"; continue }
  if (-not (Test-Path $want)) { Write-Output "NO REFERENCE $name (run with -Approve)"; $fail++; continue }
  $res = [GoldenDiff]::Compare($cur, $want, [int[]]$masks[$name])
  if ($res -eq "size") { Write-Output "FAIL $name (frame size changed)"; $fail++; continue }
  $parts = $res -split " "
  if ([int]$parts[0]) { Write-Output ("FAIL {0}: {1} pixels changed, first at {2},{3}" -f $name, $parts[0], $parts[1], $parts[2]); $fail++ }
  else { Write-Output "ok   $name" }
}
if ($Approve) { Write-Output "golden: references updated"; exit 0 }
if ($fail) { Write-Output "golden: $fail frame(s) differ"; exit 1 }
Write-Output "golden: all frames match"
