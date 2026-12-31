-- quest-driver / chat: holding a conversation.
-- Owner: verbs-chat (docs/archive/2026-09/ARCHITECT.md).
--
-- Every click here drives the RESUME seam (D1).  A chatmenu row is
-- cc_create'd text with no cache op and no button type, so a real click
-- builds RESUME_PAUSEBUTTON with action_index -1; a fabricated IF_BUTTON
-- reaches a row the client would never have built.
--
-- Two calls in a row must not both submit: api.drive.pause_pending is checked
-- BY COMPONENT ID before arming, because a player cannot double-submit and a
-- test that can is a test that proves nothing.  Identity for chat.continue_'s
-- click is resolved through api.drive.component -- the qualified
-- "<iface>:<child>" content symbol -- never a numeric id.
--
-- chatmenu's title and rows are cc_create'd at runtime and have no
-- content-pack symbol at all (chatbox_multi_init / chatbox_multi_addoption),
-- so neither api.drive.component nor a plain content-symbol lookup can name
-- one; only the dialog_options_title / dialog_options_row_N revconfig roles
-- can (plan 5.5 said "zero new C" via api.widgets, but nothing exposes
-- api.widgets to a part file other than core.lua -- only api.drive is
-- captured as a chunk-local upvalue in quest_driver/core.lua's core_bind, and
-- extending that is core-scheduler's file, not this pass's to touch -- see
-- the report filed for this pass). api.drive.options/option_row read and
-- identify those roles directly instead, entirely inside verbs-chat's own
-- files.

-- Private helpers hang off QD.chat as PLAIN FIELDS, never a top-level
-- `local`: every one of these eight files is concatenated into ONE chunk
-- before it compiles, so a `local` outside a function body is a register in
-- that single outer function, and only core.lua may spend one (docs/archive/2026-09/ARCHITECT.md
-- section 3, "Only core.lua declares chunk-scope locals").

-- The interface symbols every dialogue-shaped page can mount as, and the
-- fully-qualified continue-child symbol a real click resumes on. objectbox
-- has no continue child at all -- if_addresumebutton arms objectbox:universe
-- itself -- and chatmenu/levelup_display/questscroll are deliberately absent:
-- continuing those is not this verb's job (options goes through chat.choose,
-- levelup/scroll through verbs-read).
QD.chat._continue_symbol_by_iface = {
    chat_left = "chat_left:continue",
    chat_right = "chat_right:continue",
    messagebox = "messagebox:continue",
    messagebox_titled = "messagebox_titled:continue",
    messagebox_url = "messagebox_url:continue",
    objectbox = "objectbox:universe",
    objectbox_double = "objectbox_double:pausebutton",
    -- 633 graphicbox (a sprite beside the text, Daddy's Home's world-map
    -- box): like objectbox, its continue row is cc_created and armed on the root.
    graphicbox = "graphicbox:universe",
}

-- chat.kind()'s bucketing (plan 5.4): several interfaces collapse into one
-- kind because the TEXT verbs (verbs-read) do not need to tell them apart at
-- this level -- only chat.continue_'s exact symbol lookup above does.
QD.chat._kind_by_iface = {
    chat_left = "npc",
    chat_right = "player",
    messagebox = "mesbox",
    messagebox_titled = "mesbox",
    messagebox_url = "mesbox",
    objectbox = "objbox",
    objectbox_double = "objbox",
    graphicbox = "objbox",
    chatmenu = "options",
    levelup_display = "levelup",
    questscroll = "scroll",
}

-- meslayer_enter's switch_int(%varcint5): 7/19 answer resume_countdialog, 8
-- answers resume_namedialog, and every other nonzero value dispatches some
-- other prompt (friend/ignore add-delete, clan name, world search, chat
-- filter, autotyper, quantity-button callback, ...) that must not be typed
-- into blind. 0 and 1 are both "no prompt, ordinary chat line"
-- (meslayer_mode1.cs2: `%varcint5 <= 0 | %varcint5 = 1`).
function QD.chat._meslayer_bucket(mode)
    if mode == 7 or mode == 19 then
        return "count"
    end
    if mode == 8 then
        return "name"
    end
    if mode ~= nil and mode > 1 then
        return "other_input"
    end
    return "none"
end

-- Which page kind is live right now, synchronous, no await. See plan 5.4.
function QD.chat.kind()
    local group_res, group_id = api_drive.modal_group()
    if group_res == "ok" then
        local sym_res, sym = api_drive.symbol_name("interface", group_id)
        if sym_res == "ok" then
            return QD.chat._kind_by_iface[sym] or "none"
        end
        return "none"
    end
    local mode_res, mode = api_drive.meslayer_mode()
    if mode_res ~= "ok" then
        return "none"
    end
    return QD.chat._meslayer_bucket(mode)
end

-- The one sentence every dialogue verb says when there is no dialogue.
--
-- The 2026-09-19 Haiku pilot is the reason it exists. All four quests died at
-- their first `talk_to` (the npc was 250 tiles away -- see player.goto_tile),
-- and what the ledger then showed was not that: it was `chat.choose: rows not
-- ready` and `chat.play: ... expected kind=npc, got none`, three and four rows
-- deep, each one an internal sentence about a container that had not resolved.
-- A verb that is asked to hold a conversation nobody started must say THAT,
-- and point at the step that actually failed -- the talk_to above it -- rather
-- than describe its own empty hands.
--
-- `not_visible` is the result word for it (the fixed vocabulary's "the thing
-- is not on screen"), never `timeout`: there is nothing to wait for, and a
-- verb that waits ten ticks to say so costs every cascading row a deadline.
QD.chat._no_dialogue = "no dialogue is open -- did the talk_to before this succeed?"

-- How long chat.play's first entry waits for the server's answer to a click
-- that is still in flight (QD.chat._await_first_page).
QD.chat._first_page_ticks = 6

-- THE FIRST PAGE OF A CLICK STILL IN FLIGHT.
--
-- A world click whose settle resolved on `map_flag` returned when the CLIENT's
-- route ran out -- the player stands at the loc -- and the op it sent has not
-- been answered yet: the server runs the op on the tick the player arrives
-- there, and its page lands a tick or more after the route's end.  A player
-- waits for that page.  chat.play's first entry used to grade the empty
-- chatbox at once (`no dialogue is open`), and the row after it then clicked
-- again and walked the player off before the page came (ikov,
-- goSearchThievingLever-dialog on the test client: the Search's mesbox never
-- read, the trap never disabled).
--
-- So: when the last click settled on the map flag this tick or the one
-- before, and nothing is up, wait up to QD.chat._first_page_ticks for a page.
-- Returns nil when there is nothing to wait for or the page came, else the
-- failure detail.  The headless client never stamps map_flag (its settle waits
-- for the server's own line), so it never waits here.
function QD.chat._await_first_page(entry)
    local clicked = QD.player._op_in_flight_tick
    if clicked == nil or api_drive.tick() - clicked > 1 then
        return nil
    end
    QD.player._op_in_flight_tick = nil
    if QD.chat.kind() ~= "none" then
        return nil
    end
    local started = api_drive.tick()
    await({
        level = function()
            return QD.chat.kind() ~= "none"
        end,
        note = "chat.play: the first page of a click in flight",
    }, QD.chat._first_page_ticks)
    if QD.chat.kind() ~= "none" then
        return nil
    end
    return "chat.play: entry 1 ('" .. entry .. "'): no page opened in "
        .. (api_drive.tick() - started) .. " ticks after the click before it reached its target "
        .. "(the client's map flag ran out at tick " .. clicked .. "; the server never answered the op "
        .. "with a page)"
end

-- chat.continue_ -- see docs/archive/2026-09/QUEST_DRIVER_PLAN.md 5.4 for the five steps this
-- follows. The await releases on whichever comes first: the client's own ack
-- of the click (resume_answered, scoped to the exact row -- D6), a fresh
-- mount under chat_modal_host (a new page arrived), or the host closing.
-- resume_answered fires the same frame the client drains the click, well
-- before the server's own reply remounts anything -- which is also why a
-- SECOND chat.continue_ called right after the first returns sees
-- pause_pending still active and is refused: only a new mount clears it.
function QD.chat.continue_()
    local group_res, group_id = api_drive.modal_group()
    if group_res ~= "ok" then
        -- Nothing modal AND no meslayer page: there is no conversation at
        -- all, which is a different failure from "the modal that is up has no
        -- continue seam" (answered further down, still `unsupported`, still
        -- naming the interface).
        if QD.chat.kind() == "none" then
            return "not_visible", "chat.continue_: " .. QD.chat._no_dialogue
        end
        return group_res, "chat.continue_: nothing mounted under chat_modal_host"
    end

    local sym_res, sym = api_drive.symbol_name("interface", group_id)
    -- Kept for the detail this verb answers with (trap 12/hollow rule):
    -- named from the SAME `sym` the continue-seam lookup below already
    -- resolved, not a second api_drive.symbol_name call.
    local from_kind = sym_res == "ok" and (QD.chat._kind_by_iface[sym] or "none") or "none"
    local continue_symbol = sym_res == "ok" and QD.chat._continue_symbol_by_iface[sym] or nil
    if not continue_symbol then
        return "unsupported", "chat.continue_: " .. tostring(sym) .. " has no continue seam"
    end

    if QD.chat._resume_outstanding() then
        return "refused", "chat.continue_: a resume is already outstanding"
    end

    -- sub=-1: continue_symbol names the component itself (a leaf resume
    -- button, or objectbox:universe -- the node the role names, not a
    -- child of it). sub=0 asked DriveUi_Component for THAT component's own
    -- child at subid 0, which a leaf has none of, so this returned
    -- not_visible on every real dialogue page (QD-03). content_test.c's
    -- `resume` command (src/game/content_test.c:586) is the same call with
    -- the same -1.
    local com_res, com_id = api_drive.component(continue_symbol, -1)
    if com_res ~= "ok" then
        return com_res, "chat.continue_: " .. continue_symbol
    end

    local armed_res, armed = api_drive.click_armed(com_id)
    if armed_res ~= "ok" or not armed then
        return "not_visible", "chat.continue_: " .. continue_symbol .. " not armed"
    end

    local host_res, host_id = api_drive.component("chatbox:chatmodal", -1)

    local resume_res, resume_detail = api_drive.resume(com_id)
    if resume_res ~= "ok" then
        return resume_res, resume_detail
    end

    local await_result, await_detail = await({
        match = function(ev)
            if ev.kind == "resume_answered" then
                return ev.a == com_id
            end
            if host_res == "ok" and (ev.kind == "sub_mounted" or ev.kind == "sub_closed") then
                return ev.a == host_id
            end
            return false
        end,
        note = "chat.continue_",
    }, 6)
    if await_result ~= "ok" then
        return await_result, await_detail
    end

    local still_res = api_drive.modal_group()
    if still_res ~= "ok" then
        return "closed", "chat.continue_: modal closed"
    end
    return "ok", from_kind .. " -> " .. QD.chat.kind()
end

-- A page's own identity for a settle check: its text (npc/player/mesbox/
-- objbox, the same presented-text read chat.text() uses) or its rows
-- (options) -- so two mounts of the SAME kind in a row (two consecutive
-- "npc:" lines) are not mistaken for still being the first one. Never
-- QD.chat.text()/QD.chat.options() themselves: those await their OWN
-- readiness (chat.text up to 10 ticks; chat.options both rows resolved),
-- and a settle check wants a read of whatever is presented RIGHT NOW, not
-- one more wait stacked on top of the caller's own.
function QD.chat._page_identity(kind)
    if kind == "options" then
        local result, options = api_drive.options()
        return result == "ok" and table.concat(options.rows, "|") or nil
    end
    return QD.read._presented_text(QD.read._text_symbols)
