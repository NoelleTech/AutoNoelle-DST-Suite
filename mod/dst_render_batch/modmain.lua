-- dst_render_batch/modmain.lua
-- Standalone client-only DST Mod (V3 batching only):
-- Injects a simple On/Off toggle for native V3 render batching into Settings -> Graphics.

local SETTINGS_FILE = "dst_native_settings"
local STATUS_FILE = "dst_native_status"
local ALIVE_WINDOW_SEC = 10

local STRINGS = GLOBAL.STRINGS
local TheSim = GLOBAL.TheSim
local TEMPLATES = require("widgets/redux/templates")

local function ReadModOpt(key, fallback)
    if type(GetModConfigData) == "function" then
        local val = GetModConfigData(key)
        if val ~= nil then
            return val
        end
    end
    return fallback
end

if ReadModOpt("EnableRenderBatch", true) == false then
    return
end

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
    BATCH_LABEL = "野生渲染加速",
    ON = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.ENABLED) or "开启",
    OFF = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.DISABLED) or "关闭",
    BATCH_TIP_BASE = "启用「野生渲染加速」原生 V3 渲染合批（动态多纹理槽 + 16 材质 + GPU Mega-VBO + 地面合批），点击应用后约 1 秒生效，无需重启游戏。",
    STATUS_PREFIX = "\n当前状态：",
    HOST_NOT_DETECTED = "未检测到原生加速模块（请确认已安装最新版 DontStarveLuaJit2 并重启游戏）。",
    BATCH_ACTIVE_ON = "已启用（V3 原生渲染合批）",
    BATCH_ACTIVE_OFF = "已关闭（原生合批旁路）",
} or {
    BATCH_LABEL = "WildRender Batch",
    ON = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.ENABLED) or "Enabled",
    OFF = (STRINGS and STRINGS.UI and STRINGS.UI.OPTIONS and STRINGS.UI.OPTIONS.DISABLED) or "Disabled",
    BATCH_TIP_BASE = "Toggle WildRender native V3 render batching (dynamic multi-texture + 16-mat + GPU Mega-VBO + ground batching). Applies in ~1s without restarting.",
    STATUS_PREFIX = "\nStatus: ",
    HOST_NOT_DETECTED = "Native booster not detected (ensure updated DontStarveLuaJit2 is installed and restart the game).",
    BATCH_ACTIVE_ON = "Active (V3 native render batching)",
    BATCH_ACTIVE_OFF = "Disabled (bypassed)",
}

local function NowSec()
    if GLOBAL.os and GLOBAL.os.time then
        return GLOBAL.os.time()
    end
    return 0
end

local function NormalizeBatchEnabled(mode)
    if mode == false then
        return "off"
    end
    if type(mode) == "string" then
        local lower = string.lower(mode)
        if lower == "off" or lower == "0" or lower == "false" or lower == "no" then
            return "off"
        end
    end
    return "v3"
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

local function WriteNativeSettings(batch_mode, only_if_missing)
    if not TheSim or not TheSim.GetPersistentString or not TheSim.SetPersistentString or not GLOBAL.json or not GLOBAL.json.encode then
        return
    end
    TheSim:GetPersistentString(SETTINGS_FILE, function(ok, raw)
        local settings = (ok and DecodeJsonSafe(raw)) or {}
        if only_if_missing and settings.batch_mode ~= nil then
            return
        end
        settings.batch_mode = NormalizeBatchEnabled(batch_mode)
        settings.updated_at = NowSec()
        local enc_ok, payload = GLOBAL.pcall(GLOBAL.json.encode, settings)
        if enc_ok and type(payload) == "string" then
            TheSim:SetPersistentString(SETTINGS_FILE, payload, false)
        end
    end)
end

local cached_batch_mode = "v3"
local cached_status = nil
local cached_status_alive = false

WriteNativeSettings("v3", true)

local function LoadSettingsAndStatus(cb)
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
                batch_mode = NormalizeBatchEnabled(settings.batch_mode)
            elseif alive and status.batch_mode ~= nil then
                batch_mode = NormalizeBatchEnabled(status.batch_mode)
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

local function BuildBatchTooltip(status, alive)
    if not alive or type(status) ~= "table" then
        return TEXT.BATCH_TIP_BASE .. TEXT.STATUS_PREFIX .. TEXT.HOST_NOT_DETECTED
    end
    local m = NormalizeBatchEnabled(status.batch_mode)
    local line = (m == "off") and TEXT.BATCH_ACTIVE_OFF or TEXT.BATCH_ACTIVE_ON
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

local function CreateBatchSpinner(label_text, spinner_data, tooltip_text, tooltip_widget, tooltip_divider)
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

LoadSettingsAndStatus(nil)

AddClassPostConstruct("screens/redux/optionsscreen", function(self)
    if self._dstNativeBatchRow then
        return
    end
    if not self.grid_graphics or not self.right_spinners_graphics or not self.options or not self.working then
        return
    end

    local batch_options = {
        { text = TEXT.OFF, data = "off" },
        { text = TEXT.ON, data = "v3" },
    }

    local graphicsroot = self.grid_graphics.parent
    local spinner_tooltip, spinner_tooltip_divider = FindGraphicsTooltipWidgets(graphicsroot, self.grid_graphics)

    self.options.dst_native_batch_mode = cached_batch_mode
    self.working.dst_native_batch_mode = cached_batch_mode
    self._dst_native_user_edited_batch = false

    local batch_row, batch_spinner = CreateBatchSpinner(
        TEXT.BATCH_LABEL,
        batch_options,
        BuildBatchTooltip(cached_status, cached_status_alive),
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
        local norm = NormalizeBatchEnabled(scr.working.dst_native_batch_mode)
        cached_batch_mode = norm
        WriteNativeSettings(norm, false)
        scr._dst_native_user_edited_batch = false
        batch_spinner.default_index = batch_spinner:GetSelectedIndex()
        if batch_spinner.SetHasModification then
            batch_spinner:SetHasModification(false)
        end
        return orig_Save(scr, cb)
    end

    local function RefreshFromDisk(hydrate_unmodified)
        LoadSettingsAndStatus(function(batch_mode, status, alive)
            if not self.inst or not self.inst:IsValid() then
                return
            end

            batch_row.tooltip_text = BuildBatchTooltip(status, alive)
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
end)
