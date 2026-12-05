/*
 * BootShim.S
 * This blob is prepended to the EDK2 FD and becomes the boot.img "kernel".
 * LK decompresses it to KERNEL_ADDR (0x40080000) and jumps here.
 *
 * The display is left untouched here. SimpleFbDxe clears and flushes it before
 * publishing GOP, so the firmware logo replaces LK's screen without shim bars.
 */

_Head:
    adr     x1, _Payload
    b       _Start

_StackBase:
    .quad   UEFI_BASE

_StackSize:
    .quad   UEFI_SIZE

    .quad   0
    .quad   0
    .ascii  "ARM\x64"
    .long   0

_Start:
    mov     x4, x1

    ldr     x5, _StackBase
    cmp     x4, x5
    b.eq    _Copied

    ldr     x6, _StackSize

_copy:
    ldp     x2, x3, [x4], #16
    stp     x2, x3, [x5], #16
    subs    x6, x6, #16
    b.ne    _copy

_Copied:
    /* Push the copied FD out of the data cache before EDK2 turns the MMU on
     * and invalidates it; otherwise a dirty line could be dropped and EDK2
     * would execute a half-written firmware. */
    ldr     x5, _StackBase
    ldr     x6, _StackSize
    mov     x7, x5
    add     x8, x5, x6
    bic     x7, x7, #63

_clean:
    dc      civac, x7
    add     x7, x7, #64
    cmp     x7, x8
    b.lo    _clean

    dsb     sy
    ic      iallu
    dsb     sy
    isb

    ldr     x5, _StackBase
    isb
    br      x5

.text
.align 4

_Payload:
