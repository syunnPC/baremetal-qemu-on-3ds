; SPDX-License-Identifier: GPL-2.0-or-later

org 0x7c00
bits 16

%define BUFFER 0x6000
%define PATTERN 0x72574351

    jmp 0:boot
boot:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    cld
    sti

    mov si, test_lbas
    call read_sector
    mov eax, [BUFFER]
    test eax, eax
    setnz [already_written]
.next:
    call read_sector
    mov eax, [si]
    add eax, PATTERN
    mov di, BUFFER
    mov cx, 128
    cmp byte [already_written], 0
    jne .check
    push eax
    xor eax, eax
    repe scasd
    pop eax
    jne fail
    mov di, BUFFER
    mov cx, 128
    rep stosd
    mov ax, 0x4300
    call access_disk
    call read_sector
    mov eax, [si]
    add eax, PATTERN
    mov di, BUFFER
    mov cx, 128
.check:
    repe scasd
    jne fail
    add si, 4
    cmp si, end_lbas
    jb .next

    mov si, written_message
    cmp byte [already_written], 0
    jne .reboot
    ; Flush the ATA write cache before signaling a cold restart.
    mov dx, 0x1f7
    mov al, 0xe7
    out dx, al
    ; Four status reads cover the ATA command settling interval.
    in al, dx
    in al, dx
    in al, dx
.flush:
    in al, dx
    test al, 0x80
    jnz .flush
    test al, 0x21
    jnz fail
    jmp print
.reboot:
    mov si, reboot_message
    jmp print

read_sector:
    mov ah, 0x42
access_disk:
    mov ebx, [si]
    mov [packet + 8], ebx
    mov word [packet + 2], 1
    push si
    mov si, packet
    mov dl, 0x80
    int 0x13
    pop si
    jc fail
    ret

fail:
    mov si, fail_message
print:
    lodsb
    test al, al
    jz park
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

park:
    cli
    hlt
    jmp park

align 4
packet:
    db 16, 0
    dw 1
    dw BUFFER, 0
    dq 0
test_lbas: dd 33, 2049, 32769, 65537
end_lbas:
already_written: db 0
written_message: db "QCOW2 WRITE PASS", 10, 0
reboot_message: db "QCOW2 REBOOT PASS", 10, 0
fail_message: db "QCOW2 DISK FAIL", 10, 0
times 510 - ($ - $$) db 0
dw 0xaa55
times 2048 - ($ - $$) db 0
