; Standalone scratch-disk boot test. No physical writes, Apple I/O or radio.
bits 16
org 0x7c00
cli
xor ax,ax
mov ss,ax
mov sp,0x7c00
mov ds,ax
mov es,ax
sti
cld
mov [drive],dl
; Serial 0, 9600 8N1 on BIOSes that implement INT 14h.
mov ax,0x00e3
xor dx,dx
int 0x14
mov si,startmsg
call puts
mov dl,[drive]
mov si,dap
mov ah,0x42
int 0x13
jc bad_disk
mov di,0x0600
mov si,canary
mov cx,canary_end-canary
repe cmpsb
jne bad_disk
mov si,diskmsg
call puts
mov ax,0xf000
mov es,ax
mov di,0xe000
mov si,banner
mov cx,banner_end-banner
repe cmpsb
jne no_rom
mov di,0xd080
mov si,identity
mov cx,identity_end-identity
repe cmpsb
jne bad_rom
mov eax,[es:di]
test eax,eax
jz bad_rom
test eax,0xfffffff0
jnz bad_rom
cmp dword [es:di+4],0
jne bad_rom
xor eax,eax
mov di,0xd080
mov cx,8
sum:
add eax,[es:di]
add di,4
loop sum
test eax,eax
jnz bad_rom
mov bx,hex
mov al,[es:0xd094]
xlat
mov [caps],al
mov si,okmsg
jmp done
bad_disk:
mov si,diskerr
jmp done
no_rom:
mov si,absent
jmp done
bad_rom:
mov si,invalid
done:
call puts
halt:
hlt
jmp halt
puts:
mov dx,0x3f8
.next:
lodsb
test al,al
jz .ret
out dx,al
jmp .next
.ret:
ret
drive db 0
align 4
dap: db 16,0
dw 1,0x600,0
dq 3072*2048-1
banner db 'Aurora CSM Legacy BIOS v1.0',0
banner_end:
identity dd 0x31505847,1,32,0x6031,0x46
identity_end:
hex db '0123456789abcdef'
startmsg db '[GXP] start',13,10,0
diskmsg db '[GXP] last sector OK',13,10,0
diskerr db '[GXP] disk error',13,10,0
absent db '[GXP] ROM absent',13,10,0
invalid db '[GXP] identity invalid',13,10,0
okmsg db '[GXP] GXP1 chip=6031 board=46 caps='
caps db '?',13,10,0
%define CANARY 'GlassXP IDE tail v1'
canary db CANARY
canary_end:
times 510-($-$$) db 0
dw 0xaa55
db CANARY
times 1024-($-$$) db 0
