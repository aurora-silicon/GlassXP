/* x86-32 Windows NT5 SEH isolation trampoline.
 * Installs a stack-based EXCEPTION_REGISTRATION_RECORD on fs:[0], invokes
 * fn(arg), and recovers cleanly to caller with exception code & address
 * if a graphics DLL or driver faults.
 */
.text
.globl _gxp_seh_call
.extern _gxp_seh_handler

_gxp_seh_call:
    pushl %ebp
    movl  %esp, %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    subl  $40, %esp

    movl  %esp, %ebx
    movl  %fs:0, %eax
    movl  %eax, 0(%ebx)
    movl  $_gxp_seh_handler, 4(%ebx)
    movl  %ebp, 8(%ebx)
    movl  %esp, 12(%ebx)
    movl  %ebx, 16(%ebx)
    movl  %esi, 20(%ebx)
    movl  %edi, 24(%ebx)
    movl  $.Lseh_recover, 28(%ebx)
    movl  $0, 32(%ebx)
    movl  $0, 36(%ebx)
    movl  %ebx, %fs:0

    fninit
    pushl 12(%ebp)
    movl  8(%ebp), %eax
    call  *%eax
    addl  $4, %esp
    xorl  %eax, %eax

.Lseh_recover:
    cld
    movl  0(%ebx), %ecx
    movl  %ecx, %fs:0
    fninit
    testl %eax, %eax
    jz    .Lseh_done

    movl  16(%ebp), %edx
    testl %edx, %edx
    jz    .Lseh_no_code
    movl  32(%ebx), %ecx
    movl  %ecx, (%edx)

.Lseh_no_code:
    movl  20(%ebp), %edx
    testl %edx, %edx
    jz    .Lseh_done
    movl  36(%ebx), %ecx
    movl  %ecx, (%edx)

.Lseh_done:
    addl  $40, %esp
    popl  %edi
    popl  %esi
    popl  %ebx
    popl  %ebp
    ret
