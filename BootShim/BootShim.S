/*
 * BootShim.S
 * req build args:
 * FB_BASE
 *
 * This blob is prepended to the EDK2 FD and becomes the boot.img "kernel".
 * LK decompresses it to KERNEL_ADDR (0x40080000) and jumps here.
 *
 * Diagnostic bands written to the LK framebuffer (720x1600, 2944-byte
 * stride), kept in the vertical middle of the panel so the waterdrop notch
 * cannot hide them:
 *   green  - the shim is executing (LK jumped to us)
 *   blue   - the 2 MB EDK2 FD has been copied to UEFI_BASE (0x50000000)
 * Both stay on screen for ~2 s.  If EDK2 then boots, SimpleFbDxe clears the
 * screen; if the phone reboots with the bands visible, EDK2 itself crashed;
 * if no band ever appears, LK never reached the kernel.
 */

_Head:
    adr     x1, _Payload
    b       _Start

_StackBase:
    .quad   UEFI_BASE

_StackSize:
    .quad   UEFI_SIZE

_FbBase:
    .quad   FB_BASE

_FbStride:
    .quad   2944

    .quad   0
    .quad   0
    .ascii  "ARM\x64"
    .long   0

_Start:
    mov     x4, x1

    /* Signal A: we are running.  Green band at rows 640..687. */
    ldr     x9, _FbBase
    ldr     x11, _FbStride
    mov     x12, #640
    madd    x9, x12, x11, x9
    mov     w10, #0xFF
    lsl     w10, w10, #8
    mov     x13, #48
    bl      _Paint
    dsb     sy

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

    /* Signal B: the FD is copied and flushed.  Blue band at rows 688..735. */
    ldr     x9, _FbBase
    ldr     x11, _FbStride
    mov     x12, #688
    madd    x9, x12, x11, x9
    mov     w10, #0xFF
    lsl     w10, w10, #16
    mov     x13, #48
    bl      _Paint

    /* Hold the bands for ~2 s (CNTFRQ_EL0 * 2). */
    mrs     x12, cntfrq_el0
    mov     x13, #2
    mul     x12, x12, x13
    cbz     x12, _Jump
    mrs     x13, cntpct_el0
    add     x12, x12, x13

_delay:
    mrs     x13, cntpct_el0
    cmp     x13, x12
    b.lo    _delay

_Jump:
    ldr     x5, _StackBase
    isb
    br      x5

/* Paint x13 rows of 720 pixels starting at x9, colour w10, stride x11. */
_Paint:
    mov     x14, x13

_prow:
    mov     x12, #720
    mov     x15, x9

_ppx:
    str     w10, [x15], #4
    subs    x12, x12, #1
    b.ne    _ppx
    add     x9, x9, x11
    subs    x14, x14, #1
    b.ne    _prow
    ret

_Dead:
    wfe
    b       _Dead

.text
.align 4

_Payload:
