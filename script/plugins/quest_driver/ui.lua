-- quest-driver / ui: panels, tabs, npc and loc queries, keys and shots.
-- Owner: verbs-ui (docs/archive/2026-09/ARCHITECT.md).
--
-- Mount liveness is api.drive.group_present (UITree_GroupPresent): never
-- interface_parents, which is CS2-only, and never modal_host_uid, which is
-- set on open and never cleared on close.  ui.is_modal re-verifies for that
-- exact reason -- a bare non-zero test is wrong at boot and permanently wrong
-- after the session's first dialogue.
--
-- Only quest_driver/core.lua may declare a chunk-scope `local`; every helper
-- here hangs off QD instead. `api_drive` and `await` are core.lua's
-- chunk-scope locals, visible here because core.lua is concatenated first
-- (torirs_plugin_drive.c:69-77) and this whole plugin is one Lua chunk --
-- see quest_driver/state.lua's own banner (R1) for why that is spelled out:
-- `api.drive.*` and `QD.await` are both wrong here, `api_drive.*` and
-- `await` are right.
--
-- ui.invoke and ui.tab compose api_drive.if_click / api_drive.tab, both wired
-- through the test-only exports App_PluginDriveIfClick / App_PluginDriveTabSelect
-- (torirs_plugin_drive_ui.c's file banner) -- this stale note used to say they
-- were unreachable; a live run (verb conformance) shows both PASS.

-- ui.open deviates from plan 5.8's single-argument ui.open(interface): no
-- name -> debugproc table exists anywhere in this tree (every interface's
-- opening debugproc is its own hand-authored [debugproc,<name>] in
-- OSRS-Content, each with its own argument shape -- objbox takes an obj id,
-- farmkit takes none, bankpin takes a string), so there is nothing generic
-- to drive from a bare interface name. `interface` is the [iface:] symbol
-- ui.await_open needs; `cheat_text` is the exact debugproc line the test
-- author already knows for the content under test. Flagged in the BUILDER
-- report for the Final agent / design doc to settle.
function QD.ui.open(interface, cheat_text)
    local result, detail = QD.cheat(cheat_text)
    if result == "no_row" or result == "refused" then
        return result, detail
    end
    return QD.ui.await_open(interface)
end

-- On `ok` it names what it saw (seam27): the interface and its group id, so
-- `t.expect("x.open", t.ui.await_open(...))` is not a PASS with an empty
-- detail (gate.py fails those).
function QD.ui.await_open(interface, ticks)
    local sym_result, interface_id = api_drive.symbol("interface", interface)
    if sym_result ~= "ok" then
        return "no_row", "ui.await_open: unknown interface " .. tostring(interface)
    end
    local result, detail = await({
        level = function()
            local present_result, present = api_drive.group_present(interface_id)
            return present_result == "ok" and present
        end,
        note = "ui.await_open " .. interface,
    }, ticks or 20)
    if result ~= "ok" then
        return result, detail
    end
    return "ok", string.format("%s open (group %d)", interface, interface_id)
end

function QD.ui.await_close(interface, ticks)
    local sym_result, interface_id = api_drive.symbol("interface", interface)
    if sym_result ~= "ok" then
        return "no_row", "ui.await_close: unknown interface " .. tostring(interface)
    end
    return await({
        level = function()
            local result, present = api_drive.group_present(interface_id)
            return result == "ok" and not present
        end,
        note = "ui.await_close " .. interface,
    }, ticks or 20)
end

-- Read interface 392 `book` to its last spread and close it: the right arrow
-- while it is shown (a page turn is a resume, interface_book/osrs243/book.rs2),
-- then the close button. A book a script opens is a modal, not chat, so
-- `t.chat.drain` never reaches it; a quest that reads one calls this, with
-- the most spreads it may turn (t.exec wants a first argument):
-- `t.exec("read", t.ui.read_book, 30)`.
-- Answers ("ok", "<n> spread(s) read") once the book has closed.
function QD.ui.read_book(max_spreads)
    local open_result, open_detail = QD.ui.await_open("book", 10)
    if open_result ~= "ok" then
        return open_result, "ui.read_book: " .. tostring(open_detail)
    end
    local spreads = 1
    for turn = 1, max_spreads do
        local shown_result, shown = QD.ui.shown("book:page_right_button")
        if shown_result ~= "ok" or not shown then
            break
        end
        local _, arrow = QD.ui.widget("book:page_right_button")
        -- The arrows are resume buttons (book.rs2 if_addresumebutton): the
        -- live client answers the click with RESUME_PAUSEBUTTON itself;
        -- scriptrun has no client to translate it, so the resume is sent.
        local turn_result
        if api_drive.scriptrun == true then
            turn_result = api_drive.resume(arrow)
        else
            turn_result = QD.ui.invoke(arrow, 1)
        end
        if turn_result ~= "ok" then
            return turn_result, "ui.read_book: page turn " .. turn .. " -> " .. tostring(turn_result)
        end
        QD.ticks(1)
        spreads = spreads + 1
    end
    -- close_button's op is bound client-side (book_init -> closebutton_click,
    -- a CLOSE_MODAL); scriptrun runs no clientscripts, so it sends the close.
    local close_result
    if api_drive.scriptrun == true then
        close_result = QD.ui.close_modal()
    else
        local _, close = QD.ui.widget("book:close_button")
        close_result = QD.ui.invoke(close, 1)
    end
    if close_result ~= "ok" then
        return close_result, "ui.read_book: close_button -> " .. tostring(close_result)
    end
    local closed = QD.ui.await_close("book", 5)
    if closed ~= "ok" then
        return closed, "ui.read_book: the book stayed open"
    end
    return "ok", spreads .. " spread(s) read"
end

-- The make-menu, interface 270 `skillmulti`: await it and press one product
-- cell ("a" is the first). On scriptrun the press answers with `quantity`
-- (default 1, a batch of one) -- the resume the cell's hidden child `quantity`
-- would send once the bar showed it. The server opens the bar on the
-- remembered quantity (skill_multi.rs2 ~skill_multi_default), the whole stack
-- for a fresh player as on Jagex, so a press that took the bar's default
-- would make a different batch depending on what an earlier row picked. On the
-- live client a `quantity` is picked on the bar first, as a player does it: the
-- 1, 5 or 10 button, else X and the number, else All; without one the cell is
-- pressed at whatever the bar shows.
--     t.exec("cut.menu", t.ui.make, "a")
--     t.exec("cut.menu", t.ui.make, "a", 5)
local function make_quantity_pick(q)
    local function press(name)
        local wr, w = QD.ui.widget("skillmulti:" .. name)
        return wr == "ok" and QD.ui.invoke(w, 1) == "ok"
    end
    if (q == 1 or q == 5 or q == 10) and press(tostring(q)) then
        return "ok"
    end
    if press("x") then
        QD.ticks(1)
        local mode_res, mode = api_drive.meslayer_mode()
        if mode_res == "ok" and mode == 16 then
            return QD.chat.count(q)
        end
    end
    -- No X at two or fewer (its press opens no prompt): the quantity is the
    -- whole of it, or the one the bar already shows (a picked button has no op).
    press("all")
    return "ok"
end

function QD.ui.make(letter, quantity)
    local open_result, open_detail = QD.ui.await_open("skillmulti", 10)
    if open_result ~= "ok" then
        return open_result, "ui.make: " .. tostring(open_detail)
    end
    local cell_result, cell = QD.ui.widget("skillmulti:" .. letter)
    if cell_result ~= "ok" then
        return cell_result, "ui.make: skillmulti:" .. letter .. " " .. tostring(cell)
    end
    if api_drive.scriptrun == true then
        local q = quantity or 1
        local resume_result, resume_detail = api_drive.resume(cell, q)
        if resume_result ~= "ok" then
            return resume_result, "ui.make: skillmulti:" .. letter .. " x" .. q .. " -> " .. tostring(resume_detail)
        end
        return "ok", "skillmulti:" .. letter .. " x" .. q .. " pressed"
    end
    if quantity then
        local pick_result, pick_detail = make_quantity_pick(quantity)
        if pick_result ~= "ok" then
            return pick_result, "ui.make: x" .. quantity .. " -> " .. tostring(pick_detail)
        end
    end
    local press_result = QD.ui.invoke(cell, 1)
    if press_result ~= "ok" then
        return press_result, "ui.make: skillmulti:" .. letter .. " -> " .. tostring(press_result)
    end
    return "ok", "skillmulti:" .. letter .. " pressed"
end

-- Wrapped as a plain component id, not a ToriRS_WidgetRef: constructing that
-- retained-control wrapper is verbs-read/chat.lua's business (get_text/state
-- compose on the id this returns), and inventing a second shape here would
-- give a test two different kinds of "widget" depending which file it came
-- through.
function QD.ui.widget(sym, sub)
    local result, component_id = api_drive.component(sym, sub or -1)
    return result, component_id
end

-- ui.shown(sym, sub) -> result, shown
-- Whether a widget is on screen now: mounted, and neither it nor any parent
-- hidden (api_drive.widget_presented, the read chat.text's own presented
-- test uses). Results: ok (with true/false), no_row (unknown symbol),
-- not_visible (not mounted -- its interface is not open). A puzzle whose
-- pieces are layers the server shows and hides (if_sethide) is read with this:
-- Elemental Workshop II's junction box draws each pipe as one hidden layer.
function QD.ui.shown(sym, sub)
    local result, component_id = api_drive.component(sym, sub or -1)
    if result ~= "ok" then
        return result, false
    end
    local presented_result, presented = api_drive.widget_presented(component_id)
    if presented_result ~= "ok" then
        return presented_result, false
    end
    return "ok", presented == true
end

-- ui.model_pose(sym, sub) -> result, detail, pose
-- The pose a MODEL component (type 6) is drawn with now: pose.xan, .yan,
-- .zan, .zoom, .x_speed, .y_speed, .model, .component -- what the cache's
-- modelxan/modelyan/modelzoom baked and IF_SETANGLE / IF_SETROTATESPEED
-- (server if_setangle / if_setrotatespeed) last applied. `detail` spells the
-- reading for the ledger. Results: ok, no_row (unknown symbol), not_visible
-- (not mounted), refused (not a model component).
function QD.ui.model_pose(sym, sub)
    local result, pose = api_drive.model_pose(sym, sub or -1)
    if result ~= "ok" then
        return result, "ui.model_pose " .. tostring(sym) .. ": " .. tostring(result)
    end
    return "ok", string.format("%s xan=%d yan=%d zan=%d zoom=%d spin=%d,%d",
        tostring(sym), pose.xan, pose.yan, pose.zan, pose.zoom,
        pose.x_speed, pose.y_speed), pose
end

-- ui.await_model_pose(sym, want, ticks) -> result, detail, pose
-- Waits until every field named in `want` (e.g. {xan = 1024, zoom = 600})
-- reads that value; the detail names the last reading on timeout.
function QD.ui.await_model_pose(sym, want, ticks, sub)
    QD.ui._model_pose_last = nil
    QD.ui._model_pose_detail = nil
    local result = await({
        level = function()
            local read_result, detail, pose = QD.ui.model_pose(sym, sub)
            QD.ui._model_pose_detail = detail
            if read_result ~= "ok" then
                return false
            end
            QD.ui._model_pose_last = pose
            for field, value in pairs(want) do
                if pose[field] ~= value then
                    return false
                end
            end
            return true
        end,
        note = "ui.await_model_pose " .. tostring(sym),
    }, ticks or 20)
    return result, QD.ui._model_pose_detail, QD.ui._model_pose_last
end

function QD.ui.invoke(widget, op)
    local result, detail = api_drive.if_click(widget, op)
    -- The client's if_click answers a bare ok; a row without a detail reads
    -- as hollow, so say what was pressed.
    if detail == nil then
        detail = "ui.invoke: op " .. tostring(op) .. " on widget " .. tostring(widget) .. " -> " .. tostring(result)
    end
    return result, detail
end

