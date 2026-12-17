# Canon Flatbed Scanner Unit 101 driver

An independent USB driver for the Canon Flatbed Scanner Unit 101 (FSU101, USB 1083:162e). It runs the flatbed directly, including when no companion document feeder is connected.

| Platform | Interface | Package |
| --- | --- | --- |
| Windows 11 x64 | 32-bit and 64-bit TWAIN | Windows Installer MSI |
| Debian and Ubuntu x64 | SANE | DEB |
| macOS ARM64 and x64 | SANE | Archive with installation script |

Open the latest successful build and scroll to **Artifacts**. [Windows builds](https://github.com/VasoliChatGPTOrg/Canon-FSU101-Driver/actions/workflows/fsu101-native.yml) · [Linux and macOS builds](https://github.com/VasoliChatGPTOrg/Canon-FSU101-Driver/actions/workflows/fsu101-sane.yml)

Installation and diagnostics are in the [Windows TWAIN guide](docs/NATIVE-WINDOWS.md) and [Linux and macOS SANE guide](docs/SANE.md). The [feature inventory](docs/DEVICE-CAPABILITIES.md) describes the available controls.

The driver supports 150, 200, 300, 400, 600 and 1200 dpi, with color, grayscale and black-and-white modes. A Windows TWAIN dialog provides a glass preview, crop, tone controls and image export. Linux and macOS use libusb through SANE applications such as `scanimage`.

Physical scans have been tested on Windows with one FSU101. Linux and macOS packages have undergone installation and simulated acquisition tests. See the [geometry notes](docs/GEOMETRY.md) for the measured coverage and alignment.

The source is licensed under [AGPL-3.0](LICENSE). This is a community project. The driver does not include Canon binaries or require the Canon runtime.
