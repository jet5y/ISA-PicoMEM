; JETCD.SYS : CD-ROM driver for the CD drive of the PicoMEM (Panasonic / MKE interface)
; For MSCDEX and SHSUCDX. Part of JetMEM. License : GPL version 2 or later
; Build : nasm -f bin -o JETCD.SYS JETCD.ASM
; DEVICE=JETCD.SYS [/D:name] [/P:port]     default : MSCD001, port found alone (250, 260, 270)
cpu 8086
org 0
%ifdef SIM
 %macro OUTP 0
  call sim_out
 %endmacro
 %macro INP 0
  call sim_in
 %endmacro
%else
 %macro OUTP 0
  out dx,al
 %endmacro
 %macro INP 0
  in al,dx
 %endmacro
%endif

        dd -1
        dw 0C800h               ; Character device, IOCTL, Open/Close
        dw strat, intr
name:   db 'MSCD001 '
        dw 0
        db 0                    ; Drive letter, written by MSCDEX
        db 1                    ; Number of drives

req     dd 0
base    dw 250h
cmdb    times 7 db 0
rbuf    times 16 db 0
changed db 0                    ; The disc was changed, not yet told to DOS
play    db 0                    ; Music started
paused  db 0
pmsf    db 0,0,0                ; Position of the pause (M,S,F)
pend    db 0,0,0                ; End of the music (M,S,F)
chans   db 0,255,1,255,2,0,3,0
lba     dw 0,0
left    dw 0
dst     dw 0,0
tries   db 0

strat:  mov [cs:req],bx
        mov [cs:req+2],es
        retf

intr:   push ax
        push bx
        push cx
        push dx
        push si
        push di
        push bp
        push ds
        push es
        pushf
        cld
        push cs
        pop ds
        les bx,[req]
        mov al,[es:bx+2]
        mov si,table
.f:     cmp byte [si],255
        je .unk
        cmp al,[si]
        je .go
        add si,3
        jmp .f
.unk:   mov ax,8103h
        jmp .end
.go:    call [si+1]             ; Return AX = status word
.end:   push ax
        cmp byte [play],0       ; Is the music still playing ?
        je .idle
        cmp byte [paused],0
        jne .idle
        call refresh
        jc .idle
        test al,8
        jnz .busy
        mov byte [play],0
.idle:  pop ax
        jmp .store
.busy:  pop ax
        or ax,200h
.store: les bx,[req]
        mov [es:bx+3],ax
        popf
        pop es
        pop ds
        pop bp
        pop di
        pop si
        pop dx
        pop cx
        pop bx
        pop ax
        retf

table:  db 0
        dw init
        db 3
        dw ioin
        db 7
        dw done
        db 11
        dw done
        db 12
        dw ioout
        db 13
        dw done
        db 14
        dw done
        db 128
        dw read
        db 130
        dw done
        db 131
        dw seek
        db 132
        dw playa
        db 133
        dw stopa
        db 136
        dw resume
        db 255

done:   mov ax,100h
        ret
e_unk:  mov ax,8103h
        ret
e_nr:   mov ax,8102h            ; Not ready
        ret
e_sec:  mov ax,8108h            ; Sector not found
        ret
e_gen:  mov ax,810Ch
        ret

; ---------------------------------------------------------------- The drive
; Wait for the data (BL=2), an answer (BL=4) or one of them (BL=6). CF = nothing for 6 s. AL = status
wait_:  push cx
        push si
        push es
        xor cx,cx
        mov es,cx
        mov dx,[base]
        inc dx
        mov si,[es:46Ch]
        mov bh,200              ; Limit also without the timer interrupt
.l:     INP
        not al
        test al,bl
        jnz .ok
        loop .l
        mov ax,[es:46Ch]
        sub ax,si
        cmp ax,110
        ja .bad
        dec bh
        jnz .l
.bad:   pop es
        pop si
        pop cx
        stc
        ret
.ok:    pop es
        pop si
        pop cx
        clc
        ret

; Select the drive and forget the answers not read
drain:  push cx
        mov dx,[base]
        add dx,3
        mov al,0
        OUTP                    ; Select the drive 0, forget a command not complete
        sub dx,2
        mov al,0
        OUTP                    ; Port 0 = answers
        mov cx,64
.l:     INP
        test al,4
        jnz .e
        dec dx
        INP
        inc dx
        loop .l
