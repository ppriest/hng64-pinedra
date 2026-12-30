-- The I/O MCU's traffic as MAME has it, for bench/check_mcu: CORE_OUT, CORE_END, CORE_PLAY. mcu.bin has 16 bytes an event, in MAME's order of doing them:
-- its clocks (8 MHz) since power-on, rounded down as its scheduler does, as a 64-bit number, kind, address, two bytes free, data. Kinds: r w: the MCU at a port; W: the VR4300 at the dual-port
-- RAM, a word's address and its data, a mask byte in the last free one; C: the VR4300's command; I: the MCU takes it, which is up to where MAME's
-- recompiler stops after the write
local OUT, END = os.getenv("CORE_OUT"), tonumber(os.getenv("CORE_END"))
local play = os.getenv("CORE_PLAY") == "1" and dofile(os.getenv("CORE_TOOLS") .. "/play.lua")
local m = manager.machine
local main, mcu = m.devices[":maincpu"].spaces["program"], m.devices[":iomcu"].spaces["program"]
do local r, o = m.memory.regions[":iomcu"], assert(io.open(OUT .. "/iomcu.bin", "wb")); for a = 0, 0xffff do o:write(string.char(r:read_u8(a))) end; o:close() end
local f = assert(io.open(OUT .. "/mcu.bin", "wb"))
local frame, n = 0, 0
local function put(k, a, b, v) local t = m.time; n = n + 1; f:write(string.pack("<i8BBBBI4", t.seconds * 8000000 + t.attoseconds // 125000000000, k, a, b & 0xff, b >> 8, v)) end
taps = {
    mcu:install_read_tap(0, 15, "r", function(o, d) if o < 8 or o == 15 then put(114, o, 0, d) end end),
    mcu:install_write_tap(0, 7, "w", function(o, d) put(119, o, 0, d) end),
    mcu:install_read_tap(0xfff8, 0xfff8, "vec", function(o, d) put(73, 0, 0, 0) end),
    main:install_write_tap(0x1f808000, 0x1f8087ff, "dw", function(o, d, k)
        local e = 0; for i = 0, 3 do if k >> 8 * i & 0xff ~= 0 then e = e | 1 << i end end
        put(87, (o >> 2) & 0xff, (o >> 10 & 1) | e << 8, d) end),
    main:install_write_tap(0x1f7021c4, 0x1f7021c7, "cmd", function(o, d, k) if k & 0xffff0000 ~= 0 then put(67, 0, 0, d) end end),
}
sub = emu.add_machine_frame_notifier(function()
    frame = frame + 1
    if play then play(frame) end
    if frame == END then taps = nil; f:close(); print("MCU_OK " .. n); m:exit() end
end)
