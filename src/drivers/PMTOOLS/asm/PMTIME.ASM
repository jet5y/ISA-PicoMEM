; PMTIME.COM : Set the DOS date and time from the PicoMEM (Date and time from the Internet)
; Needs the PicoMEM firmware with CMD_GetTime and a wifi.txt with a web password (3rd line)
; and a time zone (4th line, for example : UK  or  +1 EU  or  -5 US).
; Errorlevel 0: Done  1: Not set
; nasm -f bin -o PMTIME.COM PMTIME.ASM
        cpu 8086
        org 100h
CMD_GetTime equ 0A2h
WAIT_S  equ 25                  ; Time to wait for the Wifi and the answer

        cld
        mov ax,6000h            ; PicoMEM BIOS : Detect
        mov dx,1234h
        int 13h
        push cs
        pop ds
        push cs
        pop es
        cld
        mov si,m_nopm
        cmp dx,0AA55h
        jne fail
        mov [port],ax
        call newline

        call ticks
        mov [start],ax
        mov byte [told],0
.try:   mov al,0
        call pm_get             ; AL Status AH 1/100s
        mov si,m_old
        jc fail
        cmp al,2
        je .ok
        mov si,m_off
        cmp al,1
        jne fail
        cmp byte [told],0
        jne .w
        inc byte [told]
        mov dx,m_wait
        call print
.w:     mov ah,1                ; Any key : Skip
        int 16h
        jz .nokey
        mov ah,0
        int 16h
        mov si,m_skip
        jmp fail
.nokey: call ticks
        sub ax,[start]
        cmp ax,WAIT_S*182/10
        mov si,m_none
        jae fail
        call ticks              ; Next try after 4 to 5 ticks
        mov bx,ax
.pause: call ticks
        sub ax,bx
        cmp ax,5
        jb .pause
        jmp .try

.ok:    mov [centi],ah
        mov al,1
        call pm_get
        mov si,m_old
        jc fail
        mov [year],ax
        mov al,2
        call pm_get
        jc fail
        mov [month],ax
        mov al,3
        call pm_get
        jc fail
        mov [hour],ax
        mov al,4
        call pm_get
        jc fail
        mov [sec],al

        mov cx,[year]
        mov dh,[month]
        mov dl,[day]
        mov ah,2Bh
        int 21h
        mov si,m_bad
        cmp al,0
        jne fail
        mov ch,[hour]
        mov cl,[min]
        mov dh,[sec]
        mov dl,[centi]
        mov ah,2Dh
        int 21h
        cmp al,0
        jne fail

        mov ax,[year]
        mov di,t_year
        mov cx,4
        call dec_n
        mov al,[month]
        mov di,t_month
        call dec2
        mov al,[day]
        mov di,t_day
        call dec2
        mov al,[hour]
        mov di,t_hour
        call dec2
        mov al,[min]
        mov di,t_min
        call dec2
        mov dx,m_ok
        call print
        mov ax,4C00h
        int 21h

fail:   push si
        mov dx,m_name
        call print
        pop dx
        call print
        mov ax,4C01h
        int 21h

newline:                        ; If the previous program did not end its line
        mov ah,0Fh
        int 10h
        mov ah,3
        int 10h
        cmp dl,0
        je .end
        mov dx,m_nl
        call print
.end:   ret

print:  mov ah,9
        int 21h
        ret

dec2:   mov ah,0
        mov cx,2
dec_n:  add di,cx               ; AX to CX digits at DI
        mov bx,10
.l:     xor dx,dx
        div bx
        add dl,'0'
        dec di
        mov [di],dl
        loop .l
        ret

ticks:  push ds                 ; BIOS timer (18.2 per second)
        mov ax,40h
        mov ds,ax
        mov ax,[6Ch]
        pop ds
        ret

; Read the value AL with CMD_GetTime. Return AL, AH. CF=1: Error
pm_get: mov ah,al
        call pm_ready
        jc .end
        mov dx,[port]
        inc dx
        mov al,ah
        out dx,al
        dec dx
        mov al,CMD_GetTime
        out dx,al
        call pm_ready
        jc .end
        mov dx,[port]
        inc dx
        in al,dx
        mov ah,al
        inc dx
        in al,dx
        xchg al,ah
        clc
.end:   ret

; Wait for the end of the command, 2 seconds maximum. CF=1: Error (It is cleared)
pm_ready:
        push ax
        push bx
        call ticks
        mov bx,ax
        mov dx,[port]
.l:     in al,dx
        cmp al,0
        je .ok
        cmp al,2                ; Error
        je .err
        cmp al,3                ; Unknown command
        je .err
        call ticks
        sub ax,bx
        cmp ax,37
        jb .l
        jmp .bad
.err:   mov al,0                ; Command reset
        out dx,al
.bad:   stc
        jmp .end
.ok:    clc
.end:   pop bx
        pop ax
        ret

m_nl    db 13,10,'$'
m_name  db 'PMTIME: $'
m_nopm  db 'PicoMEM not found.',13,10,'$'
m_old   db 'This PicoMEM firmware can not give the time.',13,10,'$'
m_off   db 'No Wifi clock (wifi.txt needs a web password on line 3).',13,10,'$'
m_wait  db 'PMTIME: Waiting for the Internet time (any key to skip)...',13,10,'$'
m_skip  db 'Skipped.',13,10,'$'
m_none  db 'No answer. The date and time are not changed.',13,10,'$'
m_bad   db 'DOS refused the date or time.',13,10,'$'
m_ok    db 'PMTIME: '
t_year  db '0000-'
t_month db '00-'
t_day   db '00 '
t_hour  db '00:'
t_min   db '00',13,10,'$'
port    dw 0
start   dw 0
year    dw 0
month   db 0
day     db 0
hour    db 0
min     db 0
sec     db 0
centi   db 0
told    db 0
