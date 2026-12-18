# PlatformIO pre-script: builds the public key that firmware updates are
# checked with into the firmware (hal/ota.cpp).
#
# The key comes from the file in PSS_FIRMWARE_KEY_FILE, else from
# ~/firmware-signing.pub (tools/sign_firmware.py keygen). It is a public key,
# but it stays out of the repository: a build from the public repository
# must not trust the maintainer's key. Without a key the firmware builds and
# runs, and refuses every update ("no firmware key in this build").
import base64
import os
import re

Import("env")  # noqa: F821

path = os.environ.get("PSS_FIRMWARE_KEY_FILE") or os.path.expanduser("~/firmware-signing.pub")


def read_key(p):
    with open(p) as f:
        text = f.read()
    if "-----BEGIN" in text:
        text = re.sub(r"-----(BEGIN|END) [A-Z ]+-----", "", text)
    text = "".join(text.split())
    if not re.fullmatch(r"[A-Za-z0-9+/]+={0,2}", text):
        raise SystemExit("firmware key %s is neither PEM nor base64" % p)
    der = base64.b64decode(text)
    # An ECDSA P-384 SubjectPublicKeyInfo is 120 bytes; the station checks the rest.
    if len(der) != 120:
        raise SystemExit("firmware key %s is not an ECDSA P-384 public key (%d bytes)" % (p, len(der)))
    return text


if os.path.isfile(path):
    key = read_key(path)
    env.Append(CPPDEFINES=[("PSS_FIRMWARE_KEY", '\\"%s\\"' % key)])  # noqa: F821
    print("firmware key: %s (updates on)" % path)
else:
    print("firmware key: none at %s (this build takes no updates)" % path)
