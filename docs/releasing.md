# Releasing

How a version of PCL Spool Station is released. Maintainer notes; nothing here is needed to build or use the project.

## Once per repository

- **Repository variable** `PSS_FIRMWARE_PUBLIC_KEY` (Settings → Secrets and variables → Actions → Variables): the maintainer's public firmware key, base64 DER (the line `firmware/tools/sign_firmware.py keygen` prints, starting with `MHYw`). It is public; it is a variable, not a secret. `firmware-release.yml` refuses to build without it.
- **Environment** `release` for the marketplace (`release.yml`) and the signed firmware (`firmware-release.yml`): deployment tags `v*` only, required reviewer, no bypass for administrators, secrets `PRUSA_CONNECT_EXTENSION_SIGNING_KEY` and `PSS_FIRMWARE_KEY`. The marketplace's trusted publisher names `release.yml` and this environment.
- **Secret** `PSS_FIRMWARE_KEY` in that environment, never as a repository secret: the private firmware key, ECDSA P-384, PEM, without a passphrase. Check the protection of the environment before storing it. The command asks for the passphrase if the key file has one and writes nothing to disk:

  ```
  openssl pkey -in ~/firmware-signing.pem | gh secret set PSS_FIRMWARE_KEY --env release
  ```

  Keep a copy outside GitHub: stations with a release image take updates signed with this key only, and a secret cannot be read back.

## Each release

1. On a branch: set the version in `VERSION`, `extension/module.yaml`, `extension/main.go`, `extension/openapi.json`, `extension/ui/package.json` and the install lines of both READMEs. Move the entries under `[Unreleased]` in `CHANGELOG.md` to a section `[x.y.z] - date`.
2. Pull request, checks green, merge.
3. Publish a GitHub release with the tag `vx.y.z` on the merge commit, as a pre-release for the marketplace channel "beta" or as a full release for "stable". The release notes name the public firmware key.
4. Approve two runs in the environment `release`. `firmware-release.yml` builds the firmware with the key from `PSS_FIRMWARE_PUBLIC_KEY`, waits for the approval, signs the app image and attaches `pcl-spool-station-x.y.z-app.bin`, `pcl-spool-station-x.y.z-full.bin`, `pcl-spool-station-x.y.z.pssfw` and `SHA256SUMS`; nothing is attached before the approval. `release.yml` hands the extension to the marketplace.
5. Install the `.pssfw` on a station through the page. Stations with a release image (or a build with the same key) take it.

## Signing by hand

For a release without a `.pssfw` (0.2.5 was built before the workflow signed). Check the SHA-256 of the downloaded app image against `SHA256SUMS` first, then sign it on the maintainer's computer and attach the result:

```
python3 firmware/tools/sign_firmware.py sign --key ~/firmware-signing.pem --version x.y.z \
  pcl-spool-station-x.y.z-app.bin pcl-spool-station-x.y.z.pssfw
```

## Versions on a station

A station only takes a version newer than the one it runs. A test build with a higher version on a station means the next release has to be higher still, or the station is flashed again over USB.