end

-- Waits for the mounted page to actually differ from (before_kind,
-- before_identity) -- kind, or identity for a same-kind remount -- before
-- returning. EDGE + LEVEL (api.drive.await): already different resolves
-- with no yield. A page that never changes just runs out `ticks` -- this is
-- a best-effort settle whose own (result, detail) the caller ignores, not a
-- new failure mode drain/play must branch on.
function QD.chat._settle_change(before_kind, before_identity, ticks)
    return await({
        level = function()
            local kind = QD.chat.kind()
            if kind ~= before_kind then
                return true
            end
            return QD.chat._page_identity(kind) ~= before_identity
        end,
        note = "chat._settle_change",
    }, ticks or 6)
end

-- "This page has been clicked and nothing has answered it yet."
--
-- UITree's pause_pending latch (uitree.h:1610-1615, "the component whose
-- pausebutton has been clicked and whose answer the server still owes"),
-- read through api.drive.pause_pending (DriveChat_PausePending,
-- torirs_plugin_drive_chat.c:91-103).  While it is set, the page that is
-- mounted is the page the LAST click was made ON, not the answer to it, and
-- the client says so in pixels: that component draws "Please wait..." where
-- its own continue prompt belongs (uitree_emit.c:441).  The latch is set by
-- the click and cleared by any interface open or close, so the server's
-- reply -- a remount, or the dialogue closing -- is exactly what clears it.
--
-- chat.continue_ and chat.choose already read it, to refuse a double
-- submit.  This wraps the read once so a THIRD reading of it -- "is what is
-- on screen safe to grade yet" -- says it the same way.
--
-- A read that does not resolve answers `false`: this gates waits, and a
-- driver that cannot ask the question must not wedge every one of them.
function QD.chat._resume_outstanding()
    local pending_res, pending_id = api_drive.pause_pending()
    if pending_res ~= "ok" then
        return false
    end
    return pending_id >= 0
end

-- Waits until the mounted page is READABLE AS THE NEXT PAGE.  Two arms,
-- because either one alone leaves a hole:
--
--   * no resume is outstanding (_resume_outstanding above).  This is the
--     arm that catches a SAME-KIND remount, and it is not a guess about
--     timing: the latch is the client's own record that it clicked and
--     nothing has answered.
--   * and, when the caller names the page its last action was taken on, the
--     mounted page differs from it -- kind, or identity for a same-kind
--     remount, _settle_change's own test.  The latch is dropped by ANY
--     interface open or close, so an unrelated mount landing between the
--     click and its reply can clear it while the clicked page is still the
--     one on screen; the identity arm is what notices that.
--
-- before_kind nil means "this caller has clicked nothing yet" -- entry 1 of
-- a chat.play, whose dialogue was opened by some other verb's click -- and
-- only the latch arm applies.  EDGE + LEVEL (api.drive.await): a page that
-- is already readable resolves with no yield, which is the ordinary case
-- and costs no tick at all.  A page that never becomes readable runs out
-- `ticks` and the caller grades whatever is there with the detail it would
-- have written anyway -- this is a settle, not a new failure mode.
function QD.chat._await_page_ready(before_kind, before_identity, ticks)
    return await({
        level = function()
            if QD.chat._resume_outstanding() then
                return false
            end
            if before_kind == nil then
                return true
            end
            local kind = QD.chat.kind()
            if kind ~= before_kind then
                return true
            end
            return QD.chat._page_identity(kind) ~= before_identity
        end,
        note = "chat._await_page_ready",
    }, ticks or 8)
end

