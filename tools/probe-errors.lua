-- Error-path probe: every call below is expected to raise a Lua error.
-- The point is that the error must be catchable by pcall and must not
-- terminate the client. Prints one line per check and a final marker.
local results = {}

local function check(name, fn)
    local ok, err = pcall(fn)
    results[#results + 1] = string.format("%s ok=%s err=%s", name, tostring(ok), tostring(err))
end

check("decompile_type", function() return decompile(123) end)
check("hookfunction_type", function() return hookfunction(1, 2) end)
check("hookmetamethod_type", function() return hookmetamethod(1, 2, 3) end)
check("getrawmetatable_nil", function() return getrawmetatable(nil) end)
check("setreadonly_type", function() return setreadonly(1, true) end)
check("cloneref_nil", function() return cloneref(nil) end)
check("plain_error", function() error("plain client error") end)
check("nested_pcall", function()
    local ok = pcall(function() error("nested") end)
    assert(ok == false, "nested pcall did not catch")
end)

for _, line in ipairs(results) do
    print(line)
end
print("PROBE_ERRORS_DONE")
