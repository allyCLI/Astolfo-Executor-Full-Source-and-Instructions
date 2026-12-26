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

local real = func()
local active = debug.getproto(func, 1, true)
out("ACTIVE", type(active), type(active) == "table" and #active or -1)
if type(active) == "table" then
    for i = 1, #active do
        out("A" .. i, tostring(active[i]), active[i] == real, debug.info(active[i], "n"), debug.info(active[i], "l"))
    end
end
out("REAL", tostring(real), debug.info(real, "n"), debug.info(real, "l"))
out("MATCH", type(active) == "table" and active[1] == real)

-- how many live closures share this proto, and where does real sit in getgc?
local gc = getgc(true)
local n = 0
local idx = nil
for i = 1, #gc do
    local v = gc[i]
    if type(v) == "function" then
        local ok, nm = pcall(debug.info, v, "n")
        if ok and nm == "proto" then
            n = n + 1
            if v == real then idx = i end
            out("CAND", i, tostring(v), v == real, debug.info(v, "l"))
        end
    end
end
out("CANDCOUNT", n, "realidx", tostring(idx), "gclen", #gc)

-- run the exact api-probe sequence again in isolation
local real2 = func()
local lol = debug.getproto(func, 1, true)[1]
out("SEQ", real2 == lol, tostring(real2), tostring(lol))
out("PROBE_DONE")
