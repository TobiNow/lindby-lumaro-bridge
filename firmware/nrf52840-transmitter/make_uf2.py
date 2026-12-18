# PlatformIO post-build step: also write firmware.uf2 (drag and drop onto the board's USB drive).
import os
Import("env")  # noqa: F821


def make_uf2(source, target, env):
    tool = os.path.join(env.PioPlatform().get_package_dir("framework-arduinoadafruitnrf52"),
                        "tools", "uf2conv", "uf2conv.py")
    hexfile = os.path.join(env.subst("$BUILD_DIR"), "firmware.hex")
    uf2 = os.path.join(env.subst("$BUILD_DIR"), "firmware.uf2")
    env.Execute(f'"$PYTHONEXE" "{tool}" -f 0xADA52840 -c -o "{uf2}" "{hexfile}"')


env.AddPostAction("$BUILD_DIR/firmware.hex", make_uf2)  # noqa: F821
