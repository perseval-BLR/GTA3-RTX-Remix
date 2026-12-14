# GTA III (3) RTX Remix - installer. Run install.bat (or this script in Windows PowerShell 5.1+).
#   -Game <folder>     GTA III folder (asked if omitted)
#   -Cache <folder>    a folder that already holds the downloads (same file names as installer\deps.json)
#   -SkipModelPatch    leave models\gta3.img untouched (graffiti flicker stays)
#   -Yes               answer yes to every question
param(
  [string]$Game = '',
  [string]$Cache = '',
  [switch]$SkipModelPatch,
  [switch]$Yes
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Root = Split-Path -Parent $PSScriptRoot
$Version = (Get-Content (Join-Path $Root 'VERSION') -Raw).Trim()
$Deps = Get-Content (Join-Path $PSScriptRoot 'deps.json') -Raw | ConvertFrom-Json
$Ru = ((Get-UICulture).TwoLetterISOLanguageName -eq 'ru') -or ((Get-Culture).TwoLetterISOLanguageName -eq 'ru')
$Tar = Join-Path $env:SystemRoot 'System32\tar.exe'
$Curl = Join-Path $env:SystemRoot 'System32\curl.exe'

function Say([string]$en, [string]$ru) { if ($Ru) { Write-Host $ru } else { Write-Host $en } }
function Step([string]$en, [string]$ru) { Write-Host ''; if ($Ru) { Write-Host "== $ru" -ForegroundColor Cyan } else { Write-Host "== $en" -ForegroundColor Cyan } }
function Warn([string]$en, [string]$ru) { if ($Ru) { Write-Host $ru -ForegroundColor Yellow } else { Write-Host $en -ForegroundColor Yellow } }
function Fail([string]$en, [string]$ru) { Write-Host ''; if ($Ru) { Write-Host $ru -ForegroundColor Red } else { Write-Host $en -ForegroundColor Red }; exit 1 }
function Ask([string]$en, [string]$ru) {
  if ($Yes) { return $true }
  $q = $en; if ($Ru) { $q = $ru }
  $a = Read-Host "$q [Y/N]"
  return ($a -match '^(y|yes|д|да)$')
}

Write-Host "GTA III (3) RTX Remix $Version" -ForegroundColor Green

# ---------------------------------------------------------------- game folder
Step 'Game folder' 'Папка игры'
if (-not $Game) {
  Add-Type -AssemblyName System.Windows.Forms
  $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
  $dlg.Description = 'GTA III folder (with gta3.exe)'
  if ($Ru) { $dlg.Description = 'Папка GTA III (где лежит gta3.exe)' }
  if ($dlg.ShowDialog() -eq 'OK') { $Game = $dlg.SelectedPath } else { $Game = Read-Host 'GTA III folder' }
}
$Game = $Game.Trim('"').TrimEnd('\')
$Exe = Join-Path $Game 'gta3.exe'
if (-not (Test-Path $Exe)) { Fail "gta3.exe not found in $Game" "В папке $Game нет gta3.exe" }
Say "Game: $Game" "Игра: $Game"
if (Get-Process gta3 -ErrorAction SilentlyContinue) { Fail 'Close GTA III first.' 'Сначала закройте GTA III.' }

# ---------------------------------------------------------------- game version
# the plugin works with gta3.exe 1.1; it checks the code at 0x5C2130 itself and turns off on other versions
function Test-Probe([string]$path) {
  $b = [System.IO.File]::ReadAllBytes($path)
  $nt = [BitConverter]::ToInt32($b, 0x3C)
  $base = [BitConverter]::ToUInt32($b, $nt + 0x34)
  $nsec = [BitConverter]::ToUInt16($b, $nt + 6)
  $opt = [BitConverter]::ToUInt16($b, $nt + 0x14)
  $rva = 0x5C2130 - $base
  for ($i = 0; $i -lt $nsec; $i++) {
    $s = $nt + 0x18 + $opt + 40 * $i
    $va = [BitConverter]::ToUInt32($b, $s + 12); $vs = [BitConverter]::ToUInt32($b, $s + 8)
    $raw = [BitConverter]::ToUInt32($b, $s + 20); $rs = [BitConverter]::ToUInt32($b, $s + 16)
    if ($rva -ge $va -and $rva -lt $va + [Math]::Max($vs, $rs)) {
      $o = $rva - $va + $raw
      if ($o + 4 -le $b.Length) { return ([BitConverter]::ToUInt32($b, $o) -eq 0x53E58955) }
    }
  }
  return $false
}
$sha = (Get-FileHash $Exe -Algorithm SHA256).Hash
$known = $Deps.gta3_exe_sha256.PSObject.Properties | Where-Object { $_.Name -eq $sha }
if ($known) { Say "gta3.exe $($known.Value)" "gta3.exe $($known.Value)" }
elseif (Test-Probe $Exe) { Say 'gta3.exe: version 1.1' 'gta3.exe: версия 1.1' }
else {
  Warn 'gta3.exe is not version 1.1 (Steam and Rockstar Launcher builds differ). Remix will run, but the plugin (sun, lights, fog, first person) turns itself off.' `
       'gta3.exe не версии 1.1 (у Steam и Rockstar Launcher другой exe). Remix заработает, но плагин (солнце, свет, туман, вид от первого лица) отключится сам.'
  if (-not (Ask 'Continue anyway?' 'Продолжить всё равно?')) { exit 1 }
}

# ---------------------------------------------------------------- GPU, driver, disk
Step 'Graphics card and disk' 'Видеокарта и диск'
$gpu = Get-CimInstance Win32_VideoController | Where-Object { $_.Name -match 'NVIDIA' } | Select-Object -First 1
if (-not $gpu -or $gpu.Name -notmatch 'RTX') {
  Warn 'No NVIDIA GeForce RTX card found. RTX Remix needs one (RTX 20 series or newer).' `
       'Не найдена видеокарта NVIDIA GeForce RTX. RTX Remix она нужна (серия RTX 20 или новее).'
  if (-not (Ask 'Continue anyway?' 'Продолжить всё равно?')) { exit 1 }
} else {
  $drv = ''
  try { $drv = (& nvidia-smi --query-gpu=driver_version --format=csv,noheader 2>$null | Select-Object -First 1).Trim() } catch {}
  Say "$($gpu.Name), driver $drv" "$($gpu.Name), драйвер $drv"
  if ($drv -and ([version]$drv -lt [version]'616.92')) {
    Warn 'RTX Remix 1.6.1 needs NVIDIA driver 616.92 or newer: update the driver.' `
         'RTX Remix 1.6.1 нужен драйвер NVIDIA 616.92 или новее: обновите драйвер.'
  }
}
$ModSrc = Join-Path $Root 'mod\gta3rtx'
if (-not (Test-Path (Join-Path $ModSrc 'mod.usda'))) { Fail "mod\gta3rtx is missing next to install.bat: unpack the whole release zip." "Рядом с install.bat нет mod\gta3rtx: распакуйте архив релиза целиком." }
$modBytes = (Get-ChildItem $ModSrc -Recurse -File | Measure-Object Length -Sum).Sum
$need = [Math]::Ceiling(($modBytes + 1.5GB) / 1GB)
$free = (Get-PSDrive -Name (Split-Path -Qualifier $Game).TrimEnd(':')).Free / 1GB
Say ("Free space on the game drive: {0:N0} GB (needed about {1} GB)" -f $free, $need) ("Свободно на диске игры: {0:N0} ГБ (нужно около {1} ГБ)" -f $free, $need)
if ($free -lt $need) { if (-not (Ask 'Not enough space. Continue?' 'Мало места. Продолжить?')) { exit 1 } }

# ---------------------------------------------------------------- downloads
Step 'Downloads (GitHub)' 'Загрузки (GitHub)'
$Dl = Join-Path $Root 'downloads'
New-Item -ItemType Directory -Force $Dl | Out-Null
function Get-Dep($d) {
  foreach ($dir in @($Cache, $Root, $Dl)) {
    if (-not $dir) { continue }
    $f = Join-Path $dir $d.file
    if ((Test-Path $f) -and ((Get-Item $f).Length -eq $d.size) -and ((Get-FileHash $f -Algorithm SHA256).Hash -eq $d.sha256.ToUpper())) {
      Say "ok  $($d.name)" "ok  $($d.name)"; return $f
    }
  }
  $f = Join-Path $Dl $d.file
  Say ("get {0} ({1:N0} MB)" -f $d.name, ($d.size / 1MB)) ("качаю {0} ({1:N0} МБ)" -f $d.name, ($d.size / 1MB))
  & $Curl -L --fail --retry 3 -C - -o "$f.part" $d.url
  if ($LASTEXITCODE -ne 0) { Fail "Download failed: $($d.url)" "Загрузка не удалась: $($d.url)" }
  if ((Get-FileHash "$f.part" -Algorithm SHA256).Hash -ne $d.sha256.ToUpper()) {
    Remove-Item "$f.part"; Fail "Checksum mismatch: $($d.file). Run install.bat again." "Контрольная сумма не совпала: $($d.file). Запустите install.bat ещё раз."
  }
  Move-Item "$f.part" $f -Force
  return $f
}
$RemixZip = Get-Dep $Deps.remix
$UalZip = Get-Dep $Deps.asiloader
$SpZip = Get-Dep $Deps.silentpatch
$SpdZip = Get-Dep $Deps.silentpatch_ddraw

$RemixDir = Join-Path $Dl 'remix-1.6.1'
if (-not (Test-Path (Join-Path $RemixDir 'd3d9.dll'))) {
  New-Item -ItemType Directory -Force $RemixDir | Out-Null
  & $Tar -xf $RemixZip -C $RemixDir d3d9.dll .trex LICENSE.txt ThirdPartyLicenses-bridge.txt ThirdPartyLicenses-dxvk.txt
  if ($LASTEXITCODE -ne 0) { Fail 'Could not unpack RTX Remix.' 'Не удалось распаковать RTX Remix.' }
}
$UalDir = Join-Path $Dl 'asiloader'
if (-not (Test-Path (Join-Path $UalDir 'dinput8.dll'))) {
  New-Item -ItemType Directory -Force $UalDir | Out-Null
  & $Tar -xf $UalZip -C $UalDir
  if ($LASTEXITCODE -ne 0) { Fail 'Could not unpack the ASI loader.' 'Не удалось распаковать ASI Loader.' }
}
$UalDll = Get-ChildItem $UalDir -Recurse -Filter 'dinput8.dll' | Select-Object -First 1
if (-not $UalDll) { Fail 'dinput8.dll not found in the ASI loader archive.' 'В архиве ASI Loader нет dinput8.dll.' }
$SpDir = Join-Path $Dl 'silentpatch'
if (-not (Test-Path (Join-Path $SpDir 'ddraw.dll'))) {
  New-Item -ItemType Directory -Force $SpDir | Out-Null
  & $Tar -xf $SpZip -C $SpDir SilentPatchIII.asi SilentPatchIII.ini ReadMe.txt
  & $Tar -xf $SpdZip -C $SpDir ddraw.dll
  if ($LASTEXITCODE -ne 0) { Fail 'Could not unpack SilentPatch.' 'Не удалось распаковать SilentPatch.' }
}

# ---------------------------------------------------------------- backup
Step 'Backup of the files the mod replaces' 'Бэкап файлов, которые мод заменяет'
$Bk = Join-Path $Game 'gta3rtx-backup'
$BkFiles = Join-Path $Bk 'files'
$Man = Join-Path $Bk 'installed.txt'
New-Item -ItemType Directory -Force $BkFiles | Out-Null
$installed = New-Object System.Collections.Generic.List[string]
if (Test-Path $Man) { foreach ($l in Get-Content $Man) { if ($l) { $installed.Add($l) } } }
function Mark([string]$rel) { if (-not $installed.Contains($rel)) { $installed.Add($rel) }; Set-Content -Path $Man -Value $installed -Encoding UTF8 }
function Save([string]$rel) {
  # keep the original the first time only; a file this installer put there before is not an original
  $src = Join-Path $Game $rel; $dst = Join-Path $BkFiles $rel
  if ((Test-Path $src) -and -not (Test-Path $dst) -and -not $installed.Contains($rel)) {
    New-Item -ItemType Directory -Force (Split-Path $dst) | Out-Null
    if ((Get-Item $src).PSIsContainer) { Move-Item $src $dst } else { Copy-Item $src $dst }
    Say "  saved $rel" "  сохранён $rel"
  }
}
$Saved = @('d3d8.dll', 'd3d9.dll', 'ddraw.dll', 'scripts\SilentPatchIII.asi', 'scripts\SilentPatchIII.ini', '.trex', 'rtx.conf', 'user.conf', 'scripts\global.ini', 'scripts\gta3_remix_sun.asi',
           'scripts\gta3_remix_sun.ini', 'rtx-remix\mods\gta3rtx')
if (-not $SkipModelPatch) { $Saved += 'models\gta3.img' }
foreach ($rel in $Saved) { Save $rel }
Say "Backup: $Bk" "Бэкап: $Bk"

# ---------------------------------------------------------------- files
Step 'Installing RTX Remix, the ASI loader, SilentPatch and the plugin' 'Установка RTX Remix, ASI Loader, SilentPatch и плагина'
Copy-Item (Join-Path $RemixDir 'd3d9.dll') (Join-Path $Game 'd3d9.dll') -Force; Mark 'd3d9.dll'
New-Item -ItemType Directory -Force (Join-Path $Game '.trex') | Out-Null
Copy-Item (Join-Path $RemixDir '.trex\*') (Join-Path $Game '.trex') -Recurse -Force; Mark '.trex'
Copy-Item (Join-Path $Root 'game\.trex\bridge.conf') (Join-Path $Game '.trex\bridge.conf') -Force
Copy-Item $UalDll.FullName (Join-Path $Game 'd3d8.dll') -Force; Mark 'd3d8.dll'
$Scripts = Join-Path $Game 'scripts'
New-Item -ItemType Directory -Force $Scripts | Out-Null
$gi = Join-Path $Scripts 'global.ini'
if (Test-Path $gi) {
  $t = @(Get-Content $gi)
  if ($t -match '^\s*UseD3D8to9\s*=') { $t = $t -replace '^\s*UseD3D8to9\s*=.*$', 'UseD3D8to9=1' }
  elseif ($t -match '^\s*\[GlobalSets\]') { $t = $t -replace '^\s*\[GlobalSets\]\s*$', "[GlobalSets]`r`nUseD3D8to9=1" }
  else { $t = @('[GlobalSets]', 'UseD3D8to9=1') + $t }
  Set-Content $gi $t -Encoding ASCII
} else { Copy-Item (Join-Path $Root 'game\scripts\global.ini') $gi }
Mark 'scripts\global.ini'
foreach ($f in @('gta3_remix_sun.asi', 'gta3_remix_sun.ini', 'gta3_remix_rain.dds', 'gta3_remix_sky.dds')) {
  Copy-Item (Join-Path $Root "game\scripts\$f") (Join-Path $Scripts $f) -Force; Mark "scripts\$f"
}
# SilentPatch: fixes, and the 1.1 retail game stops asking for the disc (its audio is on the hard drive).
# A SilentPatch the player already has (in the game folder or scripts) is kept, and so is any other ddraw.dll.
$spHave = (Test-Path (Join-Path $Game 'SilentPatchIII.asi')) -or ((Test-Path (Join-Path $Scripts 'SilentPatchIII.asi')) -and -not $installed.Contains('scripts\SilentPatchIII.asi'))
if ($spHave) { Say '  SilentPatch III is already installed - kept' '  SilentPatch III уже стоит - оставлен' }
else {
  foreach ($f in @('SilentPatchIII.asi', 'SilentPatchIII.ini')) { Copy-Item (Join-Path $SpDir $f) (Join-Path $Scripts $f) -Force; Mark "scripts\$f" }
  Say '  SilentPatch III' '  SilentPatch III'
}
$dd = Join-Path $Game 'ddraw.dll'
if ((Test-Path $dd) -and -not $installed.Contains('ddraw.dll')) { Say '  ddraw.dll is already there - kept' '  ddraw.dll уже есть - оставлен' }
else { Copy-Item (Join-Path $SpDir 'ddraw.dll') $dd -Force; Mark 'ddraw.dll' }
Copy-Item (Join-Path $Root 'game\rtx.conf') (Join-Path $Game 'rtx.conf') -Force; Mark 'rtx.conf'
Copy-Item (Join-Path $Root 'game\user.conf') (Join-Path $Game 'user.conf') -Force; Mark 'user.conf'

# ---------------------------------------------------------------- materials and textures
Step 'Copying the materials and textures' 'Копирование материалов и текстур'
$Mods = Join-Path $Game 'rtx-remix\mods'
$ModDir = Join-Path $Mods 'gta3rtx'
if (Test-Path $ModDir) { Remove-Item $ModDir -Recurse -Force }
New-Item -ItemType Directory -Force $Mods | Out-Null
& robocopy $ModSrc $ModDir /E /NFL /NDL /NJH /NJS /NP /R:2 /W:2 | Out-Null
if ($LASTEXITCODE -ge 8) { Fail "Could not copy the mod into $ModDir" "Не удалось скопировать мод в $ModDir" }
if (-not (Test-Path (Join-Path $ModDir 'mod.usda'))) { Fail 'mod.usda is missing after copying.' 'После копирования нет mod.usda.' }
Mark 'rtx-remix\mods\gta3rtx'
$n = (Get-ChildItem (Join-Path $ModDir 'textures') -File | Measure-Object).Count
Say "  $n textures" "  текстур: $n"

# ---------------------------------------------------------------- model patch (graffiti)
if (-not $SkipModelPatch) {
  Step 'Graffiti fix in models\gta3.img' 'Правка граффити в models\gta3.img'
  $img = Join-Path $Game 'models\gta3.img'
  $orig = Join-Path $BkFiles 'models\gta3.img'
  if (Test-Path $orig) { Copy-Item $orig $img -Force }   # always patch the original
  $patch = Get-Content (Join-Path $Root 'game\graffiti_patch.json') -Raw | ConvertFrom-Json
  $fs = [System.IO.File]::Open($img, 'Open', 'ReadWrite')
  try {
    function HexBytes([string]$h) { $b = New-Object byte[] ($h.Length / 2); for ($i = 0; $i -lt $b.Length; $i++) { $b[$i] = [Convert]::ToByte($h.Substring(2 * $i, 2), 16) }; return ,$b }
    $match = 0; $buf = New-Object byte[] 12
    foreach ($e in $patch.entries) {
      $fs.Position = [int64]$e[0]; [void]$fs.Read($buf, 0, 12)
      if (([BitConverter]::ToString($buf) -replace '-', '').ToLower() -eq $e[1]) { $match++ }
    }
    if ($match -eq $patch.entries.Count) {
      foreach ($e in $patch.entries) { $fs.Position = [int64]$e[0]; $nb = HexBytes $e[2]; $fs.Write($nb, 0, 12) }
      Say "  $($patch.models) models, $match vertices" "  моделей: $($patch.models), вершин: $match"
    } else {
      Warn "  models\gta3.img differs from the original game ($match of $($patch.entries.Count) vertices match) - left untouched; graffiti may flicker." `
           "  models\gta3.img отличается от оригинала (совпало $match из $($patch.entries.Count) вершин) - файл не тронут; граффити может мерцать."
    }
  } finally { $fs.Close() }
  Mark 'models\gta3.img'
}

Write-Host ''
if ($Ru) { Write-Host "GTA III (3) RTX Remix $Version установлен." -ForegroundColor Green } else { Write-Host "GTA III (3) RTX Remix $Version is installed." -ForegroundColor Green }
Say @"
Start gta3.exe as usual. The first start compiles shaders for a few minutes.
  Alt+X  RTX Remix menu (graphics presets, DLSS)
  F7     first-person view        F6  free camera (numpad, NumLock on)
Uninstall: uninstall.bat (restores the backup in gta3rtx-backup).
"@ @"
Запускайте gta3.exe как обычно. Первый запуск несколько минут компилирует шейдеры.
  Alt+X  меню RTX Remix (пресеты графики, DLSS)
  F7     вид от первого лица      F6  свободная камера (цифровой блок, NumLock включён)
Удаление: uninstall.bat (возвращает бэкап из gta3rtx-backup).
"@
