#!/usr/bin/env python3
"""Sign a station firmware image for an update through Prusa Connect Local.

    python3 tools/sign_firmware.py keygen  --private firmware-signing.pem --public firmware-signing.pub
    python3 tools/sign_firmware.py sign    --key firmware-signing.pem --version 0.2.2 \\
                                           .pio/build/station/firmware.bin spool-station-0.2.2.pssfw

keygen makes an ECDSA P-256 key pair. Keep the private key out of the
repository (a password manager, for example); the public key goes into the
extension's option firmware_public_key and into the firmware.

sign writes one file to upload on the page "Spool station":

    PSSFW1\\n
    {"version": ..., "size": ..., "sha256": ..., "signature": ...}\\n
    <the image>

The signature covers the version, the size and the SHA-256 of the image
(see FirmwareMessage in extension/internal/station/firmware.go), so a signed
image cannot be offered under another version.

Needs the package cryptography (pip install cryptography).
"""

import argparse
import base64
import getpass
import hashlib
import json
import os
import re
import sys

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

MAGIC = b"PSSFW1\n"
MAX_IMAGE = 0x400000  # one app slot of partitions.csv
ESP_IMAGE_MAGIC = 0xE9


def message(version: str, size: int, sha256_hex: str) -> bytes:
    return f"pcl-spool-station firmware v1\nversion={version}\nsize={size}\nsha256={sha256_hex}\n".encode()


def keygen(args) -> None:
    for path in (args.private, args.public):
        if os.path.exists(path):
            sys.exit(f"{path} exists; not overwriting it")
    passphrase = getpass.getpass("Passphrase for the private key (empty for none): ").encode()
    key = ec.generate_private_key(ec.SECP256R1())
    encryption = (serialization.BestAvailableEncryption(passphrase) if passphrase
                  else serialization.NoEncryption())
    private = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, encryption)
    public = key.public_key().public_bytes(serialization.Encoding.PEM,
                                           serialization.PublicFormat.SubjectPublicKeyInfo)
    fd = os.open(args.private, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(private)
    with open(args.public, "wb") as f:
        f.write(public)
    der = key.public_key().public_bytes(serialization.Encoding.DER,
                                        serialization.PublicFormat.SubjectPublicKeyInfo)
    print(f"private key: {args.private} (keep it out of the repository)")
    print(f"public key:  {args.public}")
    print("firmware_public_key for the extension:")
    print(base64.b64encode(der).decode())


def sign(args) -> None:
    if not re.fullmatch(r"[0-9]{1,4}\.[0-9]{1,4}\.[0-9]{1,4}", args.version):
        sys.exit("version must be three numbers, such as 0.2.2")
    with open(args.image, "rb") as f:
        image = f.read()
    if not 0 < len(image) <= MAX_IMAGE:
        sys.exit(f"{args.image} has {len(image)} bytes; an app slot takes 1 byte to 4 MiB")
    if image[0] != ESP_IMAGE_MAGIC:
        sys.exit(f"{args.image} is not an ESP32 app image")
    with open(args.key, "rb") as f:
        pem = f.read()
    try:
        key = serialization.load_pem_private_key(pem, password=None)
    except TypeError:
        key = serialization.load_pem_private_key(pem, password=getpass.getpass("Passphrase: ").encode())
    if not isinstance(key, ec.EllipticCurvePrivateKey) or key.curve.name != "secp256r1":
        sys.exit("the key must be an ECDSA P-256 private key")
    digest = hashlib.sha256(image).hexdigest()
    signature = key.sign(message(args.version, len(image), digest), ec.ECDSA(hashes.SHA256()))
    header = {"version": args.version, "size": len(image), "sha256": digest,
              "signature": base64.b64encode(signature).decode()}
    with open(args.out, "wb") as f:
        f.write(MAGIC)
        f.write(json.dumps(header, separators=(",", ":")).encode() + b"\n")
        f.write(image)
    print(f"{args.out}: version {args.version}, {len(image)} bytes, sha256 {digest}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    k = sub.add_parser("keygen", help="make an ECDSA P-256 key pair")
    k.add_argument("--private", required=True)
    k.add_argument("--public", required=True)
    k.set_defaults(run=keygen)
    s = sub.add_parser("sign", help="sign a firmware.bin")
    s.add_argument("--key", required=True)
    s.add_argument("--version", required=True)
    s.add_argument("image")
    s.add_argument("out")
    s.set_defaults(run=sign)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
