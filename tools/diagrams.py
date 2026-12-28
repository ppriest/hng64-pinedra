#!/usr/bin/env python3
"""Draws docs/split.svg and docs/frame.svg: python tools/diagrams.py"""
from html import escape
from pathlib import Path
DOCS = Path(__file__).resolve().parent.parent / "docs"
ARM, FPGA, MEM, GONE = ("#e1f5ee", "#0f6e56"), ("#eeedfe", "#534ab7"), ("#efefef", "#5e5e5e"), ("#fff", "#999")

class Svg:
    def __init__(s, w, h, title):
        s.o = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img"><title>{title}</title><defs>'
               '<marker id="p" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="6" markerHeight="6" orient="auto"><path d="M0 0L10 5L0 10z" fill="#b45f06"/></marker>'
               '<marker id="k" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="6" markerHeight="6" orient="auto"><path d="M0 0L10 5L0 10z" fill="#444"/></marker></defs>'
               '<style>text{font-family:Segoe UI,Arial,sans-serif;fill:#222}.b{font-size:15px;font-weight:600}.s{font-size:13px}.h{font-size:17px;font-weight:600}</style>'
               f'<rect width="{w}" height="{h}" fill="#fff"/>']
    def text(s, x, y, t, c="s", a="middle"): s.o.append(f'<text x="{x}" y="{y}" text-anchor="{a}" class="{c}">{escape(t)}</text>')
    def rect(s, x, y, w, h, col, dash=False, fill=True):
        s.o.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="8" fill="{col[0] if fill else "none"}" stroke="{col[1]}"' + (' stroke-dasharray="6 4"' if dash else "") + "/>")
    def box(s, x, y, w, h, col, head, *lines, dash=False):
        s.rect(x, y, w, h, col, dash)
        t = y + h / 2 - 10 * (len(lines) + 1) + 15
        s.text(x + w / 2, t, head, "b")
        for i, l in enumerate(lines): s.text(x + w / 2, t + 20 * (i + 1), l)
    def line(s, x1, y1, x2, y2): s.o.append(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="#bbb"/>')
    def arrow(s, x1, y1, x2, y2, t="", pad=False, tx=None):
        st = 'stroke="#b45f06" stroke-width="2" stroke-dasharray="7 4" marker-end="url(#p)"' if pad else 'stroke="#444" stroke-width="2" marker-end="url(#k)"'
        s.o.append(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" {st}/>')
        if t: s.text(tx or (x1 + x2) / 2, min(y1, y2) - 8, t)
    def save(s, name): (DOCS / name).write_text("\n".join(s.o + ["</svg>\n"]), encoding="utf-8")

def split():
    s = Svg(1120, 830, "What runs where")
    s.text(210, 30, "ARM, 2 x 800 MHz: hng64-pinedra", "h"); s.text(560, 30, "DDR3, 1 GB", "h"); s.text(910, 30, "FPGA: core, branch pinedra", "h")
    s.rect(20, 45, 380, 300, ARM, fill=False); s.text(210, 68, "CPU 0, the game alone", "b")
    s.box(40, 82, 340, 76, ARM, "VR4300 recompiler", "hot functions in C where a profile asks", "main RAM 16 MB, program ROM, BIOS")
    s.box(40, 170, 340, 76, ARM, "Main board", "interrupts, timers, DMA, clock, NVRAM,", "dual-port RAM, sound mailbox")
    s.box(40, 258, 340, 72, ARM, "Sender", "gathers the video and 3D writes,", "tags them with the emulated line")
    s.rect(20, 360, 380, 260, ARM, fill=False); s.text(210, 383, "CPU 1, shared with Main_MiSTer", "b")
    s.box(40, 397, 340, 62, ARM, "Sound: V53A, 16 MHz", "2 MB sound RAM, in the ARM's own memory")
    s.box(40, 471, 340, 62, ARM, "Sound: L7A1045 DSP, mixer", "NEON; out through /dev/MrAudio")
    s.box(40, 545, 340, 62, ARM, "I/O MCU, pads, DIPs, overlay", "TLCS-870 program, coin and lamps")
    s.box(470, 82, 180, 76, MEM, "Control block", "status, fences, options,", "input ring")
    s.box(470, 170, 180, 76, MEM, "Command ring", "1 MB, in the game's", "write order")
    s.box(470, 258, 180, 72, MEM, "Data", "blocks the commands", "copy from")
    s.box(470, 397, 180, 110, MEM, "Graphics ROM", "tiles, sprites, vertices,", "textures: at most 168 MB,", "loaded by the ARM")
    s.box(470, 520, 180, 87, MEM, "3D planes", "depth, two colour planes,", "blocked textures")
    s.box(720, 82, 380, 76, FPGA, "Ring reader (arm_host, from the Hornet core)", "copies, writes, fences, waits for a scan line;", "input ring, vblank count, frames finished")
    s.rect(720, 170, 380, 240, FPGA, fill=False); s.text(910, 193, "3D, 100 MHz", "b")
    s.box(740, 205, 340, 40, FPGA, "Upload queue, frame order")
    s.box(740, 257, 340, 62, FPGA, "Geometry engine: T&L", "transform, light, cull, clip, triangle setup")
    s.box(740, 331, 340, 62, FPGA, "Rasteriser", "spans, texture cache, depth and colour")
    s.rect(720, 425, 380, 195, FPGA, fill=False); s.text(910, 448, "2D and video, 125 MHz", "b")
    s.box(740, 460, 340, 62, FPGA, "Four tilemaps, sprites", "rendered a line at a time; tile VRAM in SDRAM")
    s.box(740, 536, 340, 70, FPGA, "Mixer, palette, 3D layer, timing", "512 x 448 at 61.65 Hz, HDMI and VGA")
    s.arrow(382, 294, 467, 294); s.arrow(382, 280, 467, 222); s.arrow(467, 112, 382, 112)
    s.arrow(652, 286, 717, 152); s.arrow(652, 208, 717, 132); s.arrow(717, 112, 652, 112)
    s.arrow(652, 440, 717, 480); s.arrow(652, 425, 737, 300); s.arrow(652, 560, 717, 575); s.arrow(737, 375, 652, 535)
    s.box(20, 645, 530, 165, GONE, "Leaves the FPGA: about 11,490 ALMs, 90 M10K, 9 DSP", "VR4300 8,431, I/O MCU 1,336, main board I/O 693,",
          "sound bridge 274, bus, DMA and memory paths 757", "", "The ring reader takes about 650 ALMs back.",
          "The core goes from 86% of the ALMs to about 61%.", dash=True)
    s.box(570, 645, 530, 165, GONE, "Where the room goes, one measured step at a time", "1. geometry engine: its slow instructions made fast",
          "2. rasteriser: span walker, larger depth and texture caches", "3. textures in the SDRAM the CPU leaves, if it helps", "4. a second geometry engine, only if 1 falls short", "",
          "Goal: every frame's 3D done within its frame.", dash=True)
    s.save("split.svg")

def frame():
    s = Svg(1120, 1010, "One frame between the ARM and the FPGA")
    X = (130, 400, 690, 980)
    for x, c, h, l in zip(X, (ARM, ARM, MEM, FPGA), ("ARM CPU 1", "ARM CPU 0", "DDR3", "FPGA core"),
                          ("Main, sound, I/O MCU", "the game alone", "control block, ring, data", "3D, 2D, video")):
        s.line(x, 96, x, 930); s.box(x - 100, 40, 200, 56, c, h, l)
    A, B, D, F = X
    s.arrow(A, 135, F - 3, 135, "pads, keys and OSD options, over MiSTer's SPI link, whenever they change", True, 555)
    s.arrow(F, 175, D + 3, 175, "input ring, options", True)
    s.box(F - 100, 205, 200, 76, FPGA, "Vblank", "sprite list snapshot;", "the finished 3D is shown")
    s.arrow(F - 100, 240, D + 3, 240, "vblank count, 3D status"); s.arrow(D, 272, B + 3, 272, "new count: the frame starts")
    s.arrow(D, 312, B + 103, 312, "pads and options", True); s.box(B - 100, 290, 200, 44, ARM, "Read the pads"); s.arrow(B - 100, 312, A + 103, 312, "pads", True)
    s.box(A - 100, 290, 200, 76, ARM, "I/O MCU", "runs its program,", "hands the pads on")
    s.arrow(A + 100, 385, B - 103, 385, "inputs", True)
    s.box(B - 100, 360, 200, 300, ARM, "Run the VR4300 code", "emulated time runs ahead", "of the beam", "", "p95 work: 3.4 to 8.6 ms", "of 16.2 ms (estimate)", "", "waits are skipped")
    s.arrow(B + 100, 400, D - 3, 400, "2D registers, sprites"); s.arrow(B + 100, 440, D - 3, 440, "display lists, uploads")
    s.arrow(D, 470, F - 103, 470, "in ring order")
    s.box(F - 100, 445, 200, 200, FPGA, "3D: draw this frame", "T&L, triangle setup,", "rasteriser, into the", "colour plane not shown", "", "budget 1,622 K clocks")
    s.arrow(B + 100, 545, D - 3, 545, "LINE, then a split's writes")
    s.box(F - 100, 670, 200, 96, FPGA, "2D, line by line", "the ring waits at LINE", "until the beam is there")
    s.arrow(D, 715, F - 103, 715, "writes for a scan line")
    s.arrow(B + 100, 630, D - 3, 630, "VBLANK: the frame's end")
    s.box(A - 100, 440, 200, 250, ARM, "Sound", "V53A at 16 MHz,", "L7A1045 mixing", "", "about 4 ms at a time,", "to /dev/MrAudio")
    s.arrow(B - 100, 480, A + 103, 480, "sound"); s.text((A + B) / 2, 498, "commands")
    s.arrow(A + 100, 560, B - 103, 560, "replies")
    s.box(B - 100, 690, 200, 76, ARM, "Sleep until vblank", "or, if the 3D is two", "frames behind, until it is not")
    s.box(F - 100, 800, 200, 96, FPGA, "Next vblank", "3D done: planes swap", "3D late: old picture stays")
    s.arrow(D, 830, F - 103, 830, "VBLANK is taken here"); s.arrow(F - 100, 875, D + 3, 875, "frames finished, late counts")
    s.arrow(D, 900, B + 3, 900, "the next frame starts")
    s.text(30, 962, "Time runs down, not to scale. The picture of the 3D drawn in this frame is on screen in the next one, as in the present core.", "s", "start")
    s.text(30, 984, "Orange, dashed: pads and options. Dark: the game's writes, status, sync and sound.", "s", "start")
    s.save("frame.svg")

if __name__ == "__main__":
    split(); frame()
