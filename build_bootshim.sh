cd BootShim
# -B: always rebuild.  A stale BootShim.bin that is newer than the sources is
# silently reused by make and produces an image whose shim does not match
# BootShim.S (this is how the old 112-byte shim kept ending up in images).
make -B UEFI_BASE=0x50000000 UEFI_SIZE=0x00200000 FB_BASE=0x7EC50000
rm -f BootShim.elf
cd ..
