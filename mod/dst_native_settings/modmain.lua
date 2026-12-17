local SETTINGS_FILE = "dst_native_settings"
local STATUS_FILE = "dst_native_status"
local ALIVE_WINDOW_SEC = 10

local STRINGS = GLOBAL.STRINGS
local TheSim = GLOBAL.TheSim
local TEMPLATES = require("widgets/redux/templates")

local function IsChineseLocale()
    local lang = GLOBAL.LanguageTranslator and GLOBAL.LanguageTranslator.defaultlang
    if type(lang) == "string" then
        if lang == "zh" or lang == "zhr" or lang == "zht" or string.sub(lang, 1, 2) == "zh" then
            return true
        end
    end
    if GLOBAL.LOC and GLOBAL.LOC.GetLocaleCode then
        local ok, code = GLOBAL.pcall(GLOBAL.LOC.GetLocaleCode)
        if ok and (code == "zh" or code == "zhr" or code == "zht") then
            return true
        end
    end
    return false
end

local IS_ZH = IsChineseLocale()

local TEXT = IS_ZH and {
    BATCH_LABEL = "原生渲染合批",
    ANIM_LABEL = "骨骼动画补帧",
    FPS_LABEL = "渲染帧率上限",
    OFF = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.DISABLED) or "关闭",
    ON = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.ENABLED) or "开启",
    BATCH_OPT_V3 = "V3 多纹理合批",
    BATCH_OPT_DXT5 = "V4 DXT5 图集",
    BATCH_OPT_RT = "V4 RT 图集",
    FPS_VSYNC = "垂直同步",
    FPS_UNLIMITED = "无限制",
    BATCH_TIP_BASE = "热切换 3 种原生合批方案：V3 多纹理（零额外显存）、V4 4×8K DXT5 压缩动态图集（~341 MB 显存）、V4 GPU RT 动态图集（点击应用后约 0.5 秒热生效并自动释放旧图集显存）。",
    ANIM_TIP_BASE = "在固定逻辑步（30 FPS）之间对骨骼关键帧进行平滑补帧，匹配高刷新率显示（点击应用后在下一逻辑帧边界热生效）。",
    FPS_TIP_BASE = "解除原版 60 FPS 渲染上限并动态管理垂直同步，逻辑模拟仍固定 30 FPS 不加速（点击应用后约 0.5 秒热生效）。",
    STATUS_PREFIX = "\n当前状态：",
    HOST_NOT_DETECTED = "未检测到原生补丁库（plugin_dst_batch.dll / libGLESv2.dll / opengl32.dll / libdst_batch.dylib 未加载）。",
    BATCH_ACTIVE_ALL = "已启用（V3 多纹理 14 槽 + 16 材质合批）",
    BATCH_ACTIVE_DXT5 = "已启用（V4 4×8K DXT5 压缩动态图集 + V3 兜底）",
    BATCH_ACTIVE_RT = "已启用（V4 GPU FBO RT 动态图集 + V3 兜底）",
    BATCH_ACTIVE_OFF = "已关闭（原生合批旁路）",
    BATCH_ACTIVE_CUSTOM = "已启用（自定义模式：%s）",
    ANIM_OK = "旁挂补间模块已加载并生效中",
    ANIM_LOADED_DISABLED = "旁挂模块已加载，当前已关闭补帧",
    ANIM_DISABLED = "已关闭（未加载补间模块）",
    ANIM_MISSING = "开启失败：未在原生补丁同目录找到补间模块（dst_anim_interp.dll / libdst_anim_interp.dylib）",
    ANIM_INIT_FAILED = "开启失败：补间模块初始化或特征码挂载失败（请查看 dst_batch_stats.log）",
    ANIM_LOAD_FAILED = "开启失败：旁挂模块加载失败（请查看 dst_batch_stats.log）",
    ANIM_ERROR = "开启失败：%s",
    FPS_ACTIVE_VSYNC = "已解除 60 帧限制（当前：垂直同步，跟随显示器刷新率；独占全屏取决于全屏刷新率设置）",
    FPS_ACTIVE_UNLIMITED = "已解除 60 帧限制（当前：无限制，垂直同步已关闭）",
    FPS_ACTIVE_UNLOCKED = "已生效（上限 %d FPS，垂直同步已关闭）",
    FPS_ACTIVE_DEFAULT = "已生效（上限 %d FPS，保持原版垂直同步）",
    FPS_WAITING = "等待游戏主循环挂载中…",
    FPS_UNSUPPORTED = "当前平台暂不支持原生帧率解锁",
    FPS_FAILED = "未生效：%s（请查看 dst_batch_stats.log）",
} or {
    BATCH_LABEL = "Native GL Batch",
    ANIM_LABEL = "Anim Interp",
    FPS_LABEL = "Render FPS Limit",
    OFF = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.DISABLED) or "Disabled",
    ON = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.ENABLED) or "Enabled",
    BATCH_OPT_V3 = "V3 Multi-Tex",
    BATCH_OPT_DXT5 = "V4 DXT5 Atlas",
    BATCH_OPT_RT = "V4 RT Atlas",
    FPS_VSYNC = "VSync",
    FPS_UNLIMITED = "Unlimited",
    BATCH_TIP_BASE = "Hot-switch between 3 native batching modes: V3 Multi-Tex (0 extra VRAM), V4 4x8K DXT5 Atlas (~341 MB VRAM), and V4 GPU RT Atlas (hot-applies in ~0.5s on Apply).",
    ANIM_TIP_BASE = "Interpolates skeletal keyframe poses between 30 FPS sim ticks for high-refresh displays (hot-arms on next sim tick).",
    FPS_TIP_BASE = "Unlocks the hardcoded 60 FPS render cap and toggles VSync dynamically while keeping 30 FPS sim speed (hot-applies in ~0.5s).",
    STATUS_PREFIX = "\nStatus: ",
    HOST_NOT_DETECTED = "Native GL host not detected (plugin_dst_batch.dll / libGLESv2.dll / opengl32.dll / libdst_batch.dylib not loaded).",
    BATCH_ACTIVE_ALL = "Active (V3 14-slot multi-texture + 16-mat)",
    BATCH_ACTIVE_DXT5 = "Active (V4 4x8K DXT5 dynamic atlas + V3 fallback)",
    BATCH_ACTIVE_RT = "Active (V4 GPU FBO RT dynamic atlas + V3 fallback)",
    BATCH_ACTIVE_OFF = "Disabled (bypassed)",
    BATCH_ACTIVE_CUSTOM = "Active (custom mode: %s)",
    ANIM_OK = "Sidecar loaded and interpolating",
    ANIM_LOADED_DISABLED = "Sidecar loaded; interpolation disabled",
    ANIM_DISABLED = "Disabled (sidecar not loaded)",
    ANIM_MISSING = "Enable failed: sidecar not found next to native host (dst_anim_interp.dll / libdst_anim_interp.dylib)",
    ANIM_INIT_FAILED = "Enable failed: sidecar init/hook failed (see dst_batch_stats.log)",
    ANIM_LOAD_FAILED = "Enable failed: failed to load sidecar library (see dst_batch_stats.log)",
    ANIM_ERROR = "Enable failed: %s",
    FPS_ACTIVE_VSYNC = "Unlocked (VSync, matches display refresh rate; exclusive fullscreen uses fullscreen refresh setting)",
    FPS_ACTIVE_UNLIMITED = "Unlocked (Unlimited, VSync off)",
    FPS_ACTIVE_UNLOCKED = "Active (%d FPS cap, VSync off)",
    FPS_ACTIVE_DEFAULT = "Active (%d FPS cap, default VSync)",
    FPS_WAITING = "Waiting for game main loop...",
    FPS_UNSUPPORTED = "Native FPS unlock is not supported on this platform",
    FPS_FAILED = "Inactive: %s (see dst_batch_stats.log)",
}

