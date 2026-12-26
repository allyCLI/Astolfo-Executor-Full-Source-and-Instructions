local path = "si-probe.lua"
print("SI | saveinstance exists", tostring(type(saveinstance)), tostring(saveinstance))
local ok, res = pcall(saveinstance, path)
print("SI | call ok", tostring(ok), "res", tostring(res))
local exists = false
if isfile then
    local okf, f = pcall(isfile, path)
    exists = okf and f == true
    print("SI | isfile", tostring(okf), tostring(f))
end
if exists then
    local okr, content = pcall(readfile, path)
    print("SI | read ok", tostring(okr), "len", okr and #content or -1)
    if okr then
        print("SI | head", string.format("%q", content:sub(1, 320)))
        print("SI | tail", string.format("%q", content:sub(-160)))
    end
end
print("SI | done")
