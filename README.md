# Status
Boots to UEFI Shell

SimpleFbDxe is broken due to weird MTK fb, while FrameBufferSerialPortLib works fine.

The current dandelion diagnostic build omits SimpleFbDxe/GOP and routes
DEBUG_ERROR, DEBUG_INFO, DEBUG_LOAD, and DEBUG_DISPATCH through
FrameBufferSerialPortLib (720x1600, 2944-byte stride). GOP-dependent graphics,
including the WinPE display, are unavailable until a working GOP driver is restored.

The USB Fastboot transport is only an adapter; this tree has no USB device-controller
driver that produces `USB_DEVICE_PROTOCOL` for the MT6765 MUSB controller. The
included `UsbBusDxe` is host-side and cannot make the phone enumerate as a device.
Fastboot over USB will remain unavailable until a board-specific MUSB UDC driver is added.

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