-- ui._click(sym) -> result, detail
-- The mouse pressed and let go in the middle of a component: for a button that
-- has an onclick and no option of its own, which ui.invoke cannot press (the
-- bug report form's Continue). Live client only; scriptrun has no pointer.
function QD.ui._click(sym)
    if api_drive.widget_bounds == nil then
        return "unsupported", "ui._click: no pointer on this lane"
    end
    local found, widget = QD.ui.widget(sym)
    if found ~= "ok" then
        return found, "ui._click: no component " .. tostring(sym)
    end
    local result, box = api_drive.widget_bounds(widget)
    if result ~= "ok" then
        return result, "ui._click: " .. tostring(sym) .. " has no place on screen"
    end
    local x, y = box.x + box.width // 2, box.y + box.height // 2
    QD.drive.pointer_to(x, y)
    QD.ui._frames(1, "ui._click")
    QD.drive.left_click(x, y)
    QD.ui._frames(1, "ui._click")
    return "ok", string.format("ui._click: %s at %d, %d", tostring(sym), x, y)
end

-- ui.menu(sym) -> result, texts
-- The right button pressed in a component's left end, where a chat line has its
-- text: the rows of the menu that opens, "Cancel" first, then from the bottom up.
-- ui.menu_pick(text) then presses the row whose text begins with `text`, or
-- "Cancel". Live client only.
function QD.ui.menu(sym)
    if api_drive.widget_bounds == nil then
        return "unsupported", "ui.menu: no pointer on this lane"
    end
    local found, widget = QD.ui.widget(sym)
    if found ~= "ok" then
        return found, "ui.menu: no component " .. tostring(sym)
    end
    local result, box = api_drive.widget_bounds(widget)
    if result ~= "ok" then
        return result, "ui.menu: " .. tostring(sym) .. " has no place on screen"
    end
    local x, y = box.x + math.min(40, box.width // 2), box.y + math.min(6, box.height // 2)
    QD.drive.pointer_to(x, y)
    QD.ui._frames(2, "ui.menu")
    api_drive.mouse_button("right", 1, x, y)
    api_drive.mouse_button("right", 0, x, y)
    QD.ui._frames(3, "ui.menu")
    local rows_result, rows = api_drive.menu_rows()
    if rows_result ~= "ok" then
        return rows_result, "ui.menu: no menu at " .. x .. ", " .. y
    end
    local texts = {}
    for i, row in ipairs(rows) do
        texts[i] = string.gsub(row.text, "<[^>]*>", "")
    end
    return "ok", texts
end

function QD.ui.menu_pick(text)
    local result, rows = api_drive.menu_rows()
    if result ~= "ok" then
        return result, "ui.menu_pick: no menu is open"
    end
    for _, row in ipairs(rows) do
        local plain = string.gsub(row.text, "<[^>]*>", "")
        if string.sub(plain, 1, #text) == text then
            QD.drive.pointer_to(row.centre_x, row.centre_y)
            QD.ui._frames(1, "ui.menu_pick")
            QD.drive.left_click(row.centre_x, row.centre_y)
            QD.ui._frames(2, "ui.menu_pick")
            return "ok", "ui.menu_pick: " .. plain
        end
    end
    return "not_found", "ui.menu_pick: no row begins with " .. text
end

-- ui.close_modal() -> result, detail
-- Close whatever main modal is open, the way the client's own close does
-- (CLOSE_MODAL), on both lanes.
function QD.ui.close_modal()
    return api_drive.close_modal()
end

-- ui.press_pause(parent, sub, button) -> result, detail
--
-- A button a clientscript builds as child `sub` of `parent` and answers with
-- cc_resume_pausebutton (the raids party board: enum_1538 / enum_1539). The
-- live client has the clientscripts, so there the static `button` component the
-- player clicks is pressed (op 1) and the client sends the resume itself;
-- scriptrun has no clientscript VM, so there the resume the child would send is
-- sent: RESUME_PAUSEBUTTON on `parent` with `sub`.
function QD.ui.press_pause(parent, sub, button)
    if api_drive.scriptrun == true then
        local cr, com = api_drive.component(parent, -1)
        if cr ~= "ok" then
            return cr, "ui.press_pause: no component " .. tostring(parent)
        end
        return api_drive.resume(com, sub)
    end
    local wr, widget = api_drive.component(button, -1)
    if wr ~= "ok" then
        return wr, "ui.press_pause: no component " .. tostring(button)
    end
    return QD.ui.invoke(widget, 1)
end

-- ui.drag(sym, sub, to) -> ok | no_row | not_visible | refused, detail
--
-- Drag ONE widget with the real mouse, the way a player does: press inside
-- it, move with the button held, release.  The client's own drag machine
-- (uitree_interact.c interact_drag) moves it, runs its cc_setondrag script
-- every held frame and its cc_setondragcomplete script on the release -- so
-- whatever that script reports to the server (the jigsaw's
-- IF_SCRIPT_TRIGGER, torirs_jigsaw_piece_drop.cs2) is the client's word, not
-- the driver's.  No cheat, no packet forged here.
--
-- `sym`/`sub` name the widget (`sub` a cc_create child's sub-id, -1/nil a
-- static component).  `to = { sym = <component>, x = n, y = n }` is where
-- the widget's TOP-LEFT should land, in that component's own coordinates --
-- the space a clientscript's cc_setposition uses.  The press is at a point
-- where the client's own hit stack (api_drive.widget_at) has THIS widget on
-- top -- its centre when nothing covers it -- and the release keeps the same
-- grab offset, so the drop lands the corner exactly there.  A widget covered
-- everywhere is `refused`, naming what lies on top.
--
-- The answer names where the widget is after the release, read back from the
-- client: still in `sym` at some x,y (the drop the content did not take, or
-- took and left in place), or GONE from `sym` -- a script that answered the
-- drop by moving the widget elsewhere (the jigsaw locks a placed piece onto
-- `jigsaw:pieces_locked`).  That is `ok` with the fact spelled out; the
-- caller asserts the content's own state.
QD.ui.DRAG_STEPS = 6

-- `count` rendered frames.  A pushed mouse event drains on the NEXT frame
-- (DrivePointer_MouseMove), so every press and move is followed by one.
function QD.ui._frames(count, note)
    local seen = 0
    return await({
        level = function()
            seen = seen + 1
            return seen > count
        end,
        note = note or "ui.frames",
    }, count + 2)
end

function QD.ui._bounds_of(sym, sub)
    local result, component_id = api_drive.component(sym, sub or -1)
    if result ~= "ok" then
        return result, nil, component_id
    end
    local bounds_result, bounds = api_drive.widget_bounds(component_id)
    if bounds_result ~= "ok" then
        return "not_visible", nil, component_id
    end
    return "ok", bounds, component_id
end

-- ui.drag_rows(src, src_sub, dst, dst_sub) -> result, detail
-- Drag row `src_sub` of `src` onto row `dst_sub` of `dst` (the Portal Nexus
-- configuration stages a destination this way). On the client it is the real
-- mouse drag, ui.drag, aimed so the cursor lets go over the target row's
-- centre -- the client's own drag machine then sends whatever it sends.
-- Scriptrun has no layout to drag across; it sends the packet the drop
-- makes, INV_BUTTOND (api.drive.if_drag).
function QD.ui.drag_rows(src, src_sub, dst, dst_sub)
    if api_drive.if_drag then
        return api_drive.if_drag(src, src_sub, dst, dst_sub)
    end
    local sr, source = QD.ui._bounds_of(src, src_sub)
    if sr ~= "ok" then
        return sr, "ui.drag_rows: the row " .. tostring(src) .. "[" .. tostring(src_sub) .. "] -> " .. tostring(sr)
    end
    local tr, target = QD.ui._bounds_of(dst, dst_sub)
    if tr ~= "ok" then
        return tr, "ui.drag_rows: the target " .. tostring(dst) .. "[" .. tostring(dst_sub) .. "] -> " .. tostring(tr)
    end
    local pr, parent = QD.ui._bounds_of(dst, -1)
    if pr ~= "ok" then
        return pr, "ui.drag_rows: " .. tostring(dst) .. " -> " .. tostring(pr)
    end
    -- ui.drag grabs the source at its centre and lands its top-left at
    -- (x, y) in `dst`'s own space: put that centre on the target's centre.
    local x = (target.x - parent.x) + target.width // 2 - source.width // 2
    local y = (target.y - parent.y) + target.height // 2 - source.height // 2
    return QD.ui.drag(src, src_sub, { sym = dst, x = x, y = y })
end

-- The child of one of `syms` whose drawn text contains `label` (tags
-- stripped), as sym, sub -- a button a clientscript built with cc_create.
function QD.ui._find_labelled(syms, label)
    for i = 1, #syms do
        for sub = 0, 63 do
            local r, id = api_drive.component(syms[i], sub)
            if r == "ok" then
                local tr, text = api_drive.widget_text(id)
                if tr == "ok" and QD.ui._journal_plain(text):find(label, 1, true) then
                    return syms[i], sub
                end
            end
        end
    end
    return nil, nil
end

-- ui.press_row(target, lane) -> result, detail
-- Press a row of a list interface the way a player clicks it. `target` names
-- the row: { sym = <component>, sub = n } -- a row the server armed with
-- if_addresumebutton (interface 187's lj_layer1, the Portal Nexus list's
-- key_listeners), or a clientscript button whose own op answers (the board's
-- arrow) -- or { syms = {<component>, ...}, label = "<text>" } for a button
-- found by what it says (a jewellery box destination). On the client it is a
-- real op-1 click on that child (api.drive.if_click: its own onop, its own
-- events), so the clientscript behind it runs and sends what it sends.
-- Scriptrun runs no clientscripts and builds no such children; there `lane`
-- names what the click ends in: { resume = { sym, sub } } -- the
-- RESUME_PAUSEBUTTON the button's script sends (default: the target itself)
-- -- or { name = "<text>" }, a RESUME_P_NAMEDIALOG.
function QD.ui.press_row(target, lane)
    lane = lane or {}
    if api_drive.resume_script then
        if lane.name ~= nil then
            return api_drive.resume_namedialog(tostring(lane.name))
        end
        local resume = lane.resume or target
        return api_drive.resume_script(resume.sym or resume[1], resume.sub or resume[2])
    end
    local sym, sub = target.sym, target.sub
    local where = tostring(sym) .. "[" .. tostring(sub) .. "]"
    for _ = 1, 10 do
        if target.label ~= nil then
            sym, sub = QD.ui._find_labelled(target.syms, target.label)
            where = "the button saying '" .. target.label .. "'"
        end
        if sym ~= nil then
            local r, id = api_drive.component(sym, sub)
            if r == "ok" then
                local cr, cd = api_drive.if_click(id, target.op or 1)
                return cr, "ui.press_row: " .. where .. " clicked -> " .. tostring(cr) .. " " .. tostring(cd or "")
            end
        end
        -- The interface opened this frame; its clientscript may still be
        -- building the rows.
        QD.ui._frames(2, "ui.press_row")
    end
    return "not_visible", "ui.press_row: " .. where .. " is not drawn"
end

function QD.ui.drag(sym, sub, to)
    local where = string.format("%s sub %s", tostring(sym), tostring(sub))
    if type(to) ~= "table" or type(to.sym) ~= "string" or type(to.x) ~= "number"
        or type(to.y) ~= "number" then
        return "refused", "ui.drag " .. where
            .. ": `to` must be { sym = <component>, x = n, y = n }, got " .. tostring(to)
    end
    local from_result, from, source_id = QD.ui._bounds_of(sym, sub)
    if from_result ~= "ok" then
        return from_result, "ui.drag " .. where .. ": the widget -> " .. tostring(from_result)
    end
    local presented_result, presented = api_drive.widget_presented(source_id)
    if presented_result ~= "ok" or not presented then
        return "not_visible", "ui.drag " .. where .. ": the widget is not displayed"
    end
    local origin_result, origin = QD.ui._bounds_of(to.sym, -1)
    if origin_result ~= "ok" then
        return origin_result, "ui.drag " .. where .. ": the target " .. to.sym .. " -> "
            .. tostring(origin_result)
    end
    if from.width <= 0 or from.height <= 0 then
        return "not_visible", string.format("ui.drag %s: drawn %dx%d, nothing to press",
            where, from.width, from.height)
    end

    -- Press where the client's hit stack puts THIS widget on top: widgets
    -- overlap (the jigsaw's loose pile) and a press at the centre of a
    -- covered one picks up whichever was created after it.  The centre
    -- first, then a 5x5 grid inside the bounds.
    local grab_x, grab_y = nil, nil
    local top_seen = {}
    -- The hit stack names a node by its own component id. A clientscript
    -- child's handle (api_drive.component(sym, sub)) is not that id, so it is
    -- resolved to its node's id once; a static component's are the same.
    local source_node_id = source_id
    local node_result, node = api_drive.widget_node(source_id)
    if node_result == "ok" and type(node) == "table" and node.component_id ~= nil then
        source_node_id = node.component_id
    end
    local function try_grab(x, y)
        if grab_x ~= nil then
            return
        end
        local at_result, top = api_drive.widget_at(x, y)
        if at_result == "ok" and (top == source_id or top == source_node_id) then
            grab_x, grab_y = x, y
        elseif #top_seen < 4 then
            top_seen[#top_seen + 1] = string.format("%d,%d->%s", x, y, tostring(top))
        end
    end
    try_grab(from.x + math.floor(from.width / 2), from.y + math.floor(from.height / 2))
    for row = 1, 5 do
        for column = 1, 5 do
            try_grab(from.x + math.floor(from.width * column / 6),
                from.y + math.floor(from.height * row / 6))
        end
    end
    if grab_x == nil then
        return "refused", string.format("ui.drag %s: covered -- no point of its %dx%d at %d,%d"
            .. " has it on top of the client's hit stack (%s)", where, from.width, from.height,
            from.x, from.y, table.concat(top_seen, " "))
    end
    local end_x = origin.x + to.x + (grab_x - from.x)
    local end_y = origin.y + to.y + (grab_y - from.y)

    api_drive.mouse_move(grab_x, grab_y)
    QD.ui._frames(1, "ui.drag hover " .. where)
    api_drive.mouse_button("left", 1, grab_x, grab_y)
    QD.ui._frames(1, "ui.drag press " .. where)
    local steps = QD.ui.DRAG_STEPS
    for i = 1, steps do
        local x = grab_x + math.floor((end_x - grab_x) * i / steps)
        local y = grab_y + math.floor((end_y - grab_y) * i / steps)
        api_drive.mouse_move(x, y)
        QD.ui._frames(1, "ui.drag move " .. where)
    end
    -- One more held frame at the end point: the drop script reads the
    -- position the last held frame's on_drag reported.
    QD.ui._frames(1, "ui.drag hold " .. where)
    api_drive.mouse_button("left", 0, end_x, end_y)
    QD.ui._frames(2, "ui.drag release " .. where)

    local wanted = string.format("%s %d,%d", to.sym, to.x, to.y)
    local after_result, after = QD.ui._bounds_of(sym, sub)
    if after_result ~= "ok" then
        return "ok", string.format("ui.drag %s: pressed %d,%d, released %d,%d for %s;"
            .. " the widget is no longer in %s (%s)", where, grab_x, grab_y, end_x, end_y,
            wanted, tostring(sym), tostring(after_result))
    end
    local landed_x = after.x - origin.x
    local landed_y = after.y - origin.y
    return "ok", string.format("ui.drag %s: pressed %d,%d, released %d,%d for %s; it sits at"
        .. " %d,%d", where, grab_x, grab_y, end_x, end_y, wanted, landed_x, landed_y)
end

-- ui.style(name) -> result, detail, slot
-- Pick a combat style BY NAME ("Reap", "Rapid", "Chop", "Accurate", ...),
-- never by slot. The combat tab's four buttons show the WORN WEAPON's style
-- names in their text children (combat_interface:<n>_text, filled by the
-- interface's clientscript from the weapon's combat_style_table), so which
-- slot carries "Reap" is read from the screen, not assumed. (Raid seam54:
-- every harness pressed slot 1 for every seat, so the scythe seats swung Chop,
-- which the scythe table makes stab -- 13 percent fewer hits on the Maiden.)
-- Opens the combat tab, reads the four names, presses the matching slot and
-- checks varp_com_mode reads it. Results: ok; no_style (the name is on none
-- of the four buttons: `detail` lists what they show); not_set (the press did
-- not change varp43); and the tab's own failures.
function QD.ui.style(name)
    local want = string.lower(tostring(name))
    local tab_result, tab_detail = QD.ui.tab("combat")
    if tab_result ~= "ok" then
        return tab_result, "ui.style: combat tab: " .. tostring(tab_detail)
    end
    QD.ticks(1)
    local shown = {}
    local slot = nil
    for n = 0, 3 do
        local text_result, text = QD.ui.text("combat_interface:" .. n .. "_text")
        local label = (text_result == "ok") and text or ("(" .. tostring(text_result) .. ")")
        shown[#shown + 1] = n .. "=" .. label
        if text_result == "ok" and slot == nil and string.lower(text) == want then
            slot = n
        end
    end
    local listing = table.concat(shown, " ")
    if slot == nil then
        return "no_style", "ui.style: no button shows '" .. tostring(name) .. "': " .. listing
    end
    local widget_result, widget = QD.ui.widget("combat_interface:style_slot_" .. slot)
    if widget_result ~= "ok" then
        return widget_result, "ui.style: combat_interface:style_slot_" .. slot .. " " .. tostring(widget)
    end
    local press_result, press_detail = QD.ui.invoke(widget, 1)
    if press_result ~= "ok" then
        return press_result, "ui.style: press slot " .. slot .. ": " .. tostring(press_detail)
    end
    QD.ticks(2)
    local read_result, read = QD.var.varp("varp_com_mode")
    if read_result ~= "ok" or read ~= slot then
        return "not_set", "ui.style: pressed slot " .. slot .. " ('" .. tostring(name)
            .. "') but varp_com_mode reads " .. tostring(read) .. " (" .. tostring(read_result) .. "); " .. listing
    end
    return "ok", "style '" .. tostring(name) .. "' is slot " .. slot .. " (" .. listing .. ")", slot
end

-- "the numbering the ini already documents" (plan 5.8): no name -> tab
-- number table (porcelain_frames.c's own PORCELAIN_TAB_NAME is a different
-- plugin layer's table, not this one). api_drive.tab_by_name resolves a name
-- through app->revconfig_refs' "tab" kind, the same table RevConfigRefs_Get
-- answers everywhere else in the engine: the profile's [tabs] map when a lane
-- states one, else the [role:panel_<name>] match=slot(sidebar, <n>) rows a
-- 2004 profile already carries (refs_add_tab_from_panel_role,
-- revconfig_refs.c) -- one question, one spelling, on every lane. A numeric
-- name is still passed straight through: it means "this tab number", not
-- "a name that happens to parse as one".
function QD.ui.tab(name)
    local tab_number = tonumber(name)
    if not tab_number then
        local sym_result, number = api_drive.tab_by_name(name)
        if sym_result ~= "ok" then
            return "no_row", string.format(
                "ui.tab: %s is in neither the [tabs] map nor a panel_%s role", name, name)
        end
        tab_number = number
    end
    -- The client lane's api_drive.tab answers a taken press with no detail,
    -- which the hollow rule grades FAIL: say what was pressed.
    local result, detail = api_drive.tab(tab_number)
    if result == "ok" and detail == nil then
        detail = string.format("tab %s (%d) pressed", tostring(name), tab_number)
    end
    return result, detail
end

-- emote ---------------------------------------------------------------------
--
-- t.player.emote(name) -- play ONE emote through the rev239 emote tab, the
-- way a player does: select the tab, click the emote's own cell, and settle on
-- what the server says back.  Seam10 driver-emote-tab-verb (2026-09-23):
-- Throne of Miscellania's courting legs need Clap / Dance / Blow Kiss
-- (misc_courting_emotes.rs2), and no verb could play an emote at all.
--
-- WHAT IS CLICKED.  Interface 216 `emote` builds its grid in its own onload
-- (clientscript 699 `emote_init`), one cc_create cell per emote with THE
-- EMOTE INDEX AS THE SUB-ID, and the server has ONE trigger for all of them,
-- `[if_button,emote:contents]`, reading which one from `last_slot`
-- (interface_emote/osrs243/emote.rs2).  A script-created cell is a real node
-- with its own synthetic component id (uitree.c's cc_create path,
-- UITree_AllocateDynamicComponentId), so api_drive.component("emote:contents",
-- <index>) resolves THAT cell and api_drive.if_click presses it through
-- app_plugin_click_node -- the dispatcher a real click reaches -- as op 1,
-- which is `~emote_perform` for every emote but Sit/Crab Dance (op 1 there is
-- Loop; this verb refuses those two rather than loop an emote forever).
-- No cheat, no debugproc: the packet is the tab's own IF_BUTTON1.
--
-- WHICH INDEX.  EMOTE_INDEX below is interface_emote/osrs243/emote.constant
-- verbatim (the cache's own enum_1000 numbering); the driver cannot read a
-- content constant (api_drive.symbol has no constant kind), so the table is
-- restated here and each name is the constant's without `^emote_`.  A name
-- may be written as the tab labels it -- "Blow Kiss", "Jump for Joy" -- and
-- is folded to lower_snake before the lookup.  An unknown name is `no_row`;
-- a NUMBER is pressed as that cell index as-is.
--
-- WHAT IT SETTLES ON.  The first NEW chat line after the press (message
-- serial taken before it).  The driver has no reader for the player's
-- animation (no api_drive field carries an anim id), so the line is the only
-- edge it can see: the content's reaction ("You clap along as Prince Brand
-- recites another verse..."), the server's own refusal ("You haven't
-- unlocked that emote yet." -> `refused`), or a line some other content
-- printed in the same window (named in the detail -- it is the first line,
-- not a claim it came from the emote).  An emote NOTHING reacts to prints
-- nothing, and this verb then answers `timeout` saying exactly that: an `ok`
-- there would be the hollow success the ledger exists to refuse.  So a test
-- plays an emote for its CONTENT reaction and then asserts the content's own
-- state (%misc_affection) -- never for the animation alone.
--
-- AFTERWARDS the sidebar is put back on the backpack.  Every held-item verb
-- (use_on's arming, inv_op) presses backpack cells, and QUEST_AUTHORING's own
-- trap says a use_on issued with the sidebar on another tab refuses on the
-- ARM -- the emote tab left open would be exactly that trap for the next row.
QD.player.EMOTE_INDEX = {
    yes = 0, no = 1, bow = 2, angry = 3, think = 4, wave = 5, shrug = 6,
    cheer = 7, beckon = 8, laugh = 9, jump_for_joy = 10, yawn = 11,
    dance = 12, jig = 13, spin = 14, headbang = 15, cry = 16, blow_kiss = 17,
    panic = 18, raspberry = 19, clap = 20, salute = 21, goblin_bow = 22,
    goblin_salute = 23, glass_box = 24, climb_rope = 25, lean = 26,
    glass_wall = 27, idea = 28, stamp = 29, flap = 30, slap_head = 31,
    sit_up = 36, push_up = 37, star_jump = 38, jog = 39, flex = 40,
    air_guitar = 44, explore = 49, party = 51, trick = 52,
    sit_down = 54, crab_dance = 55,
}

-- The two emotes whose op 1 is Loop, not Play (emote.rs2's [if_button]
-- swap for ^emote_sit_down / ^emote_crab_dance).
QD.player.EMOTE_LOOP_ON_OP1 = { sit_down = true, crab_dance = true }

-- emote.rs2's `~emote_perform` refusal, word for word.
QD.player.EMOTE_REFUSAL_LINE = "You haven't unlocked that emote yet."

-- Server ticks a press is given to produce its line.  `anim($anim, 20)` and
-- the content hook both run inside the IF_BUTTON handler, so the line lands
-- the tick the packet is processed; five covers a tick of packet latency
-- with room to spare.
QD.player.EMOTE_SETTLE_TICKS = 5

-- The tab cell paints ticks after the tab press (the onload builds it); the
-- same budget the worn-tab press waits (pointer.lua TAB_PAINT_TICKS).
QD.player.EMOTE_PAINT_TICKS = 12

function QD.player.emote(name)
    if type(name) == "number" then
        name = tostring(math.floor(name))
    end
    if type(name) ~= "string" or name == "" then
        return "no_row", "emote: name must be a non-empty string or a cell number, got "
            .. tostring(name)
    end
    local key = string.gsub(string.lower(name), "[%s%-]+", "_")
    local index = QD.player.EMOTE_INDEX[key]
    -- A number is "this cell", not a name that parses as one (ui.tab's rule):
    -- the tab draws cells emote.constant never names (skill capes, holiday
    -- emotes), and pressing one is how the server's refusal is reached.
    if index == nil and tonumber(name) then
        index = tonumber(name)
    end
    if index == nil then
        return "no_row", "emote: " .. name
            .. " is not in emote.constant's list (QD.player.EMOTE_INDEX)"
    end
    if QD.player.EMOTE_LOOP_ON_OP1[key] then
        return "unsupported", "emote: " .. key .. "'s op 1 is Loop, not Play"
            .. " (emote.rs2 [if_button,emote:contents]) -- not driven"
    end
    local where = key .. " (emote:contents sub " .. tostring(index) .. ")"

    local tab_result, tab_detail = QD.ui.tab("emotes")
    if tab_result ~= "ok" then
        return tab_result, "emote " .. where .. ": ui.tab(emotes) -> "
            .. tostring(tab_result) .. " " .. tostring(tab_detail)
    end
    local cell_id = nil
    local shown = QD.await({
        level = function()
            local result, component_id = api_drive.component("emote:contents", index)
            if result ~= "ok" then
                return false
            end
            local presented_result, presented = api_drive.widget_presented(component_id)
            if presented_result == "ok" and presented == true then
                cell_id = component_id
                return true
            end
            return false
        end,
        note = "emote: waiting for " .. where .. " to be displayed",
    }, QD.player.EMOTE_PAINT_TICKS)
    if shown ~= "ok" or cell_id == nil then
        local result, component_id = api_drive.component("emote:contents", index)
        return "not_visible", "emote " .. where .. ": the emote tab never displayed that cell in "
            .. tostring(QD.player.EMOTE_PAINT_TICKS) .. " ticks (component -> "
            .. tostring(result) .. " " .. tostring(component_id) .. ")"
    end

    local serial_result, since = api_drive.message_serial()
    local click_result, click_why = api_drive.if_click(cell_id, 1)
    if click_result ~= "ok" then
        QD.ui.tab("inventory")
        return click_result, "emote " .. where .. ": if_click(" .. tostring(cell_id)
            .. ", 1) -> " .. tostring(click_result) .. " " .. tostring(click_why)
    end

    local line = nil
    local settled = QD.await({
        match = function(ev)
            if ev.kind ~= "chat_message" or serial_result ~= "ok" or ev.b <= since then
                return false
            end
            local rows_result, rows = api_drive.messages()
            if rows_result == "ok" and type(rows) == "table" then
                for i = 1, #rows do
                    if rows[i].serial == ev.b then
                        line = tostring(rows[i].text)
                    end
                end
            end
            if line == nil then
                line = ""
            end
            return true
        end,
        note = "emote " .. where .. ": waiting for the server's line",
    }, QD.player.EMOTE_SETTLE_TICKS)
    local back_result = QD.ui.tab("inventory")
    local tail = " (sidebar back to inventory: " .. tostring(back_result) .. ")"

    if settled ~= "ok" then
        return "timeout", "emote " .. where .. ": pressed (cell " .. tostring(cell_id)
            .. "), no chat line in " .. tostring(QD.player.EMOTE_SETTLE_TICKS)
            .. " ticks -- nothing reacted; the emote's animation itself is not"
            .. " readable by the driver, so assert the content's own state instead" .. tail
    end
    local trimmed = string.match(line, "^%s*(.-)%s*$") or line
    if trimmed == QD.player.EMOTE_REFUSAL_LINE then
        return "refused", "emote " .. where .. ": '" .. trimmed .. "'" .. tail
    end
    return "ok", "emote " .. where .. ": pressed, first line after it '" .. trimmed .. "'" .. tail
end

function QD.ui.is_modal()
    local result, live = api_drive.modal_live()
    if result ~= "ok" then
        return result, nil
    end
    return "ok", live
end

-- npc ---------------------------------------------------------------------

function QD.npc.by_name(name)
    local result, rows = api_drive.npcs(0)
    if result ~= "ok" then
        return result, nil
    end
    for i = 1, #rows do
        if rows[i].name == name then
            return "ok", rows[i]
        end
    end
    -- The detail names the SEARCH, not just the subject: "not_found" with a
    -- bare name cannot tell a test author whether the npc is absent or
    -- whether the world query returned nothing at all, and those are
    -- different bugs in different files.
    return "not_found", string.format("%s (searched %d npc(s))", name, #rows)
end

function QD.npc.by_symbol(sym)
    local sym_result, npc_id = api_drive.symbol("npc", sym)
    if sym_result ~= "ok" then
        return "not_found", sym
    end
    local result, rows = api_drive.npcs(0)
    if result ~= "ok" then
        return result, nil
    end
    for i = 1, #rows do
        if rows[i].npc_id == npc_id or rows[i].base_npc_id == npc_id then
            return "ok", rows[i]
        end
    end
    return "no_row", string.format("%s (id %d, searched %d npc(s))", sym, npc_id, #rows)
end

function QD.npc.nearest(sym, radius)
    local sym_result, npc_id = api_drive.symbol("npc", sym)
    if sym_result ~= "ok" then
        return "not_found", sym
    end
    local result, rows = api_drive.npcs(radius or 0)
    if result ~= "ok" then
        return result, nil
    end
    -- api_drive.npcs returns nearest first, so the first identity match is
    -- the nearest one.
    for i = 1, #rows do
        if rows[i].npc_id == npc_id or rows[i].base_npc_id == npc_id then
            return "ok", rows[i]
        end
    end
    return "no_row", string.format(
        "%s (id %d, searched %d npc(s) within %d)", sym, npc_id, #rows, radius or 0)
end

-- worker 2c block: npc.await_present / npc.await_gone (QUEST_SUITE_KIT.md
-- phase 2 table) -- thin polls over npc.nearest above, generalising the
-- hand-rolled `t.await({ level = function() return t.npc.nearest(...) ==
-- "ok" end, ... })` blocks hans.lua already writes twice (hans.leaves,
-- hans.returns) into one verb each.

-- Both answer a DETAIL on `ok` (seam27): await_present the npc it found
-- (slot and tile, read back through npc.nearest), await_gone the radius it
-- searched -- a bare `ok` under t.expect/t.check was a PASS row with an empty
-- detail, which gate.py now fails.
function QD.npc.await_present(sym, radius, ticks)
    local result, detail = await({
        level = function()
            local nearest_result = QD.npc.nearest(sym, radius)
            return nearest_result == "ok"
        end,
        note = "npc.await_present " .. tostring(sym),
    }, ticks or 10)
    if result ~= "ok" then
        return result, detail
    end
    local nearest_result, row = QD.npc.nearest(sym, radius)
    if nearest_result ~= "ok" then
        return "ok", string.format("%s was present within %d (gone again on the read-back: %s %s)",
            tostring(sym), radius or 0, tostring(nearest_result), tostring(row))
    end
    return "ok", string.format("%s present within %d: slot %s at %s,%s", tostring(sym), radius or 0,
        tostring(row.slot), tostring(row.x), tostring(row.z))
end

function QD.npc.await_gone(sym, radius, ticks)
    local result, detail = await({
        level = function()
            local nearest_result = QD.npc.nearest(sym, radius)
            return nearest_result ~= "ok"
        end,
        note = "npc.await_gone " .. tostring(sym),
    }, ticks or 10)
    if result ~= "ok" then
        return result, detail
    end
    return "ok", string.format("no %s within %d", tostring(sym), radius or 0)
end
-- end worker 2c block

-- t.key / t.text / t.shot --------------------------------------------------

-- One raw press-then-release call each, mirroring content_test.c's own
-- "key " cheat (down + release, no held state a quest test would ever want).
function QD.key(name)
    local result, detail = api_drive.key(name, true)
    if result ~= "ok" then
        return result, detail
    end
    return api_drive.key(name, false)
end

-- t.text types one character a frame, as a person does. The chatbox's typed
-- line is a clientscript (meslayer_onkey) that appends to %varcstring359 the
-- value it read, and every key of one frame read the same one: six characters
-- pushed in one frame left only the last in the prompt (2026-11-10, the Voice
-- of Yama's name prompt showed "f*" for "abcdef").
function QD.text(str)
    local count = #str
    if count <= 1 then
        return api_drive.text(str)
    end
    for i = 1, count do
        local result, detail = api_drive.text(string.sub(str, i, i))
        if result ~= "ok" then
            return result, detail
        end
        if i < count then
            QD.ui._frames(1, "t.text")
        end
    end
    return "ok"
end

-- t.shot polls api_drive.shot, which answers "timeout" (this pair's own
-- private "still queued" signal, never surfaced past this function) until
-- the renderer has written the file, "ok" with the path once it has, or
-- "refused" if the request itself was refused (no session dir, or the
-- renderer declined). QD.core_next_shot both numbers the capture and folds
-- it into the next ledger row.
--
-- THE UNCHANGED FRAME. api_drive.shot has a third return value, true when
-- the picture it just wrote was byte-identical to the last one this run
-- wrote and was therefore deleted again (torirs_plugin_drive_ui.c's banner).
-- The result is still "ok" -- nothing went wrong, and a test that asked for
-- a shot got a truthful answer about the screen -- but the detail is
-- "unchanged since <that shot's name>" instead of a path, so a caller that
-- prints it prints something true. QD.core_shot_unchanged is what keeps the
-- ledger honest about it: the name leaves this row's `shots` column (there
-- is no file to claim) and the row's detail gains `[frame unchanged]`.
--
-- `keep` is passed straight through: t.exec's `<name>-FAIL` capture sets it
-- so a FAIL row always keeps a picture (core.lua's record_with_shot).
--
-- THE PHOTOGRAPH'S CAMERA, AT ZERO COST (pointer.lua's banner of that name).
-- When the press pose is occluded -- a wall, a cave rock, a tree between the
-- player and the eye -- QD.drive._shot_plan names a clear pose, and the
-- capture is taken from it without spending a frame:
--
--   pump N    aim, queue the capture, first poll -- the drive pump runs at
--             on_frame_start, BEFORE frame N's follow step (App_RunOnce), so
--             the eye frame N is drawn and captured from is the aimed one;
--   pump N+k  the first poll that answers `captured` (api_drive.shot's 4th
--             value: the renderer has taken the pixels -- k is 1 unless the
--             frame pacer skipped a draw) puts the press pose back, before
--             frame N+k's follow step rebuilds the eye from it;
--   later     the file lands and the shot answers on exactly the poll it
--             would have without the aim: the write is queued the frame the
--             slot clears and runs after the next pump
--             (torirs_plugin_drive_ui.c's QD-11 banner), so the answer is
--             always at least one frame after the put-back.
--
-- The eye is a pure function of (anchor, pitch, yaw, distance), so nothing
-- of the aim survives the put-back; QD.drive._shot_last records the polls
-- (`restored_poll` < `answered_poll` on every aimed shot measured) for a
-- probe or a conformance row.  An unoccluded pose is never touched, so its
-- picture is the one the run always took.  A shot that answers without
-- queueing (refused) puts the pose back in the same pump: no frame was drawn
-- from the aim.
QD.drive._shot_last = nil

-- THE SHOT'S FILE NAME (TEST-3, waves seam pass 7). A name too long for the
-- client's screenshot slot is written under a shortened file name
-- (torirs_plugin_drive_ui.c's banner of that name: head~hash~tail.png); the
-- row's `shots` column keeps the name the test asked for (gate.py maps it the
-- same way), and the row's detail says which file holds it. A name that fits
-- is its own file and adds nothing.
function QD.drive._note_shot_file(numbered, result, unchanged, detail)
    if result ~= "ok" or unchanged or type(detail) ~= "string" then
        return
    end
    local file = detail:match("([^/\\]+)%.png$")
    if file and file ~= numbered then
        QD.note("shot " .. numbered .. " is file " .. file .. ".png")
    end
end

function QD.shot(name, keep)
    local numbered = QD.core_next_shot(name)
    local keep_pose, aim, why = QD.drive._shot_plan()
    local last = { name = numbered, why = why, aimed = false, restored_poll = nil,
        answered_poll = nil }
    QD.drive._shot_last = last
    if aim ~= nil then
        -- Through the one camera call; a watched client never gets here
        -- (_shot_plan answers no aim there) and the call refuses it anyway.
        last.aimed = QD.drive.camera_aim({ yaw = aim.yaw, pitch = aim.pitch, zoom = aim.zoom,
            purpose = "photograph", note = "shot aim" }) == "ok"
    end
    local polls = 0
    local function put_back()
        if last.aimed and last.restored_poll == nil then
            last.restored_poll = polls
            QD.drive.camera_aim({ yaw = keep_pose.yaw, pitch = keep_pose.pitch,
                zoom = keep_pose.zoom, purpose = "photograph", note = "shot put back" })
        end
    end
    local last_result, last_detail, last_unchanged, captured = api_drive.shot(numbered, keep)
    if last_result ~= "timeout" then
        put_back()
        last.answered_poll = polls
        if last_unchanged then
            QD.core_shot_unchanged(numbered)
        end
        QD.drive._note_shot_file(numbered, last_result, last_unchanged, last_detail)
        return last_result, last_detail
    end
    local awaited, note = await({
        level = function()
            polls = polls + 1
            last_result, last_detail, last_unchanged, captured = api_drive.shot(numbered, keep)
            if captured then
                put_back()
            end
            return last_result ~= "timeout"
        end,
        note = "t.shot " .. numbered,
    }, 3)
    put_back()
    last.answered_poll = polls
    if last.aimed then
        -- One stderr line (client.log) per aimed shot, so a top-down picture
        -- in a run's shots/ says why it is not the press's own view, and the
        -- polls say the aim cost nothing (put back before the answer).
        api_drive.report(string.format("shot-aim %s: %s [put back at poll %d, answered at poll %d]",
            numbered, tostring(why), last.restored_poll, polls))
    end
    if awaited == "ok" then
        if last_unchanged then
            QD.core_shot_unchanged(numbered)
        end
        QD.drive._note_shot_file(numbered, last_result, last_unchanged, last_detail)
        return last_result, last_detail
    end
    return awaited, note
end

-- the quest journal ---------------------------------------------------------
--
-- Owner: verbs-ui / phase-2 worker 2e. APPENDED section -- everything above
-- this banner belongs to other hands (npc helpers are being inserted after
-- QD.npc.nearest by 2c), so nothing here edits a line above it.
--
-- How the journal actually opens, read out of the content rather than
-- guessed (OSRS-Content/.../interface_questjournal/scripts/quest_journal.rs2,
-- and tools/quest_gate/quest_inventory.md "Quest journal"):
--
--   * `~questlist_arm` arms `if_setevents(questlist:list, 1, $count,
--     ^if_event_op2)` at login AND on every `[if_open,questlist]` -- the
--     official client drops a group's masks whenever it closes, which a
--     journal tab switch does;
--   * clientscript 2633 (`questlist_draw_2633`) builds one dynamic text row
--     per quest under `questlist:list` with `cc_create($list, 4, $n, 0)` and
--     `cc_settext(<quest name>)`, where `$n` runs 1..db_listall(quest) and IS
--     the quest's `quest:id` column -- the same key `~quest_journal_open_by_id`
--     dispatches on.  So the row for a quest is found by its DISPLAY NAME,
--     which is the only name a test author has, and the sub id never has to
--     be written down anywhere;
--   * `[if_button2,questlist:list]` -> `~quest_journal_open_by_id(last_slot)`
--     -> the quest's own `~<abbr>_journal` proc -> `~quest_journal($title,
--     $text)`, which paints `questjournal:title` plus `qj1..qjN` through
--     `split_init`/`split_get` and mounts interface 119 with
--     `if_opensub(toplevel_osrs_stretch:floater, questjournal, 1)` (an overlay).
--
-- This drives that real click, not a debugproc: the press goes through
-- api_drive.if_click on the ROW's own runtime component id, which
-- UIIfEventTable_ButtonTarget resolves back to (questlist:list, sub) so the
-- IF_BUTTON2 the server sees carries `last_slot` = the quest id.  A
-- debugproc opener would prove the journal proc and nothing about the list,
-- the event mask, or the dispatch -- and there is no `[debugproc,journal]`
-- in this content pack anyway (checked: the only openers are questlist op 2
-- and skill_guide_v2's quest-journal button, both through the same proc).
--
-- No revconfig role and no new C reader are needed for any of this.
-- `questjournal:title`, `questjournal:qj<n>` and `questlist:list` are
-- ordinary qualified content symbols, and TORIRSSERVER_PACK_COMPONENT is
-- built by walking every interface's own `.compack`
-- (torirs_server_content.c:400-443), so they already resolve through
-- api_drive.component exactly as `questscroll:quest_title` does for
-- scroll.title.  The `[role:dialog_quest_scroll_*]` rows next door are read
-- by nothing in src/ -- they are declarative -- so mirroring them here would
-- have added config that no code path consults.  @see the 2e report.

QD.ui._journal_interface = "questjournal"
QD.ui._journal_list = "questlist:list"
-- ^questjournal_max_lines, interface_questjournal/osrs243/questjournal.constant.
QD.ui._journal_max_lines = 210
-- db_listall(quest) is ~190 in this cache and the sub ids are 1..count, so a
-- scan that stops on a run of misses reads the whole list without ever
-- writing a count down here. The run has to be longer than one miss: a row
-- whose text has not landed yet is a miss that the next sub is not.
QD.ui._journal_scan_ceiling = 400
QD.ui._journal_scan_miss_run = 12

-- Every journal string is markup: ^journal_todo is "<col=000080>",
-- ^journal_done is "<str>", ^journal_complete is "<col=ff0000>" and the
-- title is prefixed with ^journal_highlight. The client has no tag parser
-- (read.lua's banner, same reason), so the tags come off here. An
-- unterminated '<' is left alone, matching drive_ui_strip_tags in
-- torirs_plugin_drive_ui.c.
function QD.ui._journal_plain(text)
    if type(text) ~= "string" then
        return ""
    end
    local out = ""
    local at = 1
    while at <= #text do
        local open_at = string.find(text, "<", at, true)
        if not open_at then
            out = out .. string.sub(text, at)
            break
        end
        local close_at = string.find(text, ">", open_at, true)
        if not close_at then
            out = out .. string.sub(text, at)
            break
        end
        out = out .. string.sub(text, at, open_at - 1)
        at = close_at + 1
    end
    -- split_get hands back hard-break-separated lines; a trailing '|' of an
    -- empty continuation is noise in a compared string.
    out = string.gsub(out, "|", " ")
    out = string.gsub(out, "^%s+", "")
    out = string.gsub(out, "%s+$", "")
    return out
end

-- symbol (+ optional sub) -> its live text with the markup stripped, or nil
-- when the component is not mounted. Same shape as read.lua's private pair,
-- spelled here rather than borrowed so this section depends on nothing
-- another owner's file keeps private.
function QD.ui._journal_text(symbol, sub)
    local component_result, component_id = api_drive.component(symbol, sub or -1)
    if component_result ~= "ok" then
        return nil
    end
    local text_result, text = api_drive.widget_text(component_id)
    if text_result ~= "ok" then
        return nil
    end
    return QD.ui._journal_plain(text), component_id
end

-- Put the quest LIST on screen, which the quest tab alone does not do.
--
-- Measured, not assumed: driving `ui.tab("quests")` and reading
-- `questlist:list` answered zero rows every time, and the shot showed the
-- account-summary panel. Interface 629 `side_journal` is what tab 2 mounts
-- (player/osrs243/gameframe.enum: `toplevel_osrs_stretch:side2,side_journal`),
-- and 629 carries a `tab_container` the CACHE never fills -- each of its five
-- strip icons has a separate interface for a body, mounted by the SERVER
-- (interface_journal/osrs243/journal.rs2's own banner says so in as many
-- words). `~journal_show` defaults to `account_summary_sidepanel`, so a fresh
-- login sits on the summary tab and `questlist` (399) is not in the tree at
-- all.
--
-- `side_journal:quest_list` is the strip icon for it: armed op 1 at login
-- (`if_setevents(side_journal:quest_list, 0, 0, ^if_event_op1)`) with
-- `[if_button,side_journal:quest_list] ~journal_show(^journal_tab_quests)`
-- behind it, which `if_opensub`s questlist into `side_journal:tab_container`.
-- Pressing it is therefore the whole of "show me the quest list", and it is
-- the same press a player makes.
--
-- The press is skipped when the rows are already built, so re-opening a
-- second quest's journal in one test does not tear the list down and rebuild
-- it (cc_deleteall) under its own feet.
-- ui.await_presented(component, what, ticks) -> ok | not_visible, detail
--
-- A press lands only on what is DISPLAYED. api_drive.if_click answers ok as
-- soon as the node exists, and the dispatcher then drops a pick whose node or
-- an ancestor is hidden, with no packet and no word (pointer.lua's
-- _worn_press has the measurement). A tab's switch script that waits on a
-- read leaves the side panel hidden while its rows already exist, so a press
-- made then is a click on nothing -- which a player cannot make. Wait for
-- what pickset's pick_live asks, as a player waits for the panel to show;
-- no wait at all when it already shows, so a run at disk speed is unchanged.
function QD.ui.await_presented(component_id, what, ticks)
    local function presented()
        local result, shown = api_drive.widget_presented(component_id)
        return result == "ok" and shown == true
    end
    if presented() then
        return "ok", nil
    end
    local shown = await({ level = presented, note = tostring(what) .. " displayed" }, ticks)
    if shown ~= "ok" then
        return "not_visible", tostring(what) .. " was never displayed within " .. tostring(ticks) .. " ticks"
    end
    return "ok", nil
end

function QD.ui._journal_await_presented(component_id, what, ticks)
    local result, detail = QD.ui.await_presented(component_id, what, ticks)
    if result ~= "ok" then
        return result, "ui.journal_open: " .. tostring(detail)
    end
    return "ok", nil
end

-- One op-1 press on the quest-list strip icon: (ok) or (result, detail).
function QD.ui._journal_press_quest_list()
    local icon_result, icon_id = api_drive.component("side_journal:quest_list", -1)
    if icon_result ~= "ok" then
        return "not_visible", "ui.journal_open: side_journal:quest_list is not mounted"
    end
    local shown_result, shown_detail =
        QD.ui._journal_await_presented(icon_id, "side_journal:quest_list", 20)
    if shown_result ~= "ok" then
        return shown_result, shown_detail
    end
    local click_result, click_detail = api_drive.if_click(icon_id, 1)
    if click_result ~= "ok" then
        return click_result, "ui.journal_open: op 1 on side_journal:quest_list was "
            .. "refused -- " .. tostring(click_detail)
    end
    return "ok", nil
end

function QD.ui._journal_open_list()
    local tab_result, tab_detail = QD.ui.tab("quests")
    if tab_result ~= "ok" then
        return tab_result, "ui.journal_open: could not select the quest tab -- "
            .. tostring(tab_detail)
    end

    local mounted_result = await({
        level = function()
            local result = api_drive.component("side_journal:quest_list", -1)
            return result == "ok"
        end,
        note = "ui.journal_open side_journal",
    }, 10)
    if mounted_result ~= "ok" then
        return "not_visible",
            "ui.journal_open: the quest tab did not mount side_journal within 10 ticks"
    end

    -- Skipped when the rows are already built, so re-opening a second quest's
    -- journal in one test does not tear the list down and rebuild it
    -- (cc_deleteall) under its own feet.
    if api_drive.component(QD.ui._journal_list, 1) == "ok" then
        return "ok", "questlist is already on screen"
    end

    -- THE TAB SWITCH HAS TO LAND BEFORE THE PRESS, and a press that arrives
    -- too early is not refused -- it is simply not acted on, and nothing
    -- anywhere says so. Measured 2026-09-19, three runs: `ui.tab("quests")`
    -- followed immediately by op 1 on side_journal:quest_list built NO rows
    -- in 60 ticks, while the very same call made a second time built them in
    -- 0, and a first press taken 8 ticks after the tab switch built them in
    -- 8. The component resolving (the await above) only says the client has
    -- the widget, not that the tab change has been acted on.
    --
    -- So: settle, press, wait -- and if the rows still are not there, press
    -- ONCE more rather than spend the whole budget on a press that was never
    -- going to land. Two presses are safe: `~journal_show` re-opens the same
    -- sub, and the second press is what the old code was accidentally
    -- relying on.
    QD.ticks(4)
    local pressed, press_detail = QD.ui._journal_press_quest_list()
    if pressed ~= "ok" then
        return pressed, press_detail
    end

    local function rows_await(ticks)
        return await({
            level = function()
                local result = api_drive.component(QD.ui._journal_list, 1)
                return result == "ok"
            end,
            note = "ui.journal_open rows",
        }, ticks)
    end

    if rows_await(20) == "ok" then
        return "ok", "questlist is on screen"
    end

    pressed, press_detail = QD.ui._journal_press_quest_list()
    if pressed ~= "ok" then
        return pressed, press_detail
    end
    if rows_await(20) ~= "ok" then
        return "not_visible",
            "ui.journal_open: questlist:list built no rows within 40 ticks and two "
            .. "presses of the quest-list tab"
    end
    return "ok", "questlist is on screen (the second press is what built it)"
end

-- The quest-list row whose text names `display_name`: (ok, component_id,
-- sub) or (result, detail). An exact match wins; the containment fallback is
-- for the two decorations clientscript 2633 adds to a row's own text --
-- "MQ: <name>" for a miniquest and "<name> (Beta)" -- neither of which the
-- quest's `quest:displayname` carries.
function QD.ui._journal_find_row(display_name)
    local rows = {}
    local misses = 0
    local sub = 1
    while sub <= QD.ui._journal_scan_ceiling do
        local text, component_id = QD.ui._journal_text(QD.ui._journal_list, sub)
        if text == nil then
            misses = misses + 1
            if #rows > 0 and misses >= QD.ui._journal_scan_miss_run then
                break
            end
        else
            misses = 0
            rows[#rows + 1] = { text = text, component_id = component_id, sub = sub }
        end
        sub = sub + 1
    end

    if #rows == 0 then
        return "not_visible", string.format(
            "ui.journal_open: questlist:list has no rows -- the quest-list tab "
            .. "is not built (looking for %q)", tostring(display_name))
    end

    -- Exact over the WHOLE list before any containment, in two passes rather
    -- than one: "Dragon Slayer" is a substring of "Dragon Slayer II", and the
    -- sequel sorts first in this list, so a single pass that accepted a
    -- containment hit as it walked would open the wrong quest's journal and
    -- pass every assertion that only looks at the title it was given.
    for i = 1, #rows do
        if rows[i].text == display_name then
            return "ok", rows[i].component_id, rows[i].sub
        end
    end
    -- Only then the two decorations clientscript 2633 adds to a row's own
    -- text -- "MQ: <name>" for a miniquest and "<name> (Beta)" -- neither of
    -- which the quest's `quest:displayname` carries. Ambiguity here is
    -- refused, not guessed at.
    local hit = nil
    local hits = 0
    for i = 1, #rows do
        if string.find(rows[i].text, display_name, 1, true) then
            hits = hits + 1
            hit = rows[i]
        end
    end
    if hits == 1 then
        return "ok", hit.component_id, hit.sub
    end
    if hits > 1 then
        return "refused", string.format(
            "ui.journal_open: %q names %d questlist rows -- spell the row's "
            .. "own text", tostring(display_name), hits)
    end

    local sample = {}
    for i = 1, #rows do
        if #sample < 3 then
            sample[#sample + 1] = rows[i].text
        end
    end
    return "not_found", string.format(
        "ui.journal_open: no questlist row named %q (scanned %d rows, e.g. %s)",
        tostring(display_name), #rows, table.concat(sample, " / "))
end

-- Read the journal that is mounted RIGHT NOW. No click, no wait: this is the
-- reader `journal_open()` with no argument is defined to be, and the one
-- `journal_open(name)` finishes with once its own click has landed.
--
-- `first_line` is the FIRST body line, `questjournal:qj1` -- which for every
-- quest in this pack is the opening sentence of the progress text, NOT the
-- completion banner: `^journal_complete .. "QUEST COMPLETE!"` is appended
-- LAST by every one of the ~190 `~<abbr>_journal` procs (checked across the
-- tree). `lines` and `complete` are here so a caller can assert the banner
-- without this verb having to lie about which line it is on. @see the 2e
-- report's open issue for quest.expect_complete.
function QD.ui.journal_read()
    local interface_result, interface_id = api_drive.symbol("interface", QD.ui._journal_interface)
    if interface_result ~= "ok" then
        return "no_row", "ui.journal_read: unknown interface " .. QD.ui._journal_interface
    end
    local present_result, present = api_drive.group_present(interface_id)
    if present_result ~= "ok" or not present then
        return "not_visible", "ui.journal_read: interface questjournal is not mounted"
    end

    local title = QD.ui._journal_text("questjournal:title")
    if title == nil then
        return "not_visible", "ui.journal_read: questjournal:title is not mounted"
    end

    -- All 210 qj components exist on the mounted interface whether or not
    -- this quest's text reached them (`~quest_journal` only writes 1..$n and
    -- blanks $n+1..%qj_lines), so the body ends at the LAST NON-EMPTY row,
    -- not at the first empty one: a journal's own "||" paragraph break is a
    -- genuinely blank line in the middle of the text, and stopping on it
    -- would silently cut every journal short at its first paragraph.
    local lines = {}
    local complete = false
    local last_written = 0
    local line = 1
    while line <= QD.ui._journal_max_lines do
        local text = QD.ui._journal_text("questjournal:qj" .. line)
        if text == nil then
            break
        end
        lines[line] = text
        if text ~= "" then
            last_written = line
            if string.find(text, "QUEST COMPLETE", 1, true) then
                complete = true
            end
        end
        line = line + 1
    end
    while #lines > last_written do
        lines[#lines] = nil
    end

    -- A mounted journal whose title never received its IF_SETTEXT is the one
    -- state that reads like a working one and is not: say so rather than
    -- handing back an `ok` with two empty strings (the hollow rule).
    if title == "" and #lines == 0 then
        return "not_visible",
            "ui.journal_read: questjournal is mounted but carries no text yet"
    end

    return "ok", {
        title = title,
        first_line = lines[1] or "",
        lines = lines,
        line_count = #lines,
        complete = complete,
    }
end

-- (ok, {title, first_line, lines, line_count, complete}) or (result, detail).
--
-- With `display_name` (what quest.bind's `display=` carries): select the
-- quest tab, find that quest's row in the list by its own rendered name, and
-- press op 2 on it -- the real "Read journal:" click. With no argument: read
-- whatever journal is already open.
function QD.ui.journal_open(display_name)
    if display_name == nil then
        return QD.ui.journal_read()
    end

    -- Close a journal that is already open BEFORE pressing anything.
    --
    -- Measured: with Cook's Assistant's journal still up, journal_open("Dragon
    -- Slayer I") answered `ok` and handed back Cook's Assistant -- the paint
    -- wait below was already satisfied by the PREVIOUS quest's page, so a
    -- click that did not repaint (or had not repainted yet) read as a
    -- success. Interface 119 is one shared page repainted per quest, so
    -- "a journal is mounted" can never be this verb's evidence that ITS
    -- click landed. Starting from a closed page makes the wait mean what it
    -- says, and a test that opens two journals in a row no longer has to
    -- remember to close the first.
    local open_already, open_already_id = api_drive.symbol("interface", QD.ui._journal_interface)
    if open_already == "ok" then
        local present_result, present = api_drive.group_present(open_already_id)
        if present_result == "ok" and present then
            local closed_result, closed_detail = QD.ui.journal_close()
            if closed_result ~= "ok" then
                return closed_result,
                    "ui.journal_open: a journal was already open and would not close -- "
                    .. tostring(closed_detail)
            end
        end
    end

    local list_result, list_detail = QD.ui._journal_open_list()
    if list_result ~= "ok" then
        return list_result, list_detail
    end

    local find_result, row_component_id, row_sub = QD.ui._journal_find_row(display_name)
    if find_result ~= "ok" then
        return find_result, row_component_id
    end

    local shown_result, shown_detail = QD.ui._journal_await_presented(
        row_component_id, string.format("the %q row (sub %d)", display_name, row_sub), 20)
    if shown_result ~= "ok" then
        return shown_result, shown_detail
    end

    -- op 2 is "Read journal:" (clientscript 2633's own cc_setop(2, ...)); the
    -- server's mask for it was armed by ~questlist_arm when questlist mounted.
    local click_result, click_detail = api_drive.if_click(row_component_id, 2)
    if click_result ~= "ok" then
        return click_result, string.format(
            "ui.journal_open: op 2 on the %q row (sub %d) was refused -- %s",
            display_name, row_sub, tostring(click_detail))
    end

    -- The mount and the fifty IF_SETTEXTs are one server tick's work but they
    -- reach the client on separate messages, so the wait is on the TEXT, not
    -- on the group: a journal read the frame its interface appeared answers
    -- an empty title, which is the hollow `ok` this whole file exists to not
    -- produce.
    local painted_result = await({
        level = function()
            local result = QD.ui.journal_read()
            return result == "ok"
        end,
        note = "ui.journal_open " .. display_name,
    }, 20)
    if painted_result ~= "ok" then
        local read_result, read_detail = QD.ui.journal_read()
        return "timeout", string.format(
            "ui.journal_open: %q row %d clicked, but no painted journal within "
            .. "20 ticks (last read: %s / %s)",
            display_name, row_sub, tostring(read_result),
            type(read_detail) == "string" and read_detail or "table")
    end
    return QD.ui.journal_read()
end

-- (ok) once interface 119 is gone. `questjournal:close` is a static op-1
-- button re-armed on every mount by `~quest_journal_arm`
-- (if_setevents(questjournal:close, 0, 0, ^if_event_op1)) and its handler is
-- `[if_button1,questjournal:close] if_closesub(toplevel_osrs_stretch:floater)`,
-- so this is the same press a player makes -- not an if_close cheat, which
-- would close every slot (and has, elsewhere in this client).
function QD.ui.journal_close()
    local close_result, close_id = api_drive.component("questjournal:close", -1)
    if close_result ~= "ok" then
        return "not_visible", "ui.journal_close: questjournal:close is not mounted"
    end
    local click_result, click_detail = api_drive.if_click(close_id, 1)
    if click_result ~= "ok" then
        return click_result, "ui.journal_close: op 1 on questjournal:close was "
            .. "refused -- " .. tostring(click_detail)
    end
    local result, detail = QD.ui.await_close(QD.ui._journal_interface, 10)
    if result ~= "ok" then
        return result, "ui.journal_close: interface questjournal stayed mounted -- "
            .. tostring(detail)
    end
    return "ok", "questjournal closed"
end

-- SEAM silent_press_npc_step (2026-09-21) -- WHERE THE COPIES OF AN NPC ARE
-- STANDING.
--
-- QD.npc.nearest answers ONE row and the pool it reads already carries that
-- row's tile (`x`, `z`, `level`, and the server `slot` behind them --
-- drive_ui_push_npc_row, torirs_plugin_drive_ui.c).  That is enough for a
-- quest file that only has to reach an npc.  It is not enough for one that
-- has to POSITION ITSELF RELATIVE TO ONE, which is what Sheep Herder is: the
-- prod pushes a sheep one tile directly away from the player
-- (diseased_sheep.rs2:121), so the tile to stand on is computed from the
-- sheep's tile and the pen's, and which of the three copies of
-- `plaguesheep_1` (m40_52.spawn:28-30) you are talking about changes with
-- every step either of you takes.  `nearest` cannot express that question and
-- a quest file has no other way to reach the pool.
--
-- So: every copy, nearest first, each row exactly as the pool holds it.
--
-- THREE RETURNS, not the usual two: `(result, summary, rows)`.  The summary
-- is a string because a row detail is a string -- a list of tables renders as
-- `1=<table> 2=<table>` through core.lua's detail_text and tells a reader
-- nothing -- and the rows are the third value so a quest file can do
-- arithmetic on them.  t.expect/t.exec take the first two and ignore the
-- third, which is the shape they already have with every other verb.
function QD.npc.tiles(sym, radius)
    local sym_result, npc_id = api_drive.symbol("npc", sym)
    if sym_result ~= "ok" then
        return "not_found", sym, nil
    end
    local result, rows = api_drive.npcs(radius or 0)
    if result ~= "ok" or type(rows) ~= "table" then
        return result, sym, nil
    end
    local found = {}
    local parts = {}
    for i = 1, #rows do
        local row = rows[i]
        if row.npc_id == npc_id or row.base_npc_id == npc_id then
            found[#found + 1] = row
            parts[#parts + 1] = "slot " .. tostring(row.slot)
                .. " (element " .. tostring(row.element_id) .. ") at "
                .. tostring(row.x) .. "," .. tostring(row.z)
                .. " L" .. tostring(row.level)
        end
    end
    if #found == 0 then
        return "no_row", string.format(
            "%s (id %d, searched %d npc(s) within %d)",
            sym, npc_id, #rows, radius or 0), nil
    end
    return "ok", string.format("%s: %d copy(s) -- %s", sym, #found,
        table.concat(parts, "; ")), found
end

-- shop ---------------------------------------------------------------------
--
-- SEAM shop_purchase_verb (2026-09-21) -- A SHOP IS A SCREEN LIKE ANY OTHER,
-- AND NOTHING IN THE DRIVER COULD REACH IT.
--
-- Shades of Mort'ton's temple leg cannot be played without one.
-- `flamtaer_temple.rs2`'s `[oploc1,_temple_wall]` raises `%temple_resources`
-- only while the backpack holds timber, five swamp paste and a limestone
-- brick (`~add_temple_resources`), timber (`timberbeam`) exists in exactly
-- one place in this content pack -- `razmire_builders_merchants.inv`, the
-- store Razmire OPENS AS THE QUEST'S OWN REWARD for killing five shades --
-- and trap 16 forbids `::give`ing a quest's own deliverable.  So the verb
-- table had no way to play the quest, and no way to press a shop at all: 104
-- verbs and not one of them opened, read or bought from one.
--
-- WHAT A PRESS ON A SHOP CELL ACTUALLY IS, measured rather than assumed
-- (build/quest_gate/shop_probe/ledger.tsv, the Lumbridge general store
-- through `::shop`):
--
--   * `shopmain:items` (interface 300 component 16) is a GRID, and each cell
--     is a dynamic child with its own component id -- `api_drive.component
--     ("shopmain:items", sub)` resolves it and `api_drive.if_click` on THAT
--     id sends IF_BUTTON<op> with (target = the grid, sub = the cell),
--     because `UIIfEventTable_ButtonTarget` maps a dynamic child back to its
--     parent and slot (src/ui/uitree_if_events.c:122).  The probe read subs
--     0..6 as seven distinct ids and op 3 on sub 1 moved the world:
--     `pot_empty 0 -> 5; coins 20000 -> 19995`.
--   * so this needs NO new C.  `ui.widget` + `ui.invoke` are the whole press
--     path, which is also the path a player's click takes
--     (app_minimenu_run_option's UI_MINIMENU_PICK_UI arm).
--   * the ladder is fixed and is NOT the quantity bar: `shop.rs2` binds
--     `[if_button2..5,shopmain:items]` to `~shop_buy_slot(1/5/10/50)`.  Op 1
--     means whatever the bar last said and op 6 is a Value check, so neither
--     is ever pressed here -- a buy verb that depended on a mode the client
--     also writes would buy a different number on its second call.
--   * the CELL'S SUB IS THE STOCK SLOT PLUS ONE.  `script_1074` builds the
--     grid on top of a cell 0 that is the selection highlight, and
--     `~shop_main_slot` subtracts the one back off `last_slot`
--     (shop.rs2's own header).  Off by one here buys the next item along.
--
-- WHY `open` IS TOLD THE SHOP'S INV SYMBOL.  The stock the player sees is a
-- server container transmitted into the grid (`inv_transmit(%shop,
-- shopmain:items)`), and the client keeps it in `InvManager` under its inv
-- id with NO record of which component it was pushed to (struct InvContainer,
-- src/inv/inv_manager.h:53 -- inv_id, slot_count, slots, and nothing else).
-- So "which container is this screen showing" is a question the client cannot
-- answer today, and the alternative to asking the caller is a number in a
-- quest file (trap 2).  The inv symbol is the same one the shop's own `.rs2`
-- hands `~openshop` (`razmirebuildingstore`, `generalshop1`), it is in
-- `all.inv.compack`, and with it the verb can name the slot, the stock and
-- the sub in its own detail instead of taking them on faith.
--
-- Recipe for a conformance row, since this seam's author does not write one:
-- the fixture stands in Lumbridge, so
-- `t.shop.open("generalshopkeeper1", 3, "generalshop1")` then
-- `t.shop.buy("pot_empty", 5)` then `t.shop.close()` is the whole verb set
-- against a shop that needs no quest state at all (`::give coins 5000`
-- first).  `::shop` opens the same screen with no npc, for a row that wants
-- to test `buy` without `open`.
--
-- (2026-09-22) `::shop` is also the whole recipe for `shop.attach`, which
-- landed below: `t.cheat("::shop")` then `t.shop.attach("generalshop1")`
-- then `t.shop.buy("pot_empty", 1)` is a shop nothing pressed open, bought
-- from -- and the same three rows with the `attach` line removed are the
-- `no_row` this seam was.

QD.shop = {}

QD.shop._interface = "shopmain"
QD.shop._grid = "shopmain:items"
-- Buy rungs, biggest first: { how many this press buys, its op number }.
QD.shop._rungs = { { 50, 5 }, { 10, 4 }, { 5, 3 }, { 1, 2 } }
-- The inv the OPEN shop is showing, remembered by shop.open for shop.buy.
QD.shop._inv_symbol = nil
QD.shop._inv_id = nil

function QD.shop._present()
    local sym_result, interface_id = api_drive.symbol("interface", QD.shop._interface)
    if sym_result ~= "ok" then
        return false
    end
    local present_result, present = api_drive.group_present(interface_id)
    return present_result == "ok" and present == true
end

-- How many of the open shop's slots hold something, as a sentence: the
-- reading that separates "the frame mounted" from "the stock arrived", which
-- are two server messages and not always the same tick.
function QD.shop._stocked(inv_id)
    local capacity_result, capacity = api_drive.inv_capacity(inv_id)
    if capacity_result ~= "ok" then
        return -1, 0
    end
    local stocked = 0
    for slot = 0, capacity - 1 do
        local slot_result, cell = api_drive.inv_slot(inv_id, slot)
        -- empty is obj -1; obj 0 is a real item (see QD.inv.slot)
        if slot_result == "ok" and cell.obj_id >= 0 then
            stocked = stocked + 1
        end
    end
    return stocked, capacity
end

-- Every chat line newer than `since`, oldest first, as one string -- or nil.
--
-- A shop refuses in prose and never in a result word: `[label,buy_item]`
-- answers "You don't have enough coins.", "The shop has run out of stock."
-- and "You don't have enough inventory space." with a plain `mes` and then
-- simply returns, so a press that bought nothing and a press that was never
-- armed look identical from here unless the sentence travels with the row.
-- Not graded against a list, because the list would be shop.rs2's today and
-- content's tomorrow: whatever the server said is what the ledger carries.
-- (api_drive.messages answers newest-first -- torirs_plugin_drive_state.c.)
function QD.shop._lines_since(since)
    local result, rows = api_drive.messages()
    if result ~= "ok" or type(rows) ~= "table" then
        return nil
    end
    local said = {}
    for i = #rows, 1, -1 do
        if rows[i].serial > since and type(rows[i].text) == "string" then
            said[#said + 1] = rows[i].text
        end
    end
    if #said == 0 then
        return nil
    end
    return table.concat(said, " / ")
end

-- Where `item` sits in the OPEN shop: (ok, {slot, sub, stock}) or
-- (result, detail).  `sub` is the grid cell to press -- slot + 1.
function QD.shop._row(item)
    local obj_result, obj_id = api_drive.symbol("obj", item)
    if obj_result ~= "ok" then
        return "no_row", "shop: " .. tostring(item) .. " is not an obj symbol"
    end
    local capacity_result, capacity = api_drive.inv_capacity(QD.shop._inv_id)
    if capacity_result ~= "ok" then
        return capacity_result, "shop: the stock of " .. tostring(QD.shop._inv_symbol)
            .. " is not in this client's inv manager"
    end
    local offered = {}
    for slot = 0, capacity - 1 do
        local slot_result, cell = api_drive.inv_slot(QD.shop._inv_id, slot)
        if slot_result == "ok" and cell.obj_id == obj_id then
            return "ok", { slot = slot, sub = slot + 1, stock = cell.count }
        end
        if slot_result == "ok" and cell.obj_id >= 0 and #offered < 6 then
            offered[#offered + 1] = tostring(cell.obj_id) .. "x" .. tostring(cell.count)
        end
    end
    return "not_found", string.format(
        "shop: %s is not stocked by %s (%d slot(s), first few obj ids: %s)",
        tostring(item), tostring(QD.shop._inv_symbol), capacity,
        table.concat(offered, " "))
end

-- Open a shop by pressing the npc's own shop op, and wait for the STOCK.
--
-- `op` is the npc's numbered op -- 3 is "Trade" on this pack's shopkeepers
-- ([opnpc3,generalshopkeeper1]) and Razmire's builders store is 4
-- ("Trade-Builders-Store", all.npc) -- and `shop_inv` is the inv symbol that
-- npc's script hands `~openshop`.  (ok, a sentence naming the stock) or
-- (result, detail).
function QD.shop.open(npc, op, shop_inv)
    op = op or 3
    if type(shop_inv) ~= "string" then
        return "no_row", "shop.open: name the shop's own inv symbol (the one its "
            .. ".rs2 hands ~openshop, e.g. razmirebuildingstore) -- the client "
            .. "cannot tell which container a grid is showing"
    end
    local inv_result, inv_id = api_drive.symbol("inv", shop_inv)
    if inv_result ~= "ok" then
        return "no_row", "shop.open: unknown inv symbol " .. tostring(shop_inv)
    end

    -- A shop already on screen is not this press's evidence: interface 300 is
    -- one page reused by every store, so "shopmain is mounted" after the
    -- click would be satisfied by the shop that was already up.  Same
    -- reasoning as ui.journal_open's opening close.
    if QD.shop._present() then
        local closed_result, closed_detail = QD.shop.close()
        if closed_result ~= "ok" then
            return closed_result, "shop.open: a shop was already open and would not "
                .. "close -- " .. tostring(closed_detail)
        end
    end

    -- The press is click_minimenu's, not talk_to's, and the difference is
    -- twenty ticks per shop.  talk_to settles on a dialogue page or a chat
    -- line, and `~openshop` produces NEITHER -- it opens a screen -- so every
    -- open spent talk_to's whole settle budget timing out before the wait
    -- below could even start (measured: `shop.open ... ticks=22`).  The
    -- screen is this verb's own evidence and the wait for it is right here.
    local target, sym_result, sym_name = QD.player.by_symbol("npc", npc)
    if not target then
        return sym_result, "shop.open: " .. tostring(sym_name)
    end
    local since = 0
    local serial_result, serial = api_drive.message_serial()
    if serial_result == "ok" then
        since = serial
    end
    local click_result, click = QD.drive.click_minimenu(target, op)
    if click_result ~= "ok" then
        return click_result, string.format(
            "shop.open: op %d on %s -- %s", op, tostring(npc), tostring(click))
    end

    local open_result = QD.ui.await_open(QD.shop._interface, 20)
    if open_result ~= "ok" then
        local said = QD.shop._lines_since(since)
        return "not_visible", string.format(
            "shop.open: op %d on %s pressed %q but no shopmain within 20 tick(s)%s",
            op, tostring(npc),
            type(click) == "table" and tostring(click.row_text) or tostring(click),
            said and (" -- the server said: " .. said) or "")
    end

    -- The frame and the stock are two messages.  Wait for the container, or
    -- every buy below reads an empty shop and calls the item unstocked.
    local stocked = 0
    local capacity = 0
    local landed = await({
        level = function()
            stocked, capacity = QD.shop._stocked(inv_id)
            return stocked > 0
        end,
        note = "shop.open stock " .. shop_inv,
    }, 10)
    if landed ~= "ok" then
        return "timeout", string.format(
            "shop.open: shopmain is up but %s carried no stock within 10 tick(s)",
            shop_inv)
    end

    QD.shop._inv_symbol = shop_inv
    QD.shop._inv_id = inv_id
    return "ok", string.format(
        "shop.open: op %d on %s opened shopmain -- %s holds %d stocked slot(s) of %d",
        op, tostring(npc), shop_inv, stocked, capacity)
end

-- How many cells of the OPEN grid are mounted, counting from sub 0 up, and
-- whether the count ran out of `limit` before the grid ran out of cells:
-- (cells, capped).
--
-- `shopmain:items` is rebuilt per open by `clientscript_shop_main_init` out
-- of the container the server transmitted (shop.rs2:108), so the cell count
-- is a reading OF THE SCREEN and not of the caller's claim -- the one number
-- that can contradict an `attach` argument.  The loop's own stopping
-- condition is the grid's end: api_drive.component answers not_visible for a
-- sub with no dynamic child (src/plugin/torirs_plugin_drive_ui.c:79-82,
-- UITree_FindChildBySubid), and `limit` only bounds the walk so a caller
-- that wants "is it exactly N" pays N calls and not a whole bank's worth.
--
-- MEASURED (build/quest_gate/seam6_shop_attach/ledger.tsv row 6): the
-- Lumbridge general store, `generalshop1` size=40, mounts 41 cells -- the
-- forty stock slots plus `script_1074`'s cell 0, the selection highlight
-- that `~shop_main_slot` subtracts back off (open's banner above).
function QD.shop._grid_cells(limit)
    local cells = 0
    while cells < limit do
        local cell_result = api_drive.component(QD.shop._grid, cells)
        if cell_result ~= "ok" then
            return cells, false
        end
        cells = cells + 1
    end
    return cells, true
end

-- SEAM shop_opened_by_dialogue_has_no_stock_binding (2026-09-22) -- A SHOP
-- THE PLAYER DID NOT PRESS OPEN IS STILL A SHOP.
--
-- `shop.open` is the only writer of `_inv_symbol`/`_inv_id`, and it gets
-- there by pressing the npc's numbered shop op itself.  `shop.buy` refuses
-- outright when that pair is nil.  So a shop reached ANY OTHER WAY -- a
-- dialogue row ("Can I see the building store please?"), a `::shop` cheat, a
-- loc's own op -- is unbuyable while sitting open and stocked on screen:
-- Shades of Mort'ton's second Razmire trip lost three rows to it
-- (build/quest_gate/mortton/ledger.tsv 54/55/56, all FAIL with "this shop
-- was not opened through shop.open", against
-- shots/99-razmire.recure-2-dialogue-FAIL.png, which shows Razmire Builders
-- Merchants open with its three stocked cells).
--
-- `attach` is the missing half: it binds the shop that is ALREADY up.  It is
-- `open` minus the press -- same inv-symbol argument, same stock wait, same
-- two fields, same detail shape -- and it deliberately does NOT inherit
-- open's close-what-is-already-open rule: that rule exists because a shop
-- left over from before is not evidence that open's press worked, and here
-- the shop left over from before is the entire subject.
--
-- WHY IT STILL ASKS THE CALLER FOR THE INV SYMBOL, and what that costs.  The
-- client has no component -> inv mapping any more than it has the inv ->
-- component one open's banner describes (struct InvContainer,
-- src/inv/inv_manager.h:53), so "which container is this screen showing" is
-- still a question only the caller can answer.  attach carries one hazard
-- open does not: every container this client has ever been sent stays
-- resident in its InvManager -- the backpack always, and a shop after
-- `[if_close,shopmain]`'s `inv_stoptransmit` (shop.rs2:157-159 stops the
-- updates, it does not drop the container) -- so "the named inv is resident
-- and stocked", which is all open's wait ever proves, is satisfied by a
-- container that is not on screen at all.  Measured, not feared:
-- `attach("inv")` with the Lumbridge general store up bound the PLAYER'S
-- BACKPACK as the shop, and every later `buy` would then have pressed grid
-- cells off backpack slot numbers.
--
-- So attach does one thing open does not have to: it reads the grid.  A
-- shop's grid is rebuilt per open from the container that was transmitted
-- into it, and it carries exactly `slot_count + 1` cells (the stock plus
-- script_1074's selection cell).  `_grid_cells` above is that reading, the
-- check below is the contradiction, and it REFUSES rather than warns --
-- a bound-to-the-wrong-container attach does not fail here, it fails as a
-- wrong item three buys later, which is the whole failure mode this driver
-- exists to make impossible.
--
-- (ok, a sentence naming the stock) or (result, detail).
function QD.shop.attach(shop_inv)
    if type(shop_inv) ~= "string" then
        return "no_row", "shop.attach: name the shop's own inv symbol (the one "
            .. "its .rs2 hands ~openshop, e.g. razmirebuildingstore) -- the "
            .. "client cannot tell which container a grid is showing"
    end
    local inv_result, inv_id = api_drive.symbol("inv", shop_inv)
    if inv_result ~= "ok" then
        return "no_row", "shop.attach: unknown inv symbol " .. tostring(shop_inv)
    end
    if not QD.shop._present() then
        return "not_visible", "shop.attach: no shopmain is on screen -- attach "
            .. "binds a shop something ELSE already opened (a dialogue row, "
            .. "::shop, a loc op); to open one, call shop.open(npc, op, inv)"
    end

    -- Same two-message wait as open: the frame and the stock are not the same
    -- tick, and a dialogue-opened shop is read the tick its page closes.
    local stocked = 0
    local capacity = 0
    local landed = await({
        level = function()
            stocked, capacity = QD.shop._stocked(inv_id)
            return stocked > 0
        end,
        note = "shop.attach stock " .. shop_inv,
    }, 10)
    if landed ~= "ok" then
        return "timeout", string.format(
            "shop.attach: shopmain is up but %s carried no stock within 10 "
                .. "tick(s) -- is %s the shop on screen?",
            shop_inv, shop_inv)
    end

    -- The grid on screen against the container the caller named.  Walked
    -- only as far as it takes to answer "is it exactly capacity + 1".
    -- The headless host (scriptrun) answers every sub of a grid as mounted:
    -- it models no dynamic children, so there are no cells to count and the
    -- stock wait above is the whole binding there.
    if api_drive.scriptrun == true then
        QD.shop._inv_symbol = shop_inv
        QD.shop._inv_id = inv_id
        return "ok", string.format(
            "shop.attach: bound the open shopmain to %s -- %s holds %d stocked "
                .. "slot(s) of %d (scriptrun: no grid cells to count)",
            shop_inv, shop_inv, stocked, capacity)
    end
    local cells, capped = QD.shop._grid_cells(capacity + 2)
    if capped or cells ~= capacity + 1 then
        return "refused", string.format(
            "shop.attach: %s is resident with %d stocked slot(s) of %d, so the "
                .. "stock wait alone would have bound it -- but the grid on "
                .. "screen carries %s cell(s), not the %d a %d-slot container "
                .. "builds, so %s is not the shop being displayed",
            shop_inv, stocked, capacity,
            capped and ("more than " .. tostring(cells - 1)) or tostring(cells),
            capacity + 1, capacity, shop_inv)
    end

    QD.shop._inv_symbol = shop_inv
    QD.shop._inv_id = inv_id
    return "ok", string.format(
        "shop.attach: bound the open shopmain to %s -- %s holds %d stocked "
            .. "slot(s) of %d, and the grid on screen carries its %d cell(s)",
        shop_inv, shop_inv, stocked, capacity, cells)
end

-- One rung press: op `op` on the cell, then wait for the backpack to reach
-- `want`.  (ok) or (result, detail).
function QD.shop._press(item, sub, op, want)
    local cell_result, cell_id = api_drive.component(QD.shop._grid, sub)
    if cell_result ~= "ok" then
        return "not_visible", string.format(
            "shop.buy: cell %d of %s is not mounted", sub, QD.shop._grid)
    end
    local click_result, click_detail = api_drive.if_click(cell_id, op)
    if click_result ~= "ok" then
        return click_result, string.format(
            "shop.buy: op %d on cell %d was refused -- %s",
            op, sub, tostring(click_detail))
    end
    return await({
        event = "server_tick",
        match = function()
            local count_result, total = QD.inv._count(item)
            return count_result == "ok" and total >= want
        end,
        note = "shop.buy " .. tostring(item),
    }, 6)
end

-- Buy exactly `count` of `item` from the shop `shop.open` opened.
--
-- The ladder is composed greedily out of the four fixed rungs -- 25 swamp
-- paste is Buy-10, Buy-10, Buy-5 -- because a rung is the whole of what one
-- press means and there is no "buy N" the client can send.  `ok` is the
-- backpack holding `count` more than it did; anything short is `refused`,
-- carrying the server's own sentence when it printed one ("You don't have
-- enough coins.", "The shop has run out of stock.") and the presses that did
-- land when it did not.  (ok, "<item> A -> B for N coins [presses]").
function QD.shop.buy(item, count)
    count = count or 1
    if count < 1 then
        return "no_row", "shop.buy: " .. tostring(count) .. " is not a quantity"
    end
    if not QD.shop._present() then
        return "no_row", "shop.buy: no shop is on screen -- open one with shop.open"
    end
    if QD.shop._inv_id == nil then
        return "no_row", "shop.buy: this shop was not opened through shop.open, so "
            .. "its stock container is unknown -- call shop.open(npc, op, inv), "
            .. "or shop.attach(inv) if something else (a dialogue row, ::shop, "
            .. "a loc op) already put it on screen"
    end

    local row_result, row = QD.shop._row(item)
    if row_result ~= "ok" then
        return row_result, row
    end
    if row.stock < count then
        return "refused", string.format(
            "shop.buy: %s stocks %d %s, %d asked for",
            tostring(QD.shop._inv_symbol), row.stock, tostring(item), count)
    end

    local before_result, before = QD.inv._count(item)
    if before_result ~= "ok" then
        return before_result, "shop.buy: cannot read the backpack's " .. tostring(item)
    end
    local coins_before_result, coins_before = QD.inv._count("coins")
    local since = 0
    local serial_result, serial = api_drive.message_serial()
    if serial_result == "ok" then
        since = serial
    end

    local bought = 0
    local presses = {}
    local stalled = nil
    for i = 1, #QD.shop._rungs do
        local rung = QD.shop._rungs[i][1]
        local op = QD.shop._rungs[i][2]
        while count - bought >= rung and stalled == nil do
            local press_result, press_detail = QD.shop._press(
                item, row.sub, op, before + bought + rung)
            if press_result ~= "ok" then
                stalled = "Buy-" .. rung .. " answered " .. tostring(press_result)
                    .. (press_detail and (" -- " .. tostring(press_detail)) or "")
            else
                bought = bought + rung
                presses[#presses + 1] = "Buy-" .. rung
            end
        end
    end

    local after_result, after = QD.inv._count(item)
    local coins_after_result, coins_after = QD.inv._count("coins")
    local gained = (after_result == "ok" and before_result == "ok")
        and (after - before) or -1
    local paid = (coins_after_result == "ok" and coins_before_result == "ok")
        and (coins_before - coins_after) or -1
    local said = QD.shop._lines_since(since)
    local ladder = #presses > 0 and table.concat(presses, ", ") or "no press landed"
    local detail = string.format(
        "shop.buy: %s %s -> %s (%+d of %d asked), coins %s -> %s (%d paid) [%s]",
        tostring(item), tostring(before),
        after_result == "ok" and tostring(after) or tostring(after_result),
        gained, count,
        tostring(coins_before), tostring(coins_after), paid, ladder)
    if stalled ~= nil then
        detail = detail .. " -- " .. stalled
    end
    if said ~= nil then
        detail = detail .. " -- the server said: " .. said
    end
    if gained ~= count then
        return "refused", detail
    end
    return "ok", detail
end

-- Shut the shop.  There is no close button on interface 300 (its nineteen
-- components are the frame, the quantity bar, the grid and the scrollbar --
-- shopmain.compack), so this is the ESC path every other modal takes:
-- api_drive.close_modal, which app_cs2_flush drains into the server's own
-- ToriRSServer_WorldCloseModalEx and so runs `[if_close,shopmain]`.
function QD.shop.close()
    if not QD.shop._present() then
        QD.shop._inv_symbol = nil
        QD.shop._inv_id = nil
        return "ok", "shop.close: no shop was open"
    end
    local was = QD.shop._inv_symbol
    local close_result, close_detail = api_drive.close_modal()
    if close_result ~= "ok" then
        return close_result, "shop.close: close_modal -- " .. tostring(close_detail)
    end
    local gone = await({
        level = function()
            return not QD.shop._present()
        end,
        note = "shop.close",
    }, 10)
    if gone ~= "ok" then
        return "timeout", "shop.close: shopmain stayed on screen for 10 tick(s)"
    end
    QD.shop._inv_symbol = nil
    QD.shop._inv_id = nil
    return "ok", "shop.close: closed " .. tostring(was or "shopmain")
end

-- ---------------------------------------------------------------------------
-- SEAM bank_withdraw_and_deposit_verbs (matthew-mbp-m4-b56-seam2, 2026-10-03)
-- -- THE BANK, DRIVEN THE WAY A PLAYER DRIVES IT.
--
-- WHAT WAS MISSING.  No verb could use a bank, so a test's supplies were
-- capped by the 28-slot backpack at the leg where it peaks
-- (docs/quest_authoring/gaps-combat.md, "There is no bank verb"), and the
-- one way past that cap an author could reach was a mid-run `::give` -- a
-- trap 16 cheat.  Dream Mentor stopped on exactly this (ecd69a678): twenty
-- food fed to Cyrisus and six tools leave two slots, and the guide then has
-- the player bank for the dream fight's food (Quest Helper DreamMentor.java,
-- the BankSlotIcons food requirements and the lookingAtBank step).
--
-- THE FOUR VERBS (and a reading):
--   t.bank.open(booth_or_banker [, op=2] [, opts])
--       Presses the loc's (or npc's) numbered Bank op with the same
--       click_minimenu a player's right-click is, and waits for bankmain AND
--       the bank container.  `op` 2 is "Bank" on 60 of the 78 booth records
--       (bank_booths.rs2's own count; chests are op 1, banker1 is op 1 or 2).
--       opts: { at = {x, z[, level]} } names the booth copy (click_loc's loc
--       selector); { kind = "loc"|"npc" } when a symbol is both.
--   t.bank.withdraw(item, n | "all")
--       Presses `bankmain:items` cell <bank slot> with the fixed sparse ops
--       (bank.rs2 / CS2 script_5272): op 4 Withdraw-10, op 3 Withdraw-5,
--       op 2 Withdraw-1, op 7 Withdraw-All -- composed greedily, as shop.buy
--       composes its rungs.  `ok` ONLY when the backpack gained exactly n AND
--       the bank lost exactly n, both read back from the client's containers.
--   t.bank.deposit(item, n | "all")
--       The mirror, on `bankside:items` cell <backpack slot>
--       (bank_deposit.rs2): op 5 Deposit-10, op 4 Deposit-5, op 3 Deposit-1,
--       op 8 Deposit-All.  `ok` only when the backpack lost n and the bank
--       gained n.
--   t.bank.close()         -- the ESC path, as shop.close; idempotent.
--   t.bank.count(item)     -- (ok, n): the OPEN bank's count of `item`.
--
-- REFUSALS ARE NAMED.  `closed` when no bank is on screen; `not_found` when
-- the bank (withdraw) or the backpack (deposit) holds none of the item -- no
-- press is made; `refused` when the server moved less than was asked, with
-- the server's own sentence ("You don't have enough inventory space.") and a
-- leading `backpack full` / `bank holds N` naming which wall it hit.
--
-- WHY THE CELL'S SUB IS THE SLOT.  bank.rs2's `[if_button<N>,bankmain:items]`
-- withdraws `inv_getobj(bank, last_slot)` and bank_deposit.rs2's
-- `[if_button<N>,bankside:items]` deposits `inv_getobj(inv, last_slot)`; the
-- server arms the two grids over exactly those ranges
-- (torirs_server_bank.c bank_set_events: bankmain:items 0..size-1,
-- bankside:items 0..27).  So the sub is the slot, read here from the client's
-- own copy of each container -- never from the caller.
--
-- STOCKING THE BANK is a SETUP action: `::bankgive <obj> <n>` (content,
-- general/osrs243/misc/cheat_bank.rs2).  QD.cheat refuses it once the quest
-- is bound (core.lua), because after that it is a mid-run `::give`.
-- ---------------------------------------------------------------------------

QD.bank = {}

QD.bank._interface = "bankmain"
QD.bank._grid = "bankmain:items"
QD.bank._side = "bankside:items"
-- { how many one press moves, its op number }, biggest first.
QD.bank._withdraw_rungs = { { 10, 4 }, { 5, 3 }, { 1, 2 } }
QD.bank._withdraw_all_op = 7
QD.bank._deposit_rungs = { { 10, 5 }, { 5, 4 }, { 1, 3 } }
QD.bank._deposit_all_op = 8
QD.bank._backpack_slots = 28
-- One press is one server tick out and one container update back; six is
-- shop.buy's own budget for the same round trip.
QD.bank._press_ticks = 6

function QD.bank._present()
    local sym_result, interface_id = api_drive.symbol("interface", QD.bank._interface)
    if sym_result ~= "ok" then
        return false
    end
    local present_result, present = api_drive.group_present(interface_id)
    return present_result == "ok" and present == true
end

-- (ok, inv_id) of the bank container, or (result, detail).
function QD.bank._inv()
    local inv_result, inv_id = api_drive.symbol("inv", "bank")
    if inv_result ~= "ok" then
        return "no_row", "bank: no inv named bank in this pack"
    end
    return "ok", inv_id
end

-- The bank's count of obj_id, from the client's copy: (ok, n) or (result,
-- detail).  An empty bank is transmitted as a zero-slot container
-- (torirs_server_bank.c bank_transmit sends only the used prefix), so a
-- resident container with no such obj is an honest 0.
function QD.bank._held(obj_id)
    local inv_result, inv_id = QD.bank._inv()
    if inv_result ~= "ok" then
        return inv_result, inv_id
    end
    local count_result, total = api_drive.inv_count(inv_id, obj_id)
    if count_result ~= "ok" then
        return count_result, "bank: the bank container is not in this client's inv "
            .. "manager (" .. tostring(count_result) .. ")"
    end
    return "ok", total
end

-- The first slot of container `inv_id` holding obj_id, or nil; plus a short
-- list of what the first few slots DO hold, for a not_found detail.
function QD.bank._slot_of(inv_id, obj_id, limit)
    local capacity_result, capacity = api_drive.inv_capacity(inv_id)
    if capacity_result ~= "ok" then
        return nil, "no container"
    end
    if limit ~= nil and capacity > limit then
        capacity = limit
    end
    local held = {}
    for slot = 0, capacity - 1 do
        local slot_result, cell = api_drive.inv_slot(inv_id, slot)
        -- empty is obj -1; obj 0 is a real item (QD.inv.slot's banner)
        if slot_result == "ok" and cell.obj_id == obj_id then
            return slot, nil
        end
        if slot_result == "ok" and cell.obj_id >= 0 and #held < 6 then
            local name_result, name = api_drive.symbol_name("obj", cell.obj_id)
            held[#held + 1] = (name_result == "ok" and name or tostring(cell.obj_id))
                .. "x" .. tostring(cell.count)
        end
    end
    return nil, (#held > 0 and table.concat(held, " ") or "nothing")
end

-- Free backpack slots, or -1 when the backpack cannot be read.
function QD.bank._pack_free()
    local inv_result, inv_id = QD._inv_container()
    if inv_result ~= "ok" then
        return -1
    end
    local free = 0
    for slot = 0, QD.bank._backpack_slots - 1 do
        local slot_result, cell = api_drive.inv_slot(inv_id, slot)
        if slot_result ~= "ok" or cell.obj_id < 0 then
            free = free + 1
        end
    end
    return free
end

-- How many item slots the client's bank copy holds, or -1.
function QD.bank._slots_used()
    local inv_result, inv_id = QD.bank._inv()
    if inv_result ~= "ok" then
        return -1
    end
    local capacity_result, capacity = api_drive.inv_capacity(inv_id)
    if capacity_result ~= "ok" then
        return -1
    end
    local used = 0
    for slot = 0, capacity - 1 do
        local slot_result, cell = api_drive.inv_slot(inv_id, slot)
        if slot_result == "ok" and cell.obj_id >= 0 then
            used = used + 1
        end
    end
    return used
end

function QD.bank.open(target_symbol, op, opts)
    if type(op) == "table" and opts == nil then
        opts = op
        op = nil
    end
    op = op or 2
    opts = opts or {}
    if type(target_symbol) ~= "string" then
        return "no_row", "bank.open: name the bank booth/chest loc or the banker npc by its "
            .. "content symbol (e.g. lunar_moonclan_bankbooth, aide_bankbooth, banker1)"
    end
    local kind = opts.kind
    if kind == nil then
        if api_drive.symbol("loc", target_symbol) == "ok" then
            kind = "loc"
        elseif api_drive.symbol("npc", target_symbol) == "ok" then
            kind = "npc"
        end
    end
    if kind ~= "loc" and kind ~= "npc" then
        return "no_row", "bank.open: " .. target_symbol .. " is neither a loc nor an npc symbol"
    end
    local inv_result, inv_id = QD.bank._inv()
    if inv_result ~= "ok" then
        return inv_result, inv_id
    end

    -- A bank already on screen is not this press's evidence (shop.open's
    -- reasoning: one interface, reused by every booth).
    if QD.bank._present() then
        local closed_result, closed_detail = QD.bank.close()
        if closed_result ~= "ok" then
            return closed_result, "bank.open: a bank was already open and would not close -- "
                .. tostring(closed_detail)
        end
    end

    local target, sym_result, sym_name = QD.player.by_symbol(kind, target_symbol)
    if not target then
        return sym_result, "bank.open: " .. tostring(sym_name)
    end
    local copy_note = ""
    if kind == "loc" and opts.at ~= nil then
        local copy_result, copy_detail = QD.player._loc_copy(target, opts)
        if copy_result ~= "ok" then
            return copy_result, "bank.open " .. target_symbol .. ": " .. tostring(copy_detail)
        end
        copy_note = " (" .. tostring(copy_detail) .. ")"
    end
    -- A loc is pressed from beside it, as click_loc presses one: the nearer
    -- the player, the fewer other models stand between the camera and it.
    if kind == "loc" then
        QD.player.walk_near(target, nil, QD.player._loc_standoff)
    end

    local since = 0
    local serial_result, serial = api_drive.message_serial()
    if serial_result == "ok" then
        since = serial
    end
    local click_result, click = QD.drive.click_minimenu(target, op)
    if click_result ~= "ok" then
        return click_result, string.format("bank.open: op %d on %s%s -- %s",
            op, target_symbol, copy_note, tostring(click))
    end
    local pressed = type(click) == "table" and tostring(click.row_text) or tostring(click)

    -- The press walks the player to the booth first (the server routes an
    -- oploc), so the wait is a walk plus a mount.
    local open_result = QD.ui.await_open(QD.bank._interface, 30)
    if open_result ~= "ok" then
        local said = QD.shop._lines_since(since)
        return "not_visible", string.format(
            "bank.open: op %d on %s%s pressed %q but no bankmain within 30 tick(s)%s",
            op, target_symbol, copy_note, pressed,
            said and (" -- the server said: " .. said) or "")
    end
    -- The frame and the container are two messages (bank_transmit follows
    -- the two IF_OPENSUBs): wait for the container before any press reads it.
    local landed = await({
        level = function()
            return api_drive.inv_capacity(inv_id) == "ok"
        end,
        note = "bank.open container",
    }, 10)
    if landed ~= "ok" then
        return "timeout", "bank.open: bankmain is up but the bank container never "
            .. "arrived within 10 tick(s)"
    end
    return "ok", string.format(
        "bank.open: op %d (%q) on %s%s opened bankmain -- the bank holds %d item slot(s); "
            .. "the backpack has %d free slot(s)",
        op, pressed, target_symbol, copy_note, QD.bank._slots_used(), QD.bank._pack_free())
end

-- One press on `component` cell `sub` with `op`, then wait until `reached()`.
function QD.bank._press(verb, component, sub, op, reached)
    local cell_result, cell_id = api_drive.component(component, sub)
    if cell_result ~= "ok" then
        return "not_visible", string.format("%s: cell %d of %s is not mounted (%s)",
            verb, sub, component, tostring(cell_result))
    end
    local click_result, click_detail = api_drive.if_click(cell_id, op)
    if click_result ~= "ok" then
        return click_result, string.format("%s: op %d on cell %d of %s was refused -- %s",
            verb, op, sub, component, tostring(click_detail))
    end
    return await({
        event = "server_tick",
        match = reached,
        note = verb .. " press",
    }, QD.bank._press_ticks)
end

-- The shared body of withdraw and deposit.  `from_bank` true = withdraw.
function QD.bank._move(from_bank, item, count)
    local verb = from_bank and "bank.withdraw" or "bank.deposit"
    if not QD.bank._present() then
        return "closed", verb .. ": no bank is open -- open one with bank.open(booth_or_banker)"
    end
    local all = count == "all"
    if not all then
        count = count or 1
        if type(count) ~= "number" or count < 1 then
            return "no_row", verb .. ": " .. tostring(count) .. " is not a quantity (a number, or \"all\")"
        end
    end
    local obj_result, obj_id = api_drive.symbol("obj", item)
    if obj_result ~= "ok" then
        return "no_row", verb .. ": " .. tostring(item) .. " is not an obj symbol"
    end
    local bank_inv_result, bank_inv = QD.bank._inv()
    if bank_inv_result ~= "ok" then
        return bank_inv_result, bank_inv
    end
    local pack_inv_result, pack_inv = QD._inv_container()
    if pack_inv_result ~= "ok" then
        return pack_inv_result, verb .. ": no backpack container"
    end

    local bank_before_result, bank_before = QD.bank._held(obj_id)
    if bank_before_result ~= "ok" then
        return bank_before_result, verb .. ": " .. tostring(bank_before)
    end
    local pack_before_result, pack_before = api_drive.inv_count(pack_inv, obj_id)
    if pack_before_result ~= "ok" then
        return pack_before_result, verb .. ": cannot read the backpack's " .. tostring(item)
    end
    local source_holds = from_bank and bank_before or pack_before
    local source_name = from_bank and "the bank" or "the backpack"
    if source_holds <= 0 then
        local _, holding = QD.bank._slot_of(from_bank and bank_inv or pack_inv, obj_id,
            from_bank and nil or QD.bank._backpack_slots)
        return "not_found", string.format("%s: %s holds no %s -- nothing pressed (it holds: %s)",
            verb, source_name, tostring(item), tostring(holding))
    end
    if all then
        count = source_holds
    end
    if source_holds < count then
        return "refused", string.format("%s: %s holds %d %s, %d asked for -- nothing pressed",
            verb, source_name, source_holds, tostring(item), count)
    end

    local free_before = QD.bank._pack_free()
    local since = 0
    local serial_result, serial = api_drive.message_serial()
    if serial_result == "ok" then
        since = serial
    end

    -- Each press re-reads the slot: a stack that empties closes its gap
    -- (bank.rs2's withdraw banner), so the slot is never cached.
    local moved = 0
    local presses = {}
    local stalled = nil
    local function press(amount, op, label)
        local slot, holding = QD.bank._slot_of(from_bank and bank_inv or pack_inv, obj_id,
            from_bank and nil or QD.bank._backpack_slots)
        if slot == nil then
            stalled = label .. ": " .. source_name .. " no longer holds " .. tostring(item)
                .. " (it holds: " .. tostring(holding) .. ")"
            return false
        end
        local want = from_bank and (pack_before + moved + amount) or (pack_before - moved - amount)
        local press_result, press_detail = QD.bank._press(verb,
            from_bank and QD.bank._grid or QD.bank._side, slot, op, function()
                local read_result, total = api_drive.inv_count(pack_inv, obj_id)
                if read_result ~= "ok" then
                    return false
                end
                if from_bank then
                    return total >= want
                end
                return total <= want
            end)
        if press_result ~= "ok" then
            -- A press that moved SOME of its amount still landed: the ladder
            -- names it, and the deltas in the detail say how much it moved.
            presses[#presses + 1] = label .. "@" .. tostring(slot) .. " (" .. tostring(press_result) .. ")"
            stalled = label .. " on slot " .. tostring(slot) .. " answered "
                .. tostring(press_result)
                .. (press_detail and (" -- " .. tostring(press_detail)) or "")
            return false
        end
        moved = moved + amount
        presses[#presses + 1] = label .. "@" .. tostring(slot)
        return true
    end
    if all then
        press(count, from_bank and QD.bank._withdraw_all_op or QD.bank._deposit_all_op,
            from_bank and "Withdraw-All" or "Deposit-All")
    else
        local rungs = from_bank and QD.bank._withdraw_rungs or QD.bank._deposit_rungs
        for i = 1, #rungs do
            local rung = rungs[i][1]
            local op = rungs[i][2]
            while stalled == nil and count - moved >= rung do
                press(rung, op, (from_bank and "Withdraw-" or "Deposit-") .. tostring(rung))
            end
        end
    end

    -- The bank's copy is re-sent by the same flush as the backpack's
    -- (ToriRSServer_BankFlush), but read it on a wait anyway: the grading is
    -- that BOTH containers moved, and a bank that did not move is the
    -- difference between banking and conjuring.
    local bank_want = from_bank and (bank_before - count) or (bank_before + count)
    local bank_after = bank_before
    await({
        level = function()
            local read_result, total = QD.bank._held(obj_id)
            if read_result == "ok" then
                bank_after = total
            end
            return read_result == "ok" and total == bank_want
        end,
        note = verb .. " bank read-back",
    }, 3)
    local pack_after_result, pack_after = api_drive.inv_count(pack_inv, obj_id)
    local pack_delta = pack_after_result == "ok" and (pack_after - pack_before) or 0
    local bank_delta = bank_after - bank_before
    local free_after = QD.bank._pack_free()
    local said = QD.shop._lines_since(since)
    local ladder = #presses > 0 and table.concat(presses, ", ") or "no press landed"
    local detail = string.format(
        "%s: %s backpack %d -> %s (%+d), bank %d -> %d (%+d), %d asked; backpack free slots "
            .. "%d -> %d [%s]",
        verb, tostring(item), pack_before,
        pack_after_result == "ok" and tostring(pack_after) or tostring(pack_after_result),
        pack_delta, bank_before, bank_after, bank_delta, count, free_before, free_after, ladder)
    if stalled ~= nil then
        detail = detail .. " -- " .. stalled
    end
    if said ~= nil then
        detail = detail .. " -- the server said: " .. said
    end
    local want_pack = from_bank and count or -count
    local want_bank = from_bank and -count or count
    if pack_delta ~= want_pack or bank_delta ~= want_bank then
        local wall = ""
        if from_bank and free_after == 0 then
            wall = "backpack full -- "
        end
        return "refused", wall .. detail
    end
    return "ok", detail
end

function QD.bank.withdraw(item, count)
    return QD.bank._move(true, item, count)
end

function QD.bank.deposit(item, count)
    return QD.bank._move(false, item, count)
end

-- (ok, n): the OPEN bank's count of `item`.  `closed` when no bank is on
-- screen: the client keeps the last bank it was sent after the close, and a
-- script can move objs in and out of a closed bank without a transmit
-- (ToriRSServer_BankFlush sends only while open), so a closed bank's copy is
-- not a reading of the bank.
function QD.bank.count(item)
    if not QD.bank._present() then
        return "closed", "bank.count: no bank is open -- the client's copy of a closed bank "
            .. "is not a reading"
    end
    local obj_result, obj_id = api_drive.symbol("obj", item)
    if obj_result ~= "ok" then
        return "no_row", "bank.count: " .. tostring(item) .. " is not an obj symbol"
    end
    return QD.bank._held(obj_id)
end

-- Shut the bank: the ESC path every modal takes (shop.close's banner), which
-- the server drains into `[if_close,bankmain]` (bank.rs2 @closebank).
function QD.bank.close()
    if not QD.bank._present() then
        return "ok", "bank.close: no bank was open"
    end
    local close_result, close_detail = api_drive.close_modal()
    if close_result ~= "ok" then
        return close_result, "bank.close: close_modal -- " .. tostring(close_detail)
    end
    local gone = await({
        level = function()
            return not QD.bank._present()
        end,
        note = "bank.close",
    }, 10)
    if gone ~= "ok" then
        return "timeout", "bank.close: bankmain stayed on screen for 10 tick(s)"
    end
    return "ok", "bank.close: closed bankmain"
end

-- ---------------------------------------------------------------------------
-- SEAM setup_wield_text_read_and_reach_honesty (seam29, 2026-09-29) -- A
-- COMPONENT'S TEXT, READ INTO THE LEDGER.
--
-- WHAT WAS MISSING.  A book page, a journal line, a dial letter or any other
-- IF_SETTEXT the quest puts on screen could only be PHOTOGRAPHED: grandtree's
-- translation book, itexam's papers and ball's notes were proved by a PNG a
-- reviewer had to read, and a page that turned to the wrong spread (or to a
-- blank one) passed every row.  api_drive.component + api_drive.widget_text
-- (torirs_plugin_drive_ui.c / torirs_plugin_drive_read.c) already answered
-- the question; nothing public asked it.
--
-- t.ui.text(component [, sub]) -> ("ok", text) | not_visible | not_found
--   `component` is a component symbol (`book:page_left_text_1`), a numeric
--   component id (what t.ui.widget answers), or a LIST of either -- a page
--   spread over fifteen rows is read as one string, the rows joined with a
--   single space in list order and empty rows skipped.  The text is plain:
--   markup tags come off (<col=..>, <br>, <str>) and a '|' hard break reads
--   as a space, exactly as the journal reader strips it.
--   `not_found`   -- the symbol does not resolve, or the component is not in
--                    the tree (the interface is not open).  The detail names
--                    which component.
--   `not_visible` -- it is in the tree but hidden (its own hide or an
--                    ancestor's, or natively invisible): text nobody can see
--                    is not what the page shows.  The detail quotes it.
--   An EMPTY reading is `ok` with "" -- which t.exec grades hollow, on
--   purpose: an empty page is not evidence.  Use expect_text to assert.
--
-- t.ui.expect_text(component, want [, ticks [, sub]]) -> ok | not_found |
--   not_visible.  PASSes when the (joined) text contains `want` -- a plain
--   substring, or a Lua pattern written `/.../` like chat.play's choose.
--   Waits up to `ticks` (default 5) server ticks for the text to land, since
--   IF_SETTEXT arrives in the same tick as the open or one after it; a miss
--   quotes the last reading so the row says what the page DID say.
-- ---------------------------------------------------------------------------

-- One component -> (result, plain_text, label).  Never waits.
function QD.ui._text_one(component, sub)
    local label = tostring(component)
    local component_id = component
    if type(component) == "string" then
        local component_result, resolved = api_drive.component(component, sub or -1)
        if component_result ~= "ok" then
            return "not_found", label .. " is not in the tree (" .. tostring(component_result)
                .. "): its interface is not open, or the symbol is not a component", label
        end
        component_id = resolved
        if sub ~= nil and sub >= 0 then
            label = label .. "[" .. tostring(sub) .. "]"
        end
    elseif type(component) ~= "number" then
        return "not_found", "ui.text: a component is a symbol string or a component id, not a "
            .. type(component), label
    end
    local text_result, text = api_drive.widget_text(component_id)
    if text_result ~= "ok" then
        return "not_found", label .. " (component " .. tostring(component_id)
            .. ") is not in the tree (" .. tostring(text_result) .. ")", label
    end
    local plain = QD.ui._journal_plain(text)
    local presented_result, presented = api_drive.widget_presented(component_id)
    if presented_result ~= "ok" or presented ~= true then
        return "not_visible", label .. " is in the tree but not shown (hidden itself, under a"
            .. " hidden layer, or natively invisible); it holds '" .. plain .. "'", label
    end
    return "ok", plain, label
end

function QD.ui.text(component, sub)
    if type(component) ~= "table" then
        local result, text = QD.ui._text_one(component, sub)
        return result, text
    end
    if #component == 0 then
        return "not_found", "ui.text: an empty component list"
    end
    local parts = {}
    for i = 1, #component do
        local result, text = QD.ui._text_one(component[i], sub)
        if result ~= "ok" then
            return result, text
        end
        if text ~= "" then
            parts[#parts + 1] = text
        end
    end
    return "ok", table.concat(parts, " ")
end

-- `want` is a plain substring, or `/lua pattern/`.
function QD.ui._text_matches(text, want)
    local pattern = string.match(want, "^/(.*)/$")
    if pattern ~= nil then
        return string.find(text, pattern) ~= nil
    end
    return string.find(text, want, 1, true) ~= nil
end

function QD.ui.expect_text(component, want, ticks, sub)
    if type(want) ~= "string" or want == "" then
        return "not_found", "ui.expect_text: `want` must be a non-empty string"
    end
    local label = type(component) == "table"
        and (tostring(component[1]) .. " +" .. tostring(#component - 1) .. " more")
        or tostring(component)
    local last_result, last_text = QD.ui.text(component, sub)
    if last_result == "ok" and QD.ui._text_matches(last_text, want) then
        return "ok", label .. " reads '" .. last_text .. "' (has '" .. want .. "')"
    end
    local waited = QD.await({
        level = function()
            last_result, last_text = QD.ui.text(component, sub)
            return last_result == "ok" and QD.ui._text_matches(last_text, want)
        end,
        note = "ui.expect_text(" .. label .. ")",
    }, ticks or 5)
    if waited == "ok" then
        return "ok", label .. " reads '" .. last_text .. "' (has '" .. want .. "')"
    end
    if last_result ~= "ok" then
        return last_result, "ui.expect_text(" .. label .. ", '" .. want .. "'): " .. tostring(last_text)
    end
    return "not_found", label .. " reads '" .. tostring(last_text) .. "', which does not contain '"
        .. want .. "' (waited " .. tostring(ticks or 5) .. " tick(s))"
end

-- How many of `item` the WORN container holds: ("ok", count) or (result,
-- detail).  Private: the setup loop's `::wield` read-back
-- (tools/quest_gate/run.py, write_wrapper_script) is its caller -- a
-- `::wield` answers when the synthesized Wield click has been SENT, and
-- content may still refuse it (`~equip`'s level check), so the wrapper waits
-- for the worn count instead of believing the cheat.  Same reading
-- QD.player.equip settles on (pointer.lua, api_drive.inv_count on inv worn).
function QD.ui._worn_count(item)
    local obj_result, obj_id = api_drive.symbol("obj", item)
    if obj_result ~= "ok" then
        return obj_result, "no obj named " .. tostring(item)
    end
    local worn_result, worn_id = api_drive.symbol("inv", "worn")
    if worn_result ~= "ok" then
        return worn_result, "no inv named worn"
    end
    local count_result, count = api_drive.inv_count(worn_id, obj_id)
    if count_result ~= "ok" then
        return count_result, "inv_count(worn, " .. tostring(item) .. ")"
    end
    return "ok", count
end

-- npc.state / npc.await_anim ------------------------------------------------
--
-- SEAM client_npc_state_and_tile_hazards (raid seam1, docs/archive/2026-10/RAID_ORCHESTRATOR.md
-- section 4 row `npc.state`): a raid tactic reacts to what the boss is DOING,
-- and before this the pool row carried a tile, a health ratio and a hitsplat
-- and nothing else.  The row now also carries (struct DriveNpcRow):
--
--   anim_id, anim_frame   the action seq being DRAWN (-1 when none)
--   spotanim_id           the attached graphic being drawn (-1 when none)
--   seq_id, seq_tick      the newest SEQUENCE op the server SENT and the
--                         server tick it arrived on -- the attack edge
--   spotanim_sent_id,     the newest SPOTANIM op and its tick (a spell's
--   spotanim_tick         impact graphic, readable after its loop ended)
--   facing                wire face-entity: npc slot, 32768 + pid, or -1
--   face_x, face_z,       the newest FACE_COORD op (`npc_facesquare`): the
--   face_tick             absolute tile it turned the npc to and the server
--                         tick it arrived on; -1 before the first.  They
--                         outlive the turn (the entity's pending square is
--                         cleared the cycle it is consumed) and a later
--                         face-entity lock does not clear them -- `facing`
--                         says whether one is held now.  nil on a binary
--                         built before raid seam3 npc_facing_read.
--   size                  the footprint in tiles (the npc config's `size`,
--                         1 when it states none) as the client holds it NOW:
--                         a transmog rewrites it, so Xarpus reads 3 in his
--                         static form and 5 once he fights.  x, z are the
--                         footprint's south-west corner: the npc covers
--                         x .. x+size-1 by z .. z+size-1.  nil on a binary
--                         built before raid seam4 npc_state_size_and_stale_menu.
--                         Every pool row carries it (npc.nearest, by_symbol,
--                         tiles), not only npc.state's.
--
-- `seq_tick` and not "anim_id changed": the client does not restart a seq
-- re-sent while it is still playing (world_apply_primary_animation), so a
-- boss repeating one attack seq changes no drawn anim_id at all.  Every tick
-- here is a SERVER tick on api_drive.tick()'s clock.
--
-- The selector: a content symbol (the nearest copy), optionally narrowed by
-- talk_to's `{ slot = n }` / `{ at = {x, z[, level]} }`; or that table alone,
-- which names a copy of ANY npc.  A selector that matches nothing is `no_row`
-- naming what was searched -- never the next copy along.

-- ("ok", row) | (result, detail).  `row` is the pool row (nearest first).
function QD.npc._pick(selector, opts)
    local want_id
    local narrow = opts
    if type(selector) == "string" then
        local sym_result, npc_id = api_drive.symbol("npc", selector)
        if sym_result ~= "ok" then
            return "not_found", "no npc named " .. selector
        end
        want_id = npc_id
    else
        assert(type(selector) == "table",
            "npc selector must be a symbol, { slot = n } or { at = {x, z} }")
        assert(opts == nil, "npc selector given twice: a table selector takes no opts")
        narrow = selector
    end
    local want_slot, want_x, want_z, want_level
    if narrow ~= nil then
        assert(type(narrow) == "table", "npc selector opts must be { slot = n } or { at = {x, z} }")
        assert(narrow.slot == nil or narrow.at == nil, "npc selector names a copy twice")
        want_slot = narrow.slot
        if narrow.at ~= nil then
            want_x = narrow.at.x or narrow.at[1]
            want_z = narrow.at.z or narrow.at[2]
            want_level = narrow.at.level or narrow.at[3]
            assert(type(want_x) == "number", "npc selector at has no x")
            assert(type(want_z) == "number", "npc selector at has no z")
        end
        assert(want_slot ~= nil or want_x ~= nil, "npc selector names no copy")
    end
    local result, rows = api_drive.npcs(0)
    if result ~= "ok" then
        return result, "the npc pool did not answer"
    end
    for i = 1, #rows do
        local row = rows[i]
        local hit = want_id == nil or row.npc_id == want_id or row.base_npc_id == want_id
        if hit and want_slot ~= nil then
            hit = row.slot == want_slot
        end
        if hit and want_x ~= nil then
            hit = row.x == want_x and row.z == want_z and (want_level == nil or row.level == want_level)
        end
        if hit then
            return "ok", row
        end
    end
    local what = type(selector) == "string" and selector or "any npc"
    if want_slot ~= nil then
        what = what .. " slot " .. tostring(want_slot)
    elseif want_x ~= nil then
        what = what .. " at " .. tostring(want_x) .. "," .. tostring(want_z)
    end
    return "no_row", string.format("no live copy of %s (searched %d npc(s))", what, #rows)
end

-- One line for a ledger detail: every state field, named.
function QD.npc.state_text(row)
    local face = "last face square none"
    if row.face_x == nil then
        face = "last face square unread (binary before npc_facing_read)"
    elseif row.face_x >= 0 then
        face = string.format("last face square %d,%d on tick %d", row.face_x, row.face_z, row.face_tick)
    end
    local size = "size unread (binary before npc_state_size_and_stale_menu)"
    if row.size ~= nil then
        size = "size " .. tostring(row.size)
    end
    return string.format(
        "%s slot %d at %d,%d, %s: anim %d frame %d, spotanim %d, last seq %d on tick %d,"
            .. " last spotanim %d on tick %d, facing %d, %s, hp %d/%d (now tick %d)",
        tostring(row.name), row.slot, row.x, row.z, size, row.anim_id, row.anim_frame, row.spotanim_id,
        row.seq_id, row.seq_tick, row.spotanim_sent_id, row.spotanim_tick, row.facing, face,
        row.health_ratio, row.health_scale, api_drive.tick())
end

-- t.npc.state(selector[, opts]) -> ("ok", row) | not_found | no_row |
-- unsupported (a binary built before the state fields: the row has no
-- anim_id).  Record it with t.check and QD.npc.state_text(row).
function QD.npc.state(selector, opts)
    local result, row = QD.npc._pick(selector, opts)
    if result ~= "ok" then
        return result, row
    end
    if row.anim_id == nil then
        return "unsupported", "npc.state: this binary's npc rows carry no anim_id (built before"
            .. " seam client_npc_state_and_tile_hazards)"
    end
    return "ok", row
end

-- t.npc.await_anim(selector, seq_id_or_nil, ticks[, opts]) -> ("ok", detail,
-- tick, seq_id) | timeout | not_found | no_row | unsupported.
--
-- Waits for the NEXT SEQUENCE op the server sends that copy (a seq id
-- number, or nil for any seq; a stop, seq -1, is not an animation and never
-- matches) and answers the server tick it arrived on and its seq id -- how a
-- room test anchors "the boss attacked on tick T" from the player's side.
-- The copy is resolved ONCE, before the wait, and the wait watches its slot
-- (the drive event npc_seq, stamped where NPC_INFO's SEQUENCE op is applied:
-- task_exec_entity_info.c), so a second copy swinging never answers for it.
-- `ticks` defaults to 10.
function QD.npc.await_anim(selector, seq_id, ticks, opts)
    assert(seq_id == nil or type(seq_id) == "number", "npc.await_anim: seq must be an id number or nil")
    local result, row = QD.npc.state(selector, opts)
    if result ~= "ok" then
        return result, row
    end
    local slot = row.slot
    local want = seq_id ~= nil and ("seq " .. tostring(seq_id)) or "any seq"
    local got_tick, got_seq
    local waited, detail = await({
        event = "npc_seq",
        match = function(ev)
            if ev.a ~= slot or ev.b < 0 then
                return false
            end
            if seq_id ~= nil and ev.b ~= seq_id then
                return false
            end
            got_tick = ev.c
            got_seq = ev.b
            return true
        end,
        note = string.format("npc.await_anim %s slot %d (%s)", tostring(row.name), slot, want),
    }, ticks or 10)
    if waited ~= "ok" then
        return waited, string.format("%s slot %d: no %s within %d tick(s) (last seq %d on tick %d): %s",
            tostring(row.name), slot, want, ticks or 10, row.seq_id, row.seq_tick, tostring(detail))
    end
    -- On api_drive.tick()'s clock, the one npc.state's seq_tick uses: the
    -- event is stamped world cycle / 30, which reads a tick earlier than
    -- PluginDrive_ServerTickOfCycle of the same cycle (conformance
    -- npc.await_anim, 2026-11-23: edge 1154, state 1155 for the one seq).
    local after_result, after = QD.npc.state(selector, opts)
    if after_result == "ok" and after.seq_id == got_seq and after.seq_tick ~= nil and after.seq_tick >= 0 then
        got_tick = after.seq_tick
    end
    return "ok", string.format("%s slot %d: seq %d on tick %d", tostring(row.name), slot, got_seq,
        got_tick), got_tick, got_seq
end

-- t.npc.await_face(selector, since_row, ticks[, opts]) -> ("ok", detail, tick, x, z)
-- | timeout | not_found | no_row | unsupported.
--
-- Waits for a square the server turns that copy to (`npc_facesquare`,
-- NPC_INFO's FACE_COORD op) and answers the server tick it arrived on and the
-- absolute tile it turned to.  Two ways to meet it, both named in the detail:
--
--   edge   the NEXT op after this call (the drive event npc_face, stamped
--          where the op is applied: task_exec_entity_info.c).  A turn to the
--          square the npc already faces still answers -- Xarpus re-facing
--          one quadrant is a second turn, not silence.
--   since  `since` is an npc.state row of the same copy read BEFORE the
--          action, or nil.  When given, a turn newer than that reading also
--          counts even if it landed before this call: face_tick later than
--          the reading's, or a different square.  The click that caused the
--          turn is usually a verb that has already returned -- a
--          chat.continue_, a hit -- and the op went past while that verb
--          waited for its own edge.  (A second turn to the SAME square on the
--          SAME tick as the reading is invisible to this path; the edge
--          path still sees one that arrives after the call.)
--
-- Ticks are on api_drive.tick()'s clock, the one seq_tick and face_tick use
-- (not t.tick()'s; DRIVER_NOTES.md "t.tick() is the server's tick").
--
-- The copy is resolved ONCE, before the wait, like await_anim.  `ticks`
-- defaults to 10.  The server's own record of the same turn is the tick-log
-- row npc_face (slot, type, x, z).
function QD.npc.await_face(selector, since, ticks, opts)
    assert(since == nil or type(since) == "table", "npc.await_face: since must be an npc.state row or nil")
    local result, row = QD.npc.state(selector, opts)
    if result ~= "ok" then
        return result, row
    end
    if row.face_x == nil then
        return "unsupported", "npc.await_face: this binary's npc rows carry no face_x (built before"
            .. " raid seam3 npc_facing_read)"
    end
    local slot = row.slot
    local got_tick, got_x, got_z, how
    local waited, detail = await({
        event = "npc_face",
        match = function(ev)
            if ev.a ~= slot then
                return false
            end
            got_x, got_z, got_tick, how = ev.b, ev.c, ev.d, "edge"
            return true
        end,
        level = function()
            if since == nil then
                return false
            end
            local now_result, now = QD.npc._pick({ slot = slot })
            if now_result ~= "ok" or now.face_tick == nil or now.face_tick < 0 then
                return false
            end
            if now.face_tick <= (since.face_tick or -1) and now.face_x == since.face_x
                and now.face_z == since.face_z then
                return false
            end
            got_x, got_z, got_tick = now.face_x, now.face_z, now.face_tick
            how = string.format("newer than the reading %s,%s on tick %s", tostring(since.face_x),
                tostring(since.face_z), tostring(since.face_tick))
            return true
        end,
        note = string.format("npc.await_face %s slot %d", tostring(row.name), slot),
    }, ticks or 10)
    if waited ~= "ok" then
        return waited, string.format("%s slot %d: no face square within %d tick(s)%s (last %d,%d on tick %d): %s",
            tostring(row.name), slot, ticks or 10,
            since ~= nil and (" newer than the reading on tick " .. tostring(since.face_tick)) or "",
            row.face_x, row.face_z, row.face_tick, tostring(detail))
    end
    return "ok", string.format("%s slot %d at %d,%d: turned to %d,%d on tick %d (%s)", tostring(row.name),
        slot, row.x, row.z, got_x, got_z, got_tick, how), got_tick, got_x, got_z
end
