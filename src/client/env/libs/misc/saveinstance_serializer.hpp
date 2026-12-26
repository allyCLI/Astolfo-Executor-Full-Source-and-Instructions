#pragma once

// Embedded rbxlx serializer used by saveinstance(). It lives in Lua instead of
// hand-written C++ so every property is read through the same userdata API the
// executor exposes to scripts (typeof, CFrame:GetComponents, EnumItem.Value,
// NumberSequence.Keypoints, ...).
//
// The output is a Roblox XML place file (version 4) with stable referents, so
// Studio can open it directly. Unknown classes are still written as items with
// their Name; unsupported properties are skipped instead of guessed.
inline constexpr char kSaveInstanceSerializer[] = R"ASTOLFO_RBX(
local opts = ...
if type(opts) ~= "table" then opts = {} end

local noscripts = opts.noscripts == true
local saveScripts = opts.SaveScripts == true or opts.Scripts == true or opts.DecompileScripts == true
local removePlayerCharacters = opts.RemovePlayerCharacters ~= false
local fileName = tostring(opts.FileName or "saveinstance")
if fileName == "" then fileName = "saveinstance" end

local lower = fileName:lower()
if lower:sub(-6) == ".rbxlx" then
    -- keep
elseif lower:sub(-5) == ".rbxl" then
    fileName = fileName .. "x"
else
    fileName = fileName .. ".rbxlx"
end

local function clamp(v, lo, hi)
    if v < lo then return lo end
    if v > hi then return hi end
    return v
end

local function num(v)
    if type(v) ~= "number" or v ~= v or v == math.huge or v == -math.huge then
        return "0"
    end
    if math.abs(v) < 1e-12 then return "0" end
    return string.format("%.9g", v)
end

local function int(v)
    if type(v) ~= "number" or v ~= v then return "0" end
    return string.format("%.0f", math.floor(v + 0.5))
end

