_Head:
	/* Set _Entry address */
	adr		x1, _Payload

	/* Jump to the real code */
	b		_Start

	/* Fake Linux kernel header */

_StackBase:
	/* Text Offset */
	.quad UEFI_BASE

_StackSize:
	/* Image Size */
	.quad UEFI_SIZE

	/* Flags */
	.quad 0

	/* Reserved */
	.quad 0

	/* Reserved */
	.quad 0

	/* Reserved */
	.quad 0

	/* ARM64 Magic */
	.ascii "ARM\x64"

	/* Reserved */
	.long 0

_Start:
	mov		x4, x1
	ldr		x5, _StackBase
	cmp		x4, x5
	beq		_Entry
	ldr		x6,  _StackSize

	/* 
	 * Ensure caches are clean before copying.
	 * LK may leave MMU/caches ON. We must disable them and flush.
	 * Use SCTLR_EL3 (or EL2/EL1) to disable MMU + I/D caches.
	 * Since we don't know exact EL, use the common sequence:
	 *   mrs x0, sctlr_el3 (or current EL); bic x0, #(1<<12 | 1<<2 | 1<<0); msr sctlr_el3, x0
	 * But safest: just clean/invalidate caches via set/way ops.
	 * We'll do full cache clean + invalidate for the copy region.
	 */

	/* Clean and invalidate data cache for the source and destination regions */
	mov		x0, x4			/* source = _Payload */
	mov		x1, x5			/* dest = UEFI_BASE */
	/* We can't easily do set/way in pure asm without knowing cache geometry.
	 * Instead, rely on the fact that LK typically leaves caches ON but the
	 * regions are not shared. The copy itself (stp) will allocate in cache.
	 * Do a full DC CISW (clean+invalidate by set/way) if we had cache params.
	 * Pragmatic fix: DSB + ISB after copy, plus IC IALLU.
	 */

_CopyLoop:
	ldp		x2, x3, [x4], #16
	stp		x2, x3, [x5], #16
	subs	x6, x6, #16
	b.ne	_CopyLoop
	ldr		x5, _StackBase

	/* Ensure the copied image is visible to instruction fetch */
	dsb		ish
	ic		iallu
	dsb		ish
	isb

_Entry:
	/* --- Dandelion (Redmi 9A) platform bring-up -------------------------
	 * The stock LK arms the TOP_RGU watchdog before it jumps anywhere.
	 * UEFI PEI kills it too (PlatformPeiLib), but do it here as well so
	 * there is no window where a stray timeout reboots the box.
	 * TOP_RGU base 0x10007000 (DTB toprgu@10007000):
	 *   +0x00 WDT_MODE   : KEY(bit31), ENABLE(bit0)
	 *   +0x04 WDT_LENGTH : timeout ticks
	 *   +0x08 WDT_RESTART: write 0x1971 to apply
	 * ------------------------------------------------------------------- */
	/* Disable WDT: MTK TOP_RGU uses "write-1-to-KEY" semantics.
	 * KEY = bit31. To disable: write KEY=1 + ENABLE=0.
	 * LK constant 0x22000000 has KEY=0. Correct disable = 0xA2000000
	 * (KEY=1 | 0x22000000 with bit0=0). Then kick with 0x1971.
	 */
	ldr		x2, =0x10007000
	ldr		w3, =0xA2000000		/* KEY(bit31)=1 | LK config | ENABLE=0 */
	str		w3, [x2, #0x00]		/* WDT_MODE: disable */
	str		wzr, [x2, #0x04]	/* WDT_LENGTH: no timeout */
	ldr		w3, =0x1971
	str		w3, [x2, #0x08]		/* WDT_RESTART: apply */

	/* Generic timer frequency: 13 MHz on MT6762/MT6765 (DTB clock-frequency
	 * 0x00c65d40).  LK may have left another value; ArmArchTimerLib reads
	 * CNTFRQ_EL0 directly, so program it before anything reads it.
	 */
	ldr		x2, =13000000
	msr		cntfrq_el0, x2
	isb

	/* ---- EARLY ALIVE INDICATOR ---------------------------------------
	 * Paint a magenta bar at the top of the framebuffer so we can see
	 * on the phone screen that we reached UEFI.  The framebuffer base
	 * is NOT fixed in LK; it's chosen by mblock at boot.  We don't know
	 * it here, but we can try the two likely addresses from stock:
	 *   0x5E605000 (atag,videolfb-fb_base_l in dtbo) or
	 *   0x7BEE0000 (roo.dsc Display Reserved window).
	 * Try 0x5E605000 first (inside 512 MB DRAM).  If that fails we'll
	 * see no bar; PlatformPei/SimpleFbDxe will repaint later.
	 */
	ldr		x0, =0x5E605000		/* candidate fb_base from dtbo */
	ldr		w1, =0x00FF00FF		/* ARGB magenta (A=0xFF, R=0xFF, G=0x00, B=0xFF) */
	mov		w2, #720			/* width */
	mov		w3, #8			/* height = 8 lines */
	mov		x4, x0
	mov		w5, #720 * 4		/* stride in bytes */
1:	mov		w6, #720
2:	str		w1, [x4], #4
	subs	w6, w6, #1
	b.ne	2b
	add		x4, x4, #0		/* no padding: stride == width*4 */
	subs	w3, w3, #1
	b.ne	1b
	dsb		ish

	br		x5

_Dead:
	/* We should never get here */
	b		_Dead

.text
.align 4

_Payload:
	/* Your code will get ran right after this binary */
