// ARM64EC import-call helper and CHPE metadata for the ARM64X wrapper.
//
// The x64 view of an ARM64X image imports Win32 functions through ARM64EC
// thunks. Those thunks load the real function address into x11 and the return
// thunk into x10, then branch here. Call the target and continue through the
// return thunk. Finput's wrapper only uses kernel32 imports, so this small
// helper is enough and keeps the build independent of the MSVC runtime.
//
// The OS loader populates the __os_arm64x_* slots referenced by __chpe_metadata
// at image load time, so they must live in a writable data section rather than
// aliasing read-only code in .text.
    .text
    .p2align 2
    .globl __icall_helper_arm64ec
__icall_helper_arm64ec:
    stp x19, x30, [sp, #-16]!
    mov x19, x10
    blr x11
    mov x9, x19
    ldp x19, x30, [sp], #16
    cbz x9, 1f
    br x9
1:  ret

    .section .00cfg,"drw"
    .p2align 3
    .globl __os_arm64x_dispatch_call_no_redirect
__os_arm64x_dispatch_call_no_redirect:
    .quad 0
    .globl __os_arm64x_dispatch_ret
__os_arm64x_dispatch_ret:
    .quad 0
    .globl __os_arm64x_dispatch_call
__os_arm64x_dispatch_call:
    .quad 0
    .globl __os_arm64x_dispatch_icall
__os_arm64x_dispatch_icall:
    .quad 0
    .globl __os_arm64x_dispatch_icall_cfg
__os_arm64x_dispatch_icall_cfg:
    .quad 0
    .globl __os_arm64x_dispatch_fptr
__os_arm64x_dispatch_fptr:
    .quad 0
    .globl __os_arm64x_get_x64_information
__os_arm64x_get_x64_information:
    .quad 0
    .globl __os_arm64x_set_x64_information
__os_arm64x_set_x64_information:
    .quad 0

    .section .rdata,"dr"
    .p2align 2
    .globl __chpe_metadata
__chpe_metadata:
    .long 1
    .rva __hybrid_code_map
    .long __hybrid_code_map_count
    .rva __x64_code_ranges_to_entry_points
    .rva __arm64x_redirection_metadata
    .rva __os_arm64x_dispatch_call_no_redirect
    .rva __os_arm64x_dispatch_ret
    .rva __os_arm64x_dispatch_call
    .rva __os_arm64x_dispatch_icall
    .rva __os_arm64x_dispatch_icall_cfg
    .long 0
    .rva __hybrid_auxiliary_iat
    .long __x64_code_ranges_to_entry_points_count
    .long __arm64x_redirection_metadata_count
    .rva __os_arm64x_get_x64_information
    .rva __os_arm64x_set_x64_information
    .rva __arm64x_extra_rfe_table
    .long __arm64x_extra_rfe_table_size
    .rva __os_arm64x_dispatch_fptr
    .rva __hybrid_auxiliary_iat_copy
