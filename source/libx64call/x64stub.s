/* Windows x64 RegisterCallback stub - GAS-compatible port for mingw.
 * Mirrors x64stub.asm (MASM). MASM unwind directives are omitted (GAS
 * doesn't accept `proc frame`); SEH unwind for this stub is unavailable
 * in the mingw build but the call sequence itself is unchanged.
 */

.intel_syntax noprefix
.text

.global RegisterCallbackAsmStub

/* Offsets must match the C++ side (RCCallbackFunc layout). */
.set CallbackFunctionOffset, 8*3

RegisterCallbackAsmStub:
    /* Save the parameters in our spill area for use by the C stub. */
    mov qword ptr [rsp+8*1], rcx
    mov qword ptr [rsp+8*2], rdx
    mov qword ptr [rsp+8*3], r8
    mov qword ptr [rsp+8*4], r9

    /* Save floating-point registers to the left of the return address. */
    movq qword ptr [rsp-8*1], xmm0
    movq qword ptr [rsp-8*2], xmm1
    movq qword ptr [rsp-8*3], xmm2
    movq qword ptr [rsp-8*4], xmm3

    /* Set parameters for the upcoming function call. */
    lea rcx, [rsp+8]    /* UINT_PTR* aParams */
    mov rdx, rax        /* RCCallbackFunc* cbAddress */

    /* Call callback stub function. */
    sub rsp, 8*9        /* padding + xmm registers + C stub's spill area */
    call qword ptr [rax+CallbackFunctionOffset]
    add rsp, 8*9

    /* Copy return value into xmm0 in case it is float/double. */
    movq xmm0, rax

    ret
