local function out(...)
    local parts = {}
    for i = 1, select("#", ...) do parts[#parts + 1] = tostring(select(i, ...)) end
    print("GSB | " .. table.concat(parts, " | "))
end

local function hasBytecodeHeader(bytecode)
    if type(bytecode) ~= "string" then return false, "not string" end
    local version, typesVersion = string.byte(bytecode, 1, 2)
    out("header bytes", version, typesVersion, "len", #bytecode)
    if not version or version < 3 or version > 31 then return false, "version" end
    if version >= 4 then
        return typesVersion ~= nil and typesVersion >= 1 and typesVersion <= 31, "types"
    end
    return true, "ok"
end

local pcallOk, err = pcall(function()
    local characterSounds = game:GetService("Players").LocalPlayer.PlayerScripts.RbxCharacterSounds
    out("characterSounds", tostring(characterSounds))
    local soundsBytecode = getscriptbytecode(characterSounds)
    local ok1, why1 = hasBytecodeHeader(soundsBytecode)
    out("sounds header", ok1, why1, "terminate", tostring(string.find(soundsBytecode, "terminate")))

    for i = 1, 2 do
        local script2 = workspace.replicatesigmal.Script
        local bytecode = getscriptbytecode(script2)
        local ok2, why2 = hasBytecodeHeader(bytecode)
        out("sig" .. i, ok2, why2, "TriggerEnded", tostring(string.find(bytecode, "TriggerEnded")),
            "TriggerEndedP", tostring(string.find(bytecode, "TriggerEndedP")))
    end

    local container = game:GetService("ReplicatedStorage")["would_you_be_a_bop_if_you_were_a_girl?"]
    out("container", tostring(container))
    local chillBytecode = getscriptbytecode(container["yes? Interesting..."])
    local ok3, why3 = hasBytecodeHeader(chillBytecode)
    out("chill", ok3, why3, "IWantToChill", tostring(string.find(chillBytecode, "IWantToChill")),
        "IWantToChillW", tostring(string.find(chillBytecode, "IWantToChillW")),
        "IWantToChill ", tostring(string.find(chillBytecode, "IWantToChill ")))
end)
out("pcall", pcallOk, tostring(err))
out("GSB_PROBE_DONE")
