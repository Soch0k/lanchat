# Linux x86_64 AppImage

Script: `build-appimage.sh`. Full packaging context: `../README.md`.

## Dependencies (Debian/Ubuntu example)

```bash
sudo apt install build-essential qt6-base-dev qt6-base-dev-tools \
  qt6-websockets-dev qt6-svg-dev libqrencode-dev libgl1-mesa-dev \
  libxkbcommon-dev libssl-dev pkg-config ca-certificates librsvg2-bin
```

Also install `linuxdeploy`, `linuxdeploy-plugin-qt` and `appimagetool` in
`PATH`. Build on Debian 11/12 (glibc ≥ 2.31); a newer host may produce a
non-portable AppImage.

## Build

```bash
cd desktop
./packaging/linux/build-appimage.sh --version 0.2.0
```

Output:

```
desktop/dist/LanChat-0.2.0-x86_64.AppImage
desktop/dist/LanChat-0.2.0-x86_64.AppImage.sha256
```

The script runs Qt ≥ 6.8 check, `qmake6` + `make`, `linuxdeploy --plugin qt`,
bundles `libqrencode` and a system CA bundle, injects an `AppRun` that sets
`SSL_CERT_FILE`, and packages with `appimagetool` (fallback:
`linuxdeploy --output appimage`). See `--help` for `--qt-prefix`,
`--binary`, `--skip-build`, `--allow-no-qrencode`, `--allow-no-ca`,
`--build-root`, `--output-dir`, `--jobs`.

The embedded CA bundle is the public system trust store, **not** the LanChat
server CA. The server CA is imported/pinned by the application during setup
or QR pairing.

## Verify

```bash
cd desktop/dist
sha256sum -c LanChat-0.2.0-x86_64.AppImage.sha256
chmod +x LanChat-0.2.0-x86_64.AppImage
./LanChat-0.2.0-x86_64.AppImage
```

Test on Debian 11/12 and Ubuntu 20.04/22.04, KDE/XFCE/GNOME (GNOME needs an
AppIndicator extension for the tray), Wayland and X11, paths with spaces and
Cyrillic, autostart (`$APPIMAGE --minimized`), and a clean machine without Qt.

## Not tested

No Qt 6 dev toolchain, `linuxdeploy`, `linuxdeploy-plugin-qt` or `appimagetool`
is available in this environment. The script is checked with `bash -n` and the
SVG icon renders, but no AppImage was built or run. Qt plugin completeness,
glibc compatibility, tray on GNOME, Wayland and autostart are unverified.
