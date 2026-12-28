; PMSBTEST.COM : Test of the PicoMEM Sound Blaster (Needs the firmware with CMD_SBTest)
;   PMSBTEST       Runs the test. Results on the screen and in SBTEST.LOG on the SD
;   PMSBTEST OLD   Sound effects as in the previous firmware (until the next start of the PC)
;   PMSBTEST NEW   New playback
;   PMSBTEST REC   Record the next sound effects (before the game)
;   PMSBTEST SAVE  Write them to SBREC.WAV and SBREC.TXT on the SD (after the game)
; Uses the BLASTER variable (A220 I5 D1 if there is none)
; nasm -f bin -o PMSBTEST.COM PMSBTEST.ASM
        cpu 8086
        org 100h
CMD_SBTest equ 0A3h
TICKS   equ 73                  ; 4 seconds
HALF1   equ 256                 ; Does not move in the sequence : The same buffer again and again
HALF2   equ 250                 ; Every half is different and written by the interrupt
NVAL    equ 12

        cld
        mov ax,cs               ; Stack inside our 64K, buffer after it
        add ax,1000h
        mov [bufseg],ax
        add ax,1000h+80h
        cmp ax,[2]
        mov dx,m_mem
        ja quit
        mov ax,6000h            ; PicoMEM BIOS : Detect
        mov dx,1234h
        int 13h
        push cs
        pop ds
        push cs
        pop es
        cld
        cmp dx,0AA55h
        mov dx,m_nopm
        jne quit
        mov [port],ax

        mov si,81h              ; OLD or NEW
.arg:   lodsb
        cmp al,' '
        je .arg
        and al,0DFh
        cmp al,'O'
        mov cx,0104h
        mov dx,m_old
        je setmode
        cmp al,'N'
        mov cx,0004h
        mov dx,m_new
        je setmode
        cmp al,'R'
        mov cx,0006h
        mov dx,m_rec
        je setmode
        cmp al,'S'
        mov cx,0007h
        mov dx,m_save
        je setmode

        call blaster
        call dsp_reset
        mov dx,m_nosb
        jc quit
        mov dx,m_hello
        call print

        mov ax,[bufseg]         ; Buffer that does not cross a 64K page
        mov bx,ax
        add bx,3Fh
        and ax,0F000h
        and bx,0F000h
        cmp ax,bx
        je .sameseg
        mov [bufseg],bx
.sameseg:
        mov dx,m_p1
        call print
        mov bx,0                ; Test 1 : Fixed buffer, PC idle
        mov word [half],HALF1
        mov byte [refill],0
        mov byte [load],0
        call pattern_test
        jc failed
        mov dx,m_p2
        call print
        mov bx,1                ; Test 2 : Fixed buffer, busy PC
        mov byte [load],1
        call pattern_test
        jc failed
        mov dx,m_p3
        call print
        mov bx,2                ; Test 3 : As a game
        mov word [half],HALF2
        mov byte [refill],1
        mov byte [mode],18h     ; Demand mode, as DOOM
        call pattern_test
        jc failed

        call results

        mov byte [mode],58h
        mov dx,m_ta             ; Tones
        call print
        mov cx,0104h
        call command
        call tone
        mov dx,m_tb
        call print
        mov cx,0004h
        call command
        call tone
        mov dx,m_end
        jmp quit

setmode:
        push dx
        call command
        pop dx
        jc failed
        cmp al,0
        je quit
        mov dx,m_nowav
        cmp cx,0007h
        je quit
        jmp failed
quit:   call print
        mov ax,4C00h
        int 21h
failed: mov dx,m_fw
        call print
        mov ax,4C01h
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

; ---- PicoMEM command ----

; Send CMD_SBTest with CL, CH. Returns AL, AH. CF=1: Error
command:
        call pm_ready
        jc .end
        mov dx,[port]
        inc dx
        mov al,cl
        out dx,al
        inc dx
        mov al,ch
        out dx,al
        sub dx,2
        mov al,CMD_SBTest
        out dx,al
        call pm_ready
        jc .end
        mov dx,[port]
        add dx,2
        in al,dx
        mov ah,al
        dec dx
        in al,dx
        clc
