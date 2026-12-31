--
-- Performance Display
--
-- A small floating panel for the numbers that answer most client
-- performance questions: which renderer is drawing, rendered frames per
-- second, how long a frame is actually taking, and the client's memory
-- footprint.
--
-- The renderer is named because every other number here depends on it, and
-- because the client switches renderers live: an FPS read without knowing
-- whether it was Software or OpenGL is a number with no unit.
--
-- There are two frame rates here and they mean different things.
--
-- "FPS" is frames counted over the refresh window: what the client actually
-- delivered, which under a frame cap is the cap. "Frame" is api.core.frame_work_us
-- -- the time the frame's WORK took, measured by the shell and closed before
-- the pacing sleep -- averaged over the last FRAME_WINDOW frames, and
-- "Effective FPS" is a second divided by it: the rate the client could hold if
-- nothing were holding it back.
--
-- The distinction is the entire reason the second pair is worth drawing. The
-- frame time can NOT be had by subtracting two api.core.frame_ms stamps: that gap
-- is wall clock, sleep included, so it reads back the cap and effective FPS
-- would be a second copy of FPS. 4 ms of work in a 20 ms budget and 19 ms of
-- work in the same budget are both 50 FPS by the first number and 250 against
-- 53 by the second, and the gap between them is the headroom.
--
-- FPS, memory and the renderer latch on the refresh interval so a late frame does not make
-- them flicker. The work numbers update at frame start: a short window
-- is the whole reason to have one, and a stutter surfaced a second late is one
-- you have stopped looking for. Averaging FRAME_WINDOW frames is what keeps
-- them readable.
--
-- The panel is drawn in the canvas pass (on_draw_canvas): above every in-game
-- interface, and below the right-click menu, the hover text and the click
-- cross. It used to be five text widgets in the world viewport, which any
-- interface opened over the viewport covered. Nothing here is a widget, so the
-- panel takes no clicks and a number that moves costs no layout.
--

---@type torirs.Plugin
local plugin = {
    id = "performance-display",
    title = "FPS and Memory",
    version = "4.0.0",
    config = {
        { key = "show_renderer", type = "bool", default = true, label = "Show renderer" },
        { key = "show_fps", type = "bool", default = true, label = "Show FPS" },
        { key = "show_frame_time", type = "bool", default = true, label = "Show frame time (work)" },
        { key = "show_effective_fps", type = "bool", default = true, label = "Show effective FPS" },
        { key = "show_memory", type = "bool", default = true, label = "Show memory" },
        {
            key = "refresh_ms",
            type = "int",
            default = "1000",
            min = 250,
            max = 5000,
            label = "Refresh interval (ms)"
        },
        { key = "x", type = "int", default = "10", min = 0, max = 4096, label = "X position" },
        { key = "y", type = "int", default = "25", min = 0, max = 4096, label = "Y position" },
        { key = "text_color", type = "color", default = "#FFFFFF", label = "Text colour" },
        { key = "background_alpha", type = "int", default = "160", min = 0, max = 255, label = "Panel opacity (0 = no panel)" },
    },
}

-- How many recent frames the mean work time is taken over. The client's own
-- developer overlay averages its readout over 10, and matching it means the
-- two agree when both are up.
local FRAME_WINDOW = 10

local sample_started_ms = nil
local sample_frames = 0
local sample_drawn_at_start = 0
local sampled_fps = 0
local sampled_memory = nil
-- nil until the host names one: before the first renderer starts there is
-- nothing drawing, and "unknown" says that where a blank would not.
local sampled_renderer = nil

-- Ring of the last FRAME_WINDOW work times in microseconds, with a running sum
-- so the mean costs no loop. `recent_written` is the total ever written, which
-- gives both the write slot and -- until the ring fills -- how many entries
-- are real.
local recent = {}
local recent_written = 0
local recent_total = 0

local function recent_push(work_us)
    local slot = recent_written % FRAME_WINDOW + 1
    recent_total = recent_total - (recent[slot] or 0)
    recent[slot] = work_us
    recent_total = recent_total + work_us
    recent_written = recent_written + 1
end

-- Mean of the window, in microseconds. 0 when nothing has been recorded.
local function recent_mean_us()
    local count = recent_written
    if count > FRAME_WINDOW then count = FRAME_WINDOW end
    if count == 0 then return 0 end
    return recent_total / count
end

-- The renderer drawing now, by name; nil before the host has started one.
local function renderer_name(api)
    local active = api.client.display_get(api.client.display.renderer_active)
    if not active then return nil end
    return api.client.renderer_label[active]
end

