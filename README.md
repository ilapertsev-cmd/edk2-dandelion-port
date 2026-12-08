# edk2-dandelion-port

UEFI firmware for **Xiaomi Redmi 9A** (`dandelion`, SoC MT6762G/MT6765-class
Helio G25) based on [xiaomi-blossom-dev/edk2-mt6765](https://github.com/xiaomi-blossom-dev/edk2-mt6765),
patched with hardware facts extracted from the stock MIUI
`V12.0.7.0.QCDTRXM` firmware images.

## Status

- Boots to UEFI Shell (upstream base).
- Display: `SimpleFbDxe` configured for the Dandelion panel —
  **720x1600, BGRA8888, stride 2880**, framebuffer at `0x7BEE0000`
  (the LK `mblock` display window just below the TEE carve-out).
- Watchdog: TOP_RGU `0x10007000` is disabled twice — in `BootShim.S`
  (before UEFI is entered) and again in `PlatformPeiLib` (PEI phase) —
  using `WDT_MODE = 0x22000000` + `WDT_RESTART = 0x1971`.
- Boot image: packed with the exact stock parameters
  (`pagesize=2048`, `base=0x40000000`, `kernel_offset=0x00080000`,
  `ramdisk_offset=0x11b00000`, `header_version=2`).

## Building

GitHub Actions builds `boot-uefi.img` on every push (`.github/workflows/build-uefi.yml`,
edk2 `edk2-stable202302` + `edk2-platforms`, `GCC5` toolchain).

Locally:

```
git clone https://github.com/tianocore/edk2 --recursive -b edk2-stable202302 edk2
git clone https://github.com/tianocore/edk2-platforms.git edk2-platforms
make -C edk2/BaseTools          # what firstrun.sh should have done
./build.sh
```

`build.sh` produces `boot-uefi.img` (flashable via fastboot to the `boot`
partition).

## Device facts (from stock firmware)

| Item | Value |
|---|---|
| Panel | 720x1600 VDO-mode MIPI-DSI, default format `eBGRA8888` |
| Framebuffer | allocated by LK `mblock` at runtime; we own it at `0x7BEE0000` |
| Watchdog | TOP_RGU `0x10007000`: `WDT_MODE+0x00`, `WDT_LENGTH+0x04`, `WDT_RESTART+0x08` (`0x1971`) |
| Generic timer | 13 MHz (`CNTFRQ_EL0`), non-secure PPI 14 |
| GIC | distributor `0x0C000000`, CPU interface `0x0C100000` |
| UART | `0x11002000` @ 921600 8N1 |
| eMMC | MSDC0 `0x11230000`, IRQ SPI 79 |
| USB | `0x11200000` + SIF `0x11CC0000`, IRQ SPI 73 |
| DRAM | `0x40000000`, 2 GB declared in stock DTB (3 GB variant supported) |

Stock reserved windows honored by the memory map: ATF `0x47D80000`,
TEE `0x7CD00000..0x7FF00000`, SSPM `0x7FF00000`, SCP `0x9F900000`
(2 GB+ devices), plus the display window `0x7BEE0000..0x7CD00000`.

# Credits

- [edk2-exynos7885](https://github.com/sonic011gamer/edk2-exynos7885/) — upstream base tree
- [xiaomi-blossom-dev/edk2-mt6765](https://github.com/xiaomi-blossom-dev/edk2-mt6765) — MT6765 port
