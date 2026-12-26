-- Instrumentation v2: observe what the suite's environment actually sees.
pcall(function() writefile("instr2.txt", "") end)
local function log(s)
    pcall(function() appendfile("instr2.txt", tostring(s) .. "\n") end)
end
local G = getgenv()
log(string.format("G=%s fenv=%s same=%s _G=%s", tostring(G), tostring(getfenv()), tostring(G == getfenv()), tostring(_G)))
log("S.string==string " .. tostring(G.string == string))

-- Wrap string.byte without mutating the (possibly read-only) library.
local oldString = G.string
local newString = {}
for k, v in pairs(oldString) do newString[k] = v end
local oldByte = oldString.byte
newString.byte = function(s, i, j)
    local b1, b2 = oldByte(s, i, j)
    if type(s) == "string" and #s > 400 and i == 1 and j == 2 then
        log(string.format("BYTE len=%d hdr=%s,%s again=%s,%s type=%s", #s, tostring(b1), tostring(b2), tostring(oldByte(s, 1, 2)), type(s)))
    end
    return b1, b2
end
G.string = newString

local oldDebug = G.debug
local newDebug = {}
for k, v in pairs(oldDebug) do newDebug[k] = v end
local oldGetproto = oldDebug.getproto
newDebug.getproto = function(f, idx, act)
    local ok, r = pcall(oldGetproto, f, idx, act)
    local desc
    if type(r) == "table" then desc = "table#" .. tostring(#r) else desc = tostring(r) end
    log(string.format("GP idx=%s act=%s ok=%s rtype=%s r=%s", tostring(idx), tostring(act), tostring(ok), type(r), desc))
    if not ok then error(r, 0) end
    return r
end
local oldInfo = oldDebug.info
newDebug.info = function(t, opt)
    local ok, r1, r2 = pcall(oldInfo, t, opt)
    if opt == "n" or opt == "s" or opt == "l" or opt == "a" then
        log(string.format("INFO opt=%s ok=%s r1=%s r2=%s", tostring(opt), tostring(ok), tostring(r1), tostring(r2)))
    end
    if not ok then error(r1, 0) end
    return r1, r2
end
G.debug = newDebug
log("WRAPPER READY")
-- Astolfo: official sUNC runner.
-- Output is mirrored through LogService into sunc-console.txt so the host can
-- stream it; print/warn are never replaced, which keeps native closures native.
--
-- The pass/fail marks are built from bytes instead of literals so the script
-- stays pure ASCII: older Windows PowerShell reads BOM-less files as ANSI and
-- would otherwise mangle the emoji before they reach the client.

local CONSOLE_FILE = "sunc-console.txt"
local DONE_FILE = "sunc-done.txt"
local RESULT_FILE = "sunc-result.txt"

pcall(function() writefile(CONSOLE_FILE, "") end)
pcall(function() delfile(DONE_FILE) end)
pcall(function() delfile(RESULT_FILE) end)

local PASS_MARK = string.char(0xE2, 0x9C, 0x85) -- U+2705
local FAIL_MARK = string.char(0xE2, 0x9D, 0x8C) -- U+274C

-- Every log line is kept in memory. The official result list prints one
-- "<pass> name" / "<fail> name" entry per tested function; detail lines
-- ("<fail> name message") never match the exact shape, so each function is
-- counted once even though failures are printed twice.
local log = {}

local connection = game:GetService("LogService").MessageOut:Connect(function(message, messageType)
    local text = "[" .. tostring(messageType) .. "] " .. tostring(message)
    log[#log + 1] = text
    pcall(function() appendfile(CONSOLE_FILE, text .. "\n") end)
end)

local function stripPrefix(line)
    if line:sub(1, 1) == "[" then
        local close = line:find("] ", 1, true)
        if close then
            return line:sub(close + 2)
        end
    end
    return line
end

local function tally(lines)
    local passed = 0
    local failed = {}
    local failedSeen = {}
    for _, text in ipairs(lines) do
        local plain = stripPrefix(text)
        local mark
        local rest
        if plain:sub(1, #PASS_MARK) == PASS_MARK then
            mark, rest = "pass", plain:sub(#PASS_MARK + 1)
        elseif plain:sub(1, #FAIL_MARK) == FAIL_MARK then
            mark, rest = "fail", plain:sub(#FAIL_MARK + 1)
        end
        if mark then
            local name = rest:match("^%s*([%w%._%-]+)%s*$")
            if name then
                if mark == "pass" then
                    passed = passed + 1
                elseif not failedSeen[name] then
                    failedSeen[name] = true
                    failed[#failed + 1] = name
                end
            end
        end
    end
    return passed, failed
end

-- sUNC inspects the test place's scripts, so the game must be fully loaded
-- before the run starts. Without this the whole suite can finish silently.
if not game:IsLoaded() then
    game.Loaded:Wait()
end
task.wait(1.5)

if game.PlaceId ~= 90441122676618 then
    local warning = "sUNC needs the official test place (90441122676618); this place is " .. tostring(game.PlaceId)
    log[#log + 1] = warning
    pcall(function() appendfile(CONSOLE_FILE, warning .. "\n") end)
end

getgenv().sUNCDebug = {
    ["printcheckpoints"] = false,
    ["delaybetweentests"] = 0,
    ["printtesttimetaken"] = false,
}

local ok, err = pcall(function()
    local source = game:HttpGet("https://script.sunc.su/")
    local chunk, compileError = loadstring(source)
    if not chunk then
        error("loadstring failed: " .. tostring(compileError))
    end
    chunk()
end)

pcall(function() connection:Disconnect() end)

local passed, failed = tally(log)

local summary = string.format("sUNC: %d passed, %d failed", passed, #failed)
if #failed > 0 then
    summary = summary .. "\nFAILED: " .. table.concat(failed, ", ")
end

pcall(function() print(summary) end)

local result = summary .. "\n\n" .. table.concat(log, "\n")
if not ok then
    result = "ERR " .. tostring(err) .. "\n" .. result
end

pcall(function() writefile(RESULT_FILE, result) end)
pcall(function() writefile(DONE_FILE, ok and "OK" or ("ERR " .. tostring(err))) end)
