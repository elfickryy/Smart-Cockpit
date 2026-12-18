# Generates bg_assets.h:
#   BG_RGB565_240   cleaned 240x240 RGB565 copy of data/background.jpg; the
#                   branching lightning painted in the art remains available.
#   BG_BOLT_MASK    bitmask of exactly those painted lightning pixels, used by
#                   the firmware to flash the real bolts on each strike.
Add-Type -AssemblyName System.Drawing

$jpgPath = Join-Path $PSScriptRoot 'data\background.jpg'
$ms = New-Object System.IO.MemoryStream(, [System.IO.File]::ReadAllBytes($jpgPath))
$img = [System.Drawing.Image]::FromStream($ms)
$bmp = New-Object System.Drawing.Bitmap($img)
if ($bmp.Width -ne 240 -or $bmp.Height -ne 240) { Write-Error 'background must be 240x240'; exit 1 }
$W = 240; $H = 240
$rgb = New-Object 'int[]' ($W * $H)
for ($y = 0; $y -lt $H; $y++) {
  for ($x = 0; $x -lt $W; $x++) {
    $c = $bmp.GetPixel($x, $y)
    $idx = $y * $W + $x
    $r = [Math]::Sqrt(([double]$x - 120) * ([double]$x - 120) + ([double]$y - 120) * ([double]$y - 120))

    # Fade only vivid pixels on the baked-in RGB perimeter. Pacman is drawn later.
    if ($r -ge 92 -and $r -le 105) {
      $maxChannel = [Math]::Max($c.R, [Math]::Max($c.G, $c.B))
      if ($maxChannel -gt 55) {
        $c = [System.Drawing.Color]::FromArgb([int]($c.R / 10), [int]($c.G / 10), [int]($c.B / 10))
      }
    }

    # The fixed gauge arcs sit on the left/right of the inner orb. Restrict
    # removal by both radius and hue so unrelated stars/bolts stay untouched.
    if ((($x -le 108) -or ($x -ge 132)) -and $y -ge 78 -and $y -le 166 -and $r -ge 38 -and $r -le 74) {
      $maxChannel = [Math]::Max($c.R, [Math]::Max($c.G, $c.B))
      $isGreen = $c.G -gt ($c.R + 18) -and $c.G -gt ($c.B + 15)
      $isYellow = $c.R -gt ($c.B + 18) -and $c.G -gt ($c.B + 18)
      $isMagenta = $c.R -gt ($c.G + 18) -and $c.B -gt ($c.G + 15)
      if ($maxChannel -gt 50 -and ($isGreen -or $isYellow -or $isMagenta)) {
        $c = [System.Drawing.Color]::FromArgb(5, 7, 20)
      }
    }

    $rgb[$idx] = ((($c.R -shr 3) * 2048) + (($c.G -shr 2) * 32) + ($c.B -shr 3)) -band 0xFFFF
  }
}

# Output artwork removes only the baked-in RGB rim and rainbow gauge arcs.
# The original source remains untouched, and the animated Pacman is separate.

# ---- lightning mask ---------------------------------------------------------
# The painted bolts are blue/cyan pixels. Restrict the search to the outer dome
# (73 <= r <= 96) to exclude the central orb and RGB rim; the firmware lights
# these pixels during a strike, so the flash follows the painted branch shape.
#
# A halo of one pixel is added around each bolt so the strike glows slightly.
# The paint order matters: the outer neon rim is brighter than the branches, so
# a plain brightness threshold captures the rim instead of the bolts.
$bolt = New-Object 'bool[]' ($W * $H)
for ($y = 0; $y -lt $H; $y++) {
  for ($x = 0; $x -lt $W; $x++) {
    $c = $bmp.GetPixel($x, $y)
    $r = [Math]::Sqrt(([double]$x - 120) * ([double]$x - 120) + ([double]$y - 120) * ([double]$y - 120))
    if ($r -lt 73 -or $r -gt 96) { continue }   # exclude central orb and RGB rim
    # The painted branches are blue/cyan. This excludes the central cyan orb
    # and colourful gauge arcs that fooled the previous broad threshold.
    if ($c.B -lt 55 -or $c.G -lt 45) { continue }
    if ($c.R + 20 -gt $c.G -or $c.R + 20 -gt $c.B) { continue }
    $bolt[$y * $W + $x] = $true
  }
}

# drop isolated specks (image noise), keep the connected branches
$clean = New-Object 'bool[]' ($W * $H)
for ($y = 1; $y -lt ($H - 1); $y++) {
  for ($x = 1; $x -lt ($W - 1); $x++) {
    if (-not $bolt[$y * $W + $x]) { continue }
    $n = 0
    for ($oy = -1; $oy -le 1; $oy++) {
      for ($ox = -1; $ox -le 1; $ox++) {
        if (($ox -or $oy) -and $bolt[($y + $oy) * $W + ($x + $ox)]) { $n++ }
      }
    }
    if ($n -ge 2) { $clean[$y * $W + $x] = $true }
  }
}

