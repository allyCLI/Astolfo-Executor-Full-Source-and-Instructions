-- Decompile probe: find a real script in the place and decompile it.
-- Prints size and the first lines so we can tell real source from a stub.
local target, targetClass

local function scan(root)
    for _, obj in ipairs(root:GetDescendants()) do
        local ok, cls = pcall(function() return obj.ClassName end)
        if ok and (cls == "LocalScript" or cls == "Script" or cls == "ModuleScript") then
            target = obj
            targetClass = cls
            return true
        end
    end
    return false
end

local okScan, errScan = pcall(scan, game)
print("scan ok=" .. tostring(okScan) .. " err=" .. tostring(errScan))

if not target then
    print("no script found in this place")
    return
end

print("target=" .. target:GetFullName() .. " class=" .. targetClass)
local started = os.clock()
local ok, result = pcall(decompile, target)
local elapsed = os.clock() - started
print(string.format("decompile ok=%s elapsed=%.2fs", tostring(ok), elapsed))
if not ok then
    print("error=" .. tostring(result))
    return
end
print("length=" .. tostring(#result))
local shown = 0
for line in result:gmatch("[^\n]*") do
    print("| " .. line)
    shown = shown + 1
    if shown >= 12 then
        break
    end
end
print("PROBE_DECOMPILE_DONE")
