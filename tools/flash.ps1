# ビルドして、登録情報をバックアップしてから、本体に書き込む
#   tools\flash.ps1                     ビルド → バックアップ → 書き込み
#   tools\flash.ps1 -BackupOnly         バックアップだけ
#   tools\flash.ps1 -Restore <ファイル>  登録情報を書き戻す（その前に今の状態も保存する）
# バックアップに失敗したら、書き込まずに終わる
param(
  [string]$Port = 'COM5',
  [string]$Env = 'core2',
  [switch]$BackupOnly,
  [string]$Restore
)
$ErrorActionPreference = 'Stop'
$project = Split-Path $PSScriptRoot
$env:PYTHONUTF8 = '1'
# Windowsの260文字制限を避けるため、短い場所に開発ツールを置いている場合はそれを使う
if (-not $env:PLATFORMIO_CORE_DIR -and (Test-Path 'C:\pio\packages')) { $env:PLATFORMIO_CORE_DIR = 'C:\pio' }
$core = if ($env:PLATFORMIO_CORE_DIR) { $env:PLATFORMIO_CORE_DIR } else { "$env:USERPROFILE\.platformio" }

if ($BackupOnly -or $Restore) {
  $python = "$core\penv\Scripts\python.exe"
  if ($Restore) { & $python "$PSScriptRoot\nvs_backup.py" restore $Port $Restore }
  else { & $python "$PSScriptRoot\nvs_backup.py" save $Port }
  exit $LASTEXITCODE
}

$pio = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
if (-not (Test-Path $pio)) { $pio = 'pio' }
& $pio run -d $project -e $Env -t upload --upload-port $Port
if ($LASTEXITCODE -ne 0) { Write-Host '書き込みは完了していません。上のメッセージを確認してください' -ForegroundColor Red }
exit $LASTEXITCODE
