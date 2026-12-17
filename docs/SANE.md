# FSU101 on Linux and macOS

This SANE backend connects directly to USB 1083:162e with libusb. It shares acquisition, calibration, CCD profiles, image adjustments and crop coordinates with the Windows driver. No vendor runtime or companion scanner is needed. Use a SANE application such as scanimage. Apple Image Capture, TWAIN and sandboxed applications that cannot load host SANE modules are outside this interface.

The independent libusb transport still needs a first test on physical hardware. CI checks module loading and scans against a simulated optical device. The simulator is excluded from downloadable packages.

## Debian and Ubuntu x86-64

Extract the Linux Actions ZIP and run in its directory.

```sh
sudo apt install sane-utils ./libsane-fsu101_*.deb
```

Reconnect the USB cable so the local desktop user receives the udev access rule. To uninstall, run `sudo apt purge libsane-fsu101`. On a headless machine, grant the scanning user read/write access to just the scanner's USB device node.

## macOS

Choose ARM64 for Apple Silicon or X64 for Intel. Use a native Terminal and matching Homebrew installation. Extract the Actions ZIP, then in that directory run the following.

```sh
brew install sane-backends libusb
tar xzf FSU101-macOS-*.tar.gz
bash fsu101-macos.command
```

If Homebrew spends a long time building unrelated Intel dependencies, the package also includes a smaller installation option. With Xcode Command Line Tools installed, use the following in the extracted directory. This builds the checksum-verified SANE 1.4.0 loader and scanimage in your home directory. Keep the PATH setting when using this installation in a new terminal.

```sh
brew install libusb pkgconf
bash minimal-sane.sh "$HOME/.local/fsu101-sane"
export PATH="$HOME/.local/fsu101-sane/bin:$PATH"
tar xzf FSU101-macOS-*.tar.gz
bash fsu101-macos.command
```

The installer adds the module to the SANE library identified by `sane-config --prefix` and registers it under `etc/sane.d/dll.d`. Run it again after upgrading sane-backends. To remove it, run `bash fsu101-macos.command remove`. Packages are not Apple notarized. If your system blocks the downloaded module, build it locally from source.

## First page

Connect the scanner directly, release its transport lock, put a sheet on the glass and close the lid. Quit other scanner applications. List devices, check the options and scan one page.

```sh
scanimage -L
scanimage -d fsu101 -A
SANE_DEBUG_FSU101=1 scanimage -d fsu101 --mode Gray --resolution 300 --format=png > page.png 2> fsu101.log
```

An explicit name such as `fsu101:usb:001:002` selects one of several units. Use the name from the current listing. If detection fails, run `SANE_DEBUG_DLL=5 scanimage -L 2>&1 | grep fsu101`. The module requires a high-speed USB interface with 512-byte bulk endpoints. It never detaches an existing driver or resets the USB device.

The default is the full glass. Use `-l`, `-t`, `-x`, `-y` for left, top, width and height in millimeters. Use `--preview` for 150 dpi. For example, scan an A4 color page with the lid open and two-pass ambient reference.

```sh
scanimage -d fsu101 --mode Color --resolution 300 -x 210 -y 297 --ambient --format=png > book.png
```

Resolution choices are 150, 200, 300, 400, 600 and 1200 dpi. The 150 and 200 settings use 300 dpi acquisition, and 400 uses 600. The backend buffers one page before delivering bytes. At 1200 dpi a full color scan can require over 1 GB of memory. Each page gets fresh calibration and immediate optical standby after acquisition. A crop limits output size. The hardware still traverses a supported page length.

Use `--wait-for-button` to wait up to two minutes for a release and a new START press. STOP or application cancellation interrupts acquisition at the next checkpoint. No background listener runs. Use `--mode Lineart`, `--mode 'Adaptive text'` or `--mode 'Error diffusion'` for 1-bit output. Run `scanimage -d fsu101 -A` for tone, ink, background, border, sharpening, deskew and other settings.

## Build and test

Use a C++20 compiler, Python 3 and pkg-config. On Debian or Ubuntu install `build-essential pkg-config libsane-dev libusb-1.0-0-dev sane-utils python3`. On macOS install Xcode Command Line Tools and Homebrew packages `pkgconf sane-backends libusb`. From the repository root run the following.

```sh
bash scripts/build-sane.sh && python3 tests/sane.py && bash scripts/package-sane.sh
```

The packages are in `build/sane/dist`. On other Linux distributions, install the built `build/sane/package/libsane-fsu101.so.1` in the distribution's SANE backend directory and add a line containing `fsu101` to its dll.conf. Set local USB permissions for 1083:162e.
