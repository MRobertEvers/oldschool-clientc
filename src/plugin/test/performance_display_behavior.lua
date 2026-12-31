-- Appended to the actual shipped source by plugin_lua_test.c. These checks
-- control time and the canvas pass: what the readout says, and where its panel
-- is. That the canvas pass is above every interface is the engine's.
return { id = 'performance-behavior', on_start = function(host)
    local rects, texts, measures = {}, {}, 0
    -- TORIRS_DISPLAY_RENDERER_ACTIVE's answer, as a TORIRS_RENDERER_* kind.
    local work, memory, renderer, screen = 0, 128 * 1024 * 1024, 0, 30
    local api = {
        config = { show_renderer=true, show_fps=true, show_frame_time=true, show_effective_fps=true,
            show_memory=true, x=10, y=25, text_color=0xffffff, refresh_ms=1000, background_alpha=160 },
        core = {
            frame_work_us=function() return work end,
            screen=function() return screen end,
        },
        client = { memory_bytes=function() return memory end,
            display = { renderer_active = 19 },
            renderer_label = { [0] = 'Software', [1] = 'OpenGL' },
            display_get=function(setting)
                assert(setting == 19, 'the readout asks for the renderer drawing and nothing else')
                return renderer, 0, 6
            end },
    }
    -- Six pixels a letter, twelve a line.
    local font = true
    local graphics = {
        rect = function(...) rects[#rects + 1] = { ... } end,
        text = function(...) texts[#texts + 1] = { ... } end,
        text_width = function(text) measures = measures + 1; return #text * 6 end,
        text_height = function() return font and 12 or nil end,
    }
    local function draw()
        rects, texts = {}, {}
        product.on_draw_canvas(api, graphics)
    end
    local function frame(ev)
        product.on_frame_start(api, ev)
        draw()
    end
    local function shows(text)
        for _, row in ipairs(texts) do
            if row[3] == text then return true end
        end
        return false
    end

    assert(product.on_draw_world == nil, 'the world pass is under the interfaces')
    frame({now_ms=0,drawn_frames=10})
    assert(#texts == 5 and #rects == 1, 'five rows on one panel')
    assert(shows('Renderer: Software'), 'the renderer is named from the first frame')

    -- The panel is at x,y of the canvas, behind its rows, and around them all.
    local panel = rects[1]
    assert(panel[1] == 10 and panel[2] == 25 and panel[6] == 160, 'the panel is where the settings say')
    assert(panel[3] == #'Renderer: Software' * 6 + 10, 'as wide as its widest row')
    assert(panel[4] == 5 * 12 + 4 * 2 + 10, 'as high as its rows')
    for i, row in ipairs(texts) do
        assert(row[1] - #row[3] * 3 == 15, 'every row starts at the same left edge')
        assert(row[2] == 25 + 5 + 12 + (i - 1) * 14, 'the rows stack')
    end

    work=4000
    -- A live renderer switch shows at the next refresh, not at once: it
    -- latches with FPS, whose window straddles the switch anyway.
    renderer=1
    frame({now_ms=10,drawn_frames=10})
    assert(shows('Renderer: Software'), 'the renderer waits for the refresh')
    -- Fifty callbacks, but only fifteen rendered frames in one second.
    for i=1,50 do
        frame({now_ms=i*20,drawn_frames=10+math.floor(i*15/50)})
    end
    assert(shows('FPS: 15.0'), 'FPS must count rendered frames')
    assert(shows('Frame: 4.00 ms'), 'frame time must exclude pacing sleep')
    assert(shows('Effective FPS: 250.0'), 'effective rate uses work time')
    assert(shows('Memory: 128.0 MiB'), 'memory latches on the refresh interval')
    assert(shows('Renderer: OpenGL'), 'a renderer switched live is named at the refresh')
    assert(rects[1][3] == #'Effective FPS: 250.0' * 6 + 10, 'the panel grows with a longer row')
    work=20000
    for i=1,10 do frame({now_ms=1000+i*20,drawn_frames=25+i}) end
    assert(shows('Frame: 20.00 ms'), 'work window evicts old samples')
    assert(rects[1][3] == #'Effective FPS: 250.0' * 6 + 10, 'and does not shrink with a shorter one')
    work=0
    frame({now_ms=1240,drawn_frames=36})
    assert(shows('Frame: 20.00 ms'), 'unmeasured frames do not dilute work')

    local before = measures
    for i=1,20 do frame({now_ms=1240+i*20,drawn_frames=36+i}) end
    assert(measures == before, 'a text that has not changed is not measured again')

    api.config.show_fps=false; api.config.show_effective_fps=false
    api.config.x=160; api.config.y=100; api.config.text_color=0xff00ff
    product.on_config_changed(api)
    draw()
    assert(#texts == 3 and texts[2][3] == 'Frame: 20.00 ms', 'disabled metrics must disappear')
    assert(texts[3][2] == 100 + 5 + 12 + 2 * 14, 'visible lines close gaps')
    assert(texts[1][4] == 0xff00ff, 'the text has its colour')
    assert(rects[1][1] == 160 and rects[1][2] == 100, 'the panel moves with its settings')
    assert(rects[1][3] == #'Memory: 128.0 MiB' * 6 + 10, 'and is fitted anew')
    assert(rects[1][4] == 3 * 12 + 2 * 2 + 10, 'to the rows that are left')
    api.config.background_alpha = 0
    draw()
    assert(#rects == 0 and #texts == 3, 'opacity 0 is the text alone')
    api.config.background_alpha = 160

    memory=2*1024*1024*1024
    frame({now_ms=2300,drawn_frames=60})
    assert(shows('Memory: 2.00 GiB'), 'a gibibyte figure carries two decimals')
    -- A lane that measures nothing says so: nil is never shown as 0.
    memory=nil
    frame({now_ms=3400,drawn_frames=120})
    assert(shows('Memory: not measured'), 'an unmeasured footprint reads "not measured"')

    screen = 10
    draw()
    assert(#rects == 0 and #texts == 0, 'nothing outside the game')
    screen = 30
    font = false
    draw()
    assert(#rects == 0 and #texts == 0, 'no empty panel while the font loads')
    font = true
    for _, key in ipairs({ 'show_renderer', 'show_frame_time', 'show_memory' }) do api.config[key] = false end
    draw()
    assert(#rects == 0 and #texts == 0, 'no panel without a row')
    api.config.show_frame_time = true

    product.on_stop(api)
    -- An unmeasured frame records nothing, so what this row reads is the ring
    -- as the restart left it -- not a sample taken since.
    work=0
    frame({now_ms=5000,drawn_frames=170})
    assert(shows('Frame: 0.00 ms'), 'restart clears measurements')
    host.core.log('performance behavior passed')
end }
