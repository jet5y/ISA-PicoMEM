; PMUMBFIX.COM : Used by the installer. Removes the addresses after PMUMB.SYS in C:\CONFIG.SYS
; (Replaced by spaces, the size of the file does not change)
; Errorlevel 0: Done or nothing to do  1: Error
        cpu 8086
        org 100h
        cld
        mov ax,3D02h            ; Open Read/Write
        mov dx,fname
        int 21h
        jc fail
        mov bx,ax
        mov ah,3Fh
        mov cx,MAXF
        mov dx,buf
        int 21h
        jc fail
        cmp ax,MAXF             ; Too large
        jae fail
        mov si,buf
        mov di,buf
        add di,ax               ; End
        mov byte [di],13
        mov byte [chg],0
.next:  cmp si,di
        jae .done
        push si
        mov bp,word1
        mov cx,W1LEN
.cmp:   lodsb
        cmp al,'a'
        jb .up
        cmp al,'z'
        ja .up
        sub al,32
.up:    cmp al,[bp]
        jne .no
        inc bp
        loop .cmp
        add sp,2
.blank: cmp si,di
        jae .done
        cmp byte [si],13
        je .next
        cmp byte [si],10
        je .next
        cmp byte [si],' '
        je .b2
        mov byte [si],' '
        mov byte [chg],1
.b2:    inc si
        jmp .blank
.no:    pop si
        inc si
        jmp .next
.done:  cmp byte [chg],0
        je .close
        mov ax,4200h            ; Back to the start
        xor cx,cx
        xor dx,dx
        int 21h
        jc fail
        mov cx,di
        sub cx,buf
        mov dx,buf
        mov ah,40h
        int 21h
        jc fail
        cmp ax,cx
        jne fail
.close: mov ah,3Eh
        int 21h
        jc fail
        mov ax,4C00h
        int 21h
fail:   mov ax,4C01h
        int 21h
fname   db 'C:\CONFIG.SYS',0
word1   db 'PMUMB.SYS'
W1LEN   equ $-word1
chg     db 0
MAXF    equ 30000
buf:
