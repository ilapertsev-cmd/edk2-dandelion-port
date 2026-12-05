# Status

The dandelion build enables SimpleFbDxe/GOP for the 720x1600 LK framebuffer
(base `0x7EC50000`, stride 2944 bytes / 736 pixels) and clears it before the
TianoCore logo is drawn. Debug output is limited to errors. This GOP path has
not yet been verified on the phone.

UEFI Fastboot and its WinPE-specific provider have been removed. The current
tree has no eMMC/SDHCI host driver, so it cannot read `output\winpe.img` from a
phone partition. WinPeRamDiskDxe registers a valid image already present at
`0x6AC50000` and places `\EFI\Boot\bootaa64.efi` first in BootOrder. No current
boot stage loads the image there.

The 320 MiB `output\winpe.img` compresses to about 207 MB. That exceeds the
usual 64-128 MiB Android boot partition size, so it is not embedded in
`boot-uefi.img`. Autonomous WinPE boot remains blocked until an eMMC driver is
added or a verified larger image-storage path is available. The actual boot
partition capacity has not been queried from a connected phone.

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

Flash the firmware from Android Fastboot and reboot:
```
fastboot flash boot C:\path\to\boot-uefi.img
fastboot reboot
```
There is currently no supported command to load `winpe.img` into UEFI RAM:
the UEFI build has no eMMC reader or USB device-controller transport.

# Credits
[edk2-exynos7885](https://github.com/sonic011gamer/edk2-exynos7885/) - I based this port on this tree
