; Observe the four Win64 argument slots without guessing the engine's full
; signatures. Preserve vector arguments, shadow space and stack arguments.
; Each original is supplied by HookAPI::InstallHook before the first call.
option casemap:none
extern gf_observe:proc
extern gf_originals:qword

.code
observe_entry macro label_name, slot
public label_name
label_name proc frame
	sub rsp, 88h
	.allocstack 88h
	.endprolog
	mov [rsp+20h], rcx
	mov [rsp+28h], rdx
	mov [rsp+30h], r8
	mov [rsp+38h], r9
	movaps [rsp+40h], xmm0
	movaps [rsp+50h], xmm1
	movaps [rsp+60h], xmm2
	movaps [rsp+70h], xmm3
	mov ecx, slot
	lea rdx, [rsp+20h]
	call gf_observe
	movaps xmm0, [rsp+40h]
	movaps xmm1, [rsp+50h]
	movaps xmm2, [rsp+60h]
	movaps xmm3, [rsp+70h]
	mov rcx, [rsp+20h]
	mov rdx, [rsp+28h]
	mov r8, [rsp+30h]
	mov r9, [rsp+38h]
	add rsp, 88h
	jmp qword ptr [gf_originals + slot * 8]
label_name endp
endm

observe_entry gf_net, 0
observe_entry gf_entry, 1
observe_entry gf_left, 2
observe_entry gf_ctor, 3
observe_entry gf_funnel, 4
end