local function NowSec()
    if GLOBAL.os and GLOBAL.os.time then
        return GLOBAL.os.time()
    end
    return 0
end

local cached_batch_mode = "all"
local cached_anim_interp = true
local cached_fps_limit = 0
local cached_status = nil
local cached_status_alive = false

local FPS_PRESETS = { 60, 90, 120, 144, 240, -1, 0 }

local function NormalizeBatchMode(mode)
    if type(mode) == "string" then
        local lower = string.lower(mode)
        if lower == "off" then
            return "off"
        elseif lower == "dxt5_atlas" or lower == "dxt5" or lower == "v4_dxt5" then
            return "dxt5_atlas"
        elseif lower == "rt_atlas" or lower == "rt" or lower == "v4_rt" then
            return "rt_atlas"
        end
    end
    return "all"
end

local function NormalizeAnimInterp(val)
    if val == nil then
        return true
    end
    if type(val) == "boolean" then
        return val
    end
    if type(val) == "number" then
        return val ~= 0
    end
    if type(val) == "string" then
        local lower = string.lower(val)
        return lower ~= "off" and lower ~= "false" and lower ~= "0" and lower ~= "no"
    end
    return true
end

local function NormalizeFpsLimit(val)
    if val == nil then
        return 0
    end
    if type(val) == "string" then
        local lower = string.lower(val)
        if lower == "vsync" or lower == "v-sync" or lower == "sync" or lower == "-1" then
            return -1
        end
        if lower == "unlimited" or lower == "uncapped" or lower == "off" or lower == "none" or lower == "0" then
            return 0
        end
        val = tonumber(lower)
    end
    if type(val) == "number" then
        local n = math.floor(val + 0.5)
        if n == -1 then
            return -1
        end
        if n == 0 then
            return 0
        end
        if n >= 30 and n <= 1000 then
            return n
        end
    end
    return 0
