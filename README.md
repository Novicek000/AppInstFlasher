# AppInstFlasher

A flashable ZIP that installs your apps from TWRP. Put your APK files in it once, flash it after a new ROM, tick the apps you want on a touch screen menu, and press **Install as User** or **Install as System**.

<img src="docs/menu.png" width="270" alt="AppInstFlasher menu with a list of APK files and two install buttons">

## How to use

1. Download `AppInstFlasher.zip` from [Releases](../../releases) and unpack it.
2. Copy your `.apk` files into the `apk` folder.
3. Pack it again. Select **the contents** (`META-INF`, `aif`, `apk`, `config.txt`), not the folder around them. `META-INF` must be at the top level of the ZIP.
4. Flash the ROM and **start it once**, so Android can set up its storage.
5. Go back to TWRP, unlock Data if it asks, and flash the ZIP.
6. Choose your apps, press a button, reboot.

No touch? Use volume up/down to move and power to select. Press both volume keys together to switch to a plain text mode.

## User or System?

| | Install as User | Install as System |
|---|---|---|
| Works like | a normal app | an app built into the ROM |
| Goes to | `/data/app` | `/system`, `/product` or `/system_ext` |
| Survives a factory reset | no | yes, unless it was installed as a module |
| Needs | Data decrypted, ROM started once | a writable partition, or Magisk/KernelSU |

- **Already installed apps** are updated on the next boot if Magisk, KernelSU or APatch is active. Without root they are skipped.
- **Read-only system** (common since Android 10): a Magisk/KernelSU module is created instead. Recent KernelSU versions may also need a metamodule to mount it.
- **Verified boot**: if it is active, system partitions are left alone, because changing them would stop the phone from booting.
- **A/B phones**: after flashing a ROM, reboot recovery before installing as System, so the right slot is used.

## Limits

- Tested in an ARM64 virtual machine with a stand-in for TWRP, not yet on real phones. Make a backup first.
- Recoveries differ, so no ZIP can promise to work on every phone. ARM, ARM64 and x86_64 are supported.
- Split packages (`.apks`, `.xapk`, `.apkm`) are not supported.

## Something is wrong

Edit `config.txt` in the ZIP:

| Problem | Setting |
|---|---|
| Menu is sideways | `rotation=90` (or 180, 270) |
| Blue bar looks orange | `colors=rgb` or `colors=bgr` |
| Menu is not visible | `mode=text` |

A log called `AppInstFlasher.log` is saved next to the ZIP. Attach it when you report an issue. It lists the names of the apps you selected.

## Building

Needs [Zig](https://ziglang.org/download/) (built with 0.17.1) and `zip`:

```sh
ZIG=/path/to/zig ./build.sh
```

The result is `dist/AppInstFlasher.zip`.

## Third-party code

[miniz](https://github.com/richgel999/miniz) (MIT), [stb_truetype](https://github.com/nothings/stb) (public domain / MIT), [Roboto](https://github.com/googlefonts/roboto-2) (Apache 2.0).