# grow by one pixel
$grown = New-Object 'bool[]' ($W * $H)
for ($y = 0; $y -lt $H; $y++) {
  for ($x = 0; $x -lt $W; $x++) {
    if (-not $clean[$y * $W + $x]) { continue }
    for ($oy = -1; $oy -le 1; $oy++) {
      for ($ox = -1; $ox -le 1; $ox++) {
        $nx = $x + $ox; $ny = $y + $oy
        if ($nx -ge 0 -and $ny -ge 0 -and $nx -lt $W -and $ny -lt $H) { $grown[$ny * $W + $nx] = $true }
      }
    }
  }
}
$boltCount = ($clean | Where-Object { $_ }).Count
$grownCount = ($grown | Where-Object { $_ }).Count
Write-Output "lightning core: $boltCount px, with halo: $grownCount px"

# ---- background + dark mask --------------------------------------------------
$src = New-Object System.Text.StringBuilder
[void]$src.AppendLine('#ifndef BG_ASSETS_H')
[void]$src.AppendLine('#define BG_ASSETS_H')
[void]$src.AppendLine('// Dashboard artwork, 240x240 RGB565 (MSB first, matches LG_LITTLE on pushImage).')
[void]$src.AppendLine('const uint16_t BG_RGB565_240[240 * 240] PROGMEM = {')
for ($i = 0; $i -lt ($W * $H); $i += 16) {
  $chunk = @()
  for ($j = $i; $j -lt [Math]::Min($i + 16, $W * $H); $j++) { $chunk += ('0x{0:X4}' -f $rgb[$j]) }
  $line = $chunk -join ','
  if ($i + 16 -lt $W * $H) { $line += ',' }
  [void]$src.AppendLine($line)
}
[void]$src.AppendLine('};')
[void]$src.AppendLine('')
[void]$src.AppendLine('// 1bpp mask of the painted branching lightning (plus a 1 px halo).')
[void]$src.AppendLine('const uint8_t BG_BOLT_MASK[240 * 240 / 8] PROGMEM = {')
$maskBytes = New-Object 'byte[]' ($W * $H / 8)
for ($y = 0; $y -lt $H; $y++) {
  for ($x = 0; $x -lt $W; $x++) {
    if ($grown[$y * $W + $x]) {
      $bi = $y * 30 + [int][Math]::Floor($x / 8)
      $maskBytes[$bi] = $maskBytes[$bi] -bor (0x80 -shr ($x % 8))
    }
  }
}
for ($i = 0; $i -lt $maskBytes.Length; $i += 32) {
  $chunk = @()
  for ($j = $i; $j -lt [Math]::Min($i + 32, $maskBytes.Length); $j++) { $chunk += ('0x{0:X2}' -f $maskBytes[$j]) }
  $line = $chunk -join ','
  if ($i + 32 -lt $maskBytes.Length) { $line += ',' }
  [void]$src.AppendLine($line)
}
[void]$src.AppendLine('};')
[void]$src.AppendLine('#endif')
[System.IO.File]::WriteAllText((Join-Path $PSScriptRoot 'bg_assets.h'), $src.ToString())

# Visual check: cleaned artwork + the detected branching bolts in red.
$chk = New-Object System.Drawing.Bitmap(240, 240)
for ($y = 0; $y -lt 240; $y++) {
  for ($x = 0; $x -lt 240; $x++) {
    $pixel = $rgb[$y * 240 + $x]
    $r = (($pixel -shr 11) -band 0x1F) * 255 / 31
    $g = (($pixel -shr 5) -band 0x3F) * 255 / 63
    $b = ($pixel -band 0x1F) * 255 / 31
    $chk.SetPixel($x, $y, [System.Drawing.Color]::FromArgb([int]$r, [int]$g, [int]$b))
  }
}
for ($y = 0; $y -lt 240; $y++) {
  for ($x = 0; $x -lt 240; $x++) {
    if ($grown[$y * 240 + $x]) { $chk.SetPixel($x, $y, [System.Drawing.Color]::Red) }
  }
}
$out = New-Object System.Drawing.Bitmap(720, 720)
$g = [System.Drawing.Graphics]::FromImage($out)
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::Half
$g.DrawImage($chk, 0, 0, 720, 720)
$out.Save((Join-Path $PSScriptRoot 'bolts_check.png'), [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $out.Dispose(); $chk.Dispose()
Write-Output 'wrote bg_assets.h + bolts_check.png'