end

local function DecodeJsonSafe(str)
    if type(str) ~= "string" or str == "" or not GLOBAL.json or not GLOBAL.json.decode then
        return nil
    end
    local ok, data = GLOBAL.pcall(GLOBAL.json.decode, str)
    if ok and type(data) == "table" then
        return data
    end
    return nil
end

local function IsStatusAlive(status)
    if type(status) ~= "table" or type(status.ts) ~= "number" then
        return false
    end
    local now = NowSec()
    if now <= 0 then
        return true
    end
    return math.abs(now - status.ts) <= ALIVE_WINDOW_SEC
end

local function LoadSettingsAndStatus(cb)
    if not TheSim or not TheSim.GetPersistentString then
        if cb then
            cb(cached_batch_mode, cached_anim_interp, cached_fps_limit, cached_status, cached_status_alive, false, false, false)
        end
        return
    end

    TheSim:GetPersistentString(SETTINGS_FILE, function(settings_ok, settings_str)
        local settings = settings_ok and DecodeJsonSafe(settings_str) or nil
        TheSim:GetPersistentString(STATUS_FILE, function(status_ok, status_str)
            local status = status_ok and DecodeJsonSafe(status_str) or nil
            local alive = IsStatusAlive(status)

            local has_saved_batch = (settings ~= nil and settings.batch_mode ~= nil)
            local has_saved_anim = (settings ~= nil and settings.anim_interp ~= nil)
            local has_saved_fps = (settings ~= nil and settings.fps_limit ~= nil)

            local batch_mode = cached_batch_mode
            if has_saved_batch then
                batch_mode = NormalizeBatchMode(settings.batch_mode)
            elseif alive and status.batch_mode ~= nil then
                batch_mode = NormalizeBatchMode(status.batch_mode)
            end

            local anim_interp = cached_anim_interp
            if has_saved_anim then
                anim_interp = NormalizeAnimInterp(settings.anim_interp)
            elseif alive and status.anim_requested ~= nil then
                anim_interp = NormalizeAnimInterp(status.anim_requested)
            end

            local fps_limit = cached_fps_limit
            if has_saved_fps then
                fps_limit = NormalizeFpsLimit(settings.fps_limit)
            elseif alive and status.fps_limit ~= nil then
                fps_limit = NormalizeFpsLimit(status.fps_limit)
            end

            cached_batch_mode = batch_mode
            cached_anim_interp = anim_interp
            cached_fps_limit = fps_limit
            cached_status = status
            cached_status_alive = alive

            if cb then
                cb(batch_mode, anim_interp, fps_limit, status, alive, has_saved_batch, has_saved_anim, has_saved_fps)
            end
        end)
    end)
end

