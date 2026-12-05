# Status

The dandelion build enables SimpleFbDxe/GOP for the 720x1600 LK framebuffer
(base `0x7EC50000`, stride 2944 bytes / 736 pixels) and clears it before the
TianoCore logo is drawn. Debug output is limited to errors. This GOP path has
not yet been verified on the phone.

UEFI Fastboot and its WinPE-specific provider have been removed. The platform
now includes a polling, read-only MSDC0 host for eMMC and the standard EDK2
MmcDxe, DiskIoDxe, and PartitionDxe stack. The host rejects MMC block-write,
erase, and EXT_CSD switch commands; it has no write-data path.

WinPeRamDiskDxe finds the GPT partition named `cache`, requires its size to be
432 MiB, reads the first 320 MiB into the reserved buffer at `0x6AC50000`,
validates its FAT32/MBR layout, registers it as a RAM disk, and sets `BootNext`
to `\EFI\Boot\bootaa64.efi`. The controller and this boot flow still require
validation on the Redmi 9A hardware.

UART works too, but for it, you must first disable FrameBufferSerialLib in MT6765Pkg.dsc

# Building
First, clone EDK2:
```
git clone https://github.com/tianocore/edk2 --recursive -b edk2-stable202302
git clone https://github.com/tianocore/edk2-platforms.git
```
First run `./firstrun.sh` <br>
Then, `./build.sh` <br>
This should make a `boot-uefi.img` to be flashed/booted via Android Fastboot.

# Windows 10 ARM64 WinPE
Install the Windows 10 2004 ADK and its WinPE add-on, then run PowerShell as
Administrator and execute `.\tools\build_winpe.ps1`. The script creates a
320 MiB FAT32 image at `output\winpe.img` with the ARM64 boot files and a
compressed WinPE image.

Write the raw WinPE image to the 432 MiB `cache` partition, then flash the
firmware and reboot from Android Fastboot. This overwrites the existing
contents of `cache`; verify the target device and image before flashing:
```
fastboot flash cache C:\path\to\output\winpe.img
fastboot flash boot C:\path\to\boot-uefi.img
fastboot reboot
```

# Credits
[edk2-exynos7885](https://github.com/sonic011gamer/edk2-exynos7885/) - I based this port on this tree
