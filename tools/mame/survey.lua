-- Main CPU load and device traffic a frame, for every hng64 set. tools/survey.py runs it and tools/survey_report.py reads it.
-- CORE_OUT, CORE_END (frames), CORE_PLAY=1 (coin, Start, then buttons), CORE_SNAP (a picture and a RAM dump every N frames)
local OUT, ENDF, PLAY = os.getenv("CORE_OUT"), tonumber(os.getenv("CORE_END")), os.getenv("CORE_PLAY") == "1"
local SNAP = tonumber(os.getenv("CORE_SNAP") or "1500")
local m = manager.machine
local cpu = m.devices[":maincpu"]
local sp, st = cpu.spaces["program"], cpu.state["CURPC"]
local REG = {
  {"sys",0x1f700000,0x1f7010ff},{"irqc",0x1f701100,0x1f70111f},{"dmac",0x1f701200,0x1f70127f},{"rtc",0x1f702100,0x1f70217f},
  {"nvram",0x1f800000,0x1f803fff},{"dp",0x1f808000,0x1f8087ff},{"spr",0x20000000,0x2000bfff},{"clr",0x2000d800,0x2000efff},
  {"sreg",0x20010000,0x20010013},{"vram",0x20100000,0x2017ffff},{"vreg",0x20190000,0x20190037},{"pal",0x20200000,0x20203fff},
  {"tc",0x20208000,0x2020805f},{"dl",0x20300000,0x203001ff},{"dlup",0x20300200,0x20300203},{"dlv",0x20300214,0x2030021b},
  {"fbc",0x30000000,0x3000002f},{"fb",0x30100000,0x3025ffff},{"sram",0x60000000,0x603fffff},{"scom",0x68000000,0x6800000f},
  {"com",0xc0000000,0xc0001007} }
local C, names, frame = {}, {}, 0
taps = {}
local ev = io.open(OUT .. "/events.txt", "w")
local scr = m.screens[":screen"]
for _, r in ipairs(REG) do
  local n = r[1]
  C[n.."_r"], C[n.."_w"], C[n.."_b"] = 0, 0, 0
  names[#names+1] = n.."_r"; names[#names+1] = n.."_w"; names[#names+1] = n.."_b"
  taps[#taps+1] = sp:install_read_tap(r[2], r[3], n.."r", function(o, d, k) C[n.."_r"] = C[n.."_r"] + 1 end)
  taps[#taps+1] = sp:install_write_tap(r[2], r[3], n.."w", function(o, d, k)
    C[n.."_w"] = C[n.."_w"] + 1
    local b = 0; for i = 0, 3 do if (k >> (8*i)) & 0xff ~= 0 then b = b + 1 end end
    C[n.."_b"] = C[n.."_b"] + b
    if n == "dlup" or n == "vreg" then ev:write(frame, " ", n, " ", string.format("%.4f", 1 - scr:time_until_vblank_start():as_double() * scr.refresh), " ", string.format("%x", o & 0xff), "\n") end
  end)
end
local csv = io.open(OUT .. "/iface.csv", "w"); csv:write("frame,", table.concat(names, ","), "\n")
local pcs = io.open(OUT .. "/pcs.txt", "w")
local buf = {}
co = coroutine.wrap(function() while true do emu.wait(1/6173); buf[#buf+1] = string.format("%x", st.value & 0xffffffff) end end)
local play = dofile(os.getenv("CORE_TOOLS") .. "/play.lua")
sub = emu.add_machine_frame_notifier(function()
  frame = frame + 1
  local r = {}; for i, n in ipairs(names) do r[i] = tostring(C[n]); C[n] = 0 end
  csv:write(frame, ",", table.concat(r, ","), "\n")
  pcs:write(frame, " ", table.concat(buf, " "), "\n"); buf = {}; ev:flush()
  if PLAY then play(frame) end
  if frame % SNAP == 0 then
    m.video:snapshot()
    local f = io.open(string.format("%s/ram_%d.bin", OUT, frame), "wb"); f:write(sp:read_range(0, 0xffffff, 8)); f:close()
  end
  if frame >= ENDF then csv:close(); pcs:close(); ev:close(); print("SURVEY_OK"); m:exit() end
end)
co()
