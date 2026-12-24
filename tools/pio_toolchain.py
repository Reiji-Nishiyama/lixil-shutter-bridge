# Windowsでツールチェーンの展開が途中で止まり、binが1段深い場所に残る環境への対策（正常な環境では何もしない）
import os

Import("env")  # noqa: F821

toolchain = env.PioPlatform().get_package_dir("toolchain-xtensa-esp-elf")  # noqa: F821
if toolchain:
    nested = os.path.join(toolchain, "xtensa-esp-elf", "bin")
    if not os.path.isdir(os.path.join(toolchain, "bin")) and os.path.isdir(nested):
        os.environ["PATH"] = nested + os.pathsep + os.environ["PATH"]
        env.PrependENVPath("PATH", nested)  # noqa: F821