local function format_memory(bytes)
    -- nil: not measured on this lane. Never shown as 0.
    if bytes == nil then return "not measured" end
    if bytes >= 1024 * 1024 * 1024 then
        return string.format("%.2f GiB", bytes / (1024 * 1024 * 1024))
    end
    if bytes >= 1024 * 1024 then
        return string.format("%.1f MiB", bytes / (1024 * 1024))
    end
    return string.format("%.0f KiB", bytes / 1024)
end

-- The five rows, in the order they stack. One whose switch is off gives up its
-- place, so turning FPS off moves Frame up rather than leaving a hole.
local METRICS = {
    { key = "renderer", visible = "show_renderer" },
    { key = "fps", visible = "show_fps" },
    { key = "frame", visible = "show_frame_time" },
    { key = "effective", visible = "show_effective_fps" },
    { key = "memory", visible = "show_memory" },
}

local PADDING, ROW_GAP, BACKGROUND = 5, 2, 0x000000
-- api.core.screen() in the game. The title screen has no readout.
local SCREEN_GAME = 30

-- Each row's last text and its width: a text is measured when it changes.
local measured = {}
-- The panel grows to its widest row and does not shrink again until a setting
-- changes, or its edge would twitch with every digit.
local panel_width = 0

local function row_text(key)
    if key == "renderer" then return "Renderer: " .. (sampled_renderer or "unknown") end
    if key == "fps" then return string.format("FPS: %.1f", sampled_fps) end
    if key == "memory" then return "Memory: " .. format_memory(sampled_memory) end
    local work_us = recent_mean_us()
    if key == "frame" then return string.format("Frame: %.2f ms", work_us / 1000) end
    return string.format("Effective FPS: %.1f", work_us > 0 and 1000000 / work_us or 0)
end

function plugin.on_config_changed()
    panel_width = 0
end

function plugin.on_draw_canvas(api, draw)
    if api.core.screen() ~= SCREEN_GAME then return end
    -- nil while the font is on its way; text would draw nothing either.
    local line_height = draw.text_height()
    if not line_height then return end

    local config = api.config
    local rows = {}
    for _, metric in ipairs(METRICS) do
        if config[metric.visible] then
            local text = row_text(metric.key)
            local row = measured[metric.key]
            if not row or row.text ~= text then
                row = { text = text, width = draw.text_width(text) }
                measured[metric.key] = row
            end
            if row.width + 2 * PADDING > panel_width then
                panel_width = row.width + 2 * PADDING
            end
            rows[#rows + 1] = row
        end
    end
    if #rows == 0 then return end

    local step = line_height + ROW_GAP
    if config.background_alpha > 0 then
        draw.rect(config.x, config.y, panel_width, #rows * step - ROW_GAP + 2 * PADDING,
            BACKGROUND, config.background_alpha)
    end
    for i, row in ipairs(rows) do
        -- draw.text centres on x and takes the baseline as y.
        draw.text(config.x + PADDING + row.width // 2,
            config.y + PADDING + (i - 1) * step + line_height, row.text, config.text_color)
    end
end

function plugin.on_frame_start(api, ev)
    -- 0 means the host measured no frame -- a headless run reports nothing, and
    -- so does the first frame. Recording it would drag the mean toward a work
    -- time no frame took.
    local work_us = api.core.frame_work_us()
    if work_us > 0 then
        recent_push(work_us)
    end

    if not sample_started_ms then
        sample_started_ms = ev.now_ms
        sample_drawn_at_start = ev.drawn_frames
        sampled_memory = api.client.memory_bytes()
        sampled_renderer = renderer_name(api)
    else
        -- Frames DRAWN, not on_frame_start calls: the loop runs at the pacer's
        -- rate whether or not it draws, so counting calls reads 50 while the
        -- screen is capped at 15.
        sample_frames = ev.drawn_frames - sample_drawn_at_start
        local elapsed = ev.now_ms - sample_started_ms
        if elapsed >= api.config.refresh_ms then
            sampled_fps = sample_frames * 1000 / elapsed
            sampled_memory = api.client.memory_bytes()
            sampled_renderer = renderer_name(api)
            sample_frames = 0
            sample_started_ms = ev.now_ms
            sample_drawn_at_start = ev.drawn_frames
        end
    end
end

function plugin.on_stop()
    -- A re-enable starts from "Frame: 0.00 ms" rather than from a stale mean.
    sample_started_ms = nil
    sample_frames = 0
    sampled_fps = 0
    sampled_memory = nil
    sampled_renderer = nil
    recent = {}
    recent_written = 0
    recent_total = 0
    measured = {}
    panel_width = 0
end

return plugin