.end:   ret

pm_ready:                       ; 5 seconds maximum
        push bx
        call ticks
        mov bx,ax
        mov dx,[port]
.l:     in al,dx
        cmp al,0
        je .ok
        cmp al,2
        je .err
        cmp al,3
        je .err
        call ticks
        sub ax,bx
        cmp ax,91
        jb .l
        jmp .bad
.err:   mov al,0
        out dx,al
.bad:   stc
        jmp .end
.ok:    clc
.end:   pop bx
        ret

; ---- Sound Blaster ----

blaster:                        ; Read A, I and D in the BLASTER variable
        push es
        mov es,[2Ch]
        xor di,di
.var:   cmp byte [es:di],0
        je .done
        mov si,s_bl
        mov cx,8
        push di
.cmp:   mov al,[es:di]
        inc di
        cmp al,[si]
        jne .no
        inc si
        loop .cmp
        pop ax
.item:  mov al,[es:di]
        inc di
        cmp al,0
        je .done
        and al,0DFh
        cmp al,'A'
        je .a
        cmp al,'I'
        je .i
        cmp al,'D'
        jne .item
        mov al,[es:di]
        sub al,'0'
        cmp al,3
        ja .item
        mov [dma],al
        jmp .item
.i:     mov al,[es:di]
        sub al,'0'
        cmp al,3
        jb .item
        cmp al,7
        ja .item
        mov [irq],al
        jmp .item
.a:     mov al,[es:di]
        cmp al,'2'
        jne .item
        mov al,[es:di+1]
        sub al,'0'
        cmp al,9
        ja .item
        mov cl,4
        shl al,cl
        mov ah,2
        mov [sb],ax
        jmp .item
.no:    pop di
.skip:  mov al,[es:di]
        inc di
        cmp al,0
        jne .skip
        jmp .var
.done:  pop es
        ret

dsp_reset:                      ; CF=1: Not found
        mov dx,[sb]
        add dx,6
        mov al,1
        out dx,al
        mov cx,200
.w:     in al,dx
        loop .w
        mov al,0
        out dx,al
        mov dx,[sb]
        add dx,0Eh
        call ticks
        mov bx,ax
.l:     in al,dx
        test al,80h
        jnz .r
        call ticks
        sub ax,bx
        cmp ax,4
        jb .l
        stc
        ret
.r:     mov dx,[sb]
        add dx,0Ah
        in al,dx
        cmp al,0AAh
        je .ok
        stc
        ret
.ok:    clc
        ret

dsp:                            ; Send AL
        push cx
        mov ah,al
        mov dx,[sb]
        add dx,0Ch
        mov cx,0FFFFh
.l:     in al,dx
        test al,80h
        jz .ok
        loop .l
.ok:    mov al,ah
        out dx,al
        pop cx
        ret

start_sound:                    ; Buffer of 2 * [half] bytes, played in a loop
        push es
        mov byte [cur],0
        mov word [irqs],0
        mov al,[irq]
        add al,8
        mov ah,35h
        int 21h
        mov [oldint],bx
        mov [oldint+2],es
        pop es
        mov al,[irq]
        add al,8
        mov ah,25h
        mov dx,handler
        int 21h
        in al,21h
        mov [oldmask],al
        mov cl,[irq]
        mov ah,1
        shl ah,cl
        not ah
        and al,ah
        cli
        out 21h,al

        mov al,[dma]            ; DMA controller
        or al,4
        out 0Ah,al
        mov al,0
        out 0Ch,al
        mov al,[dma]
        or al,[mode]
        out 0Bh,al
        mov ax,[bufseg]
        mov cl,4
        shl ax,cl
        mov dl,[dma]
        mov dh,0
        shl dx,1
        out dx,al
        mov al,ah
        out dx,al
        mov ax,[half]
        shl ax,1
        dec ax
        inc dx
        out dx,al
        mov al,ah
        out dx,al
        mov bl,[dma]
        mov bh,0
        mov dl,[pages+bx]
        mov dh,0
        mov ax,[bufseg]
        mov al,ah
        mov cl,4
        shr al,cl
        out dx,al
        mov al,[dma]
        out 0Ah,al
        sti

        mov al,0D1h             ; Sound Blaster
        call dsp
        mov al,40h
        call dsp
        mov al,165              ; 10989 Hz, as Doom
        call dsp
        mov al,48h
        call dsp
        mov ax,[half]
        dec ax
        push ax
        call dsp
        pop ax
        mov al,ah
        call dsp
        mov al,1Ch              ; Auto init
        call dsp
        ret

