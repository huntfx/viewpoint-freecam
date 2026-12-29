; Thunk placed in our copy of cGcCameraManager's vtable, slot +0x10 (per-frame update, this = rcx, dt = xmm1).
; Calls freecam_on_frame(rcx) with every argument register saved, then jumps to the original update.
EXTERN freecam_on_frame:PROC
EXTERN g_orig_update:QWORD
.code
freecam_update_thunk PROC
  push rcx
  push rdx
  push r8
  push r9                         ; rsp = 8 mod 16 on entry, 4 pushes keep it 8 mod 16
  sub rsp, 68h                    ; 0x20 shadow + 0x40 xmm saves + 8 align -> rsp = 0 mod 16
  movdqu xmmword ptr [rsp+20h], xmm0
  movdqu xmmword ptr [rsp+30h], xmm1
  movdqu xmmword ptr [rsp+40h], xmm2
  movdqu xmmword ptr [rsp+50h], xmm3
  call freecam_on_frame            ; rcx = manager
  movdqu xmm0, xmmword ptr [rsp+20h]
  movdqu xmm1, xmmword ptr [rsp+30h]
  movdqu xmm2, xmmword ptr [rsp+40h]
  movdqu xmm3, xmmword ptr [rsp+50h]
  add rsp, 68h
  pop r9
  pop r8
  pop rdx
  pop rcx
  jmp QWORD PTR [g_orig_update]
freecam_update_thunk ENDP
END
