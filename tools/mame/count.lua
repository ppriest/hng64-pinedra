-- What a game reads from the CPU's Count register (its random numbers), with MAME's debugger: COUNT_PC is the instruction after the read, COUNT_REG the register.
-- MAME counts an instruction twice when one of its time slices ends there, so this cannot be worked out from the clocks in ref.bin.
local OUT, END = os.getenv("CORE_OUT"), tonumber(os.getenv("CORE_END"))
local play = os.getenv("CORE_PLAY") == "1" and dofile(os.getenv("CORE_TOOLS") .. "/play.lua")
local m, frame = manager.machine, 0
m.debugger:command(string.format('bpset 0x%s:maincpu,1,{printf "COUNT %%08X",%s&ffffffff; g}', os.getenv("COUNT_PC"), os.getenv("COUNT_REG")))
m.debugger.execution_state = "run"
sub = emu.add_machine_frame_notifier(function()
    frame = frame + 1
    if play then play(frame) end
    if frame == END then
        local f, l = assert(io.open(OUT .. "/count.bin", "wb")), m.debugger.consolelog
        for i = 0, #l do local v = (l[i] or ""):match("^COUNT (%x+)"); if v then f:write(string.pack("<I4", tonumber(v, 16) & 0xffffffff)) end end
        f:close(); m:exit()
    end
end)