stop_sound:
        call dsp_reset
        mov al,[dma]
        or al,4
        out 0Ah,al
        mov al,[oldmask]
        out 21h,al
        push ds
        mov al,[irq]
        add al,8
        mov ah,25h
        lds dx,[oldint]
        int 21h
        pop ds
        ret

handler:
        push ax
        push cx
        push dx
        push di
        push ds
        push es
        push cs
        pop ds
        cld
        mov dx,[sb]
        add dx,0Eh
        in al,dx
        inc word [irqs]
        cmp byte [refill],0
        je .eoi
        mov es,[bufseg]
        xor di,di
        cmp byte [cur],0
        je .first
        mov di,[half]
.first: xor byte [cur],1
        mov cx,[half]
        call sequence
.eoi:   mov al,20h
        out 20h,al
        pop es
        pop ds
        pop di
        pop dx
        pop cx
        pop ax
        iret

sequence:                       ; Next CX bytes of the sequence at ES:DI
        mov al,[seq]
.l:     stosb
        mov ah,al
        shl al,1
        shl al,1
        add al,ah
        add al,17
        loop .l
        mov [seq],al
        ret

wait_play:                      ; During TICKS. [load]=1: The PC uses the screen memory and the PicoMEM
        call ticks
        mov [t0],ax
.l:     cmp byte [load],0
        je .t
        push es
        push ds
        mov ax,0B800h           ; Text pages that are not displayed
        mov es,ax
        mov di,1000h
        mov cx,800h
        mov ax,0720h
        rep stosw
        mov ax,0D000h
        mov ds,ax
        xor si,si
        mov cx,400h
        rep lodsw
        pop ds
        pop es
.t:     call ticks
        sub ax,[t0]
        cmp ax,TICKS
        jb .l
        ret

; Test BX. CF=1: Error
pattern_test:
        mov [test_nb],bx
        mov cx,0001h
        mov ch,1                ; Without sound
        call command
        jc .end
        cmp al,0
        jne .bad
        mov es,[bufseg]
        xor di,di
        mov cx,[half]
        shl cx,1
        mov byte [seq],1
        call sequence
        push cs
        pop es
        call start_sound
        call wait_play
        mov cx,0002h            ; Stop the measure, then the sound
        call command
        pushf
        mov ax,[irqs]
        mov bx,[test_nb]
        shl bx,1
        mov [pcirq+bx],ax
        call stop_sound
        popf
        jc .end
        mov word [val],0
.read:  mov cl,3
        mov ch,[val]
        call command
        jc .end
        mov bx,[val]            ; values[test][value]
        push ax
        mov ax,[test_nb]
        mov cl,NVAL
        mul cl
        add bx,ax
        shl bx,1
        pop ax
        mov [values+bx],ax
        inc word [val]
        cmp word [val],NVAL
        jb .read
        mov cx,0005h            ; Add it to SBTEST.LOG
        call command
        jc .end
        or [logerr],al
        clc
.end:   ret
.bad:   stc
        ret

results:
        mov dx,m_head
        call print
        mov word [val],0
.row:   mov bx,[val]
        shl bx,1
        mov dx,[labels+bx]
        call print
        mov si,[val]
        shl si,1
        add si,values
        mov cx,3
.col:   mov ax,[si]
        call number
        add si,NVAL*2
        loop .col
        mov dx,m_crlf
        call print
        inc word [val]
        cmp word [val],NVAL
        jb .row
        mov dx,l_pc
        call print
        mov si,pcirq
        mov cx,3
.pc:    lodsw
        call number
        loop .pc
        mov dx,m_crlf
        call print
        mov dx,m_log
        cmp byte [logerr],0
        je .log
        mov dx,m_nolog