.e:     pop cx
        ret

; Send cmdb, and read CX bytes in rbuf + the status in AL. CF = no answer
docmd:  call drain
        call send
; Read CX bytes + the status
answer: push di
        push cx
        mov di,rbuf
        mov bl,4
.r:     call wait_
        jc .e
        dec dx
        INP
        jcxz .e                 ; The status, CF = 0
        mov [di],al
        inc di
        dec cx
        jmp .r
.e:     pop cx
        pop di
        ret

send:   push cx
        push si
        mov dx,[base]
        mov si,cmdb
        mov cx,7
.s:     lodsb
        OUTP
        loop .s
        pop si
        pop cx
        ret

; Command AL without parameter
simple: push cx
        push di
        push es
        push ds
        pop es
        push ax
        mov di,cmdb
        mov cx,7
        xor al,al
        rep stosb
        pop ax
        mov [cmdb],al
        pop es
        pop di
        pop cx
        ret

; Status of the drive in AL, the old errors are read and forgotten. CF = no answer
refresh:
        push cx
        mov al,5
        call simple
        xor cx,cx
        call docmd
        jc .e
        test al,10h
        jz .ok
        call errors
        jc .e
        mov al,5
        call simple
        xor cx,cx
        call docmd
        jmp .e
.ok:    clc
.e:     pop cx
        ret

errors: push cx
        push si
        mov al,82h
        call simple
        mov cx,8
        call docmd
        jc .e
        mov si,rbuf
        mov cx,8
.l:     lodsb
        cmp al,11h              ; Disc changed
        je .c
        cmp al,12h              ; Reset
        jne .n
.c:     mov byte [changed],1
.n:     loop .l
        clc
.e:     pop si
        pop cx
        ret

; CF = no disc in the drive
disc:   call refresh
        jc .e
        test al,40h
        jnz .e                  ; CF = 0
        stc
.e:     ret

; ---------------------------------------------------------------- Addresses
; DX:AX = sector -> CL,CH,DL = M,S,F
tomsf:  add ax,150
        adc dx,0
        mov cx,75
        cmp dx,cx
        jae .big
        div cx                  ; DX = F
        push dx
        xor dx,dx
        mov cx,60
        div cx                  ; AX = M  DX = S
        mov cl,al
        mov ch,dl
        pop dx
        or ah,ah
        jnz .big
        ret
.big:   mov cx,3B63h            ; 99:59:74
        mov dl,74
        ret

; CL,CH,DL = M,S,F -> DX:AX = sector
tolba:  push bx
        mov bl,dl
        mov al,60
        mul cl
        mov dl,ch
        xor dh,dh
        add ax,dx
        mov dx,75
        mul dx
        xor bh,bh
        add ax,bx
        adc dx,0
        sub ax,150
        sbb dx,0
        jnc .e
        xor ax,ax
        xor dx,dx
.e:     pop bx
        ret

; AL = mode (0 = sector, 1 = M,S,F), DX:SI = address -> DX:AX = sector. CF = unknown mode
getadr: cmp al,1
        ja .bad
        je .red
        mov ax,si
        clc
        ret
.red:   mov cl,dl               ; M
        mov ax,si
        mov ch,ah               ; S
        mov dl,al               ; F
        call tolba
        clc
        ret
.bad:   stc
        ret

; ---------------------------------------------------------------- Read
read:   cmp byte [es:bx+24],0   ; Only the 2048 bytes sectors
        jne .unk
        mov ax,[es:bx+18]
        mov [left],ax
        mov ax,[es:bx+14]
        mov [dst],ax
        mov ax,[es:bx+16]
        mov [dst+2],ax
        mov al,[es:bx+13]
        mov si,[es:bx+20]
        mov dx,[es:bx+22]
        call getadr
        jc .unk
        mov [lba],ax
        mov [lba+2],dx
        call disc
        jc .nr
        mov byte [tries],4
.next:  mov di,[left]
        or di,di
        jz .done
        cmp di,64
        jbe .n
        mov di,64
.n:     mov ax,[lba]
        mov dx,[lba+2]
        call tomsf
        mov byte [cmdb],10h
        mov [cmdb+1],cx
        mov [cmdb+3],dl
        mov word [cmdb+4],0
        mov ax,di
        mov [cmdb+6],al
        call drain
        call send
        les si,[dst]
        mov cx,di
