local function out(...)
    local parts = {}
    for i = 1, select("#", ...) do parts[#parts + 1] = tostring(select(i, ...)) end
    print(table.concat(parts, " | "))
end

local function func()
    local function proto()
        return "hi"
    end
    return proto
end

local r1 = func()
local p1 = debug.getproto(func, 1, true)
out("P1", #p1, p1[1] == r1)

local r2 = func()
local p2 = debug.getproto(func, 1, true)
out("P2", #p2, p2[1] == r2, p2[2] == r1)

-- drop every reference to the first closure, then force full GC
p1 = nil
p2 = nil
r1 = nil
collectgarbage("collect")
collectgarbage("collect")

local p3 = debug.getproto(func, 1, true)
out("P3", #p3, p3[1] == r2, p3[2] == nil)
out("KEEP", tostring(r2))
out("GC_PROBE_DONE")
