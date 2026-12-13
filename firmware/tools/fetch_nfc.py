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

if not os.path.exists(os.path.join(DEST, "NFC-RFAL", "library.properties")):
    os.makedirs(os.path.dirname(DEST), exist_ok=True)
    if not os.path.exists(os.path.join(DEST, ".git")):
        subprocess.check_call(["git", "clone", "--quiet", REPO, DEST])
    subprocess.check_call(["git", "-C", DEST, "checkout", "--quiet", COMMIT])
    # The repository's docs and examples are not libraries.
    print("pss nfc: ELECHOUSE ST25R3916 at", COMMIT[:7])
