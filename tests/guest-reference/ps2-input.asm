; SPDX-License-Identifier: GPL-2.0-or-later

org 0x7c00
bits 16
    jmp 0:boot

boot:
    mov ax, 0x0013
    int 0x10
    cli
    xor ax, ax
    mov ss, ax
    mov sp, 0x7c00
    mov ds, ax
    mov ax, 0xa000
    mov es, ax
    cld

    ; Enable the i8042 auxiliary port and ask the mouse to report packets.
    mov al, 0xa8
    call command
    mov al, 0xd4
    call command
    call ready
    mov al, 0xf4
    out 0x60, al
    call event
    test ah, 0x20
    jz fail
    cmp al, 0xfa
    jne fail

    mov al, 1
    call marker
    mov si, ready_text
    call print
get_event:
    call event
    test ah, 0x20
    jnz mouse
    cmp al, 0x1e
    jne .key_up
    mov byte [key_down], 1
    jmp get_event
.key_up:
    cmp al, 0x9e
    jne get_event
    cmp byte [key_down], 1
    jne fail
    mov si, keyboard_text
    call print
    mov byte [key_down], 0
    jmp get_event

mouse:
    test al, 8
    jz fail
    mov bl, al
    call event
    test ah, 0x20
    jz fail
    call event
    test ah, 0x20
    jz fail
    test bl, 2
    jz .button_up
    mov byte [button_down], 1
    mov al, 2
    call marker
    mov si, button_text
    call print
    jmp get_event
.button_up:
    cmp byte [button_down], 1
    jne get_event
    mov al, 4
    call marker
    mov si, pointer_text
    call print
    mov byte [button_down], 0
    jmp get_event

command:
    call ready
    out 0x64, al
    ret
ready:
    push ax
.wait:
    in al, 0x64
    test al, 2
    jnz .wait
    pop ax
    ret
event:
.wait:
    in al, 0x64
    test al, 1
    jz .wait
    mov ah, al
    in al, 0x60
    ret

marker:
    xor di, di
    mov ah, al
    mov cx, 3200
    rep stosw
    ret

print:
    lodsb
    test al, al
    jz .done
    mov ah, al
    mov dx, 0x3fd
.wait:
    in al, dx
    test al, 0x20
    jz .wait
    mov dx, 0x3f8
    mov al, ah
    out dx, al
    jmp print
.done:
    ret

fail:
    mov si, fail_text
    call print
.halt:
    hlt
    jmp .halt

key_down: db 0
button_down: db 0
ready_text: db "PS2 INPUT READY", 10, 0
keyboard_text: db "PS2 KEYBOARD PASS", 10, 0
button_text: db "PS2 POINTER DOWN", 10, 0
pointer_text: db "PS2 POINTER PASS", 10, 0
fail_text: db "PS2 INPUT FAILED", 10, 0
times 510 - ($ - $$) db 0
dw 0xaa55
times 2 * 1024 * 1024 - ($ - $$) db 0
