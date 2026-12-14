# GTA III (3) RTX Remix - uninstaller: removes what install.ps1 put into the game and restores the backup.
#   -Game <folder>   GTA III folder (asked if omitted)
#   -Yes             no questions
param([string]$Game = '', [switch]$Yes)
$ErrorActionPreference = 'Stop'
$Ru = ((Get-UICulture).TwoLetterISOLanguageName -eq 'ru') -or ((Get-Culture).TwoLetterISOLanguageName -eq 'ru')
function Say([string]$en, [string]$ru) { if ($Ru) { Write-Host $ru } else { Write-Host $en } }
function Fail([string]$en, [string]$ru) { if ($Ru) { Write-Host $ru -ForegroundColor Red } else { Write-Host $en -ForegroundColor Red }; exit 1 }

if (-not $Game) {
  Add-Type -AssemblyName System.Windows.Forms
  $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
  $dlg.Description = 'GTA III folder'; if ($Ru) { $dlg.Description = 'Папка GTA III' }
  if ($dlg.ShowDialog() -eq 'OK') { $Game = $dlg.SelectedPath } else { $Game = Read-Host 'GTA III folder' }
}
$Game = $Game.Trim('"').TrimEnd('\')
$Bk = Join-Path $Game 'gta3rtx-backup'
$Man = Join-Path $Bk 'installed.txt'
if (-not (Test-Path $Man)) { Fail "No installation found in $Game (gta3rtx-backup\installed.txt)." "В $Game установка не найдена (gta3rtx-backup\installed.txt)." }
if (Get-Process gta3 -ErrorAction SilentlyContinue) { Fail 'Close GTA III first.' 'Сначала закройте GTA III.' }
if (-not $Yes) {
  $q = 'Remove GTA III (3) RTX Remix and restore the original files?'; if ($Ru) { $q = 'Удалить GTA III (3) RTX Remix и вернуть исходные файлы?' }
  if ((Read-Host "$q [Y/N]") -notmatch '^(y|yes|д|да)$') { exit 1 }
}
foreach ($rel in Get-Content $Man) {
  if (-not $rel) { continue }
  $p = Join-Path $Game $rel; $b = Join-Path $Bk "files\$rel"
  if (Test-Path $p) { Remove-Item $p -Recurse -Force }
  if (Test-Path $b) { New-Item -ItemType Directory -Force (Split-Path $p) | Out-Null; Move-Item $b $p; Say "restored $rel" "возвращён $rel" }
  else { Say "removed  $rel" "удалён    $rel" }
}
# originals saved but not in the list (an interrupted install)
if (Test-Path (Join-Path $Bk 'files')) {
  Get-ChildItem (Join-Path $Bk 'files') -Recurse -File | ForEach-Object {
    $rel = $_.FullName.Substring((Join-Path $Bk 'files').Length + 1); $p = Join-Path $Game $rel
    New-Item -ItemType Directory -Force (Split-Path $p) | Out-Null; Move-Item $_.FullName $p -Force; Say "restored $rel" "возвращён $rel"
  }
}
Remove-Item $Bk -Recurse -Force
foreach ($d in @('rtx-remix\mods', 'rtx-remix')) {   # only if empty
  $p = Join-Path $Game $d
  if ((Test-Path $p) -and -not (Get-ChildItem $p -Force)) { Remove-Item $p }
}
Say 'Done. The game is back to how it was before the install.' 'Готово. Игра в том виде, в каком была до установки.'
