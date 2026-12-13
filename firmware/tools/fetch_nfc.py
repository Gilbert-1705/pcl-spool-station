# PlatformIO pre-script: fetches the ST25R3916 driver and RFAL libraries by
# ELECHOUSE at a pinned commit into .nfc/ (not kept in this repository: they
# are under STMicroelectronics' licence SLA0052, see their LICENSE files).
import os
import subprocess

Import("env")  # noqa: F821

REPO = "https://github.com/wilson-elechouse/ST25R3916.git"
COMMIT = "16eb6c7fb13e502d320924040d768a9e564209b2"
ROOT = env.subst("$PROJECT_DIR")  # noqa: F821
DEST = os.path.join(ROOT, ".nfc", "ST25R3916")

PATCH = os.path.join(ROOT, "tools", "st25r3916-i2c-no-irq.patch")
MARK = "PCL Spool Station patch"
PATCHED = os.path.join(DEST, "ST25R3916_ELECHOUSE", "src", "rfal_rfst25r3916.cpp")

if not os.path.exists(os.path.join(DEST, "NFC-RFAL", "library.properties")):
    os.makedirs(os.path.dirname(DEST), exist_ok=True)
    if not os.path.exists(os.path.join(DEST, ".git")):
        subprocess.check_call(["git", "clone", "--quiet", REPO, DEST])
    subprocess.check_call(["git", "-C", DEST, "checkout", "--quiet", COMMIT])
    # The repository's docs and examples are not libraries.
    print("pss nfc: ELECHOUSE ST25R3916 at", COMMIT[:7])

# The patch goes onto the pinned commit, also in a checkout made before it
# existed: reset the driver's files, then apply.
with open(PATCHED, encoding="utf-8", errors="replace") as f:
    patched = MARK in f.read()
if not patched:
    subprocess.check_call(["git", "-C", DEST, "checkout", "--quiet", COMMIT, "--", "."])
    subprocess.check_call(["git", "-C", DEST, "apply", "--whitespace=nowarn", PATCH])
    print("pss nfc: driver patched for I2C without an interrupt line")