local function SaveSettings(batch_mode, anim_interp, fps_limit)
    local norm_batch = NormalizeBatchMode(batch_mode)
    local norm_anim = NormalizeAnimInterp(anim_interp)
    local norm_fps = NormalizeFpsLimit(fps_limit)
    cached_batch_mode = norm_batch
    cached_anim_interp = norm_anim
    cached_fps_limit = norm_fps

    if not TheSim or not TheSim.SetPersistentString or not GLOBAL.json or not GLOBAL.json.encode then
        return
    end

    local payload = GLOBAL.json.encode({
        batch_mode = norm_batch,
        anim_interp = norm_anim,
        fps_limit = norm_fps,
        updated_at = NowSec(),
    })
    TheSim:SetPersistentString(SETTINGS_FILE, payload, false)
end

local function BuildBatchTooltip(status, alive)
    if not alive or type(status) ~= "table" then
        return TEXT.BATCH_TIP_BASE .. TEXT.STATUS_PREFIX .. TEXT.HOST_NOT_DETECTED
    end
    local m = tostring(status.batch_mode or "all")
    local line
    if m == "off" then
        line = TEXT.BATCH_ACTIVE_OFF
    elseif m == "all" then
        line = TEXT.BATCH_ACTIVE_ALL
    elseif m == "dxt5_atlas" then
        line = TEXT.BATCH_ACTIVE_DXT5
    elseif m == "rt_atlas" then
        line = TEXT.BATCH_ACTIVE_RT
    else
        line = string.format(TEXT.BATCH_ACTIVE_CUSTOM, m)
    end
    return TEXT.BATCH_TIP_BASE .. TEXT.STATUS_PREFIX .. line
end

local function BuildAnimTooltip(status, alive)
    if not alive or type(status) ~= "table" then
        return TEXT.ANIM_TIP_BASE .. TEXT.STATUS_PREFIX .. TEXT.HOST_NOT_DETECTED
    end
    local line
    if status.anim_loaded then
        line = status.anim_requested and TEXT.ANIM_OK or TEXT.ANIM_LOADED_DISABLED
    elseif status.anim_failed then
        local reason = tostring(status.anim_reason or "")
        if reason == "sidecar_not_found" then
            line = TEXT.ANIM_MISSING
        elseif reason == "init_failed" then
            line = TEXT.ANIM_INIT_FAILED
        elseif reason == "load_failed" or reason == "missing_exports" then
            line = TEXT.ANIM_LOAD_FAILED
        else
            line = string.format(TEXT.ANIM_ERROR, reason ~= "" and reason or "unknown")
        end
    else
        line = TEXT.ANIM_DISABLED
    end
    return TEXT.ANIM_TIP_BASE .. TEXT.STATUS_PREFIX .. line
end

local function BuildFpsTooltip(status, alive)
    if not alive or type(status) ~= "table" then
        return TEXT.FPS_TIP_BASE .. TEXT.STATUS_PREFIX .. TEXT.HOST_NOT_DETECTED
    end
    local line
    if status.fps_active then
        local lim = NormalizeFpsLimit(status.fps_limit)
        if lim == -1 then
            line = TEXT.FPS_ACTIVE_VSYNC
        elseif lim == 0 then
            line = TEXT.FPS_ACTIVE_UNLIMITED
        elseif lim > 60 then
            line = string.format(TEXT.FPS_ACTIVE_UNLOCKED, lim)
        else
            line = string.format(TEXT.FPS_ACTIVE_DEFAULT, lim)
        end
    else
        local reason = tostring(status.fps_reason or "")
        if reason == "waiting_game" or reason == "init" or reason == "" then
            line = TEXT.FPS_WAITING
        elseif reason == "unsupported_platform" then
            line = TEXT.FPS_UNSUPPORTED
        else
            line = string.format(TEXT.FPS_FAILED, reason)
        end
    end
    return TEXT.FPS_TIP_BASE .. TEXT.STATUS_PREFIX .. line
end

-- Warm up cache at mod init so opening OptionsScreen immediately reflects persisted choices.
LoadSettingsAndStatus(nil)

local function FindSpinnerOptionIndex(options, value)
    for i, opt in ipairs(options) do
        if opt.data == value then
            return i
        end
    end
    return 1