local function clean(s)
    local out = {}
    local i = 1
    local length = #s
    local function continuation(b)
        return b >= 0x80 and b <= 0xBF
    end
    while i <= length do
        local b = s:byte(i)
        if b == 9 or b == 10 or b == 13 or (b >= 32 and b <= 0x7F) then
            out[#out + 1] = string.char(b)
            i = i + 1
        elseif b >= 0xC2 and b <= 0xDF and i + 1 <= length and
            continuation(s:byte(i + 1)) then
            out[#out + 1] = s:sub(i, i + 1)
            i = i + 2
        elseif b == 0xE0 and i + 2 <= length and s:byte(i + 1) >= 0xA0 and
            s:byte(i + 1) <= 0xBF and continuation(s:byte(i + 2)) then
            out[#out + 1] = s:sub(i, i + 2)
            i = i + 3
        elseif ((b >= 0xE1 and b <= 0xEC) or (b >= 0xEE and b <= 0xEF)) and
            i + 2 <= length and continuation(s:byte(i + 1)) and continuation(s:byte(i + 2)) then
            out[#out + 1] = s:sub(i, i + 2)
            i = i + 3
        elseif b == 0xED and i + 2 <= length and s:byte(i + 1) >= 0x80 and
            s:byte(i + 1) <= 0x9F and continuation(s:byte(i + 2)) then
            out[#out + 1] = s:sub(i, i + 2)
            i = i + 3
        elseif b == 0xF0 and i + 3 <= length and s:byte(i + 1) >= 0x90 and
            s:byte(i + 1) <= 0xBF and continuation(s:byte(i + 2)) and continuation(s:byte(i + 3)) then
            out[#out + 1] = s:sub(i, i + 3)
            i = i + 4
        elseif b >= 0xF1 and b <= 0xF3 and i + 3 <= length and
            continuation(s:byte(i + 1)) and continuation(s:byte(i + 2)) and continuation(s:byte(i + 3)) then
            out[#out + 1] = s:sub(i, i + 3)
            i = i + 4
        elseif b == 0xF4 and i + 3 <= length and s:byte(i + 1) >= 0x80 and
            s:byte(i + 1) <= 0x8F and continuation(s:byte(i + 2)) and continuation(s:byte(i + 3)) then
            out[#out + 1] = s:sub(i, i + 3)
            i = i + 4
        else
            out[#out + 1] = " "
            i = i + 1
        end
    end
    return table.concat(out)
end

local function esc(value)
    local s = clean(tostring(value))
    s = s:gsub("&", "&amp;")
    s = s:gsub("<", "&lt;")
    s = s:gsub(">", "&gt;")
    return s
end

local function xmlProtected(name, value)
    local s = clean(tostring(value))
    s = s:gsub("%]%]>", "]]]]><![CDATA[>")
    return '<ProtectedString name="' .. name .. '"><![CDATA[' .. s .. ']]></ProtectedString>\n'
end

local function vecParts(v, count)
    local x, y = 0, 0
    local z = 0
    pcall(function()
        x, y = v.X, v.Y
        if count == 3 then z = v.Z end
    end)
    return x, y, z
end

local function colorParts(c)
    local r, g, b = 1, 1, 1
    pcall(function() r, g, b = c.R, c.G, c.B end)
    return r, g, b
end

local function cframeParts(cf)
    local x, y, z = 0, 0, 0
    local r = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }
    local ok = pcall(function()
        x, y, z, r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9] = cf:GetComponents()
    end)
    if not ok then
        pcall(function()
            local p = cf.Position
            x, y, z = p.X, p.Y, p.Z
        end)
    end
    return x, y, z, r
end

local function packColor(c)
    local r, g, b = colorParts(c)
    r = clamp(math.floor(r * 255 + 0.5), 0, 255)
    g = clamp(math.floor(g * 255 + 0.5), 0, 255)
    b = clamp(math.floor(b * 255 + 0.5), 0, 255)
    return string.format("%.0f", 0xFF000000 + r + g * 256 + b * 65536)
end

local function xmlVector2(name, v)
    local x, y = vecParts(v, 2)
    return '<Vector2 name="' .. name .. '"><X>' .. num(x) .. '</X><Y>' .. num(y) .. '</Y></Vector2>\n'
end

local function xmlVector3(name, v)
    local x, y, z = vecParts(v, 3)
    return '<Vector3 name="' .. name .. '"><X>' .. num(x) .. '</X><Y>' .. num(y) .. '</Y><Z>' .. num(z) .. '</Z></Vector3>\n'
end

local function xmlCFrame(name, cf)
    local x, y, z, r = cframeParts(cf)
    local out = { '<CoordinateFrame name="' .. name .. '">' }
    out[#out + 1] = '<X>' .. num(x) .. '</X><Y>' .. num(y) .. '</Y><Z>' .. num(z) .. '</Z>'
    out[#out + 1] = '<R00>' .. num(r[1]) .. '</R00><R01>' .. num(r[2]) .. '</R01><R02>' .. num(r[3]) .. '</R02>'
    out[#out + 1] = '<R10>' .. num(r[4]) .. '</R10><R11>' .. num(r[5]) .. '</R11><R12>' .. num(r[6]) .. '</R12>'
    out[#out + 1] = '<R20>' .. num(r[7]) .. '</R20><R21>' .. num(r[8]) .. '</R21><R22>' .. num(r[9]) .. '</R22>'
    out[#out + 1] = '</CoordinateFrame>\n'
    return table.concat(out)
end

local function xmlColor3(name, v)
    local r, g, b = colorParts(v)
    return '<Color3 name="' .. name .. '"><R>' .. num(r) .. '</R><G>' .. num(g) .. '</G><B>' .. num(b) .. '</B></Color3>\n'
end

local function xmlUDim(name, v)
    local s, o = 0, 0
    pcall(function() s, o = v.Scale, v.Offset end)
    return '<UDim name="' .. name .. '"><S>' .. num(s) .. '</S><O>' .. int(o) .. '</O></UDim>\n'
end

local function xmlUDim2(name, v)
    local xs, xo, ys, yo = 0, 0, 0, 0
    pcall(function()
        xs, xo = v.X.Scale, v.X.Offset
        ys, yo = v.Y.Scale, v.Y.Offset
    end)
    return '<UDim2 name="' .. name .. '"><XS>' .. num(xs) .. '</XS><XO>' .. int(xo) .. '</XO><YS>' .. num(ys) .. '</YS><YO>' .. int(yo) .. '</YO></UDim2>\n'
end

local function xmlRect(name, v)
    local minX, minY, maxX, maxY = 0, 0, 0, 0
    pcall(function()
        minX, minY = v.Min.X, v.Min.Y
        maxX, maxY = v.Max.X, v.Max.Y
    end)
    return '<Rect name="' .. name .. '"><min><X>' .. num(minX) .. '</X><Y>' .. num(minY) .. '</Y></min><max><X>' .. num(maxX) .. '</X><Y>' .. num(maxY) .. '</Y></max></Rect>\n'
end

local function xmlNumberRange(name, v)
    local mn, mx = 0, 1
    pcall(function() mn, mx = v.Min, v.Max end)
    return '<NumberRange name="' .. name .. '"><min>' .. num(mn) .. '</min><max>' .. num(mx) .. '</max></NumberRange>\n'
end

local function xmlNumberSequence(name, sequence)
    local out = { '<NumberSequence name="' .. name .. '"><keypoints>' }
    local ok, keypoints = pcall(function() return sequence.Keypoints end)
    if ok and type(keypoints) == "table" then
        for _, keypoint in ipairs(keypoints) do
            out[#out + 1] = '<NumberSequenceKeypoint><envelope>' .. num(keypoint.Envelope) ..
                '</envelope><time>' .. num(keypoint.Time) .. '</time><value>' .. num(keypoint.Value) ..
                '</value></NumberSequenceKeypoint>'
        end
    end
    out[#out + 1] = '</keypoints></NumberSequence>\n'
    return table.concat(out)
end

local function xmlColorSequence(name, sequence)
    local out = { '<ColorSequence name="' .. name .. '"><keypoints>' }
    local ok, keypoints = pcall(function() return sequence.Keypoints end)
    if ok and type(keypoints) == "table" then
        for _, keypoint in ipairs(keypoints) do
            local r, g, b = colorParts(keypoint.Value)
            out[#out + 1] = '<ColorSequenceKeypoint><time>' .. num(keypoint.Time) ..
                '</time><color><R>' .. num(r) .. '</R><G>' .. num(g) .. '</G><B>' .. num(b) ..
                '</B></color></ColorSequenceKeypoint>'
        end
    end
    out[#out + 1] = '</keypoints></ColorSequence>\n'
    return table.concat(out)
end

local function xmlPhysicalProperties(name, v)
    local density, friction, elasticity, frictionWeight, elasticityWeight = 0.7, 0.3, 0.5, 1, 1
    pcall(function()
        density = v.Density
        friction = v.Friction
        elasticity = v.Elasticity
        frictionWeight = v.FrictionWeight
        elasticityWeight = v.ElasticityWeight
    end)
    return '<PhysicalProperties name="' .. name .. '"><CustomPhysics>true</CustomPhysics><Density>' .. num(density) ..
        '</Density><Friction>' .. num(friction) .. '</Friction><Elasticity>' .. num(elasticity) ..
        '</Elasticity><FrictionWeight>' .. num(frictionWeight) .. '</FrictionWeight><ElasticityWeight>' ..
        num(elasticityWeight) .. '</ElasticityWeight></PhysicalProperties>\n'
end

local function contentValue(v)
    if type(v) == "string" then return v end
    local ok, url = pcall(function() return v.Url end)
    if ok and type(url) == "string" then return url end
    local okText, text = pcall(function() return tostring(v) end)
    if okText and type(text) == "string" then return text end
    return nil
end

local refs = {}
local refCounter = 0

local function serialize(kind, name, v)
    local tv = typeof(v)
    if kind == "string" then
        if tv == "string" then
            return '<string name="' .. name .. '">' .. esc(v) .. '</string>\n'
        end
        return nil
    elseif kind == "bool" then
        if tv == "boolean" then
            return '<bool name="' .. name .. '">' .. (v and "true" or "false") .. '</bool>\n'
        end
        return nil
    elseif kind == "int" then
        if tv == "number" then
            return '<int name="' .. name .. '">' .. int(v) .. '</int>\n'
        end
        return nil
    elseif kind == "float" then
        if tv == "number" then
            return '<float name="' .. name .. '">' .. num(v) .. '</float>\n'
        end
        return nil
    elseif kind == "double" then
        if tv == "number" then
            return '<double name="' .. name .. '">' .. num(v) .. '</double>\n'
        end
        return nil
    elseif kind == "vector2" then
        if tv == "Vector2" then return xmlVector2(name, v) end
        return nil
    elseif kind == "vector3" then
        if tv == "Vector3" then return xmlVector3(name, v) end
        return nil
    elseif kind == "cframe" then
        if tv == "CFrame" then return xmlCFrame(name, v) end
        return nil
    elseif kind == "color3" then
        if tv == "Color3" then return xmlColor3(name, v) end
        return nil
    elseif kind == "color3uint8" then
        if tv == "Color3" then
            return '<Color3uint8 name="' .. name .. '">' .. packColor(v) .. '</Color3uint8>\n'
        end
        return nil
    elseif kind == "brickcolor" then
        if tv == "BrickColor" then
            local number = 194
            pcall(function() number = v.Number end)
            return '<int name="' .. name .. '">' .. int(number) .. '</int>\n'
        end
        return nil
    elseif kind == "token" then
        if tv == "EnumItem" then
            local value = 0
            pcall(function() value = v.Value end)
            return '<token name="' .. name .. '">' .. int(value) .. '</token>\n'
        end
        return nil
    elseif kind == "content" then
        local url = contentValue(v)
        if url and url ~= "" then
            return '<Content name="' .. name .. '"><url>' .. esc(url) .. '</url></Content>\n'
        end
        return nil
    elseif kind == "ref" then
        if tv == "Instance" then
            local reference = refs[v]
            return '<Ref name="' .. name .. '">' .. (reference or "null") .. '</Ref>\n'
        end
        return nil
    elseif kind == "udim" then
        if tv == "UDim" then return xmlUDim(name, v) end
        return nil
    elseif kind == "udim2" then
        if tv == "UDim2" then return xmlUDim2(name, v) end
        return nil
    elseif kind == "rect" then
        if tv == "Rect" then return xmlRect(name, v) end
        return nil
    elseif kind == "numberrange" then
        if tv == "NumberRange" then return xmlNumberRange(name, v) end
        return nil
    elseif kind == "numbersequence" then
        if tv == "NumberSequence" then return xmlNumberSequence(name, v) end
        return nil
    elseif kind == "colorsequence" then
        if tv == "ColorSequence" then return xmlColorSequence(name, v) end
        return nil
    elseif kind == "physicalproperties" then
        if tv == "PhysicalProperties" then return xmlPhysicalProperties(name, v) end
        return nil
    elseif kind == "protectedstring" then
        if tv == "string" then return xmlProtected(name, v) end
        return nil
    end
    return nil
end

local function specs(source)
    local list = {}
    for line in source:gmatch("[^\r\n]+") do
        local name, kind, xml = line:match("^([^|]+)|([^|]+)|?(.*)$")
        if name and kind then
            list[#list + 1] = { name = name, kind = kind, xml = (xml ~= "" and xml or nil) }
        end
    end
    return list
end

local NAME_SPEC = specs[[
Name|string
]]

local PART_SPECS = specs[[
Anchored|bool
CanCollide|bool
CanTouch|bool
CastShadow|bool
CFrame|cframe
Color|color3uint8|Color3uint8
CustomPhysicalProperties|physicalproperties
Locked|bool
Massless|bool
Material|token
Reflectance|float
RotVelocity|vector3
Size|vector3|size
TopSurface|token
BottomSurface|token
FrontSurface|token
BackSurface|token
LeftSurface|token
RightSurface|token
Transparency|float
Velocity|vector3
]]

local PART_EXTRA = specs[[
Shape|token|shape
]]

local TRUSS_SPECS = specs[[
Style|token
]]

local SPAWN_SPECS = specs[[
AllowTeamChangeOnTouch|bool
Duration|int
Enabled|bool
Neutral|bool
TeamColor|brickcolor
]]

local SEAT_SPECS = specs[[
Disabled|bool
]]

local VEHICLE_SEAT_SPECS = specs[[
Disabled|bool
MaxSpeed|float
Torque|float
TurnSpeed|float
]]

local MESH_PART_SPECS = specs[[
CollisionFidelity|token
DoubleSided|bool
MeshId|content
RenderFidelity|token
TextureID|content
]]

local MODEL_SPECS = specs[[
PrimaryPart|ref
]]

local WORKSPACE_SPECS = specs[[
FallenPartsDestroyHeight|float
Gravity|float
]]

local PART_CLASSES = {
    Part = true,
    MeshPart = true,
    UnionOperation = true,
    PartOperation = true,
    NegateOperation = true,
    WedgePart = true,
    CornerWedgePart = true,
    TrussPart = true,
    SpawnLocation = true,
    Seat = true,
    VehicleSeat = true,
    SkateboardPlatform = true,
    Platform = true,
    FlagStand = true,
}

local SCRIPT_SPECS = specs[[
Disabled|bool
Source|protectedstring
]]

local SCRIPT_RUN_CONTEXT = specs[[
RunContext|token
]]

local DECAL_SPECS = specs[[
Color3|color3
Face|token
Texture|content
Transparency|float
]]

local TEXTURE_SPECS = specs[[
Face|token
StudsPerTileU|float
StudsPerTileV|float
Texture|content
]]

local MESH_OBJECT_SPECS = specs[[
MeshId|content
MeshType|token
Offset|vector3
Scale|vector3
TextureId|content
VertexColor|vector3
]]

local ATTACHMENT_SPECS = specs[[
CFrame|cframe
Visible|bool
]]

local POINT_LIGHT_SPECS = specs[[
Brightness|float
Color|color3
Enabled|bool
Range|float
Shadows|bool
]]

local SPOT_LIGHT_SPECS = specs[[
Angle|float
Brightness|float
Color|color3
Enabled|bool
Face|token
Range|float
Shadows|bool
]]

local PARTICLE_SPECS = specs[[
Acceleration|vector3
Brightness|float
Color|colorsequence
Drag|float
EmissionDirection|token
Enabled|bool
Lifetime|numberrange
LightEmission|float
LightInfluence|float
LockedToPart|bool
Rate|float
RotSpeed|numberrange
Rotation|numberrange
Size|numbersequence
Speed|numberrange
SpreadAngle|vector2
Texture|content
Transparency|numbersequence
VelocityInheritance|float
WindAffectsDrag|bool
ZOffset|float
]]

local BEAM_SPECS = specs[[
Attachment0|ref
Attachment1|ref
Color|colorsequence
CurveSize0|float
CurveSize1|float
Enabled|bool
FaceCamera|bool
LightEmission|float
LightInfluence|float
Segments|int
Texture|content
TextureLength|float
TextureMode|token
TextureSpeed|float
Transparency|numbersequence
Width0|float
Width1|float
ZOffset|float
]]

local TRAIL_SPECS = specs[[
Attachment0|ref
Attachment1|ref
Color|colorsequence
Enabled|bool
FaceCamera|bool
Lifetime|float
LightEmission|float
LightInfluence|float
MaxLength|float
MinLength|float
Texture|content
TextureLength|float
TextureMode|token
Transparency|numbersequence
WidthScale|numbersequence
]]

local SOUND_SPECS = specs[[
EmitterSize|float
Looped|bool
PlayOnRemove|bool
PlaybackSpeed|float
Playing|bool
RollOffMaxDistance|float
RollOffMinDistance|float
RollOffMode|token
SoundGroup|ref
SoundId|content
TimePosition|double
Volume|float
]]

local VALUE_SPECS = {
    StringValue = specs[[Value|string]],
    NumberValue = specs[[Value|double]],
    IntValue = specs[[Value|int]],
    BoolValue = specs[[Value|bool]],
    ObjectValue = specs[[Value|ref]],
    Vector3Value = specs[[Value|vector3]],
    CFrameValue = specs[[Value|cframe]],
    Color3Value = specs[[Value|color3]],
    BrickColorValue = specs[[Value|brickcolor]],
    NumberSequenceValue = specs[[Value|numbersequence]],
    ColorSequenceValue = specs[[Value|colorsequence]],
}

local CLICK_SPECS = specs[[
CursorIcon|content
MaxActivationDistance|float
MouseIcon|content
]]

local PROMPT_SPECS = specs[[
ActionText|string
AutoLocalize|bool
Enabled|bool
Exclusivity|token
GamepadKeyCode|token
HoldDuration|float
KeyboardKeyCode|token
MaxActivationDistance|float
ObjectText|string
RequiresLineOfSight|bool
Style|token
UIOffset|vector2
]]

local TOOL_SPECS = specs[[
CanBeDropped|bool
Grip|cframe
Enabled|bool
ManualActivationOnly|bool
RequiresHandle|bool
TextureId|content
ToolTip|string
]]

local SKY_SPECS = specs[[
CelestialBodiesShown|bool
MoonAngularSize|float
MoonTextureId|content
SkyboxBk|content
SkyboxDn|content
SkyboxFt|content
SkyboxLf|content
SkyboxRt|content
SkyboxUp|content
StarCount|int
SunAngularSize|float
SunTextureId|content
]]

local ATMOSPHERE_SPECS = specs[[
Color|color3
Decay|color3
Density|float
Glare|float
Haze|float
Offset|float
]]

local CLOUDS_SPECS = specs[[
Color|color3
Cover|float
Density|float
Enabled|bool
]]

local BLOOM_SPECS = specs[[
Enabled|bool
Intensity|float
Size|int
Threshold|float
]]

local BLUR_SPECS = specs[[
Enabled|bool
Size|float
]]

local COLOR_CORRECTION_SPECS = specs[[
Brightness|float
Contrast|float
Enabled|bool
Saturation|float
TintColor|color3
]]

local SUN_RAYS_SPECS = specs[[
Enabled|bool
Intensity|float
Spread|float
]]

local DOF_SPECS = specs[[
Enabled|bool
FarIntensity|float
FocusDistance|float
InFocusRadius|float
NearIntensity|float
]]

local LIGHTING_SPECS = specs[[
Ambient|color3
Brightness|float
ClockTime|float
ColorShift_Bottom|color3
ColorShift_Top|color3
EnvironmentDiffuseScale|float
EnvironmentSpecularScale|float
ExposureCompensation|float
FogColor|color3
FogEnd|float
FogStart|float
GeographicLatitude|float
GlobalShadows|bool
OutdoorAmbient|color3
ShadowSoftness|float
Technology|token
]]

local GUI_BASE_SPECS = specs[[
AnchorPoint|vector2
AutomaticSize|token
BackgroundColor3|color3
BackgroundTransparency|float
BorderColor3|color3
BorderMode|token
BorderSizePixel|int
ClipsDescendants|bool
LayoutOrder|int
Position|udim2
Rotation|float
Selectable|bool
Size|udim2
SizeConstraint|token
Visible|bool
ZIndex|int
]]

local FRAME_SPECS = specs[[
Style|token
]]

local SCROLLING_FRAME_SPECS = specs[[
BottomImage|content
CanvasPosition|vector2
CanvasSize|udim2
ElasticBehavior|token
HorizontalScrollBarInset|token
MidImage|content
ScrollBarImageColor3|color3
ScrollBarImageTransparency|float
ScrollBarThickness|int
ScrollingDirection|token
TopImage|content
VerticalScrollBarInset|token
]]

local TEXT_SPECS = specs[[
Font|token
LineHeight|float
MaxVisibleGraphemes|int
RichText|bool
Text|string
TextColor3|color3
TextDirection|token
TextScaled|bool
TextSize|float
TextStrokeColor3|color3
TextStrokeTransparency|float
TextTransparency|float
TextTruncate|token
TextWrapped|bool
TextXAlignment|token
TextYAlignment|token
]]

local BUTTON_SPECS = specs[[
AutoButtonColor|bool
Modal|bool
Selected|bool
Style|token
]]

local TEXT_BOX_SPECS = specs[[
ClearTextOnFocus|bool
MultiLine|bool
PlaceholderColor3|color3
PlaceholderText|string
ShowNativeInput|bool
TextEditable|bool
]]

local IMAGE_SPECS = specs[[
Image|content
ImageColor3|color3
ImageRectOffset|vector2
ImageRectSize|vector2
ImageTransparency|float
ResampleMode|token
ScaleType|token
SliceCenter|rect
SliceScale|float
TileSize|udim2
]]

local CANVAS_GROUP_SPECS = specs[[
GroupColor3|color3
GroupTransparency|float
]]

local VIEWPORT_FRAME_SPECS = specs[[
Ambient|color3
ImageColor3|color3
ImageTransparency|float
LightColor|color3
LightDirection|vector3
]]

local VIDEO_FRAME_SPECS = specs[[
Looped|bool
Playing|bool
TimePosition|double
Video|content
Volume|float
]]

local SCREEN_GUI_SPECS = specs[[
DisplayOrder|int
Enabled|bool
IgnoreGuiInset|bool
ResetOnSpawn|bool
ZIndexBehavior|token
]]

local SURFACE_GUI_SPECS = specs[[
Adornee|ref
AlwaysOnTop|bool
Brightness|float
CanvasSize|vector2
ClipsDescendants|bool
Enabled|bool
Face|token
LightInfluence|float
PixelsPerStud|float
SizingMode|token
ToolPunchThroughDistance|float
ZOffset|float
]]

local BILLBOARD_GUI_SPECS = specs[[
Adornee|ref
AlwaysOnTop|bool
Brightness|float
ClipsDescendants|bool
DistanceLowerLimit|float
DistanceUpperLimit|float
Enabled|bool
ExtentsOffset|vector3
ExtentsOffsetWorldSpace|vector3
LightInfluence|float
MaxDistance|float
ResetOnSpawn|bool
Size|udim2
SizeOffset|vector2
StudsOffset|vector3
StudsOffsetWorldSpace|vector3
ZIndexBehavior|token
]]

local UI_LIST_LAYOUT_SPECS = specs[[
FillDirection|token
HorizontalAlignment|token
Padding|udim
SortOrder|token
VerticalAlignment|token
Wraps|bool
]]

local UI_GRID_LAYOUT_SPECS = specs[[
CellPadding|udim2
CellSize|udim2
FillDirection|token
FillDirectionMaxCells|int
StartCorner|token
SortOrder|token
]]

local UI_PADDING_SPECS = specs[[
PaddingBottom|udim
PaddingLeft|udim
PaddingRight|udim
PaddingTop|udim
]]

local UI_CORNER_SPECS = specs[[
CornerRadius|udim
]]

local UI_STROKE_SPECS = specs[[
ApplyStrokeMode|token
Color|color3
Enabled|bool
LineJoinMode|token
Thickness|float
Transparency|float
]]

local UI_TEXT_SIZE_SPECS = specs[[
MaxTextSize|int
MinTextSize|int
]]

local UI_ASPECT_RATIO_SPECS = specs[[
AspectRatio|float
AspectType|token
DominantAxis|token
]]

local UI_SCALE_SPECS = specs[[
Scale|float
]]

local UI_SIZE_SPECS = specs[[
MaxSize|vector2
MinSize|vector2
]]

local UI_GRADIENT_SPECS = specs[[
Color|colorsequence
Enabled|bool
Offset|vector2
Rotation|float
Transparency|numbersequence
]]

local UI_FLEX_ITEM_SPECS = specs[[
FlexMode|token
GrowFactor|float
ItemLineAlignment|token
ShrinkFactor|float
]]

local SURFACE_APPEARANCE_SPECS = specs[[
AlphaMode|token
ColorMap|content
Metalness|float
MetalnessMap|content
NormalMap|content
RoughnessMap|content
]]

local HIGHLIGHT_SPECS = specs[[
Adornee|ref
DepthMode|token
Enabled|bool
FillColor|color3
FillTransparency|float
OutlineColor|color3
OutlineTransparency|float
]]

local ANIMATION_SPECS = specs[[
AnimationId|content
]]

local TEAM_SPECS = specs[[
AutoAssignable|bool
TeamColor|brickcolor
]]

local SOUND_SERVICE_SPECS = specs[[
AmbientReverb|token
DistanceFactor|float
DopplerScale|float
RespectFilteringEnabled|bool
RolloffScale|float
]]

local STARTER_GUI_SPECS = specs[[
ResetPlayerGuiOnSpawn|bool
ScreenOrientation|token
ShowDevelopmentGui|bool
]]

local STARTER_PLAYER_SPECS = specs[[
CameraMaxZoomDistance|float
CameraMinZoomDistance|float
CameraMode|token
CharacterJumpHeight|float
CharacterJumpPower|float
CharacterUseJumpPower|bool
CharacterWalkSpeed|float
EnableMouseLockOption|bool
LoadCharacterAppearance|bool
UserEmotesEnabled|bool
]]

local REPLICATED_FIRST_SPECS = specs[[
RemoveDefaultLoadingScreen|bool
]]

local TEXT_CHAT_SERVICE_SPECS = specs[[
ChatVersion|token
CreateDefaultCommands|bool
CreateDefaultTextChannels|bool
]]

local CLASS_SPECS = {
    Script = SCRIPT_SPECS,
    LocalScript = SCRIPT_SPECS,
    ModuleScript = SCRIPT_SPECS,
    Decal = DECAL_SPECS,
    Texture = TEXTURE_SPECS,
    SpecialMesh = MESH_OBJECT_SPECS,
    BlockMesh = MESH_OBJECT_SPECS,
    CylinderMesh = MESH_OBJECT_SPECS,
    FileMesh = MESH_OBJECT_SPECS,
    Attachment = ATTACHMENT_SPECS,
    PointLight = POINT_LIGHT_SPECS,
    SpotLight = SPOT_LIGHT_SPECS,
    SurfaceLight = SPOT_LIGHT_SPECS,
    ParticleEmitter = PARTICLE_SPECS,
    Beam = BEAM_SPECS,
    Trail = TRAIL_SPECS,
    Sound = SOUND_SPECS,
    ClickDetector = CLICK_SPECS,
    ProximityPrompt = PROMPT_SPECS,
    Tool = TOOL_SPECS,
    Sky = SKY_SPECS,
    Atmosphere = ATMOSPHERE_SPECS,
    Clouds = CLOUDS_SPECS,
    BloomEffect = BLOOM_SPECS,
    BlurEffect = BLUR_SPECS,
    ColorCorrectionEffect = COLOR_CORRECTION_SPECS,
    SunRaysEffect = SUN_RAYS_SPECS,
    DepthOfFieldEffect = DOF_SPECS,
    Lighting = LIGHTING_SPECS,
    Workspace = WORKSPACE_SPECS,
    Model = MODEL_SPECS,
    ScreenGui = SCREEN_GUI_SPECS,
    SurfaceGui = SURFACE_GUI_SPECS,
    BillboardGui = BILLBOARD_GUI_SPECS,
    Frame = FRAME_SPECS,
    ScrollingFrame = SCROLLING_FRAME_SPECS,
    TextLabel = TEXT_SPECS,
    TextButton = TEXT_SPECS,
    TextBox = TEXT_SPECS,
    ImageLabel = IMAGE_SPECS,
    ImageButton = IMAGE_SPECS,
    CanvasGroup = CANVAS_GROUP_SPECS,
    ViewportFrame = VIEWPORT_FRAME_SPECS,
    VideoFrame = VIDEO_FRAME_SPECS,
    UIListLayout = UI_LIST_LAYOUT_SPECS,
    UIGridLayout = UI_GRID_LAYOUT_SPECS,
    UIPadding = UI_PADDING_SPECS,
    UICorner = UI_CORNER_SPECS,
    UIStroke = UI_STROKE_SPECS,
    UITextSizeConstraint = UI_TEXT_SIZE_SPECS,
    UIAspectRatioConstraint = UI_ASPECT_RATIO_SPECS,
    UIScale = UI_SCALE_SPECS,
    UISizeConstraint = UI_SIZE_SPECS,
    UIGradient = UI_GRADIENT_SPECS,
    UIFlexItem = UI_FLEX_ITEM_SPECS,
    SurfaceAppearance = SURFACE_APPEARANCE_SPECS,
    Highlight = HIGHLIGHT_SPECS,
    Animation = ANIMATION_SPECS,
    Team = TEAM_SPECS,
    SoundService = SOUND_SERVICE_SPECS,
    StarterGui = STARTER_GUI_SPECS,
    StarterPlayer = STARTER_PLAYER_SPECS,
    ReplicatedFirst = REPLICATED_FIRST_SPECS,
    TextChatService = TEXT_CHAT_SERVICE_SPECS,
    StringValue = VALUE_SPECS.StringValue,
    NumberValue = VALUE_SPECS.NumberValue,
    IntValue = VALUE_SPECS.IntValue,
    BoolValue = VALUE_SPECS.BoolValue,
    ObjectValue = VALUE_SPECS.ObjectValue,
    Vector3Value = VALUE_SPECS.Vector3Value,
    CFrameValue = VALUE_SPECS.CFrameValue,
    Color3Value = VALUE_SPECS.Color3Value,
    BrickColorValue = VALUE_SPECS.BrickColorValue,
    NumberSequenceValue = VALUE_SPECS.NumberSequenceValue,
    ColorSequenceValue = VALUE_SPECS.ColorSequenceValue,
}

local GUI_OBJECT_CLASSES = {
    Frame = true,
    ScrollingFrame = true,
    TextLabel = true,
    TextButton = true,
    TextBox = true,
    ImageLabel = true,
    ImageButton = true,
    CanvasGroup = true,
    ViewportFrame = true,
    VideoFrame = true,
}

local propsCache = {}

local function propsFor(className)
    local cached = propsCache[className]
    if cached then return cached end

    local list = {}
    local seen = {}

    local function add(source)
        if not source then return end
        for _, spec in ipairs(source) do
            if not seen[spec.name] then
                seen[spec.name] = true
                list[#list + 1] = spec
            end
        end
    end

    add(NAME_SPEC)

    if PART_CLASSES[className] then
        add(PART_SPECS)
    end
    if className == "Part" then add(PART_EXTRA) end
    if className == "TrussPart" then add(TRUSS_SPECS) end
    if className == "SpawnLocation" then add(SPAWN_SPECS) end
    if className == "Seat" then add(SEAT_SPECS) end
    if className == "VehicleSeat" then add(VEHICLE_SEAT_SPECS) end
    if className == "MeshPart" then add(MESH_PART_SPECS) end

    if GUI_OBJECT_CLASSES[className] then
        add(GUI_BASE_SPECS)
    end
    if className == "TextButton" or className == "ImageButton" then
        add(BUTTON_SPECS)
    end
    if className == "TextBox" then
        add(TEXT_BOX_SPECS)
    end

    add(CLASS_SPECS[className])

    if className == "Script" then
        add(SCRIPT_RUN_CONTEXT)
    end

    propsCache[className] = list
    return list
end

local SERVICE_ALLOW = {
    Workspace = true,
    Lighting = true,
    ReplicatedFirst = true,
    ReplicatedStorage = true,
    StarterGui = true,
    StarterPack = true,
    StarterPlayer = true,
    Teams = true,
    SoundService = true,
    Chat = true,
    TextChatService = true,
}

local playerCharacters = {}
if removePlayerCharacters then
    pcall(function()
        local players = game:GetService("Players")
        for _, player in ipairs(players:GetPlayers()) do
            local character = player.Character
            if character then playerCharacters[character] = true end
        end
    end)
end

local roots = {}
local total = 0
local scriptTotal = 0
local scriptDecompiled = 0
local scriptFailed = 0

local SCRIPT_CLASSES = { Script = true, LocalScript = true, ModuleScript = true }

-- Roblox strips Source from replicated scripts, so a plain save keeps them
-- empty. With SaveScripts the bytecode goes through decompiler.exe and the
-- recovered Luau is written back into the file.
local function sourceFor(instance)
    local ok, src = pcall(function() return instance.Source end)
    if ok and type(src) == "string" and #src > 0 then
        return src
    end
    if type(__astolfo_decompile_inline) ~= "function" then
        return nil
    end
    local okInline, text = pcall(__astolfo_decompile_inline, instance)
    if okInline and type(text) == "string" and #text > 0 then
        scriptDecompiled = scriptDecompiled + 1
        if scriptDecompiled % 100 == 0 then
            print(string.format("saveinstance: decompiled %d/%d scripts", scriptDecompiled, scriptTotal))
        end
        return text
    end
    scriptFailed = scriptFailed + 1
    return nil
end

local function buildNode(instance)
    if playerCharacters[instance] then return nil end
    local okClass, className = pcall(function() return instance.ClassName end)
    if not okClass or type(className) ~= "string" then return nil end
    if className == "Terrain" or className == "Camera" or className == "Player" or className == "PlayerGui" then
        return nil
    end
    if SCRIPT_CLASSES[className] then
        if noscripts then
            return nil
        end
        scriptTotal = scriptTotal + 1
    end

    refCounter = refCounter + 1
    local node = {
        instance = instance,
        className = className,
        ref = "RBX" .. refCounter,
        children = {},
    }
    refs[instance] = node.ref
    total = total + 1

    local okChildren, children = pcall(function() return instance:GetChildren() end)
    if okChildren and type(children) == "table" then
        for _, child in ipairs(children) do
            local childNode = buildNode(child)
            if childNode then
                node.children[#node.children + 1] = childNode
            end
        end
    end

    return node
end

local okGame, gameChildren = pcall(function() return game:GetChildren() end)
if not okGame or type(gameChildren) ~= "table" then
    return nil, "cannot read DataModel children"
end

for _, child in ipairs(gameChildren) do
    local okClass, className = pcall(function() return child.ClassName end)
    if okClass and SERVICE_ALLOW[className] then
        local node = buildNode(child)
        if node then roots[#roots + 1] = node end
    end
end

if #roots == 0 then
    return nil, "no services to save"
end

local buffer = {}
local function write(s) buffer[#buffer + 1] = s end

local function emitProperties(node)
    local list = propsFor(node.className)
    for _, spec in ipairs(list) do
        local ok, value = pcall(function() return node.instance[spec.name] end)
        if saveScripts and spec.name == "Source" and SCRIPT_CLASSES[node.className] then
            value = sourceFor(node.instance)
            ok = value ~= nil
        end
        if ok and value ~= nil then
            local xml = serialize(spec.kind, spec.xml or spec.name, value)
            if xml then write(xml) end
        end
    end
end

local function emitNode(node)
    write('<Item class="' .. esc(node.className) .. '" referent="' .. node.ref .. '">\n<Properties>\n')
    emitProperties(node)
    write('</Properties>\n')
    for _, child in ipairs(node.children) do
        emitNode(child)
    end
    write('</Item>\n')
end

write('<roblox xmlns:xmime="http://www.w3.org/2005/05/xmlmime" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:noNamespaceSchemaLocation="http://www.roblox.com/roblox.xsd" version="4">\n')
write('<External>null</External>\n<External>nil</External>\n')
for _, root in ipairs(roots) do
    emitNode(root)
end
write('</roblox>\n')

local data = table.concat(buffer)
local okWrite, writeError = pcall(function() writefile(fileName, data) end)
if not okWrite then
    return nil, tostring(writeError)
end

local scriptNote = ""
if scriptTotal > 0 then
    if saveScripts then
        scriptNote = string.format(", scripts %d (decompiled %d, failed %d)", scriptTotal, scriptDecompiled, scriptFailed)
    else
        scriptNote = string.format(", scripts %d left empty (SaveScripts=false)", scriptTotal)
    end
end
print(string.format("saveinstance: %d instances, %.1f KB -> %s%s", total, #data / 1024, fileName, scriptNote))
return fileName
)ASTOLFO_RBX";
