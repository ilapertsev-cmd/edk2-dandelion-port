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

_CopyLoop:
	ldp		x2, x3, [x4], #16
	stp		x2, x3, [x5], #16
	subs	x6, x6, #16
	b.ne	_CopyLoop
	ldr		x5, _StackBase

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
	ldr		x2, =0x10007000
	ldr		w3, =0x22000000		/* KEY | LK config, ENABLE=0 */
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

	br		x5

_Dead:
	/* We should never get here */
	b		_Dead

.text
.align 4

_Payload:
	/* Your code will get ran right after this binary */
