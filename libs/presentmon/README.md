# PresentMon shadow dependency

- Upstream: https://github.com/GameTechDev/PresentMon
- Official release: `v2.4.1`
- Tag commit: `43bd033364154bd5eade7c11f6b0364a12380deb`
- License: MIT (`LICENSE.txt`)
- Vendored asset: official `PresentMon-2.4.1-x64.exe`
- Asset SHA-256: `D74183E7AE630F72CD3690BE0373ECBFDC6CBB86578148AAB8FA2A7166068F34`
- License SHA-256: `4C949341B1893C8C6AD82F7FB4EEDF622CD1FD9C22A9AF8F19B2DAC19D1947B6`

FPSOverlay verifies the executable SHA-256 again before starting it. The
experimental provider launches the official standalone console collector with
stdout CSV and one unique ETW session name per FPSOverlay process. The collector
starts before the game, remains alive across launcher/game PID changes, and
FPSOverlay applies the current target PID filter locally. This avoids creating a
new ETW session after an anti-cheat protected game has started. It does not use
the PresentMon service/API2 path, install a service, or install a driver.

The file is copied beside local Release and UI-QA build outputs, but it is only
started when `telemetry.frame_source_mode` selects PresentMon experimental or
shadow comparison mode. Legacy ETW remains the default source and the automatic
fallback whenever PresentMon is not healthy.