-- Pure Lua loop over chat.kind + the continue seam (plan 5.4). Stops BEFORE
-- clicking stop_at's kind. count/name/other_input/none are non-continue
-- kinds already, so the loop halts on them with no opt-in required. Any
-- result chat.continue_ cannot turn into another page (unsupported, refused,
-- not_visible) propagates straight out.
--
-- Each page's shot must be named for the page actually ON SCREEN when it is
-- taken, not for a stale read that still thinks something else is up. Two
-- things race that: chat.continue_'s own await (its banner above) can
-- resolve on resume_answered -- the CLIENT's ack of the click, fired the
-- same frame -- well before the server's reply actually remounts the next
-- page, so a `kind` read right after continue_() returns "ok" can still
-- describe the page that is CLOSING; and QD.shot itself pumps real frames
-- waiting for its own capture to land (D8/A1: a screenshot is not free),
-- during which that same pending remount can land and change what is on
-- screen out from under a name already decided before the call. Measured
-- 2026-09-19 against real published evidence: drained shots named for the
-- page a step had just left, or already showing the page after it, in both
-- directions.
--
-- So: settle first, name second. QD.chat._settle_change (above) waits,
-- content-first the same way chat.choose's own post-await classification
-- does (its QD-06 banner) and pointer.lua's _settle_after_click does for
-- clicks generally, for the mounted page to actually differ from the one
-- that was up before THIS iteration's continue_. Only once that has
-- resolved (or run out its own clock) does the NEXT iteration read `kind`
-- and take its shot, so the filename and the pixels agree. Keeps
-- QD.shot's own frame-pump semantics untouched (ui.lua) -- this settle runs
-- BEFORE the shot that needs it, not inside QD.shot itself.
function QD.chat.drain(opts)
    opts = opts or {}
    local max_pages = opts.max_pages or 40
    local stop_at = opts.stop_at
    local shots = opts.shots
    if shots == nil then
        shots = true
    end
    local pages = 0

    while true do
        local kind = QD.chat.kind()
        if kind == stop_at then
            return "ok", kind
        end
        if kind == "none" or kind == "count" or kind == "name" or kind == "other_input" then
            return "ok", kind
        end

        pages = pages + 1
        if pages > max_pages then
            return "timeout", kind
        end

        if shots then
            QD.shot(kind)
        end

        -- The settle below runs out its own clock and is never branched on,
        -- so a remount that took longer than it can still land DURING the
        -- QD.shot pump above (a screenshot is not free -- D8/A1). Re-read
        -- once here before clicking: continue_ against that NEW page is
        -- wrong twice over -- for stop_at it burns a page the caller asked
        -- to stop before touching, and for chatmenu/levelup_display/
        -- questscroll it always answers `unsupported` (chat.continue_ has no
        -- seam for those on purpose -- this file's own banner), which ends
        -- drain there instead of reporting the stop_at it had reached.
        -- Measured 2026-09-19: the cook's Talk-to page (~chatnpc_anim) lands
        -- its reply in exactly this window and drain read "chatmenu has no
        -- continue seam" on what was really a clean stop at "options".
        local settled_kind = QD.chat.kind()
        if settled_kind == stop_at then
            return "ok", settled_kind
        end
        if settled_kind == "none" or settled_kind == "count" or settled_kind == "name"
            or settled_kind == "other_input" then
            return "ok", settled_kind
        end

        -- The settle's own baseline is the page that is up RIGHT NOW --
        -- read after the shot's pump, not before it, so a remount that
        -- landed mid-pump does not make the settle below resolve on the
        -- change it has already seen.
        local identity = QD.chat._page_identity(settled_kind)

        -- A box with nothing to click (a messagebox mounted with no resume
        -- button: the empty chatbox a cutscene shows while its cast moves, or
        -- a "working..." box the script replaces itself, A Night at the Theatre's
        -- `~natt_blank_chatbox` / `~natt_mesbox_nocontinue`, RSProx index 1679
        -- [9800], [9831]) is waited out, never clicked: clicking it leaves a
        -- resume outstanding that nothing answers. Not counted as a page.
        if QD.chat._continue_unarmed() then
            pages = pages - 1
            -- Also done when the same box gains its continue: Daddy's Home's
            -- lecture shows each box first with none, then the same text with
            -- one (RSProx 4350 [284] -> [289]).
            await({
                level = function()
                    local kind = QD.chat.kind()
                    if kind ~= settled_kind or QD.chat._page_identity(kind) ~= identity then
                        return true
                    end
                    return not QD.chat._continue_unarmed()
                end,
                note = "chat.drain: unarmed box",
            }, opts.wait_ticks or 120)
            if QD.chat._continue_unarmed() and QD.chat._page_identity(QD.chat.kind()) == identity then
                return "timeout", "chat.drain: a page with no continue stayed up "
                    .. tostring(opts.wait_ticks or 120) .. " tick(s)"
            end
        -- The page already clicked, its resume still unanswered: the script
        -- behind it is acting before its next page (a cutscene's cast walking
        -- between pages, Misthalin Mystery's Sid scene: click [550], next page
        -- [557], RSProx 4336). Waited out, not clicked again and not counted.
        elseif QD.chat._resume_outstanding() then
            pages = pages - 1
            QD.chat._settle_change(settled_kind, identity, opts.wait_ticks or 120)
            if QD.chat._resume_outstanding() and QD.chat._page_identity(QD.chat.kind()) == identity then
                return "timeout", "chat.drain: a clicked page stayed unanswered "
                    .. tostring(opts.wait_ticks or 120) .. " tick(s)"
            end
        else
        local r, d = QD.chat.continue_()
        if r == "closed" then
            return "ok", "closed"
        end
        if r ~= "ok" then
            return r, d
        end

        -- continue_'s own "ok" can land before the server's reply actually
        -- remounts anything (this function's own banner above) -- settle on
        -- the mount really changing before the next iteration trusts `kind`
        -- again.
        QD.chat._settle_change(settled_kind, identity, 6)
        end
    end
end

-- True when the mounted dialogue page has a continue seam whose component is
-- NOT armed (the server opened the box without a resume button) and no
-- resume is outstanding: a page to wait out, not to click.
function QD.chat._continue_unarmed()
    local group_res, group_id = api_drive.modal_group()
    if group_res ~= "ok" then
        return false
    end
    local sym_res, sym = api_drive.symbol_name("interface", group_id)
    if sym_res ~= "ok" then
        return false
    end
    -- The plain messagebox (229), and an objectbox (193) the server left
    -- unarmed: Thurgo's pie box holds with no continue row while he eats
    -- (objbox_setbuttons "" and no events, RSProx index 4370 [552], [555]).
    -- An objectbox's row is cc_create'd and reads no text, so only its
    -- armed bit answers.
    -- And a chat_left / chat_right page sent with nothing to click: Jagex's
    -- timed scenes (Wanted!'s hunt, RSProx index 4464 [2840]: events -1..-1
    -- [] and the continue text blank) put each line up and replace it from
    -- the script.
    if sym ~= "messagebox" and sym ~= "objectbox" and sym ~= "chat_left" and sym ~= "chat_right" then
        return false
    end
    local continue_symbol = QD.chat._continue_symbol_by_iface[sym]
    if not continue_symbol then
        return false
    end
    if QD.chat._resume_outstanding() then
        return false
    end
    local com_res, com_id = api_drive.component(continue_symbol, -1)
    if com_res ~= "ok" then
        return false
    end
    -- An empty continue label is the server's own "nothing to click here"
    -- (the armed bit can outlive the page that set it).
    if sym == "messagebox" or sym == "chat_left" or sym == "chat_right" then
        local text_res, text = api_drive.widget_text(com_id)
        if text_res == "ok" and text == "" then
            return true
        end
    end
    local armed_res, armed = api_drive.click_armed(com_id)
    return armed_res == "ok" and not armed
end

-- Idempotent (already-clear answers ok immediately): the level predicate
-- below is already true before any await registers when nothing is open, so
-- api.drive.await resolves it without ever yielding (EDGE + LEVEL). Also
-- cancels an outstanding count/name prompt -- ToriRSServer_WorldCloseModalEx
-- aborts those server-side, and the same level predicate (mode back to
-- none/other_input-cleared) observes it.
function QD.chat.close()
    local function closed_now()
        local group_res = api_drive.modal_group()
        if group_res == "ok" then
            return false
        end
        local mode_res, mode = api_drive.meslayer_mode()
        if mode_res == "ok" and QD.chat._meslayer_bucket(mode) ~= "none" then
            return false
        end
        return true
    end

    if closed_now() then
        return "ok", "chat.close: already closed"
    end

    -- Named for the hollow rule (trap 12): the caller wants to know what it
    -- closed, not just that something did.
    local before_kind = QD.chat.kind()

    local close_res, close_detail = api_drive.close_modal()
    if close_res ~= "ok" then
        return close_res, close_detail
    end

    local await_res, await_detail = await({ level = closed_now, note = "chat.close" }, 6)
    if await_res ~= "ok" then
        return await_res, await_detail
    end
    return "ok", "chat.close: closed " .. tostring(before_kind)
end

-- The osrs239 "dialog" for a count/name prompt is chat_input
-- (chatbox:input), disambiguated only by the meslayer mode VarC -- refuse to
-- type blind, or the digits/letters land in ordinary chat as a public
-- message (plan 5.4).
function QD.chat.count(n)
    local mode_res, mode = api_drive.meslayer_mode()
    if mode_res ~= "ok" then
        return mode_res, "chat.count: meslayer_mode"
    end
    -- 16 is the make-menu's own X (meslayer_skillmulti), answered in the client.
    if mode ~= 7 and mode ~= 19 and mode ~= 16 then
        return "unsupported", "chat.count: not a quantity prompt (mode=" .. tostring(mode) .. ")"
    end

    -- Scriptrun has no chatbox to type into: its count_answer sends the
    -- RESUME_P_COUNTDIALOG the client's Enter would. The client has no such verb.
    if api_drive.count_answer ~= nil then
        local ans_res, ans_detail = api_drive.count_answer(n)
        if ans_res ~= "ok" then
            return ans_res, "chat.count: " .. tostring(ans_detail)
        end
        return "ok", "chat.count: entered " .. tostring(n)
    end

    local text_res, text_detail = QD.text(tostring(n))
    if text_res ~= "ok" then
        return text_res, text_detail
    end
    local key_res, key_detail = QD.key("enter")
    if key_res ~= "ok" then
        return key_res, key_detail
    end

    local await_res, await_detail = await({
        level = function()
            local m2, mode2 = api_drive.meslayer_mode()
            return m2 == "ok" and mode2 ~= 7 and mode2 ~= 19 and mode2 ~= 16
        end,
        note = "chat.count",
    }, 6)
    if await_res ~= "ok" then
        return await_res, await_detail
    end
    return "ok", "chat.count: entered " .. tostring(n)
end

-- t.player.add_friend(name) -> "ok" | "refused" | "not_visible" | "unsupported", detail
-- The friends list's Add Friend as its name prompt sends it: FRIENDLIST_ADD with the
-- name, on both lanes (api_drive.friend_add: scriptrun's d_friend_add, the client's
-- lua_drive_friend_add). The list updates when the server answers; nothing waits here.
-- A Yama duo's partner can join only a mutual friend (the Voice's Join).
function QD.player.add_friend(name)
    if api_drive.friend_add == nil then
        return "unsupported", "player.add_friend: this binary has no api_drive.friend_add"
    end
    return api_drive.friend_add(tostring(name))
end

function QD.chat.name_entry(text)
    local mode_res, mode = api_drive.meslayer_mode()
    if mode_res ~= "ok" then
        return mode_res, "chat.name_entry: meslayer_mode"
    end
    if mode ~= 8 then
        return "unsupported", "chat.name_entry: not a name prompt (mode=" .. tostring(mode) .. ")"
    end

    local text_res, text_detail = QD.text(text)
    if text_res ~= "ok" then
        return text_res, text_detail
    end
    local key_res, key_detail = QD.key("enter")
    if key_res ~= "ok" then
        return key_res, key_detail
    end

    local await_res, await_detail = await({
        level = function()
            local m2, mode2 = api_drive.meslayer_mode()
            return m2 == "ok" and mode2 ~= 8
        end,
        note = "chat.name_entry",
    }, 6)
    if await_res ~= "ok" then
        return await_res, await_detail
    end
    return "ok", "chat.name_entry: entered '" .. tostring(text) .. "'"
end

-- RESUME_P_NAMEDIALOG with `text`, sent the way an interface's own
-- clientscript sends it rather than typed into the chat prompt: the house
-- advertisement board's row arrow (poh_board_send_name) answers a
-- p_namedialog_wait that opened no prompt, so there is no meslayer to type
-- into. Scriptrun binds api.drive.resume_namedialog; a client without it
-- answers "unsupported".
function QD.chat.resume_name(text)
    if not api_drive.resume_namedialog then
        return "unsupported", "chat.resume_name: no resume_namedialog on this drive"
    end
    return api_drive.resume_namedialog(tostring(text))
end

-- RESUME_P_OBJDIALOG with `obj`: the client's item search answered (the Grand
-- Exchange's "What would you like to buy?", RSProx index 4426 [90]). Scriptrun
-- binds api.drive.resume_objdialog; a client, which searches by typing, answers
-- "unsupported".
function QD.chat.resume_obj(obj)
    if not api_drive.resume_objdialog then
        return "unsupported", "chat.resume_obj: no resume_objdialog on this drive"
    end
    return api_drive.resume_objdialog(tonumber(obj))
end

-- RESUME_P_STRINGDIALOG with `text`, which Tutorial Island's display name box
-- sends unasked when its name is looked up. The client gets there by typing
-- (t.text) and pressing "Look up name"; scriptrun, with no clientscripts,
-- binds api.drive.resume_stringdialog instead, and a client answers
-- "unsupported".
function QD.chat.resume_string(text)
    if not api_drive.resume_stringdialog then
        return "unsupported", "chat.resume_string: no resume_stringdialog on this drive"
    end
    return api_drive.resume_stringdialog(tostring(text))
end

-- api.drive.options reads dialog_options_title/_row_N directly (verbs-chat's
-- own C, see torirs_plugin_drive_chat.c): ready only once rows 1 and 2 both
-- resolve -- RUNCLIENTSCRIPT is held to the tick fence (app_cs2_flush.c:71,
-- drained at rs_gameproto_exec.c:2194), so the container can be mounted and
-- still empty for a frame, and row 1 alone can answer mid-rebuild.
function QD.chat.options()
    local result, options = api_drive.options()
    if result ~= "ok" then
        return QD.chat._no_options_result(result), "chat.options: " .. QD.chat._why_no_options()
    end
    return "ok", options.rows
end

function QD.chat.options_title()
    local result, options = api_drive.options()
    if result ~= "ok" then
        return QD.chat._no_options_result(result),
            "chat.options_title: " .. QD.chat._why_no_options()
    end
    return "ok", options.title
end

-- "There is no dialogue" is `not_visible`, whatever api.drive.options'
-- reader happened to answer -- the detail explains, the result word is the
-- one the fixed vocabulary keeps for "it is not on screen" and the one a
-- quest file branches on.
function QD.chat._no_options_result(result)
    if QD.chat.kind() == "none" then
        return "not_visible"
    end
    return result
end

-- Why api_drive.options answered nothing, said in terms of the SCREEN rather
-- than of the reader: no dialogue at all, some other page, or a chatmenu
-- whose rows really are still mid-rebuild (the one case "rows not ready"
-- always meant and the only one it describes).
function QD.chat._why_no_options()
    local kind = QD.chat.kind()
    if kind == "none" then
        return QD.chat._no_dialogue
    end
    if kind ~= "options" then
        return "the page on screen is " .. kind .. ", not an options list"
    end
    return "rows not ready"
end

-- The interface that opened -- or, failing that, closed -- OUTSIDE the chat
-- modal while a choose's click was being served, named: "shopmain (3824)
-- opened" where the symbol pack knows the group, "interface 3824 opened"
-- where it does not, nil where nothing did.  `watch` is the table
-- QD.chat.choose fills from its own await (below).
function QD.chat._choose_other_screen(watch)
    local id = watch.screen
    local verb = "opened"
    if id == nil then
        id = watch.closed
        verb = "closed"
    end
    if id == nil then
        return nil
    end
    local name_res, name = api_drive.symbol_name("interface", id)
    if name_res == "ok" and name ~= nil and name ~= "" then
        return name .. " (" .. tostring(id) .. ") " .. verb
    end
    return "interface " .. tostring(id) .. " " .. verb
end

-- The newest chat line the server printed since `serial`, or nil.  (api_drive
-- .messages answers newest-first -- torirs_plugin_drive_state.c -- so the
-- first row past the cursor IS the newest.)  A serial of -1 means the
-- pre-click read itself failed and nothing may be concluded from the ring.
function QD.chat._choose_new_line(serial)
    if serial == nil or serial < 0 then
        return nil
    end
    local result, rows = api_drive.messages()
    if result ~= "ok" or type(rows) ~= "table" then
        return nil
    end
    for i = 1, #rows do
        if rows[i].serial ~= nil and rows[i].serial > serial
            and type(rows[i].text) == "string" and rows[i].text ~= "" then
            return rows[i].text
        end
    end
    return nil
end

-- Grade a choose whose click has already been served.  `title`/`rows` are the
-- menu as it was CLICKED; `screen` names an interface that opened or closed
-- outside the chat modal while it was served and `line` the newest chat line
-- the server printed, either of them nil for "nothing did".
--
-- THE MENU COMING BACK BYTE-IDENTICAL DECIDES NOTHING BY ITSELF.  It is the
-- shape of the server's own replay -- chat.rs2:251-263's `[proc,p_choice_open]`
-- is re-called by `~p_choice2..5`'s `while (last_slot < 1 | last_slot > N)`
-- loop, which re-sends the same header and the same options, prints no chat
-- line and opens no other screen -- and that is a real refusal every caller
-- must see.  But it is ALSO exactly what a choose that worked perfectly reads
-- like when the row's handler ends in a screen of its own: NOTHING closes the
-- chatmenu, so the menu still sitting under ~openshop's shopmain
-- (razmire_keelgan.rs2:246 -> :289 -> shop.rs2:95's `if_openmain_side`) is the
-- menu that was clicked -- unchanged, and already answered.  Graded on the
-- menu alone, that landed click was called `refused, 'stale reopen'` and took
-- Shades of Mort'ton's whole shop leg with it (build/quest_gate/mortton/
-- ledger.tsv row 53, and its shot shows the open shop).
--
-- So: ask what else changed first.  Only an unchanged menu with nothing else
-- changed is the replay.
function QD.chat._choose_verdict(title, rows, screen, line)
    local now_kind = QD.chat.kind()
    if now_kind ~= "options" then
        return "ok", "chat.choose: page changed"
    end

    local now_options_res, now_options = api_drive.options()
    if now_options_res ~= "ok" then
        return "ok", "chat.choose: page changed"
    end
    local now_rows = now_options.rows
    local now_title = now_options.title

    local identical = now_title == title and #now_rows == #rows
    if identical then
        for i, text in ipairs(rows) do
            if now_rows[i] ~= text then
                identical = false
                break
            end
        end
    end
    if not identical then
        return "ok", "chat.choose: options changed"
    end
    if screen ~= nil then
        return "ok", "chat.choose: the options are unchanged -- nothing closes "
            .. "a chatmenu whose row opened a screen -- but " .. tostring(screen)
            .. " while the click was served"
    end
    if line ~= nil then
        return "ok", "chat.choose: the options are unchanged, but the server "
            .. "answered: " .. tostring(line)
    end
    return "refused", "stale reopen"
end

-- selector is a 1-based row index or an exact row text (plan 5.5). Rows are
-- cc_create'd with no cache op and no button type: a real click builds
-- RESUME_PAUSEBUTTON with action_index -1, through api.drive.option_row's
-- identity seam.
function QD.chat.choose(selector)
    local options_res, options = api_drive.options()
    if options_res ~= "ok" then
        return QD.chat._no_options_result(options_res),
            "chat.choose: " .. QD.chat._why_no_options()
    end
    local rows = options.rows
    local title = options.title

    -- Three selector forms (plan 5.5 + the chat.play pattern form): a
    -- 1-based row index, an exact row text, or a "/lua pattern/" string
    -- (leading and trailing "/", the body matched against each row's text
    -- with string.find, first row wins) -- for a row whose text varies by
    -- content (an item name, a quantity) where the author cannot spell it
    -- exactly.
    local row_index = nil
    if type(selector) == "number" then
        if rows[selector] ~= nil then
            row_index = selector
        end
    elseif type(selector) == "string" and #selector >= 2
        and selector:sub(1, 1) == "/" and selector:sub(-1) == "/" then
        local pattern = selector:sub(2, -2)
        for i, text in ipairs(rows) do
            if text:find(pattern) then
                row_index = i
                break
            end
        end
    else
        for i, text in ipairs(rows) do
            if text == selector then
                row_index = i
                break
            end
        end
    end
    if not row_index then
        return "no_row", "chat.choose: " .. tostring(selector)
    end

    if QD.chat._resume_outstanding() then
        return "refused", "chat.choose: a resume is already outstanding"
    end

    local com_res, com_id = api_drive.option_row(row_index)
    if com_res ~= "ok" then
        return com_res, "chat.choose: row " .. tostring(row_index)
    end

    -- Resolved before resume(), same as chat.continue_ (QD-03: sub=-1 names
    -- the host component itself, not a child of it).
    local host_res, host_id = api_drive.component("chatbox:chatmodal", -1)

    -- What the screen is BESIDE this menu, read before the click so the
    -- verdict below can tell the server's replay from an answer that landed
    -- somewhere else (see QD.chat._choose_verdict's banner).  `screen` is
    -- filled by the await's own match(), which is handed EVERY drive event --
    -- a descriptor that names no `event` leaves the kind filter at -1
    -- (torirs_plugin_drive.c's drive_pump_once) -- and app_boot.c:1203/1273
    -- stamp a=target_uid b=interface_id on the mounted and the queued edge
    -- alike, so a mount outside chat_modal_host is one comparison away.
    -- The watch is armed only when the host component RESOLVED: with no uid
    -- to compare against, every mount would look foreign and the replay
    -- detection -- which is load-bearing for every real refusal -- would be
    -- the thing that broke.
    local watch = { host = nil, screen = nil, closed = nil, serial = -1 }
    if host_res == "ok" then
        watch.host = host_id
    end
    local serial_res, serial = api_drive.message_serial()
    if serial_res == "ok" then
        watch.serial = serial
    end

    local resume_res, resume_detail = api_drive.resume(com_id)
    if resume_res ~= "ok" then
        return resume_res, resume_detail
    end

    -- QD-06: resume_answered is the CLIENT's own ack of the click -- it
    -- fires the same frame the click drains, well before the server's own
    -- reply remounts anything (see chat.continue_'s banner above). Ending
    -- the wait on it meant classify() below ran while the old chatmenu was
    -- still mounted unchanged, so every successful choose read back its OWN
    -- pre-click snapshot and was misclassified "refused, stale reopen".
    -- Release on the server's reply instead -- a fresh mount or a close
    -- under chat_modal_host -- or on the deadline, and only then classify.
    local await_result, await_detail = await({
        match = function(ev)
            if watch.host == nil then
                return false
            end
            local mine = ev.a == watch.host
            if not mine then
                if ev.kind == "sub_mounted" or ev.kind == "sub_opened" then
                    watch.screen = watch.screen or ev.b
                elseif ev.kind == "sub_closed" then
                    watch.closed = watch.closed or ev.b
                end
            end
            if ev.kind == "sub_mounted" or ev.kind == "sub_closed" then
                return mine
            end
            return false
        end,
        note = "chat.choose",
    }, 5)
    if await_result ~= "ok" and await_result ~= "timeout" then
        return await_result, await_detail
    end

    -- Classify.  This runs whether the release above was the server's reply
    -- or the deadline -- a deadline with the rows still exactly as sent IS
    -- the stale-reopen shape (CC_DELETEALL rebuilds the same group in place,
    -- so no fresh chat_modal_host mount need fire to release the await early
    -- on that path) -- and it is the deadline path a ~openshop row takes,
    -- because a screen mounted outside the chat modal releases nothing here.
    return QD.chat._choose_verdict(
        title, rows,
        QD.chat._choose_other_screen(watch),
        QD.chat._choose_new_line(watch.serial))
end

-- ---------------------------------------------------------------- chat.play
--
-- A scripted walk over a whole conversation: an author states the pages the
-- dialogue is expected to show, in order, instead of hand-writing a
-- drain/choose pair per page and a shot per step (README's own broken
-- example -- test/quests/README.md, replaced by phase 3 -- was exactly that
-- hand-written shape, and forgetting the shot is the failure mode plan
-- section 5 calls out). Every entry is read against whatever the PREVIOUS
-- entry's own action already settled onto -- continue_/choose/count/
-- name_entry each already await their own fresh mount -- so chat.play itself
-- never calls `await`; it only reads chat.kind()/chat.text()/chat.options(),
-- all synchronous.
--
-- Entries (see docs/archive/2026-09/QUEST_SUITE_KIT.md's phase 2 table):
--   "npc:<substr>"     current page must be kind "npc", text contains
--                       substr; then continue_.
--   "player:<substr>"  same, kind "player".
--   "mesbox:<substr>"  same, kind "mesbox".
--   "options"          current page must be kind "options"; a bare check --
--                       it does not click anything, the NEXT entry (a
--                       "choose:") does. Two "options" in a row past the
--                       first is a stuck-page bug in the LIST, same as a
--                       missing "choose:" -- chat.play does not guess a row.
--   "choose:<sel>"     kind must be "options"; <sel> is passed straight to
--                       chat.choose (exact row text, 1-based index text is
--                       NOT accepted here -- only the string forms -- or a
--                       "/lua pattern/", chat.choose's own third form).
--   "*"                any ONE page of kind npc/player/mesbox/objbox (the
--                       kinds continue_ has a seam for); continue_'d with no
--                       text check. Landing on options/count/name/none is a
--                       mismatch here -- there is nothing generic to click.
--   "npc:*"/"player:*"/"mesbox:*"  same wildcard, but pinned to that one
--                       kind (unlike bare "*", which accepts any of the
--                       four) -- for a page whose text is not worth spelling
--                       but whose KIND the author still wants checked.
--   "count:<n>"        kind must be "count"; chat.count(n).
--   "name:<text>"      kind must be "name"; chat.name_entry(text).
--   "end"              kind must be "none" (the dialogue already closed);
--                       terminal, no action.
--
-- Fails on the first mismatch, returning ("mismatch", detail) with the page
-- kind and (where the kind carries one) its text in detail; a verb called
-- along the way (continue_/choose/count/name_entry) that itself answers
-- something other than "ok" propagates that exact (result, detail) instead
-- of being reworded into "mismatch" -- the caller sees whichever failure
-- actually happened.
--
-- Succeeds with ("ok", "<N> page(s): kind:fragment, ...") -- one
-- "kind:fragment" per entry matched, in order, the fragment being the first
-- ~30 characters of the page's own text where an entry read one (npc/
-- player/mesbox, tags stripped) or the entry itself otherwise (choose/
-- count/name/end), or for "*" the page it actually continued past
-- ("*=npc 'Hello Effendi!'"), the whole joined string capped at ~480
-- characters.
-- Never ("ok", nil) -- chat.play used to be the hollow rule's own textbook
-- case (QUEST_AUTHORING.md trap 12): a verb whose successful answer IS
-- legitimately informative cannot go through t.exec unless it says so.
--
-- Screenshots: each entry gets exactly one shot, taken as soon as it starts
-- (so a mismatch still leaves a picture of the page that did not match),
-- named "<kind>-p<N>" where N is this call's own 1-based page ordinal and
-- <kind> is the entry's EXPECTED kind ("npc", "player", "mesbox", "options"
-- for both a bare "options" and a "choose:", "count", "name", "none" for
-- "end", "any" for "*") -- e.g. "npc-p1", "options-p2", "npc-p3". The
-- filename's actual ordering prefix ("NN-") is QD.core_next_shot's own
-- run-wide counter, reached the only way any part file reaches it: through
-- QD.shot. chat.play supplies a distinguishing suffix, never a second
-- counter of its own.
--
-- A page whose frame is byte-identical to the last shot this run wrote is
-- not WRITTEN (ui.lua's QD.shot, torirs_plugin_drive_ui.c's banner) -- but
-- it is still REQUESTED, rendered and awaited here, and that is the part
-- this file depends on: the frame pump these calls buy is what the two
-- banners below ("`kind` is read AFTER the shot") are built on, and it is
-- unchanged. Only the file is dropped, afterwards, once its bytes turn out
-- to match. Consecutive pages of a real dialogue differ, so in practice the
-- ones this suppresses are the pages nothing moved on.
QD.chat._play_kind_by_prefix = {
    npc = "npc",
    player = "player",
    mesbox = "mesbox",
    -- objectbox / objectbox_double / graphicbox: a box with its text graded
    -- like a mesbox's ("objbox:You find a variety").
    objbox = "objbox",
    count = "count",
    name = "name",
}

-- One chat.play entry -> {kind=, action=, arg=}, or nil, detail on a
-- malformed entry ("unsupported" at the call site -- a bad LIST is not a
-- mismatch against a live page, it is the test itself being unrunnable).
function QD.chat._play_parse(entry)
    if entry == "options" then
        return { kind = "options", action = "expect" }
    end
    if entry == "*" then
        return { kind = "any", action = "any" }
    end
    if entry == "end" then
        return { kind = "none", action = "end" }
    end

    local colon = entry:find(":", 1, true)
    if not colon then
        return nil, "chat.play: malformed entry '" .. tostring(entry) .. "'"
    end
    local prefix = entry:sub(1, colon - 1)
    local arg = entry:sub(colon + 1)

    if prefix == "choose" then
        return { kind = "options", action = "choose", arg = arg }
    end

    local kind = QD.chat._play_kind_by_prefix[prefix]
    if not kind then
        return nil, "chat.play: unknown entry '" .. tostring(entry) .. "'"
    end
    if kind == "count" then
        local n = tonumber(arg)
        if not n then
            return nil, "chat.play: count: needs a number, got '" .. tostring(arg) .. "'"
        end
        return { kind = "count", action = "count", arg = n }
    end
    if kind == "name" then
        return { kind = "name", action = "name", arg = arg }
    end
    return { kind = kind, action = "text", arg = arg }
end

-- What the live page currently is, for a mismatch's detail -- the kind, plus
-- its text (npc/player/mesbox) or its rows (options), read fresh so the
-- detail shows what actually mounted, not the entry that expected something
-- else.
function QD.chat._play_describe(kind)
    if kind == "npc" or kind == "player" or kind == "mesbox" or kind == "objbox" then
        -- The raw presented read, NOT QD.chat.text(): this runs only on a
        -- path that is already failing, and the one thing it owes that row
        -- is the sentence on screen RIGHT NOW.  chat.text() would spend up
        -- to ten more ticks waiting for a readiness this page has just been
        -- found not to have, then answer `timeout` -- replacing the quoted
        -- sentence a reader needs with the name of the wait that hid it.
        local text = QD.read._presented_text(QD.read._text_symbols)
        return kind .. " text=" .. (text ~= nil and ("'" .. tostring(text) .. "'") or "<nothing presented>")
    end
    if kind == "options" then
        local opt_res, rows = QD.chat.options()
        return "options rows=" .. (opt_res == "ok" and table.concat(rows, "|") or tostring(rows))
    end
    return kind
end

-- A page named for a person: its kind plus the first words of its text
-- (npc/player/mesbox/objbox), or its rows (options).  Read raw, like
-- _play_describe, and short: it goes into every "*" entry's summary.
function QD.chat._play_page_name(kind)
    if kind == "options" then
        local result, options = api_drive.options()
        if result == "ok" then
            return "options[" .. table.concat(options.rows, "|"):sub(1, 40) .. "]"
        end
        return "options"
    end
    local text = QD.read._presented_text(QD.read._text_symbols)
    if text == nil then
        return kind
    end
    return kind .. " '" .. QD.read._strip_tags(tostring(text)):sub(1, 24) .. "'"
end

-- Before entry `index` is graded: the click the previous entry made must have
-- been ANSWERED.  nil when it was (or when nothing was clicked yet and no
-- resume is outstanding); otherwise (result, detail) for chat.play to return.
--
-- The answer to a continue is the server's next mount or close, and the
-- client's pause_pending latch (_resume_outstanding) is up until it lands.
-- A page the server follows with a p_delay and no if_close keeps the latch
-- up for that whole delay, which is legitimate -- so a latch still up when
-- the first 8-tick readiness wait runs out gets a second 8 ticks of its own.
--
-- A latch still up after that is not a race this verb can win by waiting:
-- the server has taken the click and nothing it runs will ever answer it.
-- desertrescue, seam23 (build/quest_gate/s23cr_full1, TORIRSSERVER_VERBOSE):
-- Al Shabim's [opnpc1] opened "Hello Effendi!" and was then DROPPED by the
-- one-parked-script rule ("dropping [proc,chatnpc_anim], which suspended
-- while [proc,mercenary_attack] waits"), and the click on it answered "no
-- trigger for [if_button0,chat_left:continue]".  chat.play used to walk
-- straight into continue_ there and report its double-submit refusal, "a
-- resume is already outstanding" -- which named the driver as the culprit
-- for a page no script owned.  The row now says what happened: which
-- entry's click, on which page, went unanswered, and where to look.
--
-- Third answer, (nil, note): the latch DID clear, but only in the second
-- wait.  A page nobody owns is also cleared by whatever script closes the
-- chatbox next (Al Shabim's orphan was closed ~10 ticks later by the parked
-- ~mercenary_attack), and the entry that follows then reads "the dialogue
-- closed" -- true, and useless without the note that the click before it
-- went unanswered all that time.  chat.play appends the note to that entry's
-- failure detail; on success it is dropped (a long legitimate p_delay).
function QD.chat._play_await_answer(index, entry, acted_kind, acted_identity, acted_page)
    local started = api_drive.tick()
    QD.chat._await_page_ready(acted_kind, acted_identity, 8)
    if not QD.chat._resume_outstanding() then
        return nil
    end
    local clicked
    if acted_kind == nil then
        clicked = "a click made before this chat.play (the page up is "
            .. QD.chat._play_page_name(QD.chat.kind()) .. ")"
    else
        clicked = "entry " .. (index - 1) .. "'s click on " .. tostring(acted_page)
    end
    await({
        level = function()
            return not QD.chat._resume_outstanding()
        end,
        note = "chat.play: answer to the last click",
    }, 8)
    if not QD.chat._resume_outstanding() then
        return nil, " [" .. clicked .. " was unanswered ('Please wait...') for "
            .. (api_drive.tick() - started) .. " ticks before the page changed -- a long p_delay "
            .. "after the page, or a page no script was parked on (TORIRSSERVER_VERBOSE=1 prints the "
            .. "server's 'dropping [...]' line)]"
    end
    return "timeout", "chat.play: entry " .. index .. " ('" .. entry .. "'): the server never answered "
        .. clicked .. " in " .. (api_drive.tick() - started) .. " ticks -- the page still says "
        .. "'Please wait...' and no script took the resume (an orphaned page: the script that "
        .. "opened it was dropped or is not parked on it; TORIRSSERVER_VERBOSE=1 prints the "
        .. "server's 'dropping [...]' line)"
end

function QD.chat.play(list)
    local summary = {}
    -- The page THIS call's last SUBMITTING entry acted on (continue_/
    -- choose/count/name_entry), for _await_page_ready's identity arm.  nil
    -- through entry 1: whatever opened the dialogue was another verb's
    -- click, and this call has no page of its own to compare against yet --
    -- there the latch arm is the whole readiness test, and it is enough
    -- (QD.chat._await_page_ready's banner).
    local acted_kind = nil
    local acted_identity = nil
    -- The same page, described for a person (kind plus the first words of
    -- its text, or its rows): what a detail names when the answer to the
    -- click on it never came.
    local acted_page = nil

    for index, entry in ipairs(list) do
        local parsed, parse_detail = QD.chat._play_parse(entry)
        if not parsed then
            return "unsupported", parse_detail
        end

        -- THE PAGE MUST BE READY BEFORE IT IS GRADED.  chat.play read
        -- whatever was mounted with no readiness test at all, so a page the
        -- PREVIOUS entry has already clicked -- still up, drawing "Please
        -- wait...", the server's remount in flight -- was graded as the
        -- answer to that click.  chat.continue_ and chat.choose have always
        -- read the same latch (to refuse a double submit); chat.play never
        -- did, and the t.ticks(N) a quest file writes in front of it is a
        -- guess that cannot be right for every machine.
        --
        -- Ernest the Chicken, 2026-09-20 (build/quest_gate/haunted
        -- ledger.tsv row 55, shot 68-ernest-thanks-FAIL.png): Oddenstein's
        -- "Let's get this fixed then." page resumes into mes/p_delay(2)/
        -- mes/p_delay(2)/~change_ernest before Ernest's own page opens
        -- (professor_oddenstein.rs2:86-92), and BOTH pages are kind `npc`,
        -- so neither chat.kind() nor the t.ticks(5) in haunted.lua could
        -- tell them apart.  The next chat.play read the old page's sentence
        -- and failed on it, and five rows behind it failed too.
        local ready_res, ready_detail = QD.chat._play_await_answer(index, entry, acted_kind,
            acted_identity, acted_page)
        if ready_res ~= nil then
            return ready_res, ready_detail
        end
        -- ready_detail with a nil result is the slow-answer note (above).
        local answer_note = ready_detail or ""

        -- The click before this chat.play may still be in flight: wait for its
        -- page before grading an empty chatbox (QD.chat._await_first_page).
        if index == 1 and parsed.action ~= "end" then
            local first_detail = QD.chat._await_first_page(entry)
            if first_detail ~= nil then
                QD.shot(parsed.kind .. "-p" .. index)
                return "not_visible", first_detail
            end
        end

        -- Same race chat.drain's own banner documents (measured 2026-09-19:
        -- the cook's Talk-to page lands its reply during exactly this
        -- window): continue_/choose/count/name_entry can all return "ok" on
        -- the CLIENT's own resume_answered ack, well before the server's
        -- reply actually remounts the next page. QD.shot pumps real
        -- frames while it waits for its capture, and the previous entry's
        -- click can land during exactly that pump -- so `kind` is read
        -- AFTER the shot, never before it, or this entry grades the page
        -- that was still closing, not the one that is actually live.
        QD.shot(parsed.kind .. "-p" .. index)
        local actual_kind = QD.chat.kind()

        -- NOTHING IS ON SCREEN. Every entry but "end" wants a page to read or
        -- click, so this is `not_visible` -- the page is absent -- and not a
        -- `mismatch`, which means "a page is up and it is the wrong one".
        -- The pilot's four quests all died here reading "expected kind=npc,
        -- got none" while the real failure was the talk_to two rows above
        -- (see QD.chat._no_dialogue). An entry deeper into the list says
        -- something else, because by then a conversation DID start and then
        -- ended early, and pointing at the talk_to would be pointing at the
        -- one step that worked.
        if actual_kind == "none" and parsed.action ~= "end" then
            if index == 1 then
                return "not_visible", "chat.play: entry 1 ('" .. entry .. "'): "
                    .. QD.chat._no_dialogue
            end
            return "not_visible", "chat.play: entry " .. index .. " ('" .. entry
                .. "'): the dialogue closed after " .. (index - 1) .. " page(s)" .. answer_note
        end
        -- Overridden below for a "text" action that actually reads one;
        -- everything else summarises as the LIST entry it matched, capped
        -- the same 30 characters (this file's own banner above).
        local fragment = entry:sub(1, 30)

        if parsed.action == "expect" or parsed.action == "text" then
            if actual_kind ~= parsed.kind then
                return "mismatch", "chat.play: entry " .. index .. " ('" .. entry
                    .. "') expected kind=" .. parsed.kind .. ", got " .. QD.chat._play_describe(actual_kind) .. answer_note
            end
            if parsed.action == "text" then
                local text_res, text = QD.chat.text()
                if text_res ~= "ok" then
                    return "mismatch", "chat.play: entry " .. index .. " ('" .. entry
                        .. "') text unread (" .. tostring(text_res) .. "): " .. tostring(text)
                end
                local stripped = QD.read._strip_tags(text)
                -- "npc:*"/"player:*"/"mesbox:*": the same wildcard bare "*"
                -- is, pinned to one kind (this file's own banner above) --
                -- kind already checked above, so skip the substring check
                -- rather than searching the page for a literal "*".
                if parsed.arg ~= "*" and not stripped:find(parsed.arg, 1, true) then
                    return "mismatch", "chat.play: entry " .. index .. " ('" .. entry .. "') "
                        .. actual_kind .. " text does not contain '" .. parsed.arg
                        .. "' -- text='" .. tostring(text) .. "'"
                end
                fragment = stripped:sub(1, 30)
                -- Read BEFORE the click: this is the page the NEXT entry's
                -- readiness wait must see the back of.
                acted_kind, acted_identity = actual_kind, QD.chat._page_identity(actual_kind)
                acted_page = QD.chat._play_page_name(actual_kind)
                local r, d = QD.chat.continue_()
                if r ~= "ok" then
                    return r, "chat.play: entry " .. index .. " continue_ -- " .. tostring(d)
                end
            end

        elseif parsed.action == "choose" then
            if actual_kind ~= "options" then
                return "mismatch", "chat.play: entry " .. index .. " ('" .. entry
                    .. "') expected options, got " .. QD.chat._play_describe(actual_kind)
            end
            acted_kind, acted_identity = actual_kind, QD.chat._page_identity(actual_kind)
            acted_page = QD.chat._play_page_name(actual_kind)
            local r, d = QD.chat.choose(parsed.arg)
            if r ~= "ok" then
                return r, "chat.play: entry " .. index .. " ('" .. entry .. "') choose -- " .. tostring(d)
            end

        elseif parsed.action == "count" then
            if actual_kind ~= "count" then
                return "mismatch", "chat.play: entry " .. index .. " ('" .. entry
                    .. "') expected count, got " .. QD.chat._play_describe(actual_kind)
            end
            acted_kind, acted_identity = actual_kind, QD.chat._page_identity(actual_kind)
            acted_page = QD.chat._play_page_name(actual_kind)
            local r, d = QD.chat.count(parsed.arg)
            if r ~= "ok" then
                return r, "chat.play: entry " .. index .. " ('" .. entry .. "') count -- " .. tostring(d)
            end

        elseif parsed.action == "name" then
            if actual_kind ~= "name" then
                return "mismatch", "chat.play: entry " .. index .. " ('" .. entry
                    .. "') expected name, got " .. QD.chat._play_describe(actual_kind)
            end
            acted_kind, acted_identity = actual_kind, QD.chat._page_identity(actual_kind)
            acted_page = QD.chat._play_page_name(actual_kind)
            local r, d = QD.chat.name_entry(parsed.arg)
            if r ~= "ok" then
                return r, "chat.play: entry " .. index .. " ('" .. entry .. "') name_entry -- " .. tostring(d)
            end

        elseif parsed.action == "end" then
            if actual_kind ~= "none" then
                return "mismatch", "chat.play: entry " .. index .. " ('end') expected no dialogue, got "
                    .. QD.chat._play_describe(actual_kind)
            end

        elseif parsed.action == "any" then
            if actual_kind == "options" or actual_kind == "count" or actual_kind == "name"
                or actual_kind == "none" then
                return "mismatch", "chat.play: entry " .. index
                    .. " ('*') cannot blindly continue past " .. QD.chat._play_describe(actual_kind) .. answer_note
            end
            acted_kind, acted_identity = actual_kind, QD.chat._page_identity(actual_kind)
            acted_page = QD.chat._play_page_name(actual_kind)
            -- "*" matched whatever was up; the summary names THAT page, so a
            -- reader can see which page each wildcard graded.
            fragment = "*=" .. acted_page
            local r, d = QD.chat.continue_()
            if r ~= "ok" then
                return r, "chat.play: entry " .. index .. " ('*') on " .. acted_page
                    .. " continue_ -- " .. tostring(d)
            end
        end

        summary[#summary + 1] = parsed.kind .. ":" .. fragment
    end

    -- THE LAST CLICK IS OWED AN ANSWER TOO, and nothing inside the loop ever
    -- waits for it.
    --
    -- The readiness wait above runs BEFORE an entry, so entries 2..N each
    -- make the PREVIOUS entry's click safe to grade.  Entry N's click has no
    -- entry behind it, so chat.play handed back inside the very tick it had
    -- just clicked in -- and what a quest file does next is read exactly what
    -- the conversation was for: the item that was handed over, the varp that
    -- moved, the xp that was paid.  The server writes those DURING a tick and
    -- transmits them at the END of it, so a read taken in the same tick is a
    -- read of the world from before the conversation.
    --
    -- Sheep Herder, 2026-09-21 (build/quest_gate/sh_feed_probe/ledger.tsv).
    -- Councillor Halgrive's accept ends ~mesbox(...) / inv_add(inv,
    -- poisoned_feed, 1) / %sheepherderquest = ^..._dr_orbon
    -- (councillor_halgrive.rs2:54-58), and the whole nineteen-page
    -- conversation costs THREE server ticks -- several pages are clicked
    -- inside one tick -- so the add and chat.play's return fall in the same
    -- one.  Five readings of that backpack, taken one after another with
    -- nothing else between them, answered: immediately 0, again 0, after the
    -- resume latch cleared 0, after t.settle() 0, after ONE SERVER TICK 1.
    -- Neither the latch nor a settle is the boundary; the tick is.
    --
    -- That is also why halgrive.feed_granted passed before the readiness wait
    -- landed and failed after it.  The wait moved the loop a few frames
    -- earlier inside the tick and the quest file's read crossed back over the
    -- transmit boundary -- the boundary was always there, and every green row
    -- that read a dialogue's effect was on the lucky side of it.
    --
    -- Two conditions, in order, and only when this call actually submitted
    -- something (a list of pure `expect`/`end` entries clicked nothing, so
    -- there is no answer outstanding and nothing to wait for):
    --   * the last click has been ANSWERED -- _await_page_ready's own two
    --     arms, so `ok` from chat.play also means the page it left behind is
    --     the one the server sent, not the one it clicked;
    --   * and that answer's tick has ENDED, so everything else the server
    --     wrote in it has been transmitted.
    if acted_kind ~= nil then
        QD.chat._await_page_ready(acted_kind, acted_identity, 8)
        QD.ticks(1)
    end

    local joined = table.concat(summary, ", ")
    if #joined > 480 then
        joined = joined:sub(1, 480)
    end
    return "ok", #summary .. " page(s): " .. joined
end

-- ============================================================ t.game
--
-- Minigames a quest must WIN, played through the same clicks a person makes.
-- Seam24 rune_draw_strategy (2026-09-28); the board, 2026-11-23.
--
--   t.game.runedraw(policy) -> ("ok", reading) | refused | mismatch | timeout | ...
--
-- ONE game of Robin's Runedraw (Ghosts Ahoy), from the page talk_to on
-- `ahoy_robin` leaves up (his "Yes, I'll give you a game." options) or from
-- the board already open, to Robin's menu after the settlement pages (left
-- open: the caller picks another game or the third row).  `reading` is
-- { outcome = "won"|"lost", mine, robin, draws, holds, debt (the sum his
-- pages say he owes; nil when no page names it), signed (true once he signed
-- the bow), pages, menu (true when his options page is up), text }.
--
-- THE GAME IS INTERFACE 9 (`ahoy_runedraw`), as RSProx recorded it and
-- quest_ghostsahoy/osrs243/ahoy_manual.rs2 plays it since 96a05ddce9 -- not
-- the dialogue pages this verb was first written for.  The 25-coin stake goes
-- with the "Yes" page.  A ten-rune bag (Air 1 .. Nature 9 and the Death
-- rune), each draw uniform over what is left.  The player's Draw puts a rune
-- in his row (runedraw_score_l is his total) and Robin draws ONE rune 2-4
-- ticks later (runedraw_score_r), then "Your turn"; Robin never holds.  After
-- the player's Hold Robin draws every tick until he is AHEAD (the player
-- loses) or draws the Death rune (the player wins).  Either Death rune ends
-- it at once: "You win!" / "You lose!" in runedraw_totalscore_l, and the
-- board closes three ticks later.  There is no level game.
--
-- Every choice is made from what the board shows -- the two totals, so the
-- runes out of the bag (each value is drawn once, so a total's step names the
-- rune) -- never from a server read.
--
-- THE POLICY.  With Robin a fixed rule and the bag exact, QD.game._runedraw_turn
-- computes P(win) of every state (runes out, the player's total) under the
-- best reply, memoised over at most 512 * 46 states: 53.0% won, against
-- 50.0% for always drawing (ghostsahoy.lua's loop) and 10% for holding at once.
--
-- `policy` is nil or "optimal" for that, or a function(state) -> "draw"|"hold"
-- (state = { out = {[v]=true}, mine, robin, left }) for a test that wants to
-- measure something else.

QD.game = {}

-- Rune values out of the bag, as a bitmask over bits 1..9 (bit v = value v):
-- their sum and how many runes (Death included) are still in the bag, one
-- table each, built on first use so the search below reads instead of loops.
function QD.game._runedraw_tables()
    if QD.game._runedraw_sum_of ~= nil then
        return
    end
    local sum_of, left_of = {}, {}
    for mask = 0, 1023, 2 do
        local total, left = 0, 10
        for v = 1, 9 do
            if (mask >> v) & 1 == 1 then
                total = total + v
                left = left - 1
            end
        end
        sum_of[mask], left_of[mask] = total, left
    end
    QD.game._runedraw_sum_of, QD.game._runedraw_left_of = sum_of, left_of
end

-- The search is ~20,000 states, more than one resume's instruction budget
-- (torirs_plugin_lua.c PLUGIN_LUA_STEP_BUDGET), so it gives the frame back
-- every 400 states; it runs before the first press, once per driver life.
QD.game._runedraw_work = 0
function QD.game._runedraw_count()
    QD.game._runedraw_work = QD.game._runedraw_work + 1
    if QD.game._runedraw_work >= 400 then
        QD.game._runedraw_work = 0
        QD.ticks(1)
    end
end

QD.game._runedraw_memo_turn = {}
QD.game._runedraw_memo_hold = {}

-- After the player's Hold: Robin draws until he is ahead or draws Death
-- ([if_button,ahoy_runedraw:runedraw_btn_hold]).  P(the player wins).
function QD.game._runedraw_hold(mask, mine)
    local key = mask * 64 + mine
    local memo = QD.game._runedraw_memo_hold[key]
    if memo ~= nil then
        return memo
    end
    QD.game._runedraw_count()
    local left = QD.game._runedraw_left_of[mask]
    local robin = QD.game._runedraw_sum_of[mask] - mine
    local value = 1 / left -- his Death rune
    for v = 1, 9 do
        if (mask >> v) & 1 == 0 and robin + v <= mine then
            value = value + QD.game._runedraw_hold(mask | (1 << v), mine) / left
        end
    end
    QD.game._runedraw_memo_hold[key] = value
    return value
end

-- The player's turn at its best reply: P(win) and "draw"/"hold".  A Draw is
-- the player's rune (Death loses) and then Robin's one rune (Death wins).
function QD.game._runedraw_turn(mask, mine)
    local key = mask * 64 + mine
    local memo = QD.game._runedraw_memo_turn[key]
    if memo ~= nil then
        return memo[1], memo[2]
    end
    QD.game._runedraw_count()
    local hold = QD.game._runedraw_hold(mask, mine)
    local left = QD.game._runedraw_left_of[mask]
    local draw = 0
    for v = 1, 9 do
        if (mask >> v) & 1 == 0 then
            local after = mask | (1 << v)
            local robin_left = QD.game._runedraw_left_of[after]
            local reply = 1 / robin_left
            for w = 1, 9 do
                if (after >> w) & 1 == 0 then
                    reply = reply + QD.game._runedraw_turn(after | (1 << w), mine + v) / robin_left
                end
            end
            draw = draw + reply / left
        end
    end
    local value, choice = draw, "draw"
    if hold > draw then
        value, choice = hold, "hold"
    end
    QD.game._runedraw_memo_turn[key] = { value, choice }
    return value, choice
end

function QD.game._runedraw_mask(state)
    local mask = 0
    for v = 1, 9 do
        if state.out[v] then
            mask = mask | (1 << v)
        end
    end
    return mask
end

function QD.game._runedraw_describe(state)
    local out = {}
    for v = 1, 9 do
        if state.out[v] then
            out[#out + 1] = tostring(v)
        end
    end
    return "out={" .. table.concat(out, ",") .. "} mine=" .. state.mine .. " robin=" .. state.robin
end

-- The board as the client shows it now, or nil when it is not open.  Raw
-- texts: an empty total is "" and means 0.
QD.game._RUNEDRAW_TEXTS = {
    mine = "ahoy_runedraw:runedraw_score_l", robin = "ahoy_runedraw:runedraw_score_r",
    left = "ahoy_runedraw:runedraw_totalscore_l", right = "ahoy_runedraw:runedraw_totalscore_r",
}
function QD.game._runedraw_board()
    local board = {}
    for key, sym in pairs(QD.game._RUNEDRAW_TEXTS) do
        local cr, id = api_drive.component(sym, -1)
        if cr ~= "ok" then
            return nil
        end
        local tr, text = api_drive.widget_text(id)
        if tr ~= "ok" then
            return nil
        end
        board[key] = QD.read._strip_tags(tostring(text or ""))
    end
    local sr, shown = QD.ui.shown("ahoy_runedraw:runedraw_layer_draw")
    board.my_turn = sr == "ok" and shown == true
    board.mine_n = tonumber(board.mine) or 0
    board.robin_n = tonumber(board.robin) or 0
    if board.left == "You win!" then
        board.outcome = "won"
    elseif board.left == "You lose!" then
        board.outcome = "lost"
    end
    return board
end

-- Fold Robin's total into `state`: his step is the rune he drew.
function QD.game._runedraw_robin_total(state, total)
    if total == state.robin then
        return nil
    end
    local rune = total - state.robin
    if rune < 1 or rune > 9 or state.out[rune] then
        return "Robin's total went " .. state.robin .. " -> " .. total .. " with "
            .. QD.game._runedraw_describe(state)
    end
    state.out[rune] = true
    state.robin = total
    return nil
end

function QD.game._runedraw_press(button)
    local wr, widget = QD.ui.widget("ahoy_runedraw:" .. button)
    if wr ~= "ok" then
        return wr, "no component ahoy_runedraw:" .. button
    end
    return QD.ui.invoke(widget, 1)
end

function QD.game.runedraw(policy)
    if policy ~= nil and policy ~= "optimal" and type(policy) ~= "function" then
        return "unsupported", "game.runedraw: policy is nil, \"optimal\" or a function(state), not "
            .. tostring(policy)
    end
    QD.game._runedraw_tables()
    if policy == nil or policy == "optimal" then
        QD.game._runedraw_turn(0, 0) -- the whole table, before the first press
    end
    local state = {
        out = {}, mine = 0, robin = 0, my_dead = false, robin_dead = false, draws = 0, holds = 0,
        outcome = nil, debt = nil, signed = false, pages = 0, text = {}, menu = false,
    }
    if QD.game._runedraw_board() == nil then
        -- Robin's pages before his menu ("Would you sign this oak longbow
        -- for me?" ...), continued as a person does.
        local kind = QD.chat.kind()
        local lead = 0
        while (kind == "npc" or kind == "player") and lead < 8 do
            lead = lead + 1
            local pr, pd = QD.chat.play({ "*" })
            if pr ~= "ok" then
                return pr, "game.runedraw: continue to Robin's menu -- " .. tostring(pd)
            end
            kind = QD.chat.kind()
        end
        if kind ~= "options" then
            return "refused", "game.runedraw: no game was offered -- a " .. tostring(kind)
                .. " page is up, not Robin's options"
        end
        local pr, pd = QD.chat.play({ "choose:Yes, I'll give you a game." })
        if pr ~= "ok" then
            return "refused", "game.runedraw: no game was played -- choose 'Yes, I'll give you a game.' -> "
                .. tostring(pr) .. " " .. tostring(pd)
        end
        -- The player says it back ("Yes, I'll give you a game.") and the
        -- board opens on that page's click.
        local orr, od = "timeout", "the board did not open"
        for _ = 1, 4 do
            if QD.game._runedraw_board() ~= nil then
                orr = "ok"
                break
            end
            local k = QD.chat.kind()
            if k == "player" or k == "npc" or k == "mesbox" then
                QD.chat.play({ "*" })
            end
            orr, od = QD.ui.await_open("ahoy_runedraw", 3)
            if orr == "ok" then
                break
            end
        end
        if orr ~= "ok" then
            return "refused", "game.runedraw: no game was played -- the board never opened ("
                .. tostring(od) .. ")"
        end
    end
    local board = nil
    for turn = 1, 12 do
        -- Wait for the player's turn, or the end of the game.
        local wr = QD.await({
            level = function()
                board = QD.game._runedraw_board()
                return board == nil or board.outcome ~= nil or board.my_turn
            end,
            note = "game.runedraw: waiting for my turn",
        }, 8)
        if wr ~= "ok" then
            return "timeout", "game.runedraw: the turn never came back -- " .. QD.game._runedraw_describe(state)
        end
        if board == nil or board.outcome ~= nil then
            break
        end
        local problem = QD.game._runedraw_robin_total(state, board.robin_n)
        if problem ~= nil then
            return "mismatch", "game.runedraw: " .. problem
        end
        if board.mine_n ~= state.mine then
            return "mismatch", "game.runedraw: the board shows my total " .. board.mine_n
                .. ", the pages read " .. QD.game._runedraw_describe(state)
        end
        local choice
        if policy == nil or policy == "optimal" then
            _, choice = QD.game._runedraw_turn(QD.game._runedraw_mask(state), state.mine)
        else
            choice = policy({
                out = state.out, mine = state.mine, robin = state.robin,
                left = QD.game._runedraw_left_of[QD.game._runedraw_mask(state)],
            })
        end
        if choice ~= "draw" and choice ~= "hold" then
            return "unsupported", "game.runedraw: the policy answered " .. tostring(choice)
                .. ", not \"draw\" or \"hold\""
        end
        state.text[#state.text + 1] = choice
        if choice == "draw" then
            local pr, pd = QD.game._runedraw_press("runedraw_btn_draw")
            if pr ~= "ok" then
                return pr, "game.runedraw: Draw -> " .. tostring(pd)
            end
            state.draws = state.draws + 1
            -- My rune lands in the press's tick: my total moves, or the Death
            -- rune ends it.
            local dr = QD.await({
                level = function()
                    board = QD.game._runedraw_board()
                    return board == nil or board.outcome ~= nil or board.mine_n ~= state.mine
                end,
                note = "game.runedraw: waiting for my rune",
            }, 4)
            if dr ~= "ok" then
                return "timeout", "game.runedraw: the Draw landed no rune -- " .. QD.game._runedraw_describe(state)
            end
            if board ~= nil and board.mine_n ~= state.mine then
                local rune = board.mine_n - state.mine
                if rune < 1 or rune > 9 or state.out[rune] then
                    return "mismatch", "game.runedraw: my total went " .. state.mine .. " -> "
                        .. board.mine_n .. " with " .. QD.game._runedraw_describe(state)
                end
                state.out[rune] = true
                state.mine = board.mine_n
            elseif board ~= nil and board.outcome == "lost" then
                state.my_dead = true
            end
        else
            local pr, pd = QD.game._runedraw_press("runedraw_btn_hold")
            if pr ~= "ok" then
                return pr, "game.runedraw: Hold -> " .. tostring(pd)
            end
            state.holds = state.holds + 1
            local hr = QD.await({
                level = function()
                    board = QD.game._runedraw_board()
                    if board ~= nil and board.robin_n ~= state.robin then
                        QD.game._runedraw_robin_total(state, board.robin_n)
                    end
                    return board == nil or board.outcome ~= nil
                end,
                note = "game.runedraw: Robin draws after my Hold",
            }, 14)
            if hr ~= "ok" then
                return "timeout", "game.runedraw: no result after Hold -- " .. QD.game._runedraw_describe(state)
            end
            break
        end
    end
    if board ~= nil then
        local problem = QD.game._runedraw_robin_total(state, board.robin_n)
        if problem ~= nil then
            return "mismatch", "game.runedraw: " .. problem
        end
        state.outcome = board.outcome
    end
    if state.outcome == nil then
        return "mismatch", "game.runedraw: the board closed before it showed 'You win!' or 'You lose!' -- "
            .. QD.game._runedraw_describe(state)
    end
    -- The result must agree with the totals that led to it.
    local expected
    if state.my_dead then
        expected = "lost"
    elseif state.holds > 0 and state.robin > state.mine then
        expected = "lost"
    else
        expected = "won"
        state.robin_dead = true
    end
    if expected ~= state.outcome then
        return "mismatch", "game.runedraw: the board said '" .. state.outcome .. "' but the totals read "
            .. expected .. " -- " .. QD.game._runedraw_describe(state)
    end
    -- The board closes three ticks on; then Robin's pages, to his menu.
    QD.ui.await_close("ahoy_runedraw", 8)
    local quiet = 0
    while state.pages < 20 do
        local kind = QD.chat.kind()
        if kind == "options" then
            state.menu = true
            break
        elseif kind == "npc" or kind == "player" or kind == "mesbox" or kind == "objbox" then
            quiet = 0
            state.pages = state.pages + 1
            local tres, text = QD.chat.text()
            if tres == "ok" then
                text = QD.read._strip_tags(text)
                local owed = text:match("owe me (%d+) gold")
                if owed then
                    state.debt = tonumber(owed)
                end
                if text:find("Robin signs the oak longbow", 1, true) then
                    state.signed = true
                end
            end
            local pr, pd = QD.chat.play({ "*" })
            if pr ~= "ok" then
                return pr, "game.runedraw: continue past '" .. tostring(text):sub(1, 40) .. "' -- " .. tostring(pd)
            end
        else
            quiet = quiet + 1
            if quiet > 4 then
                break
            end
            QD.ticks(1)
        end
    end
    return "ok", {
        outcome = state.outcome, mine = state.mine, robin = state.robin, draws = state.draws,
        holds = state.holds, debt = state.debt, signed = state.signed, pages = state.pages,
        menu = state.menu,
        text = state.outcome .. " " .. state.mine .. "-" .. state.robin
            .. (state.my_dead and " (you drew Death)" or "") .. (state.robin_dead and " (Robin drew Death)" or "")
            .. " draws=" .. state.draws .. " holds=" .. state.holds
            .. " debt=" .. tostring(state.debt) .. (state.signed and " SIGNED" or "")
            .. (state.menu and " [menu up]" or ""),
    }
end

-- t.chat.say(text) -> ("ok"|"refused"|"not_visible"|"unsupported", detail):
-- one line of PUBLIC chat, the packet the chatbox sends (MESSAGE_PUBLIC,
-- colour/effect 0), on both lanes (api_drive.say). Refused: empty, over 80
-- characters, a character chat cannot carry, or a "::" line. Every player in
-- view reads it -- the speaker too -- through the player-info chat block on
-- the server's next tick: t.chat.public.
function QD.chat.say(text)
    assert(type(text) == "string")
    if api_drive.say == nil then
        return "unsupported", "t.chat.say: this binary has no api_drive.say (rebuild)"
    end
    return api_drive.say(text)
end

-- t.chat.public(since) -> ("ok", rows, newest): the PUBLIC chat lines
-- (chatbox type 2, or 1 from a crowned speaker) with serial > since, oldest first, each {sender, text,
-- serial}; `newest` is the newest serial read (pass it back as `since`).
-- Text arrives as the chat codec gives it back: lower case, sentence-cased.
-- Every chat line newer than serial `since`, oldest first, of any type (a game
-- message as well as public chat): { type, sender, text, serial }.
function QD.chat.lines(since)
    assert(math.type(since) == "integer")
    local result, rows = api_drive.messages(100)
    if result ~= "ok" then
        return result, rows
    end
    local out = {}
    for i = #rows, 1, -1 do
        local m = rows[i]
        if m.serial > since then
            out[#out + 1] = { type = m.type, sender = m.sender, text = m.text, serial = m.serial }
        end
    end
    return "ok", out
end

function QD.chat.public(since)
    assert(math.type(since) == "integer")
    local result, rows = api_drive.messages(100)
    if result ~= "ok" then
        return result, rows, since
    end
    local out, newest = {}, since
    for i = #rows, 1, -1 do
        local m = rows[i]
        if m.serial > since then
            if m.serial > newest then
                newest = m.serial
            end
            -- 2 is public chat; 1 is the same line from a player with a
            -- crown (MODCHAT), which every staff account's speech is -- the
            -- conformance character's own "conformance says hello" came back
            -- type 1 and read as no public line (2026-11-22).
            if m.type == 2 or m.type == 1 then
                out[#out + 1] = { sender = m.sender, text = m.text, serial = m.serial }
            end
        end
    end
    return "ok", out, newest
end