.sec:   mov bl,6
        call wait_
        jc .fail
        test al,2
        jnz .data
        INP                     ; The data can arrive just before the answer
        test al,2
        jnz .fail
.data:  push cx
        mov ax,si               ; ES:DI = normalized address
        mov cl,4
        shr ax,cl
        mov di,es
        add ax,di
        mov es,ax
        and si,15
        mov di,si
        mov al,1
        OUTP                    ; Port 0 = data
        dec dx
        mov cx,256
.byte:
%rep 8
        INP
        stosb
%endrep
        loop .byte
        inc dx
        mov al,0
        OUTP                    ; Port 0 = answers
        mov si,di
        pop cx
        loop .sec
        xor cx,cx
        call answer
        jc .fail
        test al,10h
        jnz .fail
        mov [dst],si
        mov [dst+2],es
        xor ah,ah
        mov al,[cmdb+6]
        sub [left],ax
        add [lba],ax
        adc word [lba+2],0
        mov byte [tries],4
        jmp .next
.done:  jmp done
.unk:   jmp e_unk
.nr:    call zero
        jmp e_nr
.fail:  call abort
        call disc               ; Forget the error
        jc .nr
        dec byte [tries]
        jz .bad
        jmp .next
.bad:   call zero
        jmp e_sec

; Nothing was read : the number of sectors is 0
zero:   les bx,[req]
        mov word [es:bx+18],0
        ret

abort:  call drain
        mov dx,[base]
        mov al,8
        OUTP
        xor cx,cx
        jmp answer

; ---------------------------------------------------------------- Music
seek:   cmp byte [play],0       ; It would stop the music
        jne .d
        mov al,[es:bx+13]
        mov si,[es:bx+20]
        mov dx,[es:bx+22]
        call getadr
        jc .u
        push ax
        push dx
        call disc
        pop dx
        pop ax
        jc .n
        call seekto
.d:     jmp done
.u:     jmp e_unk
.n:     jmp e_nr

seekto: call tomsf
        mov al,1
        push cx
        call simple
        pop cx
        mov [cmdb+1],cx
        mov [cmdb+3],dl
        xor cx,cx
        jmp docmd

playa:  mov al,[es:bx+13]
        mov si,[es:bx+14]
        mov dx,[es:bx+16]
        mov di,[es:bx+18]
        mov bp,[es:bx+20]
        call getadr
        jc .u
        mov [lba],ax
        mov [lba+2],dx
        mov ax,di
        or ax,bp
        jz .d
        call disc
        jc .n
        mov al,0Eh
        call simple
        mov ax,[lba]
        mov dx,[lba+2]
        call tomsf
        mov [cmdb+1],cx
        mov [cmdb+3],dl
        mov [pmsf],cx
        mov [pmsf+2],dl
        mov ax,[lba]
        mov dx,[lba+2]
        add ax,di
        adc dx,bp
        call tomsf
        mov [cmdb+4],cx
        mov [cmdb+6],dl
        mov [pend],cx
        mov [pend+2],dl
        mov byte [paused],0
        mov byte [play],0
        xor cx,cx
        call docmd
        jc .n
        test al,10h
        jnz .g                  ; Not a music track
        mov byte [play],1
.d:     jmp done
.u:     jmp e_unk
.n:     jmp e_nr
.g:     call errors
        jmp e_gen

; First stop = pause, second = stop
stopa:  cmp byte [play],0
        je .d
        cmp byte [paused],0
        jne .stop
        call where
        mov ax,[rbuf+4]
        mov [pmsf],ax
        mov al,[rbuf+6]
        mov [pmsf+2],al
        mov al,0Dh
        call simple             ; Bit 7 of the parameter = 0 : pause
        xor cx,cx
        call docmd
        mov byte [paused],1
.d:     jmp done
.stop:  mov cx,[pmsf]
        mov dl,[pmsf+2]
        call tolba
        call seekto
        xor ax,ax
        mov [pmsf],ax
        mov [pmsf+2],al
        mov [pend],ax
        mov [pend+2],al
        mov [play],al
        mov [paused],al
        jmp done

resume: cmp byte [paused],0
        je .g
        mov al,0Dh
        call simple
        mov byte [cmdb+1],80h
        xor cx,cx
        call docmd
        jc .n
        mov byte [paused],0
        jmp done
