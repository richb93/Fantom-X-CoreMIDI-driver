#!/bin/bash
set -eu
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
release=$(cat ../VERSION)
mkdir -p ../dist "$work/resources"
sed "s/@VERSION@/$release/g;s/@ARCHS@/${ARCHS// /,}/g;s/@MIN_OS@/$MIN_OS/g" Distribution.xml > "$work/Distribution.xml"
for page in resources/*.html; do
    sed "s/@VERSION@/$release/g" "$page" > "$work/$page"
done
root="$work/root"
midi="$root/Library/Audio/MIDI Drivers"
app="$root/Applications/Fantom-X/Uninstall Fantom-X CoreMIDI Driver.app"
mkdir -p "$midi" "$app/Contents/MacOS"
ditto --noextattr ../build/Fantom-X.plugin "$midi/Fantom-X.plugin"
python3 - "$app/Contents/Info.plist" "$release" "$MIN_OS" <<'PY'
import sys,plistlib
with open(sys.argv[1],'wb') as f:
    plistlib.dump(dict(CFBundleIdentifier='org.fantomx.usbmidi.uninstall',
        CFBundleExecutable='Uninstall',CFBundleName='Uninstall Fantom-X CoreMIDI Driver',
        CFBundlePackageType='APPL',CFBundleVersion=sys.argv[2],CFBundleShortVersionString=sys.argv[2],
        NSHighResolutionCapable=True,LSMinimumSystemVersion=sys.argv[3]),f)
PY
flags=()
for arch in $ARCHS; do
    flags+=(-arch "$arch")
done
clang "${flags[@]}" -mmacosx-version-min="$MIN_OS" -fobjc-arc -framework Cocoa -O2 Uninstall.m -o "$app/Contents/MacOS/Uninstall"
if [ -n "${APP_IDENTITY:-}" ]; then
    for bundle in "$app" "$midi/Fantom-X.plugin"; do
        codesign --force --timestamp --options runtime -s "$APP_IDENTITY" "$bundle"
    done
else
    codesign --force -s - "$app"
fi
for bundle in "$app" "$midi/Fantom-X.plugin"; do
    codesign --verify --strict --all-architectures "$bundle"
done
pkgbuild --analyze --root "$root" "$work/components.plist"
python3 - "$work/components.plist" <<'PY'
import sys,plistlib
path=sys.argv[1]
with open(path,'rb') as f: components=plistlib.load(f)
for entry in components:
    entry.update(BundleIsRelocatable=False,BundleOverwriteAction='upgrade',BundleIsVersionChecked=False)
with open(path,'wb') as f: plistlib.dump(components,f)
PY
pkgbuild --root "$root" --ownership recommended --component-plist "$work/components.plist" --identifier org.fantomx.usbmidi.pkg --version "$release" --install-location / "$work/FantomXComponent.pkg"
# Limit authorization and preserve existing permissions on home directories.
pkgutil --expand "$work/FantomXComponent.pkg" "$work/expanded"
sed -i '' 's/auth="root"/auth="none"/;s/overwrite-permissions="true"/overwrite-permissions="false"/' "$work/expanded/PackageInfo"
mv "$work/FantomXComponent.pkg" "$work/original.pkg"
pkgutil --flatten "$work/expanded" "$work/FantomXComponent.pkg"
args=(--distribution "$work/Distribution.xml")
if [ -n "${INSTALLER_IDENTITY:-}" ]; then
    args+=(--sign "$INSTALLER_IDENTITY" --timestamp)
fi
productbuild --resources "$work/resources" --package-path "$work" "${args[@]}" "$work/driver.pkg"
suffix=""
if [ "$ARCH" = arm64 ]; then suffix="-arm64"; fi
output="../dist/Fantom-X-CoreMIDI-Driver-$release$suffix.pkg"
mv "$work/driver.pkg" "$output"
shasum -a 256 "$output"
