-- Instrumentation: log raw getscriptbytecode / getscriptclosure results.
pcall(function() writefile("instr-bc.txt", "") end)
local pending = {}
local function flush(force)
    if #pending == 0 then return end
    if force or #pending >= 4 then
        local text = table.concat(pending, "\n") .. "\n"
        pending = {}
        pcall(function() appendfile("instr-bc.txt", text) end)
    end
end

local G = getgenv()
pending[#pending+1] = "IDENT genv=" .. tostring(G) .. " fenv=" .. tostring(getfenv()) .. " same=" .. tostring(G == getfenv()) .. " _G=" .. tostring(_G)

local oldBC = G.getscriptbytecode
G.getscriptbytecode = function(inst)
    local ok, r = pcall(oldBC, inst)
    local b1, b2, b3, b4
    if type(r) == "string" then b1, b2, b3, b4 = string.byte(r, 1, 4) end
    pending[#pending+1] = string.format("BC %s ok=%s type=%s len=%s hdr=%s,%s,%s,%s", tostring(inst), tostring(ok), type(r), type(r) == "string" and #r or "-", tostring(b1), tostring(b2), tostring(b3), tostring(b4))
    flush(false)
    if not ok then error(r, 0) end
    return r
end

local oldGSC = G.getscriptclosure
if type(oldGSC) == "function" then
    G.getscriptclosure = function(inst)
        local ok, r = pcall(oldGSC, inst)
        local info = "?"
        if type(r) == "function" then
            info = tostring(debug.info(r, "n")) .. "/" .. tostring(debug.info(r, "l")) .. "/" .. tostring(debug.info(r, "s"))
        end
        pending[#pending+1] = string.format("GSC %s ok=%s type=%s info=%s", tostring(inst), tostring(ok), type(r), info)
        flush(false)
        if not ok then error(r, 0) end
        return r
    end
end
flush(true)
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