.n:     jmp e_nr
.g:     jmp e_gen

where:  mov al,87h              ; Position, 11 bytes : ?,ctl,track,index,M,S,F,m,s,f,?
        call simple
        mov cx,11
        jmp docmd

swapn:  push cx                 ; Control on the high bits
        mov cl,4
        rol al,cl
        pop cx
        ret

; ---------------------------------------------------------------- IOCTL
ioin:   les di,[es:bx+14]
        mov al,[es:di]
        cmp al,15
        ja .unk
        xor ah,ah
        mov si,ax
        shl si,1
        jmp [.t+si]
.t:     dw .hdr,.loc,.unk,.unk,.chan,.unk,.stat,.size,.vol,.chg,.disk,.trk,.q,.unk,.unk,.aud
.unk:   jmp e_unk
.nr:    jmp e_nr
.ok:    jmp done
.hdr:   mov word [es:di+1],0
        mov [es:di+3],cs
        jmp done
.loc:   call where
        jc .nr
        mov cx,[rbuf+4]
        mov dl,[rbuf+6]
        cmp byte [es:di+1],1
        ja .unk
        je .lred
        call tolba
        mov [es:di+2],ax
        mov [es:di+4],dx
        jmp done
.lred:  mov [es:di+2],dl        ; F,S,M,0
        mov [es:di+3],ch
        mov [es:di+4],cl
        mov byte [es:di+5],0
        jmp done
.chan:  mov si,chans
        inc di
        mov cx,8
        rep movsb
        jmp done
.stat:  call refresh
        jc .nr
        mov dx,212h             ; Not locked, plays music, sectors or M:S:F
        test al,40h
        jnz .s1
        or dx,800h              ; No disc
.s1:    mov [es:di+1],dx
        mov word [es:di+3],0
        jmp done
.size:  cmp byte [es:di+1],0
        jne .unk
        mov word [es:di+2],2048
        jmp done
.chg:   call refresh
        mov al,0FFh             ; Changed
        jc .c1
        cmp byte [changed],0
        jne .c1
        mov al,1                ; Not changed
.c1:    mov byte [changed],0
        mov [es:di+1],al
        jmp done
.vol:   call info
        jc .nr
        mov cx,[rbuf+3]
        mov dl,[rbuf+5]
        call tolba
        mov [es:di+1],ax
        mov [es:di+3],dx
        jmp done
.disk:  call info
        jc .nr
        mov ax,[rbuf+1]
        mov [es:di+1],ax        ; First, last track
        mov al,[rbuf+5]
        mov [es:di+3],al
        mov al,[rbuf+4]
        mov [es:di+4],al
        mov al,[rbuf+3]
        mov [es:di+5],al
        mov byte [es:di+6],0
        jmp done
.trk:   call disc
        jc .nr2
        mov al,8Ch
        call simple
        mov al,[es:di+1]
        mov [cmdb+2],al
        mov cx,8
        call docmd
        jc .nr2
        cmp byte [rbuf+2],0
        je .sec
        mov al,[rbuf+6]
        mov [es:di+2],al
        mov al,[rbuf+5]
        mov [es:di+3],al
        mov al,[rbuf+4]
        mov [es:di+4],al
        mov byte [es:di+5],0
        mov al,[rbuf+1]
        call swapn
        mov [es:di+6],al
        jmp done
.nr2:   jmp e_nr
.sec:   jmp e_sec
.q:     call disc
        jc .nr2
        call where
        jc .nr2
        mov al,[rbuf+1]
        call swapn
        mov [es:di+1],al
        mov al,[rbuf+2]         ; Track in BCD
        aam
        mov cl,4
        shl ah,cl
        or al,ah
        mov [es:di+2],al
        mov al,[rbuf+3]
        mov [es:di+3],al
        mov ax,[rbuf+7]         ; In the track
        mov [es:di+4],ax
        mov al,[rbuf+9]
        xor ah,ah
        mov [es:di+6],ax
        mov ax,[rbuf+4]         ; On the disc
        mov [es:di+8],ax
        mov al,[rbuf+6]
        mov [es:di+10],al
        jmp done
.aud:   mov al,[paused]
        xor ah,ah
        mov [es:di+1],ax
        mov si,pmsf
        call .m
        mov si,pend
        add di,4
        call .m
        jmp done
