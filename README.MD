# Fantom-X CoreMIDI Driver

Use a Roland Fantom-X as a USB MIDI input and output in macOS music apps. The plug-in runs inside CoreMIDI. Connect one instrument at a time. The driver carries MIDI messages, including SysEx, and requires no kernel extension or background app.

[Download the installer from GitHub Releases](https://github.com/richb93/Fantom-X-CoreMIDI-driver/releases/latest)

## Compatibility

| Target | Details |
| --- | --- |
| Instruments | Fantom-X6, X7, X8 and XR in USB MIDI mode |
| Intel | Built for macOS 10.15 Catalina and later |
| Apple silicon | Built for macOS 11 Big Sur and later |

The Fantom-XR has been tested on Apple silicon running macOS 26. The keyboard models share the USB ID used by Roland's original driver. Native Intel, earlier macOS versions and the keyboard models still need hardware testing.

## Install the release

1. Download `Fantom-X-CoreMIDI-Driver-1.0.0.pkg` from Releases. The installer contains everything you need. Quit music apps before installation.
2. Double-click the package and follow Installer's instructions. It installs for your account. See the unsigned package notes below if macOS blocks it.
3. Log out and back in. With USB disconnected, select **MIDI** as the instrument's USB mode, then connect it to your Mac.
4. Open **Audio MIDI Setup → Window → Show MIDI Studio**. Look for **Fantom-X**, then choose it as the input or output in your DAW.

### Unsigned package

The package is unsigned and has no Apple notarization ticket. If you trust the download, macOS may offer **Open Anyway** in **System Settings → Privacy & Security** after the first open attempt. [Apple's guidance](https://support.apple.com/en-gb/102445)

If you prefer Terminal, first compare the following SHA-256 digest with the one on the GitHub release page. Stop if they differ.

```sh
shasum -a 256 ~/Downloads/Fantom-X-CoreMIDI-Driver-1.0.0.pkg
```

For a verified copy you trust, the following optional command removes the download quarantine attribute from this specific package. This bypasses the usual quarantine prompt and does not authenticate the publisher. Use the exact filename in Downloads, then double-click the package.

```sh
xattr -rd com.apple.quarantine ~/Downloads/Fantom-X-CoreMIDI-Driver-1.0.0.pkg
```

### Uninstall

Quit MIDI apps. In Finder, choose **Go → Home → Applications → Fantom-X** and open **Uninstall Fantom-X CoreMIDI Driver**. Confirm **Move to Trash**, then log out and back in. The app checks the bundle identifiers before moving itself and `~/Library/Audio/MIDI Drivers/Fantom-X.plugin` to the Trash.

## Build from source

Use a Mac with recent Xcode Command Line Tools that can compile both x86_64 and arm64. The scripts use Apple Clang, make, Python 3, lipo, codesign, pkgbuild and productbuild. Install the tools once if needed, then wait for installation to finish.

```sh
xcode-select --install
```

The repository includes the upstream libusb 1.0.29 source archive. The build checks its SHA-256 before extraction and builds both static libraries locally. Homebrew and a system libusb installation are unnecessary.

```sh
git clone https://github.com/richb93/Fantom-X-CoreMIDI-driver.git
cd Fantom-X-CoreMIDI-driver
make
```

The default target builds `build/Fantom-X.plugin` and `dist/Fantom-X-CoreMIDI-Driver-1.0.0.pkg`. Building does not install the driver. The package contains the plug-in and a native Universal 2 uninstaller. Both executables are ad-hoc signed by default.

| Command | Purpose |
| --- | --- |
| `make driver` | Build the plug-in alone |
| `make test` | Exercise MIDI encoding, SysEx boundaries, plug-in discovery and two start/stop cycles in a standalone host |
| `make clean` | Remove generated build and dist directories |

Disconnect the synth before running the standalone test because it can briefly claim the USB interface. For a hardware check after installation, play a phrase from the DAW, request the current patch from an editor, and check that the same port comes back after reconnecting.

### Apple silicon and alternative libusb builds

Use `make ARCH=arm64` to build only for Apple silicon. This skips Intel compilation for the driver, libusb and uninstaller and writes a separate `-arm64.pkg` targeting macOS 11 or later. Use `make test ARCH=arm64` for the corresponding tests. The default `make` requires both architectures and stops if either fails.

To experiment with another libusb version, download the official `libusb-<version>.tar.bz2` asset from [libusb releases](https://github.com/libusb/libusb/releases). Extract it and point `LIBUSB_SRC` at the folder containing `configure` and `libusb/libusb.h`. The example uses 1.0.29. Substitute the folder you extracted.

```sh
make LIBUSB_SRC="$HOME/Downloads/libusb-1.0.29"
make test LIBUSB_SRC="$HOME/Downloads/libusb-1.0.29"
```

Combine both options with `make ARCH=arm64 LIBUSB_SRC="$HOME/Downloads/libusb-1.0.29"`. Each override rebuilds libusb from the supplied source. Omit the override to return to the bundled version. Only build trusted source directories because their configure scripts run locally. Other versions may require changes to the build or driver. If distributing a custom package, provide the corresponding libusb source and license alongside it.

## How the driver works

- **Registration.** The plug-in's Info.plist maps CoreMIDI's driver type to `FantomFactory`. The factory supplies version 2 of Apple's MIDIDriverInterface. The MIDI server calls Start and passes in devices from the saved MIDI setup.
- **USB discovery.** A worker opens Roland USB ID `0582:006d` using a private libusb context. If the device has no active configuration, it selects the sole configuration. It inspects interface 0 for an alternate setting with bulk or interrupt endpoints in both directions. It claims the interface and uses the reported packet sizes.
- **Device lifecycle.** A timer on the server run loop reconciles USB state every 200 ms. It creates or reuses one device with one entity, one source and one destination. When the connection ends, the driver discards pending output, releases the USB interface and marks the device offline. It retries discovery after one second.
- **Mac to synth.** Send copies MIDI packets into a timestamp-ordered queue with a 4 MiB accounting limit. A sequence number keeps equal timestamps in order. The writer waits against the Mac host clock, then encodes the byte stream into four-byte USB MIDI events on cable zero. The encoder tracks running status and partial SysEx across packets. Real-time messages can pass through mid-SysEx. Flush cancels queued output and resets the encoder for subsequent messages.
- **Synth to Mac.** The read loop uses the code index number in each USB MIDI event to determine the valid byte count. It discards other cable numbers, timestamps each fragment and passes it to CoreMIDI through MIDIReceived.

See [driver.cpp](driver/driver.cpp) for USB and CoreMIDI lifecycle code, [midi.hpp](driver/midi.hpp) for the encoder and [installer](installer) for packaging and removal.

## Preparing a release

Set the version in `VERSION`, update the example filenames in this README, then run `make clean`, `make` and `make test`. Upload the package in `dist` to the matching GitHub release and copy the SHA-256 printed by make into the release notes. For Developer ID signing, set both `APP_IDENTITY` and `INSTALLER_IDENTITY` to the corresponding signing identities before building. Notarization is a separate step.

## Third-party software

[libusb 1.0.29](https://github.com/libusb/libusb/releases/tag/v1.0.29) is statically linked under the GNU LGPL 2.1 or later. See [license](third_party/libusb-LICENSE.txt) and the [complete upstream source and author credits](third_party/libusb-1.0.29.tar.bz2). Use the `LIBUSB_SRC` option above to relink with modified source.

This is an independent project for Roland instruments.
