# Status
Boots to UEFI Shell

SimpleFbDxe is broken due to weird mtk fb, while FrameBufferSerialLib works fine

UART works too, but for it, you must first disable FrameBufferSerialLib in MT6765Pkg.dsc

# Building
First, clone EDK2:
```
git clone https://github.com/tianocore/edk2 --recursive -b edk2-stable202302
git clone https://github.com/tianocore/edk2-platforms.git
```
First run `./firstrun.sh` <br>
Then, `./build.sh` <br>
This should make a boot-uefi.img to be flashed/booted via fastboot.

# Windows 10 ARM64 WinPE
Install the Windows 10 2004 ADK and its WinPE add-on, then run PowerShell as
Administrator and execute `.\tools\build_winpe.ps1`. The script creates a
320 MiB FAT32 image at `output\winpe.img` with the ARM64 boot files and a
compressed WinPE image.

To load WinPE from RAM, flash the firmware from Android Fastboot and reboot:
```
fastboot flash boot C:\path\to\boot-uefi.img
fastboot reboot
```
After the UEFI Fastboot interface appears on USB, send the image:
```
fastboot flash winpe C:\path\to\winpe.img
```
The UEFI registers the received image as a RAM disk and starts Windows Boot
Manager. This flow has not been tested on physical hardware.

# Credits
[edk2-exynos7885](https://github.com/sonic011gamer/edk2-exynos7885/) - I based this port on this tree
