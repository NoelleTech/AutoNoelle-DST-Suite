-- plugins/plugin_dst_batch/modmain.lua
-- Bridges DontStarveLuaJit2 mod config options to client_save/dst_native_settings
-- so plugin_dst_batch.dll hot-applies them cleanly (and stays in sync with dst_native_settings UI).

local ctx = ...
if not ctx or not ctx.is_client or not ctx.is_windows then
    return
end

local function read_opt(key, fallback)
    local val = ctx.get_config and ctx.get_config(key) or nil
    if val == nil then
        return fallback
    end
    return val
end

if read_opt("EnableRenderBatch", true) == false then
    return
end

local batch_mode = read_opt("RenderBatchMode", "follow")
if batch_mode ~= "follow" and batch_mode ~= "all" and batch_mode ~= "dxt5_atlas" and batch_mode ~= "rt_atlas" and batch_mode ~= "off" then
    batch_mode = "follow"
end

local anim_interp = read_opt("RenderBatchAnimInterp", true)
if type(anim_interp) ~= "boolean" then
    anim_interp = (anim_interp ~= false and anim_interp ~= 0 and anim_interp ~= "off")
end

local fps_limit = read_opt("RenderBatchFpsLimit", -2)
if type(fps_limit) ~= "number" then
    fps_limit = tonumber(fps_limit) or -2
end
fps_limit = math.floor(fps_limit + 0.5)

local g = GLOBAL
local sim = TheSim or (g and g.TheSim)
local json_lib = json or (g and g.json)
local os_lib = os or (g and g.os)

if not sim or not sim.GetPersistentString or not sim.SetPersistentString or not json_lib or not json_lib.encode then
    return
end

sim:GetPersistentString("dst_native_settings", function(ok, raw)
    local settings = {}
    if ok and type(raw) == "string" and raw ~= "" and json_lib.decode then
        local dec_ok, parsed = pcall(json_lib.decode, raw)
        if dec_ok and type(parsed) == "table" then
            settings = parsed
        end
    end

    if batch_mode ~= "follow" then
        settings.batch_mode = batch_mode
    elseif settings.batch_mode == nil then
        settings.batch_mode = "all"
    end
    settings.anim_interp = anim_interp
    if fps_limit ~= -2 then
        settings.fps_limit = fps_limit
    elseif settings.fps_limit == nil then
        settings.fps_limit = 0
    end
    settings.updated_at = (os_lib and os_lib.time) and os_lib.time() or 0

    local enc_ok, payload = pcall(json_lib.encode, settings)
    if enc_ok and type(payload) == "string" then
        sim:SetPersistentString("dst_native_settings", payload, false)
    end
end)
