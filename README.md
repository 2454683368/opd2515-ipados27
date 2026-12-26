# opd2515-ipados27

Clean-room open-source **UniXNU Format-2** device repository for booting native **iPadOS 27.0.1 (`24A446`, arm64e, XNU 12377.121.6)** on **OPPO Pad Mini (`OPD2515` / `OP6548L1`, Qualcomm Snapdragon 8 Gen 5 `SM8845P`, 12 GiB RAM / 256–512 GiB UFS 4.0)**.

> **Zero proprietary binaries**: This repository contains only open-source configurations, patches, scripts, and clean-room drivers. It does **not** distribute Apple IPSW/OS/Cryptex images, precompiled kernels, or OPPO/Qualcomm vendor firmware.

## Pioneer Roadmap

- **Wave 1 (Current)**: Unified GitHub Actions (`macos-26`) pipeline compiling iPadOS 27.0.1 (`24A446`) APFS Data Seed (with automatic UUID binding), arm64e prelinked XNU 12377.121.6 kernel (8/8 Oryon SMP, 16 KiB user VA alignment, `GopFramebuffer`/`IOMobileFramebufferLegacy` 1680×2520, `AppleKeyStoreState`, SM8845P `ShengUfs` supporting `unixnu_ipados` → `unixnu` partition fallback), BDS-patched `UniXNU-bds.efi` + `DarwinBoot.efi`, and zero-write `boot-ipados27.img`.
- **Wave 2**: Port `QcomGeniSpi` + Goodix `GT9966` Touch (`hid-device-24A446.json`) + `Opd2515Buttons` + USB-C CDC-ACM console (`usbcon=1`).
- **Wave 3**: Port Adreno 829 GPU Metal (`AdrenoMetal` / Turnip `gpuaddon.bin` + `RedwoodGPU`/`IOAcceleratorES`) + DPU 120/144 Hz scanout.
- **Wave 4**: Wi-Fi (`WCN7750`), Bluetooth, ADSP AudioReach, sensors (`OPDSNSR1`), cameras, and SuperVOOC/thermal tuning.

## Safety Redlines

1. Always test bring-up images with **zero-write `fastboot boot`** in GBL/SuperFb Fastboot (`product=canoe`, entered via **Power + Vol-Up** → `Entering Boot Menu` → `Enter Fastboot`).
2. **Never** run `adb reboot bootloader`, and **never** `fastboot flash` / `erase` / `format` `boot_*`, `abl_*`, `xbl_*`, `sde88`, `persist`, or `userdata`.
3. For untethered dual-boot on `p17 unixnu_esp`, always use GPT type **`0700`** (Microsoft Basic Data, 4096 B FAT32) — **never `EF00`**.
4. Never commit `UNIXNU_UNIQUE_CHIP_ID`, `IDENTITY.BIN`, private keys, Apple IPSW/DMG assets, or vendor firmware blobs.

## Upstream Credits

Built on top of the open-source work of:
- [UniXNU/UniXNU](https://github.com/UniXNU/UniXNU) (`BSD-2-Clause-Patent`)
- [nansi00/UniXNU-opd2515](https://github.com/nansi00/UniXNU-opd2515) & [nansi00/UniXNU-sm8845-common](https://github.com/nansi00/UniXNU-sm8845-common)
- [GuangYiDing/OPPO-Pad-Mini-macOS-Release](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release) (`BSD-2-Clause-Patent`)
- [menglilongxia/UniXNU-liuqin-ipados27](https://github.com/menglilongxia/UniXNU-liuqin-ipados27) (24A446 ABI fixtures & Data seed tooling)
