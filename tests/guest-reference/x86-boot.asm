; SPDX-License-Identifier: GPL-2.0-or-later

org 0x7c00
bits 16

%define PAGE_TABLES 0x10000
%define MODE_INFO 0x6000
%define WIDTH 400
%define PANEL_HEIGHT 240
%define TOUCH_WIDTH 320

%ifdef CTRBOOT_TEST_PAGED
%define COLD_FIRST 0x08000000
%define COLD_SECOND (COLD_FIRST + 512 * 1024)
%define ALIAS_PHYSICAL COLD_FIRST
%else
%define ALIAS_PHYSICAL 0x200000
%endif

    jmp 0:boot
%ifdef CTRBOOT_TEST_OPTICAL
    ; xorriso inserts the El Torito boot-info table at byte 8.
    times 8 - ($ - $$) db 0
    dd 0
boot_lba: dd 0
    times 64 - ($ - $$) db 0
%endif
boot:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    cld
    sti

%ifdef CTRBOOT_TEST_OPTICAL
    mov [boot_drive], dl
    mov eax, [boot_lba]
    inc eax
    mov [disk_packet + 8], eax
    mov bp, 128
.read:
    mov byte [disk_packet + 2], 1
    mov si, disk_packet
    mov dl, [boot_drive]
    mov ah, 0x42
    push bp
    int 0x13
    pop bp
    jc fail16
    cmp word [0x5000], bp
    jne fail16
    inc dword [disk_packet + 8]
    dec bp
    jne .read
%else
    mov si, disk_packet
    mov ah, 0x42
    int 0x13
    jc fail16
%endif
    cmp word [stage_magic], 0xc7ce
    jne fail16
    jmp stage2

fail16:
    cli
.halt:
    hlt
    jmp .halt

align 4
disk_packet:
    db 16, 0
%ifdef CTRBOOT_TEST_OPTICAL
    dw 1
    dw 0x5000, 0
%else
    dw (stage2_end - stage2 + 511) / 512
    dw stage2, 0
%endif
    dq 1
%ifdef CTRBOOT_TEST_OPTICAL
boot_drive: db 0
%endif

times 510 - ($ - $$) db 0
dw 0xaa55

stage2:
%ifdef CTRBOOT_TEST_PAGED
    call verify_e820
%endif
    ; Get the VGA PCI linear framebuffer address from the option ROM.
    mov ax, 0x4f01
    mov cx, 0x0118
    mov di, MODE_INFO
    int 0x10
    cmp ax, 0x004f
    jne fail16
    mov eax, [MODE_INFO + 40]
    test eax, eax
    jz fail16
    mov [frame_address], eax

    cli
    mov dx, 0x01ce
    mov ax, 4
    xor bx, bx
    call vbe_write
    mov ax, 1
    mov bx, WIDTH
    call vbe_write
    mov ax, 2
    mov bx, 2 * PANEL_HEIGHT
    call vbe_write
    mov ax, 3
    mov bx, 32
    call vbe_write
    mov ax, 4
    mov bx, 0x41
    call vbe_write

    in al, 0x92
    and al, ~1
    or al, 2
    out 0x92, al

%ifdef CTRBOOT_TEST_X86_64
    ; Identity-map the first 4 GiB for RAM and the VGA PCI framebuffer.
    mov ax, PAGE_TABLES >> 4
    mov es, ax
    xor eax, eax
    xor di, di
    mov cx, 7 * 4096 / 4
    rep stosd
    mov dword [es:0], PAGE_TABLES + 0x1000 + 3
    mov di, 0x1000
    mov eax, PAGE_TABLES + 0x2000 + 3
    mov cx, 5
.directories:
    stosd
    add di, 4
    add eax, 4096
    loop .directories

    mov di, 0x2000
    mov eax, 0x83
    mov cx, 4 * 512
.identity:
    stosd
    add di, 4
    add eax, 0x200000
    loop .identity

    ; Map virtual address 4 GiB to a distinct physical page.
    mov dword [es:0x6000], ALIAS_PHYSICAL | 0x83
%endif

    lgdt [gdt_pointer]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:protected_mode

%ifdef CTRBOOT_TEST_PAGED
verify_e820:
    xor ebx, ebx
    mov byte [e820_flags], 0
.next:
    mov eax, 0xe820
    mov edx, 0x534d4150
    mov ecx, 24
    mov di, MODE_INFO
    mov dword [di + 20], 1
    int 0x15
    jc .finished
    cmp eax, 0x534d4150
    jne fail16
    cmp ecx, 20
    jb fail16
    cmp dword [di + 4], 0
    jne .more
    cmp dword [di + 12], 0
    jne .more
    mov eax, [di]
    add eax, [di + 8]
    jc .more
    cmp eax, 512 * 1024 * 1024
    jne .check_usable
    or byte [e820_flags], 1
.check_usable:
    cmp dword [di], 0x100000
    jne .more
    cmp dword [di + 16], 1
    jne .more
    cmp eax, 0x1ff00000
    jb .more
    cmp eax, 512 * 1024 * 1024
    ja fail16
    or byte [e820_flags], 2
.more:
    test ebx, ebx
    jnz .next
