#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""MIPS code of a window: python bench/dism.py <window> <address> [instructions]   (WSL, for its objdump)"""
import subprocess, sys, tempfile, shutil
ram = open(sys.argv[1] + "/ram0.bin", "rb").read(); a = int(sys.argv[2], 16); n = int(sys.argv[3]) if len(sys.argv) > 3 else 24; o = a & 0xffffff
R = "zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra".split()
OP = {2:"j",3:"jal",4:"beq",5:"bne",6:"blez",7:"bgtz",8:"addi",9:"addiu",10:"slti",11:"sltiu",12:"andi",13:"ori",14:"xori",15:"lui",20:"beql",21:"bnel",22:"blezl",23:"bgtzl",24:"daddi",25:"daddiu",26:"ldl",27:"ldr",
 32:"lb",33:"lh",34:"lwl",35:"lw",36:"lbu",37:"lhu",38:"lwr",40:"sb",41:"sh",42:"swl",43:"sw",44:"sdl",45:"sdr",46:"swr",47:"cache",49:"lwc1",53:"ldc1",55:"ld",57:"swc1",61:"sdc1",63:"sd"}
FN = {0:"sll",2:"srl",3:"sra",4:"sllv",6:"srlv",7:"srav",8:"jr",9:"jalr",16:"mfhi",17:"mthi",18:"mflo",19:"mtlo",24:"mult",25:"multu",26:"div",27:"divu",32:"add",33:"addu",34:"sub",35:"subu",36:"and",37:"or",38:"xor",39:"nor",42:"slt",43:"sltu",45:"daddu",47:"dsubu",56:"dsll",58:"dsrl",59:"dsra",60:"dsll32",62:"dsrl32",63:"dsra32"}
for k in range(n):
    pc = a + 4 * k; i = int.from_bytes(ram[o + 4 * k:o + 4 * k + 4], "big"); op, rs, rt, rd, sa, fn, im = i >> 26, i >> 21 & 31, i >> 16 & 31, i >> 11 & 31, i >> 6 & 31, i & 63, i & 0xffff
    si = im - (im >> 15 << 16)
    if op == 0: t = f"{FN.get(fn, '?%02x' % fn):7} {R[rd]},{R[rs]},{R[rt]},{sa}" if i else "nop"
    elif op == 1: t = f"regimm{rt:<2} {R[rs]},{pc + 4 + 4 * si:08x}"
    elif op in (2, 3): t = f"{OP[op]:7} {(pc & 0xf0000000) | (i & 0x3ffffff) << 2:08x}"
    elif 4 <= op < 8 or 20 <= op < 24: t = f"{OP[op]:7} {R[rs]},{R[rt]},{pc + 4 + 4 * si:08x}"
    elif op == 17: t = f"cop1    rs {rs} ft {rt} fs {rd} fd {sa} fn {fn:02x}"
    elif op == 16: t = f"cop0    {i:08x}"
    elif op >= 32 or op in (26, 27): t = f"{OP.get(op, '?%02x' % op):7} {'f%d' % rt if op in (49, 53, 57, 61) else R[rt]},{si}({R[rs]})"
    else: t = f"{OP.get(op, '?%02x' % op):7} {R[rt]},{R[rs]},{si:#x}"
    print(f"{pc:08x}  {i:08x}  {t}")
