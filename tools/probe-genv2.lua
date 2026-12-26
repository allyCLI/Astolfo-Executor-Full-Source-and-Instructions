-- Identity probe for getgenv / getfenv.
local function show(name, value)
    print(name .. "=" .. type(value) .. ":" .. tostring(value))
end

show("genv", getgenv())
show("fenv", getfenv())
show("fenv0", getfenv(0))
show("G", _G)
show("genv_mt", getmetatable(getgenv()))
show("fenv_mt", getmetatable(getfenv()))

print("genv==fenv " .. tostring(getgenv() == getfenv()))
print("genv==fenv0 " .. tostring(getgenv() == getfenv(0)))
print("G==fenv " .. tostring(_G == getfenv()))
print("G==genv " .. tostring(_G == getgenv()))

show("fenv_of_genv", getfenv(getgenv))
show("fenv_of_show", getfenv(show))
print("fenv_of_genv==fenv " .. tostring(getfenv(getgenv) == getfenv()))
print("fenv_of_genv==fenv0 " .. tostring(getfenv(getgenv) == getfenv(0)))
print("fenv_of_genv==genv " .. tostring(getfenv(getgenv) == getgenv()))

local ev = getgenv()
rawset(ev, "__raw_probe", 77)
print("rawget fenv raw probe=" .. tostring(rawget(getfenv(), "__raw_probe")))
print("rawget genv raw probe=" .. tostring(rawget(getgenv(), "__raw_probe")))
print("plain read=" .. tostring(__raw_probe))
rawset(ev, "__raw_probe", nil)
print("PROBE_GENV2_DONE")
