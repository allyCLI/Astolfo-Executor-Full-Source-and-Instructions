-- Reproduces the sUNC getscriptbytecode checks verbatim and prints raw values.
local function hasBytecodeHeader(bytecode)
    local version, typesVersion = string.byte(bytecode, 1, 2)
    print(string.format("  header: type=%s len=%s v1=%s v2=%s", type(bytecode), tostring(bytecode and #bytecode), tostring(version), tostring(typesVersion)))
    if not version or version < 3 or version > 31 then
        return false
    end
    if version >= 4 then
        return typesVersion ~= nil and typesVersion >= 1 and typesVersion <= 31
    end
    return true
end

local sounds = game:GetService("Players").LocalPlayer.PlayerScripts.RbxCharacterSounds
print("sounds=" .. tostring(sounds))
local bc = getscriptbytecode(sounds)
print("checks: byte1=" .. tostring(hasBytecodeHeader(bc)) .. " terminate=" .. tostring(bc and string.find(bc, "terminate") ~= nil))

for i = 1, 2 do
    local s = workspace.replicatesigmal.Script
    local b = getscriptbytecode(s)
    print("script pass " .. i .. ": header=" .. tostring(hasBytecodeHeader(b)) .. " TriggerEnded=" .. tostring(b and string.find(b, "TriggerEnded") ~= nil) .. " bad=" .. tostring(b and string.find(b, "TriggerEndedP") ~= nil))
end

local container = game:GetService("ReplicatedStorage")["would_you_be_a_bop_if_you_were_a_girl?"]
print("container=" .. tostring(container))
if container then
    local child = container["yes? Interesting..."]
    print("child=" .. tostring(child))
    local cb = child and getscriptbytecode(child)
    print("chill: header=" .. tostring(hasBytecodeHeader(cb)) .. " IWantToChill=" .. tostring(cb and string.find(cb, "IWantToChill") ~= nil) .. " bad1=" .. tostring(cb and string.find(cb, "IWantToChillW") ~= nil) .. " bad2=" .. tostring(cb and string.find(cb, "IWantToChill ") ~= nil))
end
print("PROBE_BC_DONE")
