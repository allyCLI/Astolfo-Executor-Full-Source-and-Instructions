-- Astolfo: UNC (Vyperia) runner.
-- Console output is mirrored through LogService into unc-console.txt; the
-- structured report is written to unc-report.json and summarised in
-- unc-result.txt so the host can show the score.

local CONSOLE_FILE = "unc-console.txt"
local DONE_FILE = "unc-done.txt"
local RESULT_FILE = "unc-result.txt"
local REPORT_FILE = "unc-report.json"

pcall(function() writefile(CONSOLE_FILE, "") end)
pcall(function() delfile(DONE_FILE) end)
pcall(function() delfile(RESULT_FILE) end)
pcall(function() delfile(REPORT_FILE) end)

local connection = game:GetService("LogService").MessageOut:Connect(function(message, messageType)
    pcall(function()
        appendfile(CONSOLE_FILE, "[" .. tostring(messageType) .. "] " .. tostring(message) .. "\n")
    end)
end)

-- The suite reads instances from the place, so wait until it is fully loaded
-- or the whole run can finish before the first script exists.
if not game:IsLoaded() then
    game.Loaded:Wait()
end
task.wait(1.5)

local ok, err = pcall(function()
    local source = game:HttpGet("https://gitlab.com/ltseverydayyou/uuuuuuu/-/raw/main/UNC%20test")
    local chunk, compileError = loadstring(source)
    if not chunk then
        error("loadstring failed: " .. tostring(compileError))
    end
    chunk()
end)

pcall(function() connection:Disconnect() end)

local report = getgenv().VyperiaUNCResults or getgenv().UNCResults
local lines = {}

if report then
    local encoded, json = pcall(function()
        return game:GetService("HttpService"):JSONEncode(report)
    end)
    if encoded and type(json) == "string" then
        pcall(function() writefile(REPORT_FILE, json) end)
    end

    local score = report.score or {}
    lines[#lines + 1] = string.format(
        "score=%.1f%% pass=%d scored=%d untested=%d failed=%d",
        tonumber(score.percent) or -1, tonumber(score.pass) or 0, tonumber(score.scored) or 0,
        tonumber(score.untested) or 0, tonumber(score.failed) or 0)

    local failures = 0
    for _, row in ipairs(report.results or {}) do
        if row.status ~= "PASS" and row.status ~= "EXCLUDED" then
            failures = failures + 1
            if failures <= 15 then
                lines[#lines + 1] = string.format("%s  %s  %s", tostring(row.status), tostring(row.name),
                    tostring(row.detail or ""))
            end
        end
    end
    if failures > 15 then
        lines[#lines + 1] = string.format("... and %d more", failures - 15)
    end
else
    lines[#lines + 1] = "No report: " .. (ok and "the suite returned nothing" or tostring(err))
end

pcall(function() writefile(RESULT_FILE, table.concat(lines, "\n")) end)
pcall(function() writefile(DONE_FILE, ok and "OK" or ("ERR " .. tostring(err))) end)
