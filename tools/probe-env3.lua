local function out(...)
    local parts = {}
    for i = 1, select("#", ...) do parts[#parts + 1] = tostring(select(i, ...)) end
    print(table.concat(parts, " | "))
end

local g = getgenv()
local f = getfenv()
local f0 = getfenv(0)
out("genv", tostring(g), "fenv", tostring(f), "fenv0", tostring(f0), "G", tostring(_G))
out("info getgenv", debug.info(getgenv, "s"), debug.info(getgenv, "n"))
out("info getfenv", debug.info(getfenv, "s"), debug.info(getfenv, "n"))
out("isexec getgenv", isexecutorclosure(getgenv))
out("isexec getfenv", isexecutorclosure(getfenv))
out("fenv==fenv0", f == f0)
local gg = getfenv(getgenv)
out("getfenv(g)==f", gg == f, "==f0", gg == f0, "==g", gg == g, "val", tostring(gg))
local gf = getfenv(getfenv)
out("getfenv(getfenv)==f", gf == f, "==f0", gf == f0, "==g", gf == g, "val", tostring(gf))
local g1 = getfenv(1)
out("getfenv(1)==f", g1 == f, "==f0", g1 == f0, "==g", g1 == g, "val", tostring(g1))
out("getfenv(0)==f0", getfenv(0) == f0)
local mf = getmetatable(f)
local mf0 = getmetatable(f0)
local mg = getmetatable(g)
out("mf idx G", mf and mf.__index == _G, "mf idx f0", mf and mf.__index == f0, "mf idx g", mf and mf.__index == g)
out("mf0 idx G", mf0 and mf0.__index == _G, "mf0 idx f", mf0 and mf0.__index == f, "mf0 idx g", mf0 and mf0.__index == g)
out("mg idx G", mg and mg.__index == _G, "mg idx f", mg and mg.__index == f, "mg idx f0", mg and mg.__index == f0)
out("rawget f getgenv", rawget(f, "getgenv") ~= nil, "rawget g getgenv", rawget(g, "getgenv") ~= nil)
g.kingvonisud = 123
out("after g set, f read", f.kingvonisud, "g read", g.kingvonisud)
f.kingvonisud = nil
out("after f clear, g read", g.kingvonisud, "f read", f.kingvonisud)
out("ENV3_DONE")
