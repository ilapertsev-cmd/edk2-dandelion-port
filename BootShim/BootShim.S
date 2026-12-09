/*
 * BootShim.S
 * This blob is prepended to the EDK2 FD and becomes the boot.img "kernel".
 * LK decompresses it to KERNEL_ADDR (0x40080000) and jumps here.
 *
 * A narrow green stripe confirms that LK transferred control to this shim.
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
    /* Disable MT6765/MT6762 TOP_RGU watchdog early (HARDWARE_MAP.md).
     * WDT_MODE(0x00)=0x22000000 (key+disable), LENGTH(0x04)=0, RESTART(0x08)=0x1971.
     */
    ldr     x9, =0x10007000
    ldr     w10, =0x22000000
    str     w10, [x9, #0x00]
    mov     w10, #0
    str     w10, [x9, #0x04]
    ldr     w10, =0x1971
    str     w10, [x9, #0x08]

    /* Set CNTFRQ_EL0 = 13 MHz (HARDWARE_MAP.md: 0x00c65d40). Windows/UEFI timer expects it. */
    ldr     x9, =13000000
    msr     cntfrq_el0, x9
    isb

    /* Draw an 8-pixel green marker across the visible top of the panel. */
    movz    x0, #0x0000
    movk    x0, #0x7ec5, lsl #16
    movz    w3, #0xff00
    mov     x2, #8
_MarkerRow:
    mov     x4, #720
_MarkerPixel:
    str     w3, [x0], #4
    subs    x4, x4, #1
    b.ne    _MarkerPixel
    add     x0, x0, #64
    subs    x2, x2, #1
    b.ne    _MarkerRow

    /* Make the marker visible before the firmware changes cache settings. */
    movz    x5, #0x0000
    movk    x5, #0x7ec5, lsl #16
    mov     x6, #23552
    add     x6, x5, x6
    bic     x5, x5, #63
_MarkerFlush:
    dc      civac, x5
    add     x5, x5, #64
    cmp     x5, x6
    b.lo    _MarkerFlush
    dsb     sy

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
