.intel_syntax noprefix
.text

.global ps4_rdmsr
.global ps4_cpu_disable_wp
.global ps4_cpu_enable_wp

ps4_rdmsr:
	mov	ecx, edi
	rdmsr
	shl	rdx, 32
	or	rax, rdx
	ret

ps4_cpu_disable_wp:
	mov	rax, cr0
	and	rax, ~0x10000
	mov	cr0, rax
	ret

ps4_cpu_enable_wp:
	mov	rax, cr0
	or	rax, 0x10000
	mov	cr0, rax
	ret
