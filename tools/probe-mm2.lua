-- mm2 loader diagnostic: mirrors the public loader step by step and appends
-- every stage to mm2-probe.txt, so a hang is visible as a missing marker while
-- the heartbeat keeps ticking, and a crash leaves the last marker on disk.
local LOG = "mm2-probe.txt"
pcall(delfile, LOG)

local function stamp()
    return os.date("%H:%M:%S")
end

local function mark(...)
    local parts = {}
    for i = 1, select("#", ...) do
        parts[#parts + 1] = tostring((select(i, ...)))
    end
    local line = stamp() .. " " .. table.concat(parts, " ")
    pcall(appendfile, LOG, line .. "\n")
    print("[mm2-probe]", line)
end

task.spawn(function()
    local beat = 0
    while true do
        beat = beat + 1
        pcall(appendfile, LOG, stamp() .. " beat " .. beat .. "\n")
        task.wait(1)
    end
end)

mark("start place=", game.PlaceId, "job=", game.JobId)
mark("globals: http_request=", type(http_request), "request=", type(request),
    "cloneref=", type(cloneref), "getgenv=", type(getgenv),
    "buffer=", type(buffer), "vector=", type(vector), "loadstring=", type(loadstring))

-- 1. SDK source: local cache first so a flaky CDN cannot stop the test.
local sdkSource
local sdkOrigin
do
    local ok, data = pcall(function()
        if isfile("mm2-sdk.lua") then return readfile("mm2-sdk.lua") end
        return nil
    end)
    if ok and type(data) == "string" and #data > 100 then
        sdkSource, sdkOrigin = data, "cache"
    else
        local okHttp, downloaded = pcall(function()
            return game:HttpGet("https://sdk.luaprot.net/")
        end)
        sdkSource, sdkOrigin = downloaded, okHttp and "http" or "error"
    end
end
mark("sdk source=", sdkOrigin, "type=", type(sdkSource), "len=", type(sdkSource) == "string" and #sdkSource or -1)
if type(sdkSource) ~= "string" or #sdkSource < 100 then
    mark("abort: sdk source")
    return
end

-- 2. what our request() does with the node probe the SDK runs first.
local okReq, reqResult = pcall(function()
    return request({ Url = "https://eu-1.luaprot.net/api/v1/nodes/get",
                     url = "https://eu-1.luaprot.net/api/v1/nodes/get",
                     Method = "GET" })
end)
mark("request ok=", okReq, "type=", type(reqResult),
    "status=", type(reqResult) == "table" and tostring(reqResult.StatusCode) or "n/a",
    "bodylen=", type(reqResult) == "table" and type(reqResult.Body) == "string" and #reqResult.Body or -1)

-- 3. compile + run the SDK factory exactly like the loader.
local sdkFactory, compileErr = loadstring(sdkSource)
mark("sdk compiled=", type(sdkFactory), "err=", tostring(compileErr))
if not sdkFactory then
    mark("abort: sdk compile")
    return
end

local okRun, sdk = pcall(sdkFactory)
mark("sdk ran ok=", okRun, "type=", type(sdk), "value=", tostring(sdk))
if not okRun or type(sdk) ~= "table" then
    mark("abort: sdk run")
    return
end

sdk.scriptId = "37743968616798245389"
local scriptEnv = getfenv()
mark("env identity: getfenv()==getgenv() ", tostring(scriptEnv == getgenv()),
    "ff.PulseSDK before=", tostring(scriptEnv.PulseSDK))
getgenv().PulseSDK = sdk
getgenv().PulseKey = true
getgenv().PulseGame = "MM2"
getgenv().PulseKeyLink = "https://luaprot.net/ad/a74953f3"
mark("sdk configured scriptId=", tostring(sdk.scriptId),
    "loadScript=", type(sdk.loadScript), "checkKey=", type(sdk.checkKey),
    "ff sees PulseSDK=", tostring(scriptEnv.PulseSDK),
    "ff sees PulseKey=", tostring(scriptEnv.PulseKey))

-- 4. UI payload: fetch, compile, then call it inline like the loader does.
local uiSource
local uiOrigin
do
    local ok, data = pcall(function()
        if isfile("mm2-ui.lua") then return readfile("mm2-ui.lua") end
        return nil
    end)
    if ok and type(data) == "string" and #data > 1000 then
        uiSource, uiOrigin = data, "cache"
    else
        local okHttp, downloaded = pcall(function()
            return game:HttpGet("https://raw.githubusercontent.com/joshhhie/beta-resources/refs/heads/main/ui.lua")
        end)
        uiSource, uiOrigin = downloaded, okHttp and "http" or "error"
    end
end
mark("ui source=", uiOrigin, "type=", type(uiSource), "len=", type(uiSource) == "string" and #uiSource or -1)
if type(uiSource) ~= "string" or #uiSource < 1000 then
    mark("abort: ui source")
    return
end

local uiFactory, uiErr = loadstring(uiSource)
mark("ui compiled=", type(uiFactory), "err=", tostring(uiErr))
if not uiFactory then
    mark("abort: ui compile")
    return
end

mark("ui call begin")
local okCall, callErr = pcall(uiFactory)
mark("ui call returned ok=", okCall, "err=", tostring(callErr))
mark("done")
