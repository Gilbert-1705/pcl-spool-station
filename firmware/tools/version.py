# PlatformIO pre-script: passes the version in ../VERSION to the firmware.
import os

Import("env")  # noqa: F821

root = env.subst("$PROJECT_DIR")  # noqa: F821
try:
    version = open(os.path.join(root, "..", "VERSION")).read().strip()
except OSError:
    version = "0.0.0-dev"
env.Append(CPPDEFINES=[("PSS_VERSION", '\\"%s\\"' % version)])  # noqa: F821
