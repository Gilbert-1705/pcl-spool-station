# Releasing

How a version of PCL Spool Station is released. Maintainer notes; nothing here is needed to build or use the project.

## Once per repository

- **Repository variable** `PSS_FIRMWARE_PUBLIC_KEY` (Settings → Secrets and variables → Actions → Variables): the maintainer's public firmware key, base64 DER (the line `firmware/tools/sign_firmware.py keygen` prints, starting with `MHYw`). It is public; it is a variable, not a secret. `firmware-release.yml` refuses to build without it.
- **Environment** `release` for the marketplace (`release.yml`): deployment tags `v*` only, required reviewer, secret `PRUSA_CONNECT_EXTENSION_SIGNING_KEY`. The marketplace's trusted publisher names `release.yml` and this environment.
- The private firmware key stays on the maintainer's computer. It is never stored on GitHub.

## Each release

1. On a branch: set the version in `VERSION`, `extension/module.yaml`, `extension/main.go`, `extension/openapi.json`, `extension/ui/package.json` and the install lines of both READMEs. Move the entries under `[Unreleased]` in `CHANGELOG.md` to a section `[x.y.z] - date`.
2. Pull request, checks green, merge.
3. Publish a GitHub release with the tag `vx.y.z` on the merge commit, as a pre-release for the marketplace channel "beta" or as a full release for "stable". The release notes name the public firmware key.
4. `firmware-release.yml` builds the firmware with the key from `PSS_FIRMWARE_PUBLIC_KEY` and attaches `pcl-spool-station-x.y.z-app.bin`, `pcl-spool-station-x.y.z-full.bin` and `SHA256SUMS`. `release.yml` hands the extension to the marketplace after the approval in the environment `release`.
5. Sign the app image on the maintainer's computer and attach the result to the release:

   ```
   python3 firmware/tools/sign_firmware.py sign --key ~/firmware-signing.pem --version x.y.z \
     pcl-spool-station-x.y.z-app.bin pcl-spool-station-x.y.z.pssfw
   ```

   Check the SHA-256 of the downloaded app image against `SHA256SUMS` first. Stations with a release image (or a build with the same key) take the `.pssfw` through the page.

A station only takes a version newer than the one it runs. A test build with a higher version on a station means the next release has to be higher still, or the station is flashed again over USB.