end

local function FindGraphicsTooltipWidgets(graphicsroot, grid_graphics)
    local tooltip_text = nil
    local tooltip_divider = nil
    if graphicsroot and graphicsroot.children then
        for child in pairs(graphicsroot.children) do
            if child ~= grid_graphics then
                if child.SetString and not tooltip_text then
                    tooltip_text = child
                elseif child.SetTexture and not tooltip_divider then
                    tooltip_divider = child
                end
            end
        end
    end
    return tooltip_text, tooltip_divider
end

local function EnsureGridRows(grid, min_rows)
    if not grid or grid.rows >= min_rows then
        return
    end
    for r = grid.rows + 1, min_rows do
        local row = {}
        for c = 1, grid.cols do
            row[c] = nil
        end
        grid.items_by_coords[r] = row
    end
    grid.rows = min_rows
end

local function CreateNativeOptionSpinner(label_text, spinner_data, tooltip_text, tooltip_widget, tooltip_divider)
    -- Matches exact dimensions in scripts/screens/redux/optionsscreen.lua
    local label_width = 200
    local spinner_width = 220
    local spinner_height = 36
    local narrow_field_nudge = -50
    local space_between = 5

    local w = TEMPLATES.LabelSpinner(
        label_text, spinner_data,
        label_width, spinner_width, spinner_height, space_between,
        nil, nil, narrow_field_nudge, nil, nil, tooltip_text)

    local total_width = label_width + spinner_width + space_between
    w.bg = w:AddChild(TEMPLATES.ListItemBackground(total_width + 15, spinner_height + 5))
    w.bg:SetPosition(-40, 0)
    w.bg:MoveToBack()

    local function ongainfocus()
        if tooltip_widget ~= nil and w.tooltip_text ~= nil then
            tooltip_widget:SetString(w.tooltip_text)
            if tooltip_divider ~= nil then
                tooltip_divider:Show()
            end
        end
    end

    local function onlosefocus()
        if w.parent and not w.parent.focus and tooltip_widget ~= nil then
            tooltip_widget:SetString("")
            if tooltip_divider ~= nil then
                tooltip_divider:Hide()
            end
        end
    end

    w.bg.ongainfocus = ongainfocus
    w.bg.onlosefocus = onlosefocus
    w.spinner.ongainfocusfn = ongainfocus
    w.spinner.onlosefocusfn = onlosefocus

    return w, w.spinner
end

