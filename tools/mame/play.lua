-- Scripted play from frame 1500: coin, Start, then random buttons. Returns a function to call once a frame.
local m = manager.machine
local function field(name) for _, p in pairs(m.ioport.ports) do local f = p.fields[name]; if f then return f end end end
local coin, start = field("Coin 1"), field("1 Player Start")
local btn = {}
for _, n in ipairs({"P1 Button 1","P1 Button 2","P1 Button 3","P1 Up","P1 Down","P1 Left","P1 Right"}) do btn[#btn+1] = {n, field(n)} end
local accel = field("Accelerator") or field("P1 Pedal 1")
local rng = 12345
local function rand(n) rng = (rng * 1103515245 + 12345) & 0x7fffffff; return (rng >> 8) % n end
return function(frame)
    if frame < 1500 then return end
    local q = (frame - 1500) % 900
    if coin then coin:set_value((q < 4 or (q >= 30 and q < 34)) and 1 or 0) end
    if start then start:set_value(((q >= 90 and q < 96) or (q >= 200 and q < 206)) and 1 or 0) end
    if frame % 8 == 0 then for _, b in ipairs(btn) do if b[2] then b[2]:set_value(rand(3) == 0 and 1 or 0) end end end
    if accel then accel:set_value(0xff) end
end
