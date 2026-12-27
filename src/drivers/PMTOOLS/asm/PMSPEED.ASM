; PMSPEED.COM : Read speed of the first hard disk (BIOS Int 13h). It only reads.
; nasm -f bin -o PMSPEED.COM PMSPEED.ASM
        cpu 8086
        org 100h
BIGN    equ 32                  ; Sectors in a large read (16 KB)
        cld
        mov ah,8                ; Disk geometry
        mov dl,80h
        int 13h
        push cs
        pop ds
        push cs
        pop es
        jc nodisk
        cmp dl,0
        je nodisk
        and cx,3Fh
        jz nodisk
        mov [spt],cx
        mov al,dh
        mov ah,0
        inc ax
        mov [heads],ax
        mov ax,cs               ; Buffer : Start of a 64K DMA page after the program
        add ax,1FFFh
        and ax,0F000h
        mov [bufseg],ax
        add ax,BIGN*32
        cmp ax,[2]              ; End of the memory
        mov dx,m_mem
        ja quit
        mov dx,m_hello
        call print

        mov word [count],1      ; 1 sector at a time
        mov word [total],1024
        call test_read
        jc error
        mov di,t_one
        call show
        mov ax,BIGN             ; Up to 32, never more than a track
        cmp ax,[spt]
        jbe .n
        mov ax,[spt]
.n:     mov [count],ax
        mov word [total],8192
        call test_read
        jc error
        mov di,t_big
        call show
        mov dx,m_res
        jmp quit
nodisk: mov dx,m_nodisk
        jmp quit
error:  mov dx,m_err
quit:   call print
        mov ax,4C00h
        int 21h

print:  mov ah,9
        int 21h
        ret

ticks:  push ds
        mov ax,40h
        mov ds,ax
        mov ax,[6Ch]
        pop ds
        ret

; Read [total] sectors, [count] at a time. AX = Ticks
test_read:
        mov word [lba],0
        call ticks
        mov bx,ax
.sync:  call ticks              ; Start at a new tick
        cmp ax,bx
        je .sync
        mov [t0],ax
.l:     mov ax,[lba]
        xor dx,dx
        div word [spt]          ; AX Track DX Sector-1
        mov si,[spt]
        sub si,dx               ; Left in this track
        inc dx
        mov cl,dl
        xor dx,dx
        div word [heads]        ; AX Cylinder DX Head
        mov dh,dl
        mov dl,80h
        mov ch,al
        ror ah,1
        ror ah,1
        and ah,0C0h
        or cl,ah
        mov ax,[count]
        cmp ax,si
        jbe .c1
        mov ax,si
.c1:    mov si,[total]
        sub si,[lba]
        cmp ax,si
        jbe .c2
        mov ax,si
.c2:    mov [now],ax
        mov ah,2
        mov es,[bufseg]
        xor bx,bx
        int 13h
        push cs
        pop ds
        push cs
        pop es
        jc .end
        mov ax,[now]
        add [lba],ax
        mov ax,[lba]
        cmp ax,[total]
        jb .l
        call ticks
        sub ax,[t0]
        jnz .t
        inc ax
.t:     clc
.end:   ret

; KB/s = sectors/2 * 18.2 / ticks, 5 characters at DI
show:   mov bx,ax
        mov ax,[total]
        mov cx,91
        mul cx                  ; Sectors * 9.1 * 10
        mov cx,ax               ; 32 / 16 bits, then / 10
        mov ax,dx
        xor dx,dx
        div bx
        mov ax,cx
        div bx
        xor dx,dx
        mov bx,10
        div bx
        mov cx,5
        add di,5
.l:     xor dx,dx
        div bx
        add dl,'0'
        dec di
        mov [di],dl
        cmp ax,0
        je .end
        loop .l
.end:   ret

m_hello db 'PMSPEED: Reading the first hard disk...',13,10,'$'
m_nodisk db 'PMSPEED: No hard disk.',13,10,'$'
m_mem   db 'PMSPEED: Not enough memory.',13,10,'$'
m_err   db 'PMSPEED: Read error.',13,10,'$'
m_res   db '  Small reads (1 sector)  :'
t_one   db '      KB/s',13,10
        db '  Large reads (16 KB)     :'
t_big   db '      KB/s',13,10,'$'
spt     dw 0
heads   dw 0
bufseg  dw 0
count   dw 0
total   dw 0
lba     dw 0
now     dw 0
t0      dw 0
