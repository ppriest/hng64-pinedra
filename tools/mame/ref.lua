-- Everything the VR4300 does outside RAM and ROM, for bench/check_run: CORE_OUT, CORE_END, CORE_PLAY. nvram.bin is what a new board's NVRAM has. ref.bin has three words a record, in MAME's order;
-- the low two bits of the first are the kind:
--   0, 1  a read, a write: word address, data, mask of the bytes (bit 3 = bits 31-24)
--   2     before a read of the interrupt level: CPU clocks (30 bits), EPC
--   3     with bits 7-2: 0 a frame: its number from bit 8, CPU clocks. 1 a pad port or 2 an analogue input as the I/O MCU sees it for the first time: its number from
--         bit 8 and the value from bit 16; the MCU's clocks when it still had the old value; and when it has this one
local OUT, END = os.getenv("CORE_OUT"), tonumber(os.getenv("CORE_END"))
local play = os.getenv("CORE_PLAY") == "1" and dofile(os.getenv("CORE_TOOLS") .. "/play.lua")
local m = manager.machine
local cpu = m.devices[":maincpu"]
local main, mcu, state = cpu.spaces["program"], m.devices[":iomcu"].spaces["program"], cpu.state
for name, size in pairs({ iomcu = 0x10000, nvram = 0x4000 }) do local r, o = m.memory.regions[":" .. name], assert(io.open(OUT .. "/" .. name .. ".bin", "wb")); for a = 0, size - 1 do o:write(string.char(r and r:read_u8(name == "nvram" and a ~ 3 or a) or 0)) end; o:close() end
local f = assert(io.open(OUT .. "/ref.bin", "wb")); f:setvbuf("full", 1 << 20)
local pack, frame, n = string.pack, 0, 0
local mask4 = {}
for i = 0, 15 do local k = 0; for b = 0, 3 do if i >> b & 1 == 1 then k = k | 0xff << 8 * b end end; mask4[k] = i end
local function put(a, b, c) n = n + 1; f:write(pack("<I4I4I4", a, b, c)) end
local function clocks() local t = m.time; return t.seconds * 50000000 + t.attoseconds // 20000000000 end
local function mcu_clocks() local t = m.time; return t.seconds * 8000000 + t.attoseconds // 125000000000 end
local epc = state["EPC"]
taps = {}
for _, r in ipairs({{0x1f700000, 0x1f80ffff}, {0x20000000, 0x203fffff}, {0x30000000, 0x303fffff}, {0x60000000, 0x6fffffff}, {0xc0000000, 0xc000ffff}}) do
    taps[#taps + 1] = main:install_read_tap(r[1], r[2], "r", function(o, d, k)
        if o & ~3 == 0x1f701104 then put((clocks() & 0x3fffffff) << 2 | 2, epc.value & 0xffffffff, 0) end
        put(o & ~3, d & 0xffffffff, mask4[k & 0xffffffff] or 16) end)
    taps[#taps + 1] = main:install_write_tap(r[1], r[2], "w", function(o, d, k) put(o & ~3 | 1, d & 0xffffffff, mask4[k & 0xffffffff] or 16) end)
end
local port1, adc = 0, 0
local seen, when = {}, {}
local function input(kind, i, v) local t, k = mcu_clocks(), kind << 8 | i; if seen[k] ~= v then put(3 | kind << 2 | i << 8 | v << 16, when[k] or 0, t); seen[k] = v end; when[k] = t end
taps[#taps + 1] = mcu:install_write_tap(1, 1, "p1", function(o, d) port1 = d end)
taps[#taps + 1] = mcu:install_write_tap(14, 14, "ad", function(o, d) adc = d & 15 end)
taps[#taps + 1] = mcu:install_read_tap(3, 3, "in", function(o, d) input(1, port1 >> 5, d) end)
taps[#taps + 1] = mcu:install_read_tap(15, 15, "an", function(o, d) input(2, adc, d) end)
sub = emu.add_machine_frame_notifier(function()
    frame = frame + 1
    put(3 | frame << 8, clocks() & 0xffffffff, 0)
    if play then play(frame) end
    if frame == END then taps = nil; f:close(); print("REF_OK " .. n); m:exit() end
end)
