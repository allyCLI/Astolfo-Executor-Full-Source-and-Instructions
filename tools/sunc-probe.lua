-- Diagnostic copy of the official sUNC runner.
-- Wraps the runner environment's own getscriptbytecode/debug tables (the suite
-- snapshots them from getfenv(), so editing getgenv() never reaches it) and
-- records every call plus a traceback when the call fails.
local CONSOLE_FILE = "sunc-console.txt"
local DONE_FILE = "sunc-done.txt"
local RESULT_FILE = "sunc-result.txt"
local WARN_FILE = "warn-detail.txt"
local GSB_FILE = "gsb-detail.txt"
local DBG_FILE = "dbg-detail.txt"

pcall(function() writefile(CONSOLE_FILE, "") end)
pcall(function() writefile(WARN_FILE, "") end)
pcall(function() writefile(GSB_FILE, "") end)
pcall(function() writefile(DBG_FILE, "") end)
pcall(function() delfile(DONE_FILE) end)
pcall(function() delfile(RESULT_FILE) end)

local PASS_MARK = string.char(0xE2, 0x9C, 0x85)
local FAIL_MARK = string.char(0xE2, 0x9D, 0x8C)

local log = {}
local connection = game:GetService("LogService").MessageOut:Connect(function(message, messageType)
    local text = "[" .. tostring(messageType) .. "] " .. tostring(message)
    log[#log + 1] = text
    pcall(function() appendfile(CONSOLE_FILE, text .. "\n") end)
end)

local function stripPrefix(line)
    if line:sub(1, 1) == "[" then
        local close = line:find("] ", 1, true)
        if close then return line:sub(close + 2) end
    end
    return line
end

local function tally(lines)
    local passed = 0
    local failed, failedSeen = {}, {}
    for _, text in ipairs(lines) do
        local plain = stripPrefix(text)
        local mark, rest
        if plain:sub(1, #PASS_MARK) == PASS_MARK then
            mark, rest = "pass", plain:sub(#PASS_MARK + 1)
        elseif plain:sub(1, #FAIL_MARK) == FAIL_MARK then
            mark, rest = "fail", plain:sub(#FAIL_MARK + 1)
        end
        if mark then
            local name = rest:match("^%s*([%w%._%-]+)%s*$")
            if name then
                if mark == "pass" then passed = passed + 1
                elseif not failedSeen[name] then failedSeen[name] = true; failed[#failed + 1] = name end
            end
        end
    end
    return passed, failed
end

if not game:IsLoaded() then game.Loaded:Wait() end
task.wait(1)

getgenv().sUNCDebug = {
    ["printcheckpoints"] = false,
    ["delaybetweentests"] = 0,
    ["printtesttimetaken"] = false,
}

-- Runner environment table the suite will receive as `environment`.
local suiteEnv = getfenv()
getgenv().__sunc_env = suiteEnv

local function jlog(file, text)
    pcall(function() appendfile(file, text .. "\n") end)
end

-- The warn hook is intentionally not installed: replacing warn changes
-- getfenv(warn) and makes the getrenv integrity check fail. LogService still
-- mirrors the runner's warnings into sunc-console.txt.
local function describe(x)
    if typeof(x) == "Instance" then
        local ok, n = pcall(function() return x:GetFullName() end)
        return (ok and n or "?") .. "[" .. x.ClassName .. "]"
    end
    return tostring(x)
end

-- The header check reads the first bytes of the bytecode with string.byte.
-- Hook it (C-level, so iscclosure/getfenv checks are unaffected) and record
-- every call that looks like a bytecode header read.
local rawByte = string.byte
local origByte = rawByte
local function byteHook(s, i, j)
    local r1, r2, r3, r4 = origByte(s, i, j)
    if type(s) == "string" and #s > 1000 and (i == nil or i <= 4) then
        jlog(GSB_FILE, string.format("str.byte len=%d i=%s j=%s -> %s,%s,%s,%s",
            #s, tostring(i), tostring(j), tostring(r1), tostring(r2), tostring(r3), tostring(r4)))
    end
    return r1, r2, r3, r4
end
local byteHooked = false
if type(hookfunction) == "function" then
    local okH, orig = pcall(hookfunction, string.byte, byteHook)
    if okH and type(orig) == "function" then
        origByte = orig
        byteHooked = true
    end
end
if not byteHooked then
    string.byte = byteHook
end
jlog(GSB_FILE, "byteHook installed=" .. tostring(byteHooked))

local rawGsb = suiteEnv.getscriptbytecode
local inspected = false
jlog(GSB_FILE, string.format("raw getscriptbytecode=%s sharedWithGenv=%s",
    tostring(rawGsb), tostring(rawGsb == getgenv().getscriptbytecode)))
suiteEnv.getscriptbytecode = function(x)
    local callerLine = debug.info(2, "l")
    local callerSrc = debug.info(2, "s")
    local callerFn = debug.info(2, "f")
    local ok, b = pcall(rawGsb, x)
    if not ok then
        jlog(GSB_FILE, string.format("CALL ERROR obj=%s src=%s:%s err=%s", describe(x), tostring(callerSrc), tostring(callerLine), tostring(b)))
        jlog(GSB_FILE, "TRACE " .. tostring(debug.traceback("", 2)))
        error(b, 0)
    end
    local a1, a2 = string.byte(b, 1, 2)
    local envInfo = "?"
    if type(callerFn) == "function" then
        local okEnv, env = pcall(getfenv, callerFn)
        if okEnv and type(env) == "table" then
            local es = env.string
            local v, t = "?", "?"
            local desc = "nil"
            if type(es) == "table" and type(es.byte) == "function" then
                local okB, r1, r2 = pcall(es.byte, b, 1, 2)
                if okB then v, t = r1, r2 else v, t = "ERR", tostring(r1) end
                desc = string.format("tbl byteEqGlobal=%s hdr=%s,%s", tostring(es.byte == string.byte), tostring(v), tostring(t))
            else
                desc = "type=" .. type(es)
            end
            envInfo = string.format("callerEnv[%s] eqProbeEnv=%s envString[%s]", desc, tostring(env == suiteEnv), es == string and "globalString" or tostring(es))
        else
            envInfo = "noenv " .. tostring(env)
        end
    end
    jlog(GSB_FILE, string.format("call obj=%s type=%s len=%s hdr=%s,%s src=%s:%s %s",
        describe(x), type(b), b and #b or -1, tostring(a1), tostring(a2),
        tostring(callerSrc), tostring(callerLine), envInfo))
    if type(b) == "string" then
        local v, tv = string.byte(b, 1, 2)
        local headerOk = v ~= nil and v >= 3 and v <= 31 and (v < 4 or (tv ~= nil and tv >= 1 and tv <= 31))
        jlog(GSB_FILE, string.format(
            "verdict header=%s v=%s tv=%s terminate=%s TriggerEnded=%s TriggerEndedP=%s IWantToChill=%s IWantToChillW=%s IWantToChillSp=%s",
            tostring(headerOk), tostring(v), tostring(tv),
            tostring(string.find(b, "terminate", 1, true) ~= nil),
            tostring(string.find(b, "TriggerEnded", 1, true) ~= nil),
            tostring(string.find(b, "TriggerEndedP", 1, true) ~= nil),
            tostring(string.find(b, "IWantToChill", 1, true) ~= nil),
            tostring(string.find(b, "IWantToChillW", 1, true) ~= nil),
            tostring(string.find(b, "IWantToChill ", 1, true) ~= nil)))
    end
    if type(callerFn) == "function" then
        local okI, src, line, name, nups = pcall(debug.info, callerFn, "slnu")
        if okI then
            jlog(GSB_FILE, string.format("caller info src=%s line=%s name=%s nups=%s",
                tostring(src), tostring(line), tostring(name), tostring(nups)))
        end
    end
    if not inspected and type(callerFn) == "function" then
        inspected = true
        local function dumpConsts(label, f)
            local out = {}
            for k = 1, 96 do
                local okk, c = pcall(debug.getconstant, f, k)
                if not okk then break end
                local t = type(c)
                if t == "string" then
                    if #c > 48 then c = "<" .. #c .. "b>" end
                elseif t ~= "number" and t ~= "boolean" then
                    c = "<" .. t .. ">"
                end
                out[#out + 1] = tostring(c)
            end
            jlog(GSB_FILE, label .. " [" .. table.concat(out, ",") .. "]")
        end
        dumpConsts("testConsts", callerFn)
        for i = 1, 40 do
            local okU, uval = pcall(debug.getupvalue, callerFn, i)
            if not okU then break end
            if uval == nil then break end
            local line = "upv " .. i .. " " .. type(uval)
            if type(uval) == "function" then
                local src = select(2, pcall(debug.info, uval, "s"))
                local lineNo = select(2, pcall(debug.info, uval, "l"))
                line = line .. " " .. tostring(src) .. ":" .. tostring(lineNo)
                local nums, has31, has3 = {}, false, false
                for k = 1, 96 do
                    local okk, c = pcall(debug.getconstant, uval, k)
                    if not okk then break end
                    if type(c) == "number" then
                        nums[#nums + 1] = c
                        if c == 31 then has31 = true end
                        if c == 3 then has3 = true end
                    end
                end
                line = line .. " nums={" .. table.concat(nums, ",") .. "}"
                if has31 and has3 then
                    local okc, r = pcall(uval, b)
                    line = line .. " call=" .. tostring(okc) .. ":" .. tostring(r)
                end
            elseif type(uval) == "string" then
                line = line .. " len=" .. #uval
            else
                line = line .. " v=" .. tostring(uval):sub(1, 40)
            end
            jlog(GSB_FILE, line)
        end
    end
    return b
end

-- Proxy the runner's debug table so getupvalue/getstack errors record their
-- caller instead of surfacing as an opaque "index out of range".
local rawDebug = suiteEnv.debug
local debugProxy = setmetatable({}, { __index = rawDebug })
local rawGetupvalue = rawDebug.getupvalue
debugProxy.getupvalue = function(f, i)
    local ok, res = pcall(rawGetupvalue, f, i)
    if not ok then
        local info = ""
        if type(f) == "function" then
            local n = 0
            for k = 1, 32 do
                local okn, name = pcall(rawDebug.getupvalue, f, k)
                if not okn then n = k - 1; break end
                if name == nil then n = k - 1; break end
            end
            info = " upvalues=" .. tostring(n)
        end
        jlog(DBG_FILE, string.format("GETUPVALUE ERROR idx=%s type=%s%s err=%s src=%s:%s",
            tostring(i), type(f), info, tostring(res),
            tostring(debug.info(2, "s")), tostring(debug.info(2, "l"))))
        jlog(DBG_FILE, "TRACE " .. tostring(debug.traceback("", 2)))
        error(res, 0)
    end
    return res
end
suiteEnv.debug = debugProxy

local ok, err = pcall(function()
    local source = game:HttpGet("https://script.sunc.su/")
    local chunk, compileError = loadstring(source)
    if not chunk then error("loadstring failed: " .. tostring(compileError)) end
    chunk()
end)

pcall(function() connection:Disconnect() end)

local passed, failed = tally(log)
local summary = string.format("sUNC: %d passed, %d failed", passed, #failed)
if #failed > 0 then summary = summary .. "\nFAILED: " .. table.concat(failed, ", ") end
pcall(function() print(summary) end)

local result = summary .. "\n\n" .. table.concat(log, "\n")
if not ok then result = "ERR " .. tostring(err) .. "\n" .. result end
pcall(function() writefile(RESULT_FILE, result) end)
pcall(function() writefile(DONE_FILE, ok and "OK" or ("ERR " .. tostring(err))) end)
