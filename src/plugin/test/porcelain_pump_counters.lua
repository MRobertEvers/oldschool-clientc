-- A small plugin that describes five text rows, run by plugin_lua_test.c against
-- the REAL Porcelain layer over the shared testbed engine.
--
-- Three things only a file with the real layer under it can say.
--
-- 1. The PUMP is installed. Nothing in this file calls fence or commit, and yet
--    five rows exist on the engine.
--
-- 2. The fence is FIRST and the commit is LAST. `creates` read at the TOP of
--    the first handler is already 5, which it could not be if the runtime
--    called the handler before fencing; and `revalidates` read at the top of
--    the SECOND handler is already 1, which it could not be if nothing
--    committed after the first.
--
-- 3. The STEADY STATE, from the layer's own counters.
local FIRST = 1
local SECOND = 2
local RESET_AT = 16
local READ_AT = 36

local seen = 0
-- The third handler the pump installs. This table declares no on_server_tick
-- at all, so the only thing that can fire this timer is the runtime forwarding
-- the cadence -- which is the shape screenshot.lua's delayed captures depend
-- on and which nothing else in the suite reaches.
local ticks = 0
-- The driver sends exactly this many between the reset and the reading.
local TICKS_SENT = 3

local ROWS = { 'one', 'two', 'three', 'four', 'five' }
local shown = {}

local function compose(api)
    for _, key in ipairs(ROWS) do shown[key] = key end
    if not api.config.show_two then shown.two = '' end
end

local function describe(build)
    for i, key in ipairs(ROWS) do
        build.text({
            key = 'pump_' .. key, text = shown[key], w = 200, h = 15,
            place = { kind = 'inside', on = 'viewport', corner = 'top_left', dx = 10, dy = 15 * i },
        })
    end
end

return {
    id = 'porcelain-pump',
    config = { { key = 'show_two', type = 'bool', default = true, label = 'Show two' } },
    on_start = function(api)
        compose(api)
        assert(api.porcelain.open(), 'the layer is there')
        api.porcelain.describe(describe)
        api.porcelain.every_server_tick(function() ticks = ticks + 1 end)
    end,
    -- Recomposed, not noted: the only thing that can make the next fence
    -- re-describe is the runtime's own note.
    on_config_changed = function(api) compose(api) end,
    on_stop = function(api) api.porcelain.close() end,
    on_frame_start = function(api)
        local before = api.porcelain.counters_read()
        seen = seen + 1
        if seen == FIRST then
            assert(before.creates == 5,
                'the pump fences BEFORE the plugin handler: the five rows already ' ..
                'exist the first time the handler is reached')
            assert(before.describe_runs == 2,
                'and the fence ran its second pass to consume the bind its first raised')
        elseif seen == SECOND then
            assert(before.revalidates == 1,
                'the pump commits: the first frame resolved the layout exactly once')
            -- And it commits at the END of the frame, not before the handler.
            -- A missing commit is NOT a missing revalidate -- the next fence
            -- finds the unflushed epoch and flushes it for you -- so the tell
            -- is the finding it records on the way past. Reading the count
            -- here is how "the commit happened" is distinguished from "the
            -- layer cleaned up after a pump that forgot".
            for _, one in ipairs(api.porcelain.findings()) do
                assert(one.detail ~= 'fence without commit',
                    'the pump commits after the plugin handler: a fence whose commit ' ..
                    'never came is a budget finding, not a silent frame')
            end
        end
        if seen == RESET_AT then
            api.porcelain.counters_reset()
        elseif seen == READ_AT then
            local now = api.porcelain.counters_read()
            api.core.log(string.format(
                'counters engine_calls=%d allocations=%d describe_runs=%d creates=%d ' ..
                'removes=%d setters=%d revalidates=%d property_applies=%d over %d frames',
                now.engine_calls, now.allocations, now.describe_runs, now.creates,
                now.removes, now.setters, now.revalidates, now.property_applies,
                READ_AT - RESET_AT))
            -- The plan's rule, read rather than believed. `property_applies`
            -- is the sharp one: zero means the hash compare short-circuited
            -- the whole property walk, which is the rule. A non-zero here with
            -- zero setters would mean every per-field compare merely happened
            -- to match, which is a second line of defence and not the rule.
            assert(now.describe_runs == 0, 'a settled description must not re-describe')
            assert(now.engine_calls == 0, 'and must make no engine call at all')
            assert(now.allocations == 0, 'and must allocate nothing')
            assert(now.setters == 0, 'and must write no setter')
            assert(now.creates == 0 and now.removes == 0,
                'and must neither create nor remove a row')
            assert(now.revalidates == 0, 'and must cost no layout resolve')
            assert(now.property_applies == 0,
                'and must not walk a single item property set: an unchanged hash is ' ..
                'one compare and nothing else')
            assert(ticks == TICKS_SENT,
                'the pump forwards the server tick: a timer fired although nothing ' ..
                'declares on_server_tick')
            api.core.log('porcelain pump counters verified')
        end
    end,
}
