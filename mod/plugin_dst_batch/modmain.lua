-- plugins/plugin_dst_batch/modmain.lua
-- DontStarveLuaJit2 dual-entry plugin Lua face (batching only):
-- 1) Syncs RenderBatchMode config (if not "follow") to client_save/dst_native_settings.
-- 2) Injects the "Native GL Batch" hot-switch spinner directly into Settings -> Graphics.

local ctx = ...
if not ctx or not ctx.is_client or not ctx.is_windows then
    return
end

local function read_opt(key, fallback)
    local val = nil
    if ctx.get_config then
        val = ctx.get_config(key)
    end
    if val == nil and type(GetModConfigData) == "function" then
        val = GetModConfigData(key)
    end
    if val == nil then
        return fallback
    end
    return val
end

if read_opt("EnableRenderBatch", true) == false then
    print("[plugin_dst_batch] disabled by EnableRenderBatch=false")
    return
end

local SETTINGS_FILE = "dst_native_settings"
local STATUS_FILE = "dst_native_status"
local ALIVE_WINDOW_SEC = 10

local g = GLOBAL
local TheSim = TheSim or (g and g.TheSim)
local json_lib = json or (g and g.json)
local os_lib = os or (g and g.os)

local function NowSec()
    if os_lib and os_lib.time then
        return os_lib.time()
    end
    return 0
end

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

local function DecodeJsonSafe(str)
    if type(str) ~= "string" or str == "" or not json_lib or not json_lib.decode then
        return nil
    end
    local ok, data = pcall(json_lib.decode, str)
    if ok and type(data) == "table" then
        return data
    end
    return nil
end

local function WriteBatchModeToDisk(new_mode, only_if_missing)
    if not TheSim or not TheSim.GetPersistentString or not TheSim.SetPersistentString or not json_lib or not json_lib.encode then
        return
    end
    local norm = NormalizeBatchMode(new_mode)
    TheSim:GetPersistentString(SETTINGS_FILE, function(ok, raw)
        local settings = (ok and DecodeJsonSafe(raw)) or {}
        if only_if_missing and settings.batch_mode ~= nil then
            return
        end
        settings.batch_mode = norm
        settings.updated_at = NowSec()
        local enc_ok, payload = pcall(json_lib.encode, settings)
        if enc_ok and type(payload) == "string" then
            TheSim:SetPersistentString(SETTINGS_FILE, payload, false)
        end
    end)
end

local configured_mode = read_opt("RenderBatchMode", "follow")
if configured_mode ~= "follow" and configured_mode ~= "all" and configured_mode ~= "dxt5_atlas" and configured_mode ~= "rt_atlas" and configured_mode ~= "off" then
    configured_mode = "follow"
end

if configured_mode ~= "follow" then
    WriteBatchModeToDisk(configured_mode, false)
else
    WriteBatchModeToDisk("all", true)
end

local function IsChineseLocale()
    local lang = g and g.LanguageTranslator and g.LanguageTranslator.defaultlang
    if type(lang) == "string" then
        if lang == "zh" or lang == "zhr" or lang == "zht" or string.sub(lang, 1, 2) == "zh" then
            return true
        end
    end
    if g and g.LOC and g.LOC.GetLocaleCode then
        local ok, code = pcall(g.LOC.GetLocaleCode)
        if ok and (code == "zh" or code == "zhr" or code == "zht") then
            return true
        end
    end
    return false
end

