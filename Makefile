# PCL Spool Station: the extension (extension/) and the station firmware
# (firmware/).
#
#   make core            fetch and build the Prusa Connect Local libraries
#                        (extension/.core)
#   make test            extension tests (Go) and firmware tests (native)
#   make test-extension  Go vet and tests
#   make test-firmware   built-in languages/skins up to date, native tests
#   make check           type check of the page
#   make release         the extension as extension/release/spool-station/
#   make firmware        the station firmware (PlatformIO)
#   make assets          regenerate the built-in languages and skins after
#                        editing firmware/lang/*.json or firmware/skins/*.json
#
# Needs: Go 1.26, Node 22, pnpm, git, sha256sum; Python 3 and PlatformIO for
# the firmware.

.PHONY: core test test-extension test-firmware check release firmware assets clean

core:
	$(MAKE) -C extension core

test: test-extension test-firmware

test-extension:
	$(MAKE) -C extension test

test-firmware:
	python3 firmware/tools/gen_assets.py --check
	cd firmware && pio test -e native

check:
	$(MAKE) -C extension check

release:
	$(MAKE) -C extension release

firmware:
	cd firmware && pio run -e station

assets:
	python3 firmware/tools/gen_assets.py
	mkdir -p extension/internal/assets/lang extension/internal/assets/skins
	cp firmware/lang/*.json extension/internal/assets/lang/
	cp firmware/skins/*.json extension/internal/assets/skins/

clean:
	$(MAKE) -C extension clean
	rm -rf firmware/.pio
