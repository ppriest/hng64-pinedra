-- The sound CPU's input as MAME has it, for bench/sound: CORE_OUT, CORE_END, CORE_PLAY. sound.txt has a line an event, with MAME's time in us:
--   E cmd        a write to the sound CPU enable; with 55AA, sound RAM goes to sndram-<k>.bin (byte n at the V53A's address n)
--   W/R off mask data    the main CPU at the mailbox, 0x68000000 + off
--   S            main CPU writes to sound RAM while the sound CPU runs, a count a frame
local OUT, END = os.getenv("CORE_OUT"), tonumber(os.getenv("CORE_END"))
local play = os.getenv("CORE_PLAY") == "1" and dofile(os.getenv("CORE_TOOLS") .. "/play.lua")
local m = manager.machine
local main = m.devices[":maincpu"].spaces["program"]
local f = assert(io.open(OUT .. "/sound.txt", "w"))
local frame, enables, on, late, busy, done, err = 0, 0, false, 0, false, false, nil
local function us() return m.time:as_double() * 1e6 end
do
    local r, o = m.memory.regions[":l7a1045"], assert(io.open(OUT .. "/samples.bin", "wb"))
    for b = 0, r.size - 1, 0x10000 do local t = {}; for a = b, b + 0xffff, 4 do t[#t + 1] = string.pack("<I4", r:read_u32(a)) end; o:write(table.concat(t)) end
    o:close()
end
local function dump()
    busy = true
    local o = assert(io.open(string.format("%s/sndram-%d.bin", OUT, enables), "wb"))
    for b = 0x60200000, 0x603fffff, 0x10000 do local t = {}; for a = b, b + 0xffff, 4 do t[#t + 1] = string.pack(">I4", main:read_u32(a)) end; o:write(table.concat(t)) end
    o:close(); enables = enables + 1; busy = false
end
local function guard(fn) return function(o, d, k) if not busy and not done then local ok, e = pcall(fn, o, d, k); if not ok and not err then err = e end end end end
taps = {
    main:install_write_tap(0x6f000000, 0x6f000003, "en", guard(function(o, d, k)
        if (k & 0xffff0000) == 0 then return end
        local c = d >> 16 & 0xffff; if c == 0x55aa then dump() end
        on = c == 0x55aa; f:write(string.format("E %.3f %04X\n", us(), c)) end)),
    main:install_write_tap(0x68000000, 0x6800000f, "mw", guard(function(o, d, k) f:write(string.format("W %.3f %X %08X %08X\n", us(), o & 15, k, d)) end)),
    main:install_read_tap(0x68000000, 0x6800000f, "mr", guard(function(o, d, k) f:write(string.format("R %.3f %X %08X %08X\n", us(), o & 15, k, d)) end)),
    main:install_write_tap(0x60200000, 0x603fffff, "sr", guard(function() if on then late = late + 1 end end)),
}
frames = emu.add_machine_frame_notifier(function()
    frame = frame + 1
    if late > 0 then f:write(string.format("S %.3f %d\n", us(), late)); late = 0 end
    if play then play(frame) end
    if frame == END then done = true; f:write(string.format("Z %.3f\n", us())); f:close(); print(err and "SOUND_ERROR " .. tostring(err) or "SOUND_OK " .. enables .. " enables"); m:exit() end
end)
