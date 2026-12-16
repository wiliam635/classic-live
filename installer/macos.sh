#!/bin/bash
# Uso: installer/macos.sh <versao> [pasta-do-build]
set -euo pipefail
VERSION="$1"
BUILD="${2:-build}"
APP="$BUILD/ClassicLive_artefacts/Release/Classic Live.app"
STAGE="$(mktemp -d)"
mkdir -p dist "$STAGE/root"
ditto --norsrc "$APP" "$STAGE/root/Classic Live.app"
# motor de separação por GPU (Apple Silicon), compilado por .github/workflows/motor.yml
if [ -n "${MOTOR_DIR:-}" ]; then
  mkdir -p "$STAGE/root/Classic Live.app/Contents/Resources/motor"
  ditto --norsrc "$MOTOR_DIR" "$STAGE/root/Classic Live.app/Contents/Resources/motor"
  chmod +x "$STAGE/root/Classic Live.app/Contents/Resources/motor/demucs-mlx-swift"
fi
codesign --force --deep --sign - "$STAGE/root/Classic Live.app"
# o disco do SSD (ExFAT) grava tudo como rwx------: ajusta para o padrão dos aplicativos
chmod -R u+rwX,go+rX,go-w "$STAGE/root/Classic Live.app"
pkgbuild --analyze --root "$STAGE/root" "$STAGE/components.plist"
plutil -replace 0.BundleIsRelocatable -bool NO "$STAGE/components.plist"
pkgbuild --root "$STAGE/root" --component-plist "$STAGE/components.plist" \
  --identifier com.classic.live --version "$VERSION" --install-location /Applications \
  "dist/Classic-Live-$VERSION-macOS-Universal.pkg"
ditto -c -k --norsrc --keepParent "$STAGE/root/Classic Live.app" "dist/Classic-Live-$VERSION-macOS-Universal.zip"
rm -rf "$STAGE"
