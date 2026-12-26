local outer = getfenv()
local mid = loadstring("return getfenv()")()
print("outer==mid", tostring(outer == mid))
print("mid.string==string", tostring(mid.string == string))
print("mid.string.byte==string.byte", tostring(mid.string.byte == string.byte))

local canSeeGlobal = rawget(mid, "string")
print("mid raw string", tostring(canSeeGlobal))

print("--- direct")
local script = game:GetService("Players").LocalPlayer.PlayerScripts.RbxCharacterSounds
local b = getscriptbytecode(script)
print("bytecode", type(b), b and #b or -1, string.byte(b, 1, 2))
print("via mid.string", mid.string.byte(b, 1, 2))
print("via getfenv().string", getfenv().string.byte(b, 1, 2))

for depth = 1, 4 do
    local parts = {}
    for i = 1, depth do
        parts[#parts + 1] = "local e" .. i .. " = getfenv()"
    end
    local tail = "return function() local env = e" .. depth .. "; local v,t = env.string.byte(bytecode, 1, 2); return v,t,env.string==string,env.string.byte==string.byte,getfenv(env.string.byte)==getfenv() end"
    local src = table.concat(parts, "\n") .. "\n" .. tail
    local fn = loadstring(src)
    if fn then
        local f = fn()
        local v, t, eq, beq, feq = f()
        print("depth", depth, "v", v, "t", t, "eqGlobal", eq, "byteEqGlobal", beq, "fenvEq", feq)
    else
        print("depth", depth, "compile fail", fn)
    end
end