local src = readfile("sunc-probe.lua")
local chunk, err = loadstring(src)
print("compile-ok:", chunk ~= nil)
print("compile-err:", tostring(err))
local ln = tonumber(string.match(tostring(err), ":(%d+):"))
if ln then
    local lines = string.split(src, "\n")
    print("line", ln, "=>", tostring(lines[ln]))
    for i = math.max(1, ln - 2), math.min(#lines, ln + 2) do
        print(i, lines[i])
    end
end