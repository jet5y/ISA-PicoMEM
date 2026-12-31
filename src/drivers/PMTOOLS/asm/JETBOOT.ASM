; JETBOOT : restarts the PC when the PicoMEM has its new firmware
; Start it before the update. Interrupts stay off while it waits : drivers and parts of DOS can be in memory of
; the PicoMEM, which is away during the update. Part of JetMEM, GPL 2 or later
; nasm -f bin -o JETBOOT.COM JETBOOT.ASM        -dTEST : without a PicoMEM, only the steps

        cpu 8086
        org 100h
%define TEST_PORT 2A3h                  ; Each read gives the last value + 1
%define TICKS     33000                 ; Changes of the refresh bit : about half a second

start:  mov ax,cs
        cmp ax,9000h
        jb low_ok
        mov dx,m_high
        jmp quit
low_ok: mov sp,stack_top
        call present
        jnc found
        mov dx,m_none
        jmp quit
found:  mov dx,m_wait
        mov ah,9
        int 21h
        mov ah,0Dh                      ; Write what DOS still has
        int 21h
        mov ax,4A10h                    ; And SMARTDRV
        xor bx,bx
        mov cx,0EBABh
        int 2Fh
        cmp ax,0BABEh
        jne nocache
        mov ax,4A10h
        mov bx,1
        int 2Fh
nocache:
        mov cx,4                        ; The disk gets a moment
flushw: push cx
        call halfsec
        pop cx
        loop flushw
        cli
        cld

; 1. Until it goes away. Esc : back to DOS
        mov word [count],1200           ; 10 minutes
w_gone: call halfsec
        call key_esc
        jc back
        call present
        jc gone
        dec word [count]
        jnz w_gone
back:   sti
        mov dx,m_back
        jmp quit

; 2. Until it is here again, for 3 seconds without a break, and ready. No way back to DOS from here
gone:   mov si,t_away
        call show
        mov word [count],1200
w_back: mov word [good],0
w_more: call halfsec
        call present
        jc absent
        inc word [good]
        cmp word [good],6
        jb w_more
        cmp word [good],40              ; 20 seconds are enough, ready or not
        jae restart
        mov dx,2A0h
        in al,dx
%ifdef TEST
        mov al,0
%endif
        or al,al
        jnz w_more
restart:
        mov si,t_now
        call show
        call halfsec
        xor ax,ax
        mov es,ax
        mov word [es:472h],0            ; A complete start
        mov cx,0FFFFh
kbw:    in al,64h                       ; The keyboard controller resets the processor
        test al,2
        jz kbok
        loop kbw
kbok:   mov al,0FEh
        out 64h,al
        call halfsec
        jmp 0FFFFh:0                    ; If it did not

absent: dec word [count]
        jnz w_back
        mov si,t_fail
        call show
        mov word [count],0FFFFh         ; Goes on looking
        jmp w_back

quit:   push cs
        pop ds
        mov ah,9
        int 21h
        mov ax,4C01h
        int 21h

; Carry : the PicoMEM does not answer
present:
%ifdef TEST
        inc word [fake]                 ; Here, away from the 8th to the 14th question, here
        cmp word [fake],8
        jb p_yes
        cmp word [fake],14
        jae p_yes
        jmp p_no
%endif
        mov dx,TEST_PORT
        in al,dx
        mov ah,al
        mov cx,8
p_next: in al,dx
        inc ah
        cmp al,ah
        jne p_no
        loop p_next
p_yes:  clc
        ret
p_no:   stc
        ret

; The refresh bit changes every 15 microseconds, also without interrupts. DX stops it on a PC without the bit
halfsec:
        push ax
        push bx
        push cx
        push dx
        mov cx,TICKS
        in al,61h
        and al,10h
        mov ah,al
h_next: xor dx,dx
h_same: in al,61h
        and al,10h
        cmp al,ah
        jne h_edge
        dec dx
        jnz h_same
        mov cx,1
h_edge: mov ah,al
        loop h_next
        pop dx
        pop cx
        pop bx
        pop ax
        ret

key_esc:                                ; Carry : Esc was pressed
        in al,64h
        test al,1
        jz k_no
        mov ah,al
        in al,60h
        test ah,20h                     ; From the mouse
        jnz key_esc
        cmp al,1
        jne key_esc
        stc
        ret
k_no:   clc
        ret

show:                                   ; Line SI in the middle of an empty screen, without the BIOS
        push si
        xor ax,ax
        mov ds,ax
        mov bx,0B800h
        cmp byte [449h],7
        jne colour
        mov bx,0B000h
colour: push cs
        pop ds
        mov es,bx
        xor di,di
        mov ax,1F20h
        cmp bx,0B000h
        jne s_fill
        mov ah,7
s_fill: mov cx,2000
        rep stosw
        pop si
        mov di,160*11+16
s_next: lodsb
        or al,al
        jz s_end
        cmp al,10
        jne s_put
        mov di,160*13+16
        jmp s_next
s_put:  stosb
        inc di
        jmp s_next
s_end:  ret

m_high: db 'Start JETBOOT without LH: it must be in the memory below 640 KB.',13,10,'$'
m_none: db 'JETBOOT: no PicoMEM found.',13,10,'$'
m_wait: db 'JETBOOT is ready. Install the new firmware with the web page now.',13,10
        db 'The PC restarts by itself when the PicoMEM is back.  Esc = back to DOS',13,10,'$'
m_back: db 'JETBOOT stopped. The PC will not restart by itself.',13,10,'$'
t_away: db 'DO NOT TURN OFF THE PC!  The PicoMEM is installing its new firmware.',10,'This takes about 2 minutes. Then the PC restarts by itself.',0
t_now:  db 'The PicoMEM is back.',10,'The PC restarts now.',0
t_fail: db 'The PicoMEM does not answer.',10,'Look at the web page. If it says so, turn the PC off and on.',0
fake:   dw 0
        align 2
count:  dw 0
good:   dw 0
        times 256 db 0
stack_top:
