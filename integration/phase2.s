// A standalone .text section, entered at offset zero with no dyld or SDK.
// Exercise the same Darwin VM operations in Unicorn and Dynarmic.
.text
    mov x20, #16384
    mov x0, #0
    lsl x1, x20, #1
    mov x2, #3
    mov x3, #0x1002             // MAP_ANON | MAP_PRIVATE
    mov x4, #-1
    mov x5, #0
    mov x16, #197               // mmap two adjacent pages
    svc #0x80
    b.cs fail
    tst x0, #16383
    b.ne fail
    mov x19, x0
    add x21, x19, x20
    sub x22, x21, #4
    mov x0, x22
    mov x16, #-89               // mach_timebase_info straddles the page boundary
    svc #0x80
    cbnz x0, fail
    ldr w9, [x22]
    cmp w9, #125
    b.ne fail
    ldr w9, [x21]
    cmp w9, #3
    b.ne fail
    mov x0, x21
    mov x1, x20
    mov x2, #1
    mov x16, #74                // mprotect the second page read-only
    svc #0x80
    b.cs fail
    mov w9, #42
    str w9, [x22]
    mov x0, x22
    mov x16, #-89               // the failed copyout must not alter either page
    svc #0x80
    cbz x0, fail
    ldr w9, [x22]
    cmp w9, #42
    b.ne fail
    ldr w9, [x21]
    cmp w9, #3
    b.ne fail
    mov x0, x21
    mov x1, x20
    mov x16, #73                // munmap
    svc #0x80
    b.cs fail
    mov x0, x21
    mov x1, x20
    mov x2, #3
    mov x3, #0x1012             // MAP_FIXED | MAP_ANON | MAP_PRIVATE
    mov x4, #-1
    mov x5, #0
    mov x16, #197
    svc #0x80
    b.cs fail
    cmp x0, x21
    b.ne fail
    ldr w9, [x21]               // a fresh page, no stale TLB entry
    cbnz w9, fail
    mov x0, x22
    mov x16, #-89
    svc #0x80
    cbnz x0, fail
    ldr w9, [x21]
    cmp w9, #3
    b.ne fail
    mov x0, #51
    b done
fail:
    mov x0, #99
done:
    mov x16, #1
    svc #0x80
