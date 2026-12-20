/* LLD's Darwin driver always adds LC_LOAD_DYLINKER. Emit a static arm64
   MH_EXECUTE directly, matching wsm/tests/loader_semantics.rs. */
ENTRY(_start)
SECTIONS {
    . = 0x100000000;
    .image : {
        LONG(0xfeedfacf) LONG(0x0100000c) LONG(0) LONG(2)
        LONG(2) LONG(end_commands - commands) LONG(0) LONG(0)
        commands = .;
        LONG(0x19) LONG(72)                 /* LC_SEGMENT_64 */
        BYTE(95) BYTE(95) BYTE(84) BYTE(69) BYTE(88) BYTE(84)  /* __TEXT */
        . += 10;
        QUAD(ADDR(.image)) QUAD(ALIGN(SIZEOF(.image), 16384))
        QUAD(0) QUAD(SIZEOF(.image))
        LONG(5) LONG(5) LONG(0) LONG(0)     /* read + execute */
        LONG(5) LONG(288) LONG(6) LONG(68)  /* LC_UNIXTHREAD, ARM_THREAD_STATE64 */
        . += 256;                           /* x0..x28, fp, lr, sp */
        QUAD(_start) QUAD(0)                /* pc, cpsr, padding */
        end_commands = .;
        *(.text .text.*)
        *(.rodata .rodata.*)
    }
}