AddClassPostConstruct("screens/redux/optionsscreen", function(self)
    if not self.grid_graphics or not self.right_spinners_graphics or not self.options or not self.working then
        return
    end

    local batch_options = {
        { text = TEXT.OFF, data = "off" },
        { text = TEXT.BATCH_OPT_V3, data = "all" },
        { text = TEXT.BATCH_OPT_DXT5, data = "dxt5_atlas" },
        { text = TEXT.BATCH_OPT_RT, data = "rt_atlas" },
    }
    local anim_options = {
        { text = TEXT.OFF, data = false },
        { text = TEXT.ON, data = true },
    }
    local fps_options = {}
    for _, v in ipairs(FPS_PRESETS) do
        local label
        if v == -1 then
            label = TEXT.FPS_VSYNC
        elseif v == 0 then
            label = TEXT.FPS_UNLIMITED
        else
            label = string.format("%d FPS", v)
        end
        table.insert(fps_options, {
            text = label,
            data = v,
        })
    end

    local graphicsroot = self.grid_graphics.parent
    local spinner_tooltip, spinner_tooltip_divider = FindGraphicsTooltipWidgets(graphicsroot, self.grid_graphics)

    self.options.dst_native_batch_mode = cached_batch_mode
    self.working.dst_native_batch_mode = cached_batch_mode
    self.options.dst_native_anim_interp = cached_anim_interp
    self.working.dst_native_anim_interp = cached_anim_interp
    self.options.dst_native_fps_limit = cached_fps_limit
    self.working.dst_native_fps_limit = cached_fps_limit

    self._dst_native_user_edited_batch = false
    self._dst_native_user_edited_anim = false
    self._dst_native_user_edited_fps = false

    local batch_row, batch_spinner = CreateNativeOptionSpinner(
        TEXT.BATCH_LABEL,
        batch_options,
        BuildBatchTooltip(cached_status, cached_status_alive),
        spinner_tooltip,
        spinner_tooltip_divider)
    self._dstNativeBatchRow = batch_row
    self.dstNativeBatchSpinner = batch_spinner

    local anim_row, anim_spinner = CreateNativeOptionSpinner(
        TEXT.ANIM_LABEL,
        anim_options,
        BuildAnimTooltip(cached_status, cached_status_alive),
        spinner_tooltip,
        spinner_tooltip_divider)
    self._dstNativeAnimInterpRow = anim_row
    self.dstNativeAnimInterpSpinner = anim_spinner

    local fps_row, fps_spinner = CreateNativeOptionSpinner(
        TEXT.FPS_LABEL,
        fps_options,
        BuildFpsTooltip(cached_status, cached_status_alive),
        spinner_tooltip,
        spinner_tooltip_divider)
    self._dstNativeFpsLimitRow = fps_row
    self.dstNativeFpsLimitSpinner = fps_spinner

    local function RefreshLiveTooltipIfFocused(row)
        if spinner_tooltip ~= nil and row ~= nil and (row.focus or (row.bg and row.bg.focus) or (row.spinner and row.spinner.focus)) then
            spinner_tooltip:SetString(row.tooltip_text or "")
        end
    end

    local function FindFpsOptionIndex(val)
        local norm = NormalizeFpsLimit(val)
        for i, opt in ipairs(fps_options) do
            if opt.data == norm then
                return i
            end
        end
        return #fps_options
    end

    local function SyncSpinnersFromWorking(update_defaults)
        local b_idx = FindSpinnerOptionIndex(batch_options, self.working.dst_native_batch_mode)
        batch_spinner:SetSelectedIndex(b_idx)
        if update_defaults then
            batch_spinner.default_index = b_idx
        end
        if batch_spinner.SetHasModification then
            batch_spinner:SetHasModification(
                batch_spinner.default_index ~= nil and batch_spinner:GetSelectedIndex() ~= batch_spinner.default_index)
        end

        local a_idx = FindSpinnerOptionIndex(anim_options, self.working.dst_native_anim_interp)
        anim_spinner:SetSelectedIndex(a_idx)
        if update_defaults then
            anim_spinner.default_index = a_idx
        end
        if anim_spinner.SetHasModification then
            anim_spinner:SetHasModification(
                anim_spinner.default_index ~= nil and anim_spinner:GetSelectedIndex() ~= anim_spinner.default_index)
        end

        local f_idx = FindFpsOptionIndex(self.working.dst_native_fps_limit)
        fps_spinner:SetSelectedIndex(f_idx)
        if update_defaults then
            fps_spinner.default_index = f_idx
        end
        if fps_spinner.SetHasModification then
            fps_spinner:SetHasModification(
                fps_spinner.default_index ~= nil and fps_spinner:GetSelectedIndex() ~= fps_spinner.default_index)
        end
    end

    batch_spinner.OnChanged = function(_, data)
        self._dst_native_user_edited_batch = true
        self.working.dst_native_batch_mode = data
        if batch_spinner.SetHasModification then
            batch_spinner:SetHasModification(batch_spinner:GetSelectedIndex() ~= batch_spinner.default_index)
        end
        self:UpdateMenu()
    end

    anim_spinner.OnChanged = function(_, data)
        self._dst_native_user_edited_anim = true
        self.working.dst_native_anim_interp = data
        if anim_spinner.SetHasModification then
            anim_spinner:SetHasModification(anim_spinner:GetSelectedIndex() ~= anim_spinner.default_index)
        end
        self:UpdateMenu()
    end

    fps_spinner.OnChanged = function(_, data)
        self._dst_native_user_edited_fps = true
        self.working.dst_native_fps_limit = data
        if fps_spinner.SetHasModification then
            fps_spinner:SetHasModification(fps_spinner:GetSelectedIndex() ~= fps_spinner.default_index)
        end
        self:UpdateMenu()
    end

    batch_spinner:EnablePendingModificationBackground()
    anim_spinner:EnablePendingModificationBackground()
    fps_spinner:EnablePendingModificationBackground()
    SyncSpinnersFromWorking(true)

    table.insert(self.right_spinners_graphics, batch_spinner)
    local batch_grid_row = #self.right_spinners_graphics
    table.insert(self.right_spinners_graphics, anim_spinner)
    local anim_grid_row = #self.right_spinners_graphics
    table.insert(self.right_spinners_graphics, fps_spinner)
    local fps_grid_row = #self.right_spinners_graphics

    EnsureGridRows(self.grid_graphics, fps_grid_row)
    self.grid_graphics:AddItem(batch_row, 2, batch_grid_row)
    self.grid_graphics:AddItem(anim_row, 2, anim_grid_row)
    self.grid_graphics:AddItem(fps_row, 2, fps_grid_row)

    if self._DoFocusHookups then
        self:_DoFocusHookups()
    end

    local orig_InitializeSpinners = self.InitializeSpinners
    self.InitializeSpinners = function(scr, first)
        orig_InitializeSpinners(scr, first)
        SyncSpinnersFromWorking(false)
    end

    local orig_Save = self.Save
    self.Save = function(scr, cb)
        SaveSettings(scr.working.dst_native_batch_mode, scr.working.dst_native_anim_interp, scr.working.dst_native_fps_limit)
        scr._dst_native_user_edited_batch = false
        scr._dst_native_user_edited_anim = false
        scr._dst_native_user_edited_fps = false
        batch_spinner.default_index = batch_spinner:GetSelectedIndex()
        if batch_spinner.SetHasModification then
            batch_spinner:SetHasModification(false)
        end
        anim_spinner.default_index = anim_spinner:GetSelectedIndex()
        if anim_spinner.SetHasModification then
            anim_spinner:SetHasModification(false)
        end
        fps_spinner.default_index = fps_spinner:GetSelectedIndex()
        if fps_spinner.SetHasModification then
            fps_spinner:SetHasModification(false)
        end
        return orig_Save(scr, cb)
    end

    local function RefreshFromDisk(hydrate_unmodified)
        LoadSettingsAndStatus(function(batch_mode, anim_interp, fps_limit, status, alive)
            if not self.inst or not self.inst:IsValid() then
                return
            end

            batch_row.tooltip_text = BuildBatchTooltip(status, alive)
            anim_row.tooltip_text = BuildAnimTooltip(status, alive)
            fps_row.tooltip_text = BuildFpsTooltip(status, alive)
            RefreshLiveTooltipIfFocused(batch_row)
            RefreshLiveTooltipIfFocused(anim_row)
            RefreshLiveTooltipIfFocused(fps_row)

            if hydrate_unmodified then
                local changed_clean_state = false
                if not self._dst_native_user_edited_batch and self.working.dst_native_batch_mode ~= batch_mode then
                    self.options.dst_native_batch_mode = batch_mode
                    self.working.dst_native_batch_mode = batch_mode
                    changed_clean_state = true
                end
                if not self._dst_native_user_edited_anim and self.working.dst_native_anim_interp ~= anim_interp then
                    self.options.dst_native_anim_interp = anim_interp
                    self.working.dst_native_anim_interp = anim_interp
                    changed_clean_state = true
                end
                if not self._dst_native_user_edited_fps and self.working.dst_native_fps_limit ~= fps_limit then
                    self.options.dst_native_fps_limit = fps_limit
                    self.working.dst_native_fps_limit = fps_limit
                    changed_clean_state = true
                end
                if changed_clean_state then
                    SyncSpinnersFromWorking(true)
                    self:UpdateMenu()
                end
            end
        end)
    end

    RefreshFromDisk(true)

    if self.inst and self.inst.DoPeriodicTask then
        self._dst_native_status_task = self.inst:DoPeriodicTask(1.0, function()
            RefreshFromDisk(false)
        end)
    end

    local orig_OnDestroy = self.OnDestroy
    self.OnDestroy = function(scr)
        if scr._dst_native_status_task then
            scr._dst_native_status_task:Cancel()
            scr._dst_native_status_task = nil
        end
        if orig_OnDestroy then
            return orig_OnDestroy(scr)
        end
    end
end)
