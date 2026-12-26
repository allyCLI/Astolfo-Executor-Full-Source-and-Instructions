-- Globals + bytecode probe: reports the raw header bytes and getgenv identity.
local function header(name, bc)
    if type(bc) ~= "string" then
        print(name .. " type=" .. type(bc))
        return
    end
    local a, b, c, d = string.byte(bc, 1, 4)
    print(string.format("%s len=%d header=%d,%d,%d,%d", name, #bc, a, b, c, d))
end

local players = game:GetService("Players")
local sounds = players.LocalPlayer and players.LocalPlayer.PlayerScripts:FindFirstChild("RbxCharacterSounds")
print("sounds=" .. tostring(sounds) .. " class=" .. tostring(sounds and sounds.ClassName))
if sounds then
    local bc = getscriptbytecode(sounds)
    header("sounds", bc)
    if type(bc) == "string" then
        print("sounds terminate=" .. tostring(string.find(bc, "terminate", 1, true) ~= nil))
    end
end

local holder = workspace:FindFirstChild("replicatesigmal")
print("replicatesigmal=" .. tostring(holder))
if holder then
    local s = holder:FindFirstChild("Script")
    print("script=" .. tostring(s) .. " class=" .. tostring(s and s.ClassName))
    local bc = s and getscriptbytecode(s)
    header("script", bc)
    if type(bc) == "string" then
        print("script TriggerEnded=" .. tostring(string.find(bc, "TriggerEnded", 1, true) ~= nil))
    end
end

local g1 = getgenv()
local g2 = getgenv()
print("genv same=" .. tostring(g1 == g2) .. " type=" .. type(g1))
print("genv vs fenv same=" .. tostring(getfenv() == g1))
g1.__astolfo_probe = 4242
print("genv sees=" .. tostring(g1.__astolfo_probe))
print("fenv index sees=" .. tostring(__astolfo_probe))
local fe = getfenv()
print("rawget fenv=" .. tostring(rawget(fe, "__astolfo_probe")))
print("getfenv(getgenv)==getfenv()=" .. tostring(getfenv(getgenv) == getfenv()))

local chunk = loadstring("return __astolfo_probe")
local ok, value = pcall(chunk)
print("loadstring sees=" .. tostring(ok) .. "," .. tostring(value))
g1.__astolfo_probe = nil
print("PROBE_GLOBALS_DONE")
