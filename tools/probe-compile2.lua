local src = readfile("sunc-probe.lua")
local lines = string.split(src, "\n")

local function compile(text)
    local chunk, err = loadstring(text)
    return chunk ~= nil, tostring(err)
end

print("--- minimal snippets")
local snippets = {
    "game:IsLoaded()",
    "if not game:IsLoaded() then game.Loaded:Wait() end",
    "local connection = game:GetService(\"LogService\").MessageOut:Connect(function(a) end)",
    "local name = rest:match(\"^%s*([%w%._%-]+)%s*$\")",
    "jlog(GSB_FILE, string.format(\"call obj=%s src=%s:%s\", a, b, c))",
}
for i, s in ipairs(snippets) do
    local ok, err = compile(s)
    print(i, ok, err)
end

print("--- prefix scan")
local lastOk = 0
for n = 1, #lines do
    local ok, err = compile(table.concat(lines, "\n", 1, n))
    if not ok then
        print("first failing prefix ends at line", n)
        print("error:", err)
        for i = math.max(1, n - 3), n do print(i, lines[i]) end
        break
    end
    lastOk = n
end
print("last ok prefix", lastOk)