-- Is getgenv() stable across threads/coroutines?
local g = getgenv()
local f = getfenv()
print("chunk genv=" .. tostring(g) .. " fenv=" .. tostring(f) .. " same=" .. tostring(g == f))

task.spawn(function()
    print("task genv same=" .. tostring(getgenv() == g) .. " genv=" .. tostring(getgenv()) .. " fenv=" .. tostring(getfenv()))
end)

task.defer(function()
    print("defer genv same=" .. tostring(getgenv() == g))
end)

local co = coroutine.create(function()
    print("coro genv same=" .. tostring(getgenv() == g) .. " fenv=" .. tostring(getfenv()))
end)
coroutine.resume(co)

local ok, err = pcall(function()
    print("pcall genv same=" .. tostring(getgenv() == g))
end)
print("pcall ok=" .. tostring(ok))

print("genv vs fenv(0): " .. tostring(getgenv() == getfenv(0)))
print("fenv vs fenv(0): " .. tostring(getfenv() == getfenv(0)))
print("_G vs genv: " .. tostring(_G == getgenv()))
print("fenv of getgenv: " .. tostring(getfenv(getgenv)) .. " sameAsFenv=" .. tostring(getfenv(getgenv) == getfenv()))

task.wait(0.3)
print("after wait genv same=" .. tostring(getgenv() == g) .. " fenv=" .. tostring(getfenv()))
print("PROBE_STABLE_DONE")
