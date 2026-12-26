-- Environment chain probe: where getfenv(0), getfenv() and getgenv() point.
local function chain(name, t)
    local seen = {}
    for i = 1, 5 do
        if type(t) ~= "table" then
            print(name .. " ended at " .. tostring(t))
            return
        end
        if seen[t] then
            print(name .. " cycle at level " .. i)
            return
        end
        seen[t] = true
        local mt = getmetatable(t)
        if not mt then
            print(name .. " level" .. i .. " t=" .. tostring(t) .. " mt=nil")
            return
        end
        local idx = rawget(mt, "__index")
        print(name .. " level" .. i .. " t=" .. tostring(t) .. " idx=" .. type(idx) .. ":" .. tostring(idx))
        t = idx
    end
end

chain("fenv0", getfenv(0))
chain("fenv", getfenv())
chain("genv", getgenv())

local g = getgenv()
g.__chain_probe = 515
print("genv sees=" .. tostring(g.__chain_probe))
print("fenv sees=" .. tostring(getfenv().__chain_probe))
print("fenv0 sees=" .. tostring(getfenv(0).__chain_probe))
print("plain sees=" .. tostring(__chain_probe))
g.__chain_probe = nil
print("PROBE_CHAIN_DONE")