local function GetText()
    local STRINGS = (g and g.STRINGS) or STRINGS
    if IsChineseLocale() then
        return {
            BATCH_LABEL = "原生渲染合批",
            OFF = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.DISABLED) or "关闭",
            BATCH_OPT_V3 = "V3 多纹理合批",
            BATCH_OPT_DXT5 = "V4 DXT5 图集",
            BATCH_OPT_RT = "V4 RT 图集",
            BATCH_TIP_BASE = "热切换 3 种原生合批方案：V3 多纹理（零额外显存，动态扩展至 25~26 槽）、V4 6×8K DXT5 数组动态图集（~512 MB 显存，单采样槽）、V4 GPU RT 四叉树动态图集（点击应用后约 0.5 秒热生效并自动释放旧图集显存）。",
            STATUS_PREFIX = "\n当前状态：",
            HOST_NOT_DETECTED = "未检测到原生合批插件（plugin_dst_batch.dll 未加载）。",
            BATCH_ACTIVE_ALL = "已启用（V3 动态多纹理 14~26 槽 + 16 材质合批）",
            BATCH_ACTIVE_DXT5 = "已启用（V4 6×8K DXT5 数组动态图集 + V3 兜底）",
            BATCH_ACTIVE_RT = "已启用（V4 GPU FBO RT 四叉树动态图集 + V3 兜底）",
            BATCH_ACTIVE_OFF = "已关闭（原生合批旁路）",
            BATCH_ACTIVE_CUSTOM = "已启用（自定义模式：%s）",
        }
    end
    return {
        BATCH_LABEL = "Native GL Batch",
        OFF = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.DISABLED) or "Disabled",
        BATCH_OPT_V3 = "V3 Multi-Tex",
        BATCH_OPT_DXT5 = "V4 DXT5 Atlas",
        BATCH_OPT_RT = "V4 RT Atlas",
        BATCH_TIP_BASE = "Hot-switch between 3 native batching modes: V3 Multi-Tex (0 extra VRAM, up to 26 slots), V4 6x8K DXT5 Array Atlas (~512 MB VRAM), and V4 GPU RT Quadtree Atlas (hot-applies in ~0.5s on Apply).",
        STATUS_PREFIX = "\nStatus: ",
        HOST_NOT_DETECTED = "Native batch plugin not detected (plugin_dst_batch.dll not loaded).",
        BATCH_ACTIVE_ALL = "Active (V3 dynamic 14..26-slot multi-texture + 16-mat)",
        BATCH_ACTIVE_DXT5 = "Active (V4 6x8K DXT5 array dynamic atlas + V3 fallback)",
        BATCH_ACTIVE_RT = "Active (V4 GPU FBO RT quadtree dynamic atlas + V3 fallback)",
        BATCH_ACTIVE_OFF = "Disabled (bypassed)",
        BATCH_ACTIVE_CUSTOM = "Active (custom mode: %s)",
    }
end

local cached_batch_mode = (configured_mode ~= "follow") and NormalizeBatchMode(configured_mode) or "all"
local cached_status = nil
local cached_status_alive = false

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

local function LoadBatchState(cb)
    if not TheSim or not TheSim.GetPersistentString then
        if cb then
            cb(cached_batch_mode, cached_status, cached_status_alive)
        end
        return
    end
    TheSim:GetPersistentString(SETTINGS_FILE, function(settings_ok, settings_str)
        local settings = settings_ok and DecodeJsonSafe(settings_str) or nil
        TheSim:GetPersistentString(STATUS_FILE, function(status_ok, status_str)
            local status = status_ok and DecodeJsonSafe(status_str) or nil
            local alive = IsStatusAlive(status)

            local batch_mode = cached_batch_mode
            if settings ~= nil and settings.batch_mode ~= nil then
                batch_mode = NormalizeBatchMode(settings.batch_mode)
            elseif alive and status.batch_mode ~= nil then
                batch_mode = NormalizeBatchMode(status.batch_mode)
            end

            cached_batch_mode = batch_mode
            cached_status = status
            cached_status_alive = alive

            if cb then
                cb(batch_mode, status, alive)
            end
        end)
    end)
end

local function BuildBatchTooltip(TEXT, status, alive)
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

local function CreateBatchSpinner(TEMPLATES, label_text, spinner_data, tooltip_text, tooltip_widget, tooltip_divider)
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