.log:   jmp print

number: push cx                 ; AX in 8 characters
        push si
        mov di,t_num+8
        mov bx,10
        mov cx,8
.l:     xor dx,dx
        div bx
        add dl,'0'
        dec di
        mov [di],dl
        dec cx
        cmp ax,0
        jne .l
.sp:    dec di
        mov byte [di],' '
        loop .sp
        mov dx,t_num
        call print
        pop si
        pop cx
        ret

tone:   mov es,[bufseg]
        xor di,di
        mov cx,512
.l:     mov bx,di
        and bx,1Fh
        mov al,[sine+bx]
        stosb
        loop .l
        push cs
        pop es
        mov word [half],HALF1
        mov byte [refill],0
        mov byte [load],0
        call start_sound
        call wait_play
        jmp stop_sound

sine    db 128,152,175,196,213,226,235,239,240,239,235,226,213,196,175,152
        db 128,104,81,60,43,30,21,17,16,17,21,30,43,60,81,104
pages   db 87h,83h,81h,82h
s_bl    db 'BLASTER='
m_mem   db 'PMSBTEST: Not enough memory.',13,10,'$'
m_nopm  db 'PMSBTEST: PicoMEM not found.',13,10,'$'
m_nosb  db 'PMSBTEST: No Sound Blaster. Run PMINIT /SB 1 first.',13,10,'$'
m_fw    db 13,10,'PMSBTEST: This firmware does not have the sound test.',13,10,'$'
m_old   db 'PMSBTEST: Sound effects as BEFORE (old).',13,10,'$'
m_new   db 'PMSBTEST: NEW sound effects.',13,10,'$'
m_rec   db 'PMSBTEST: Recording starts with the first sound. After the game: PMSBTEST SAVE',13,10,'$'
m_save  db 'PMSBTEST: Saved as SBREC.WAV and SBREC.TXT on the SD card.',13,10,'$'
m_nowav db 'PMSBTEST: Nothing was recorded, or the SD card could not be written.',13,10,'$'
m_hello db 'PMSBTEST: Sound Blaster test. No sound for 12 seconds.',13,10,'$'
m_p1    db ' Test 1: PC idle...',13,10,'$'
m_p2    db ' Test 2: PC busy...',13,10,'$'
m_p3    db ' Test 3: As a game...',13,10,'$'
m_ta    db 'Tone A (old playback), 4 seconds...',13,10,'$'
m_tb    db 'Tone B (new playback), 4 seconds...',13,10,'$'
m_end   db 'Done. Which tone is cleaner, A or B ? Are there clicks ?',13,10,'$'
m_head  db 13,10,'                         Test 1  Test 2  Test 3',13,10,'$'
m_crlf  db 13,10,'$'
m_log   db 'Added to SBTEST.LOG on the SD card.',13,10,'$'
m_nolog db 'SBTEST.LOG could not be written.',13,10,'$'
t_num   db '        $'
labels  dw l0,l1,l2,l3,l4,l5,l6,l7,l8,l9,l10,l11
l0      db 'Bytes received         $'
l1      db 'Wrong bytes            $'
l2      db 'Jumps (old sound)      $'
l3      db 'Buffer ends seen       $'
l4      db 'Late bytes             $'
l5      db 'Longest DMA wait (us)  $'
l6      db 'Card buffer full       $'
l7      db 'Card buffer empty      $'
l8      db 'Interrupts sent        $'
l9      db 'Longest answer (us)    $'
l10     db 'Audio output gaps      $'
l11     db 'Extra bytes caught     $'
l_pc    db 'Interrupts received    $'
sb      dw 220h
irq     db 5
dma     db 1
half    dw 0
mode    db 58h                  ; Single, auto init, memory to card. 18h: Demand
refill  db 0
load    db 0
logerr  db 0
seq     db 1
port    dw 0
bufseg  dw 0
cur     db 0
irqs    dw 0
oldint  dd 0
oldmask db 0
t0      dw 0
test_nb dw 0
val     dw 0
pcirq   dw 0,0,0
values  times 3*NVAL dw 0
