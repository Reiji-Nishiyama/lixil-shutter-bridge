# PlatformIOから呼ばれる。書き込みと消去の直前に必ず登録情報を保存し、保存できなければ中止する
import os
import sys

Import("env")  # noqa: F821

sys.path.insert(0, os.path.join(env.subst("$PROJECT_DIR"), "tools"))  # noqa: F821
import nvs_backup  # noqa: E402


def backup_before_write(source, target, env):
    env.AutodetectUploadPort()
    port = env.subst("$UPLOAD_PORT")
    try:
        nvs_backup.save(port, env.subst("$PYTHONEXE"))
    except (nvs_backup.BackupError, OSError) as e:
        print(f"[中止] 登録情報を保存できないため、書き込みません: {e}")
        return 1
    return 0


for name in ("upload", "erase"):
    env.AddPreAction(name, backup_before_write)  # noqa: F821
