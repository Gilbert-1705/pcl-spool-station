#!/usr/bin/env bash
# Sign a release image with the maintainer's key, for firmware-release.yml:
#
#   firmware/tools/sign_release.sh <version> <app.bin> <out.pssfw>
#
# PSS_FIRMWARE_KEY         private key, ECDSA P-384, PEM, without a passphrase
# PSS_FIRMWARE_PUBLIC_KEY  its public half, PEM or base64 DER; the key the
#                          release images are built with
# PYTHON                   python with the package cryptography (default python3)
#
# Refuses to sign when the two keys do not belong together: stations with a
# release image would refuse the update. The signed file is checked with
# openssl afterwards, on its own, not with the code that wrote it.
#
# To sign by hand with a key file, use sign_firmware.py directly.
set -euo pipefail
umask 077

fail() {
  echo "::error::$*" >&2
  exit 1
}

[ $# -eq 3 ] || fail "usage: sign_release.sh <version> <app.bin> <out.pssfw>"
version="$1" image="$2" out="$3"
[ -n "${PSS_FIRMWARE_KEY:-}" ] || fail "PSS_FIRMWARE_KEY is not set"
[ -n "${PSS_FIRMWARE_PUBLIC_KEY:-}" ] || fail "PSS_FIRMWARE_PUBLIC_KEY is not set"
case "$PSS_FIRMWARE_KEY" in
  *ENCRYPTED*) fail "PSS_FIRMWARE_KEY has a passphrase; store the key without one" ;;
esac

tools="$(cd "$(dirname "$0")" && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

printf '%s\n' "$PSS_FIRMWARE_KEY" > "$tmp/key.pem"
unset PSS_FIRMWARE_KEY # not for the processes started below
openssl pkey -in "$tmp/key.pem" -pubout -outform DER -out "$tmp/pub.der" 2> /dev/null ||
  fail "PSS_FIRMWARE_KEY is not a private key in PEM"
expected="$(printf '%s\n' "$PSS_FIRMWARE_PUBLIC_KEY" | sed '/^-----/d' | tr -d '[:space:]')"
[ "$(openssl base64 -A -in "$tmp/pub.der")" = "$expected" ] ||
  fail "PSS_FIRMWARE_PUBLIC_KEY is not the public half of PSS_FIRMWARE_KEY"

"${PYTHON:-python3}" "$tools/sign_firmware.py" sign \
  --key "$tmp/key.pem" --version "$version" "$image" "$out"
rm -f "$tmp/key.pem"

# The check: magic, signature over version, size and SHA-256 of the image
# that went in, and the same image in the file.
[ "$(head -n 1 "$out")" = "PSSFW1" ] || fail "$out has no PSSFW1 header"
header="$(sed -n '2{p;q;}' "$out")"
signature="$(printf '%s' "$header" | sed -n 's/.*"signature":"\([^"]*\)".*/\1/p')"
size="$(($(wc -c < "$image")))"
sum="$(openssl dgst -sha256 -r "$image" | cut -d' ' -f1)"
printf 'pcl-spool-station firmware v1\nversion=%s\nsize=%s\nsha256=%s\n' \
  "$version" "$size" "$sum" > "$tmp/message"
printf '%s' "$signature" | openssl base64 -d -A > "$tmp/signature.der"
openssl dgst -sha384 -verify "$tmp/pub.der" -keyform DER \
  -signature "$tmp/signature.der" "$tmp/message" > /dev/null ||
  fail "the signature in $out does not verify"
tail -c "$size" "$out" | cmp -s - "$image" || fail "$out does not hold $image"
head_size="$(head -n 2 "$out" | wc -c)"
[ "$(($(wc -c < "$out")))" -eq "$((head_size + size))" ] || fail "$out has bytes that do not belong there"
chmod 644 "$out"
echo "signature of $out checked"