.m:     mov al,[si+2]
        mov [es:di+3],al
        mov al,[si+1]
        mov [es:di+4],al
        mov al,[si]
        mov [es:di+5],al
        mov byte [es:di+6],0
        ret

info:   call disc
        jc .e
        mov al,8Bh
        call simple
        mov cx,6
        call docmd
.e:     ret

ioout:  les di,[es:bx+14]
        mov al,[es:di]
        cmp al,1
        je .d
        cmp al,3
        je .chan
        cmp al,2
        je .reset
        cmp al,0
        je .eject
        cmp al,5
        je .close
        jmp e_unk
.chan:  mov cx,8
        mov si,1
.c:     inc di
        mov al,[es:di]
        mov [chans-1+si],al
        inc si
        loop .c
.d:     jmp done
.eject: mov al,6
        jmp .x
.close: mov al,7
.x:     mov word [play],0       ; And paused
        call simple
        xor cx,cx
        call docmd
        jmp done
.reset: mov word [play],0
        mov al,0Ah              ; No answer to this one
        call simple
        call drain
        call send
        call refresh
        jmp done

%ifdef SIM
%include "sim.inc"
%endif

; ---------------------------------------------------------------- Start (not kept in memory)
; CF = no drive at the port [base]
find:   mov al,83h
        call simple
        call drain
        call send
        mov cx,2000             ; Answers at once
        mov dx,[base]
        inc dx
.w:     INP
        test al,4
        jz .a
        loop .w
        stc
        ret
.a:     dec dx
        INP
        cmp al,'C'
        jne .no
        INP
        cmp al,'R'
        jne .no
        INP
        cmp al,'-'
        jne .no
        call drain
        clc
        ret
.no:    stc
        ret

init:   push es
        push bx
        les si,[es:bx+18]       ; Text after DEVICE=
.a:     mov al,[es:si]
        cmp al,' '
        jb .tab
        inc si
        cmp al,'/'
        jne .a
        mov al,[es:si]
        and al,0DFh
        cmp byte [es:si+1],':'
        jne .a
        cmp al,'D'
        je .name
        cmp al,'P'
        jne .a
        add si,2
        xor dx,dx
.h:     mov al,[es:si]
        sub al,'0'
        jb .hx
        cmp al,10
        jb .hd
        and al,0DFh
        sub al,7
        cmp al,10
        jb .hx
        cmp al,16
        jae .hx
.hd:    mov cl,4
        shl dx,cl
        or dl,al
        inc si
        jmp .h
.hx:    mov [base],dx
        jmp .a
.tab:   cmp al,9
        jne .find
        inc si
        jmp .a
.name:  add si,2
        mov di,name
        mov cx,8
.n:     mov al,[es:si]
        cmp al,' '
        jbe .pad
        cmp al,'/'
        je .pad
        inc si
        cmp al,'a'
        jb .up
        cmp al,'z'
        ja .up
        sub al,32
.up:    mov [di],al
        inc di
        loop .n
        jmp .a
.pad:   mov byte [di],' '
        inc di
        loop .pad
        jmp .a

.find:  call find               ; First the port of the command line
        jnc .found
        mov si,ports
.p:     lodsw
        or ax,ax
        jz .none
        mov [base],ax
        call find
        jc .p
.found: mov al,[base]
        mov cl,4
        shr al,cl
        add al,'0'
        mov [m_port+1],al
        mov si,name
        mov di,m_name
        mov cx,8
.c:     lodsb
        mov [di],al
        inc di
        loop .c
        call refresh
        mov dx,m_ok
        mov ah,9
        int 21h
        pop bx
        pop es
        mov byte [es:bx+13],0
        mov word [es:bx+14],find
        mov [es:bx+16],cs
        jmp done
.none:  mov dx,m_no
        mov ah,9
        int 21h
        pop bx
        pop es
        mov byte [es:bx+13],0
        mov word [es:bx+14],0
        mov [es:bx+16],cs
        mov word [4],0          ; No device
        mov ax,810Ch
        ret

ports   dw 250h,260h,270h,0
m_ok    db 'JETCD 1.0: PicoMEM CD drive found at port '
m_port  db '250, name '
m_name  db '        ',13,10,'$'
m_no    db 'JETCD: No CD drive found. Turn it on in Settings on the PicoMEM web page',13,10,'$'
