-- A window of the VR4300's execution, for bench/check_interp.c. tools/windows.py runs it under -debug.
--   CORE_OUT, CORE_RAW (the trace), CORE_FROM (0: from reset), CORE_FRAMES, CORE_PLAY=1, CORE_ROMS (dump the ROMs there instead)
-- state0/ram0 at the start, state1/ram1 at the end, trace.tr (R1-R31 HI LO FCR31 FPR0-31, then "PC: instruction", all before the
-- instruction) and io.txt (every access outside RAM and ROM, in bus order: rw address mask data).
-- With -debug MAME's recompiler does not use its fast RAM path, so its accesses go through the taps.
local OUT, RAW, FROM = os.getenv("CORE_OUT"), os.getenv("CORE_RAW"), tonumber(os.getenv("CORE_FROM"))
local TO = FROM + tonumber(os.getenv("CORE_FRAMES"))
local m = manager.machine
local cpu = m.devices[":maincpu"]
local sp = cpu.spaces["program"]

local function dump(path, from, to)
    local f = assert(io.open(path, "wb"))
    for a = from, to, 0x100000 do f:write(sp:read_range(a, math.min(a + 0xfffff, to), 8)) end
    f:close()
end
if os.getenv("CORE_ROMS") then
    dump(os.getenv("CORE_ROMS") .. "/bios.bin", 0x1fc00000, 0x1fc7ffff)
    dump(os.getenv("CORE_ROMS") .. "/prg.bin", 0x04000000, 0x05ffffff)
    print("ROMS_OK"); m:exit(); return
end

local function state(path)      -- the save state has what the debugger does not show: Status, Cause, EPC and the TLB
    local names = {}
    for k in pairs(cpu.items) do names[#names + 1] = k end
    table.sort(names)
    local f = assert(io.open(path, "w"))
    for _, k in ipairs(names) do
        local it = emu.item(cpu.items[k])
        if it.count <= 256 then
            local v, b = {}, it:read_block(0, it.size * it.count)   -- read() cannot return a 64-bit value with its top bit set
            for i = 0, it.count - 1 do v[#v + 1] = string.format("%X", (string.unpack("<I" .. it.size, b, i * it.size + 1))) end
            f:write(k, " ", it.count, " ", table.concat(v, " "), "\n")
        end
    end
    f:close()
end

local iof
taps = {}
local function arm()
    state(OUT .. "/state0.txt"); dump(OUT .. "/ram0.bin", 0, 0xffffff)
    iof = assert(io.open(OUT .. "/io.txt", "wb"))
    for _, r in ipairs({ { 0x01000000, 0x03ffffff }, { 0x06000000, 0x1fbfffff }, { 0x1fc80000, 0xffffffff } }) do
        taps[#taps + 1] = sp:install_read_tap(r[1], r[2], "r" .. r[1], function(o, d, k) iof:write(string.format("R %08X %08X %08X\n", o, k, d)) end)
        taps[#taps + 1] = sp:install_write_tap(r[1], r[2], "w" .. r[1], function(o, d, k) iof:write(string.format("W %08X %08X %08X\n", o, k, d)) end)
    end
    local dbg, regs = m.debugger, {}
    dbg.visible_cpu = cpu
    for w in ("at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra HI LO CCR31"):gmatch("%S+") do regs[#regs + 1] = w end
    for i = 0, 31 do regs[#regs + 1] = "FPR" .. i end
    dbg:command('trace ' .. RAW .. '/trace.tr,maincpu,noloop,{tracelog "' .. ("%016X "):rep(#regs) .. '",' .. table.concat(regs, ",") .. '}')
    dbg:command('go')
end

local play = dofile(os.getenv("CORE_TOOLS") .. "/play.lua")
local frame = 0
if FROM == 0 then arm() end
sub = emu.add_machine_frame_notifier(function()
    frame = frame + 1
    if frame == TO then
        m.debugger:command('trace off,maincpu')
        taps = nil
        iof:close(); state(OUT .. "/state1.txt"); dump(OUT .. "/ram1.bin", 0, 0xffffff)
        print("WINDOW_OK"); m:exit(); return
    end
    if os.getenv("CORE_PLAY") == "1" then play(frame) end
    if frame == FROM then arm() end
end)