local function InjectBatchSpinner(self)
    if self._dstNativeBatchRow then
        return
    end
    if not self.grid_graphics or not self.right_spinners_graphics or not self.options or not self.working then
        return
    end

    local req_ok, TEMPLATES = pcall(require, "widgets/redux/templates")
    if not req_ok or not TEMPLATES then
        return
    end

    local TEXT = GetText()
    local batch_options = {
        { text = TEXT.OFF, data = "off" },
        { text = TEXT.BATCH_OPT_V3, data = "all" },
        { text = TEXT.BATCH_OPT_DXT5, data = "dxt5_atlas" },
        { text = TEXT.BATCH_OPT_RT, data = "rt_atlas" },
    }

    local graphicsroot = self.grid_graphics.parent
    local spinner_tooltip, spinner_tooltip_divider = FindGraphicsTooltipWidgets(graphicsroot, self.grid_graphics)

    self.options.dst_native_batch_mode = cached_batch_mode
    self.working.dst_native_batch_mode = cached_batch_mode
    self._dst_native_user_edited_batch = false

    local batch_row, batch_spinner = CreateBatchSpinner(
        TEMPLATES,
        TEXT.BATCH_LABEL,
        batch_options,
        BuildBatchTooltip(TEXT, cached_status, cached_status_alive),
        spinner_tooltip,
        spinner_tooltip_divider)
    self._dstNativeBatchRow = batch_row
    self.dstNativeBatchSpinner = batch_spinner

    local function RefreshLiveTooltipIfFocused(row)
        if spinner_tooltip ~= nil and row ~= nil and (row.focus or (row.bg and row.bg.focus) or (row.spinner and row.spinner.focus)) then
            spinner_tooltip:SetString(row.tooltip_text or "")
        end
    end

    local function SyncSpinnerFromWorking(update_defaults)
        local b_idx = FindSpinnerOptionIndex(batch_options, self.working.dst_native_batch_mode)
        batch_spinner:SetSelectedIndex(b_idx)
        if update_defaults then
            batch_spinner.default_index = b_idx
        end
        if batch_spinner.SetHasModification then
            batch_spinner:SetHasModification(
                batch_spinner.default_index ~= nil and batch_spinner:GetSelectedIndex() ~= batch_spinner.default_index)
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

    batch_spinner:EnablePendingModificationBackground()
    SyncSpinnerFromWorking(true)

    table.insert(self.right_spinners_graphics, batch_spinner)
    local batch_grid_row = #self.right_spinners_graphics
    EnsureGridRows(self.grid_graphics, batch_grid_row)
    self.grid_graphics:AddItem(batch_row, 2, batch_grid_row)

    if self._DoFocusHookups then
        self:_DoFocusHookups()
    end

    local orig_InitializeSpinners = self.InitializeSpinners
    self.InitializeSpinners = function(scr, first)
        orig_InitializeSpinners(scr, first)
        SyncSpinnerFromWorking(false)
    end

    local orig_Save = self.Save
    self.Save = function(scr, cb)
        local norm = NormalizeBatchMode(scr.working.dst_native_batch_mode)
        cached_batch_mode = norm
        WriteBatchModeToDisk(norm, false)
        scr._dst_native_user_edited_batch = false
        batch_spinner.default_index = batch_spinner:GetSelectedIndex()
        if batch_spinner.SetHasModification then
            batch_spinner:SetHasModification(false)
        end
        return orig_Save(scr, cb)
    end

    local function RefreshFromDisk(hydrate_unmodified)
        LoadBatchState(function(batch_mode, status, alive)
            if not self.inst or not self.inst:IsValid() then
                return
            end
            batch_row.tooltip_text = BuildBatchTooltip(TEXT, status, alive)
            RefreshLiveTooltipIfFocused(batch_row)

            if hydrate_unmodified and not self._dst_native_user_edited_batch and self.working.dst_native_batch_mode ~= batch_mode then
                self.options.dst_native_batch_mode = batch_mode
                self.working.dst_native_batch_mode = batch_mode
                SyncSpinnerFromWorking(true)
                self:UpdateMenu()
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
end

local function HookOptionsScreenCtor()
    local opt_ok, OptionsScreen = pcall(require, "screens/redux/optionsscreen")
    if opt_ok and type(OptionsScreen) == "table" and type(OptionsScreen._ctor) == "function" then
        if not OptionsScreen._dst_batch_hooked then
            OptionsScreen._dst_batch_hooked = true
            local orig_ctor = OptionsScreen._ctor
            OptionsScreen._ctor = function(self, ...)
                orig_ctor(self, ...)
                InjectBatchSpinner(self)
            end
            print("[plugin_dst_batch] hooked OptionsScreen._ctor for Graphics Settings hot-switch")
        end
        return true
    end
    return false
end

LoadBatchState(nil)

if type(AddClassPostConstruct) == "function" then
    AddClassPostConstruct("screens/redux/optionsscreen", InjectBatchSpinner)
    print("[plugin_dst_batch] registered AddClassPostConstruct(optionsscreen), mode=" .. tostring(configured_mode))
elseif type(AddGamePostInit) == "function" then
    AddGamePostInit(function()
        HookOptionsScreenCtor()
    end)
    print("[plugin_dst_batch] registered AddGamePostInit->OptionsScreen._ctor, mode=" .. tostring(configured_mode))
else
    HookOptionsScreenCtor()
end
