"""ESP32のNVS領域（シャッターの登録情報など）をパソコンに保存する・書き戻す。

保存先: ~/lixil-shutter-bridge-backup
ファイルにはシャッターの鍵やWi-Fiの情報が入る。公開したり他人に渡したりしないこと。

使い方:
  python nvs_backup.py save COM5
  python nvs_backup.py restore COM5 <ファイル>
"""
import hashlib
import subprocess
import sys
from datetime import datetime
from pathlib import Path

NVS_ADDRESS = 0x9000
NVS_SIZE = 0x5000
BACKUP_DIR = Path.home() / "lixil-shutter-bridge-backup"


class BackupError(Exception):
    pass


def _esptool(python, port, *args):
    cmd = [python, "-m", "esptool", "--chip", "esp32", "--port", port, "--baud", "460800", *args]
    if subprocess.run(cmd).returncode != 0:
        raise BackupError(f"esptoolが失敗しました。シリアルモニタを閉じ、ポート {port} が正しいか確認してください")


def registered_count(data):
    """登録済みシャッターの数。NVSの項目名は、末尾を0で埋めた16バイトで記録されている"""
    if b"shutter\0" not in data:
        return 0
    return sum(key.ljust(16, b"\0") in data for key in (b"addr", b"addr2"))


def save(port, python=sys.executable):
    BACKUP_DIR.mkdir(parents=True, exist_ok=True)
    path = BACKUP_DIR / f"nvs_{datetime.now():%Y%m%d_%H%M%S}.bin"
    part = path.with_suffix(".part")
    _esptool(python, port, "read-flash", hex(NVS_ADDRESS), hex(NVS_SIZE), str(part))
    data = part.read_bytes()
    if len(data) != NVS_SIZE:  # 途中で切れたファイルを成功と扱わない
        raise BackupError(f"読み出したサイズが違います: {len(data)}")
    part.rename(path)
    print(f"[バックアップ] {path}")
    print(f"[バックアップ] シャッターの登録の記録: {registered_count(data)}件  SHA256 {hashlib.sha256(data).hexdigest()[:16]}…")
    return path


def restore(port, file, python=sys.executable):
    data = Path(file).read_bytes()
    if len(data) != NVS_SIZE or registered_count(data) == 0:
        raise BackupError("登録情報のバックアップではないファイルです")
    save(port, python)  # 書き戻す前の状態も残す
    _esptool(python, port, "write-flash", hex(NVS_ADDRESS), str(file))
    print("[復元] 完了")


if __name__ == "__main__":
    try:
        if len(sys.argv) == 3 and sys.argv[1] == "save":
            save(sys.argv[2])
        elif len(sys.argv) == 4 and sys.argv[1] == "restore":
            restore(sys.argv[2], sys.argv[3])
        else:
            sys.exit(__doc__)
    except (BackupError, OSError) as e:
        sys.exit(f"[エラー] {e}")
