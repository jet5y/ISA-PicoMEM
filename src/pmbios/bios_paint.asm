; Colours of the start-up screen. The text is printed first, as before, then this changes only the attributes :
; nothing here can stop or change the start. Not for a monochrome screen or another width
; Title: white on blue - Lines with a bullet: names in cyan, values in white, Ok in green, Fail and Skipped in red
%define P_LABEL 03h
%define P_VALUE 0Fh
%define P_TEXT  07h
%define P_OK    0Ah
%define P_BAD   0Ch

Paint_Screen:
	PUSH AX
	PUSH CX
	PUSH DX
	PUSH SI
	PUSH DI
	PUSH DS
	XOR AX,AX
	MOV DS,AX
	CMP byte [449h],3			; Text mode, colour
	JA .End
	CMP byte [44Ah],80
	JNE .End
	MOV AX,0B800h
	MOV DS,AX
	XOR SI,SI
	CMP byte [SI+16],'2'		; "PicoMEM 2" : Not if the screen has moved up
	JNE .Rows
	CMP byte [SI],'P'
	JNE .Rows
	MOV AH,1Fh
	CALL .Fill
.Rows:
	CMP byte [SI],'>'
	JE .Key
	CMP byte [SI],'P'			; "PicoMEM Boot"
	JNE .NotKey
	CMP byte [SI+16],'B'
	JNE .NotKey
.Key:
	MOV AH,0Eh
	CALL .Fill
.NotKey:
	CMP byte [SI+2],254
	JNE .NextRow
	MOV DI,SI
	MOV CX,80
	MOV DX,2000h+P_LABEL		; DH : Previous character, DL : Colour of the text
.Char:
	MOV AL,[DI]
	CMP AL,254
	JNE .NotBullet
	MOV AH,0Bh
	JMP .Put
.NotBullet:
	CMP AL,'['
	JNE .NotSize
	MOV DL,P_TEXT
.NotSize:
	CMP DH,' '
	JNE .Middle
; First character of a word
	CMP AL,'-'
	JNE .NotDash
	CMP byte [DI+2],' '
	JNE .NotDash
	MOV DL,P_LABEL
	MOV AH,P_TEXT
	JMP .Put
.NotDash:
	CMP DL,P_LABEL
	JNE .Value
	CMP AL,'0'					; A number without ":" before
	JB .Middle
	CMP AL,'9'
	JA .Middle
	MOV DL,P_VALUE
	JMP .Middle
.Value:
	CMP DL,P_TEXT
	JE .Middle
	MOV DL,P_VALUE
	MOV AH,[DI+2]
	CMP AX,'Ok'					; NASM : first letter in AL
	JNE .NotOk
	MOV DL,P_OK
.NotOk:
	CMP AX,'Fa'
	JE .Bad
	CMP AX,'Sk'
	JNE .Middle
.Bad:
	MOV DL,P_BAD
.Middle:
	MOV AH,DL
	CMP DL,P_LABEL
	JNE .Put
	CMP AL,':'
	JE .Colon
	CMP AL,'@'
	JNE .Put
.Colon:
	MOV AH,P_TEXT
	MOV DL,P_VALUE
.Put:
	MOV [DI+1],AH
	MOV DH,AL
	INC DI
	INC DI
	LOOP .Char
.NextRow:
	ADD SI,160
	CMP SI,25*160
	JB .Rows
.End:
	POP DS
	POP DI
	POP SI
	POP DX
	POP CX
	POP AX
	RET

.Fill:							; The complete line
	MOV DI,SI
	MOV CX,80
.FillLoop:
	MOV [DI+1],AH
	INC DI
	INC DI
	LOOP .FillLoop
	RET
