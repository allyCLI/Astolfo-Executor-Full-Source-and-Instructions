local function out(...)
    local parts = {}
    for i = 1, select("#", ...) do
        parts[#parts + 1] = tostring(select(i, ...))
    end
    print(table.concat(parts, " | "))
end

local gs = game:GetService("Players").LocalPlayer.PlayerScripts
local rb = gs.RbxCharacterSounds
out("RB class", rb.ClassName, rb:GetFullName())

local f = getscriptclosure(rb)
out("GSC", type(f), f and debug.info(f, "n"), f and debug.info(f, "s"), f and debug.info(f, "l"))
if type(f) == "function" then
    local inactive = debug.getproto(f, 1, false)
    out("INACTIVE", type(inactive), inactive and debug.info(inactive, "n"), inactive and debug.info(inactive, "s"), inactive and debug.info(inactive, "l"))
    local active = debug.getproto(f, 1, true)
    out("ACTIVE", type(active), type(active) == "table" and #active or -1)
    if type(active) == "table" and active[1] then
        out("ACTIVE1", debug.info(active[1], "n"), debug.info(active[1], "s"), debug.info(active[1], "l"))
        out("ACTIVE1 call", pcall(active[1]))
    end
    if type(inactive) == "function" then
        out("INACTIVE call", pcall(inactive))
    end
end

-- inactive proto info from a live function, as the suite does
local target
for _, value in pairs(getgc()) do
    if type(value) == "function" and debug.info(value, "n") == "forgives_flushed" then
        target = value
        break
    end
end
out("TARGET", type(target), target and debug.info(target, "s"), target and debug.info(target, "l"))
if target then
    local tp = debug.getproto(target, 1)
    out("TPROTO", type(tp), tp and debug.info(tp, "n"), tp and debug.info(tp, "s"), tp and debug.info(tp, "l"), tp and select(2, debug.info(tp, "a")))
    if tp then out("TPROTO call", pcall(tp)) end
    local ta = debug.getproto(target, 1, true)
    out("TACTIVE", type(ta), type(ta) == "table" and #ta or -1)
    if type(ta) == "table" and ta[1] then
        out("TACTIVE1", debug.info(ta[1], "n"), debug.info(ta[1], "s"), debug.info(ta[1], "l"))
    end
end

-- bytecode header, exactly through this chunk's environment
local env = getfenv()
local bc = env.getscriptbytecode(rb)
out("BC", type(bc), type(bc) == "string" and #bc or -1)
if type(bc) == "string" then
    out("BC header", env.string.byte(bc, 1, 4))
    out("BC finds", env.string.find(bc, "terminate") ~= nil, env.string.find(bc, "TriggerEnded") ~= nil)
end
out("PROBE_GP_DONE")