.finished:
    cmp byte [e820_flags], 3
    jne fail16
    ret

e820_flags: db 0
%endif

vbe_write:
    out dx, ax
    inc dx
    mov ax, bx
    out dx, ax
    dec dx
    ret

align 8
gdt:
    dq 0
    dq 0x00cf9a000000ffff
    dq 0x00af9a000000ffff
    dq 0x00cf92000000ffff
gdt_end:
gdt_pointer:
    dw gdt_end - gdt - 1
    dd gdt

bits 32
protected_mode:
    mov ax, 0x18
    mov ds, ax
    mov es, ax
    mov ss, ax

%ifdef CTRBOOT_TEST_X86_64
    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax
    mov eax, PAGE_TABLES
    mov cr3, eax
    mov ecx, 0xc0000080
    rdmsr
    or eax, 1 << 8
    wrmsr
    mov eax, cr0
    or eax, 1 << 31
    mov cr0, eax
    jmp 0x10:long_mode

bits 64
long_mode:
    mov rsp, 0x7000
    mov rbx, 0x100000008
    mov rax, 0x89abcdef01234567
    xor r11d, r11d
    mov rdx, 0x76543210fedcba98
    mov [r11 + 8], rdx
    mov qword [r11 + ALIAS_PHYSICAL + 8], 0
    mov [rbx], rax
    cmp [rbx], rax
    jne park
    cmp [r11 + ALIAS_PHYSICAL + 8], rax
    jne park
    cmp [r11 + 8], rdx
    jne park

%define TablePointer rbx
%define FramePointer rdi
%define ColorIndex rax
%define ColumnIndex rdx
%define LocalAddress rel
%else
    mov esp, 0x7000
    mov dword [8], 0x76543210
    mov dword [0x200008], 0x89abcdef
    cmp dword [8], 0x76543210
    jne park
    cmp dword [0x200008], 0x89abcdef
    jne park

%define TablePointer ebx
%define FramePointer edi
%define ColorIndex eax
%define ColumnIndex edx
%define LocalAddress abs
%endif

%ifdef CTRBOOT_TEST_PAGED
    ; Both cold pages use the same pager cache slot. Execute distinct code
    ; before eviction and after restoration, then verify the restored data.
    mov edi, COLD_FIRST
    mov byte [FramePointer], 0xb8
    mov dword [FramePointer + 1], 0x13579bdf
    mov byte [FramePointer + 5], 0xc3
    mov dword [FramePointer + 64], 0x0f1c2d3e
    call FramePointer
    cmp eax, 0x13579bdf
    jne park

    mov edi, COLD_SECOND
    mov byte [FramePointer], 0xb8
    mov dword [FramePointer + 1], 0x2468ace0
    mov byte [FramePointer + 5], 0xc3
    mov dword [FramePointer + 64], 0xf0e1d2c3
    call FramePointer
    cmp eax, 0x2468ace0
    jne park

    mov edi, COLD_FIRST
    cmp dword [FramePointer + 64], 0x0f1c2d3e
    jne park
    call FramePointer
    cmp eax, 0x13579bdf
    jne park
    mov edi, COLD_SECOND
    cmp dword [FramePointer + 64], 0xf0e1d2c3
    jne park
    call FramePointer
    cmp eax, 0x2468ace0
    jne park
%endif

    mov edi, [LocalAddress frame_address]
    mov esi, WIDTH
    mov ebp, WIDTH / 3
    lea TablePointer, [LocalAddress top_colors]
    call paint_panel
    add edi, (WIDTH - TOUCH_WIDTH) / 2 * 4
    mov esi, TOUCH_WIDTH
    mov ebp, TOUCH_WIDTH / 3
    lea TablePointer, [LocalAddress bottom_colors]
    call paint_panel

park:
    hlt
    jmp park

paint_panel:
    xor ecx, ecx
.row:
    xor edx, edx
.pixel:
    xor eax, eax
    cmp ecx, 81
    setae al
    add eax, eax
    cmp edx, ebp
    cmc
    adc eax, 0
    mov eax, [TablePointer + ColorIndex * 4]
    cmp edx, 13
    jb .store
    cmp edx, 42
    jae .store
    cmp ecx, 17
    jb .store
    cmp ecx, 28
    jae .store
    mov eax, 0x214263
.store:
    mov [FramePointer + ColumnIndex * 4], eax
    inc edx
    cmp edx, esi
    jb .pixel
    add edi, WIDTH * 4
    inc ecx
    cmp ecx, PANEL_HEIGHT
    jb .row
    ret

align 4
frame_address: dd 0
top_colors: dd 0xff0000, 0x00ff00, 0x0000ff, 0xffff00
bottom_colors: dd 0x00ffff, 0xff00ff, 0xffffff, 0x28140a
stage_magic: dw 0xc7ce
stage2_end:

%ifdef CTRBOOT_TEST_OPTICAL
times 2048 - ($ - $$) db 0
%assign optical_sector 128
%rep 128
    dw optical_sector
    times 2046 db 0
    %assign optical_sector optical_sector - 1
%endrep
%else
times 2 * 1024 * 1024 - ($ - $$) db 0
%endif
