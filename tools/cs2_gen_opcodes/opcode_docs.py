"""Per-opcode documentation for CS2 opcodes implemented in cs2vm.c and cs2_host_ui.c.

Stack args are listed bottom -> top (top is popped first).
"""

from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True)
class OpcodeDoc:
    summary: str
    int_in: tuple[str, ...] = ()
    str_in: tuple[str, ...] = ()
    int_out: tuple[str, ...] = ()
    str_out: tuple[str, ...] = ()
    operand: str | None = None
    notes: str | None = None


OPCODE_DOCS: dict[str, OpcodeDoc] = {
    "RUNELITE_CALLBACK": OpcodeDoc(
        summary="Invoke a synchronous named plugin callback",
        str_in=("event_name",),
        notes="Remaining stack slots are live callback arguments/results. The host must not yield or recursively run scripts.",
    ),
    # --- VM core (cs2vm.c) ---
    "PUSH_CONSTANT_INT": OpcodeDoc(
        summary="Push int constant",
        operand="int constant",
        int_out=("operand",),
    ),
    "PUSH_CONSTANT_STRING": OpcodeDoc(
        summary="Push string constant",
        operand="string index",
        str_out=("script_string[operand]",),
    ),
    "PUSH_VAR": OpcodeDoc(
        summary="Read varp",
        operand="varp id",
        int_out=("varp[operand]",),
    ),
    "POP_VAR": OpcodeDoc(
        summary="Write varp",
        operand="varp id",
        int_in=("value",),
        notes="varp[operand] = value",
    ),
    "PUSH_VARBIT": OpcodeDoc(
        summary="Read varbit",
        operand="varbit id",
        int_out=("varbit[operand]",),
    ),
    "POP_VARBIT": OpcodeDoc(
        summary="Write varbit",
        operand="varbit id",
        int_in=("value",),
        notes="varbit[operand] = value",
    ),
    "PUSH_VARC_INT": OpcodeDoc(
        summary="Read client int varc",
        operand="varc id",
        int_out=("varc_int[operand]",),
    ),
    "POP_VARC_INT": OpcodeDoc(
        summary="Write client int varc",
        operand="varc id",
        int_in=("value",),
        notes="varc_int[operand] = value",
    ),
    "PUSH_VARC_STRING": OpcodeDoc(
        summary="Read client string varc",
        operand="varc id",
        str_out=("varc_string[operand]",),
    ),
    "POP_VARC_STRING": OpcodeDoc(
        summary="Write client string varc",
        operand="varc id",
        str_in=("value",),
        notes="varc_string[operand] = value",
    ),
    "PUSH_INT_LOCAL": OpcodeDoc(
        summary="Push int local",
        operand="local index",
        int_out=("int_local[operand]",),
    ),
    "POP_INT_LOCAL": OpcodeDoc(
        summary="Pop int local",
        operand="local index",
        int_in=("value",),
        notes="int_local[operand] = value",
    ),
    "PUSH_STRING_LOCAL": OpcodeDoc(
        summary="Push string local",
        operand="local index",
        str_out=("str_local[operand]",),
    ),
    "POP_STRING_LOCAL": OpcodeDoc(
        summary="Pop string local",
        operand="local index",
        str_in=("value",),
        notes="str_local[operand] = value",
    ),
    "JOIN_STRING": OpcodeDoc(
        summary="Concatenate strings",
        str_in=("a", "b"),
        str_out=("a + b",),
    ),
    "POP_INT_DISCARD": OpcodeDoc(
        summary="Discard int",
        operand="unused (a byte, like RETURN's; not a repeat count)",
        int_in=("value",),
        notes="discards exactly one value",
    ),
    "POP_STRING_DISCARD": OpcodeDoc(
        summary="Discard string",
        operand="unused (a byte, like RETURN's; not a repeat count)",
        str_in=("value",),
        notes="discards exactly one value",
    ),
    "BRANCH": OpcodeDoc(
        summary="Unconditional branch",
        operand="branch offset",
        notes="pc += operand",
    ),
    "BRANCH_NOT": OpcodeDoc(
        summary="Branch if not equal",
        int_in=("a", "b"),
        operand="branch offset",
        notes="pc += operand if a != b",
    ),
    "BRANCH_EQUALS": OpcodeDoc(
        summary="Branch if equal",
        int_in=("a", "b"),
        operand="branch offset",
        notes="pc += operand if a == b",
    ),
    "BRANCH_LESS_THAN": OpcodeDoc(
        summary="Branch if less",
        int_in=("a", "b"),
        operand="branch offset",
        notes="pc += operand if a < b",
    ),
    "BRANCH_GREATER_THAN": OpcodeDoc(
        summary="Branch if greater",
        int_in=("a", "b"),
        operand="branch offset",
        notes="pc += operand if a > b",
    ),
    "BRANCH_LESS_THAN_OR_EQUALS": OpcodeDoc(
        summary="Branch if less than or equal",
        int_in=("a", "b"),
        operand="branch offset",
        notes="pc += operand if a <= b",
    ),
    "BRANCH_GREATER_THAN_OR_EQUALS": OpcodeDoc(
        summary="Branch if greater than or equal",
        int_in=("a", "b"),
        operand="branch offset",
        notes="pc += operand if a >= b",
    ),
    "SWITCH": OpcodeDoc(
        summary="Switch jump",
        int_in=("key",),
        notes="pc = case target or fall through",
    ),
    "ADD": OpcodeDoc(
        summary="Integer add",
        int_in=("a", "b"),
        int_out=("a + b",),
    ),
    "SUB": OpcodeDoc(
        summary="Integer subtract",
        int_in=("a", "b"),
        int_out=("a - b",),
    ),
    "MULTIPLY": OpcodeDoc(
        summary="Integer multiply",
        int_in=("a", "b"),
        int_out=("a * b",),
    ),
    "DIVIDE": OpcodeDoc(
        summary="Integer divide",
        int_in=("a", "b"),
        int_out=("a / b",),
        notes="VM error if b == 0; otherwise truncates toward zero",
    ),
    "MODULO": OpcodeDoc(
        summary="Integer modulo",
        int_in=("a", "b"),
        int_out=("a % b",),
        notes="VM error if b == 0; remainder has the dividend's sign",
    ),
    "AND": OpcodeDoc(
        summary="Bitwise and",
        int_in=("a", "b"),
        int_out=("a & b",),
    ),
    "OR": OpcodeDoc(
        summary="Bitwise or",
        int_in=("a", "b"),
        int_out=("a | b",),
    ),
    "TESTBIT": OpcodeDoc(
        summary="Test bit set",
        int_in=("value", "bit"),
        int_out=("(value & (1 << bit)) != 0",),
    ),
    "GOSUB_WITH_PARAMS": OpcodeDoc(
        summary="Call script",
        int_in=("callee args per signature",),
        int_out=("callee returns per signature",),
    ),
    "DEFINE_ARRAY": OpcodeDoc(
        summary="Define int array",
        operand="array id",
        int_in=("size",),
        notes="creates array[operand]",
    ),
    "PUSH_ARRAY_INT": OpcodeDoc(
        summary="Read array element",
        operand="array id",
        int_in=("index",),
        int_out=("array[operand][index]",),
    ),
    "POP_ARRAY_INT": OpcodeDoc(
        summary="Write array element",
        operand="array id",
        int_in=("index", "value"),
        notes="array[operand][index] = value",
    ),
    "ENUM": OpcodeDoc(
        summary="Enum lookup",
        int_in=("input_type", "output_type", "enum_id", "key"),
        int_out=("mapped value or -1",),
    ),
    "RETURN": OpcodeDoc(
        summary="Return from script",
        notes="pops frame",
    ),
    # --- Host widget create/find (cs2_host_ui.c) ---
    "CC_CREATE": OpcodeDoc(
        summary="Create dynamic child component",
        operand="0 = active component, 1 = dot component",
        int_in=("parent", "type", "child_index", "is_nested"),
        notes=(
            "sets active to new child. Fixed CC_CREATE to take 4 args\n"
            "(rev ≥ 200 / osrs230), which was breaking stack analysis.\n"
            "Older revisions (< 200) used 3 args [parent, type, child_index]."
        ),
    ),
    "CC_DELETEALL": OpcodeDoc(
        summary="Delete every dynamic child of a component",
        int_in=("component",),
    ),
    "CC_FIND": OpcodeDoc(
        summary="Find child by sub-id",
        int_in=("parent", "sub"),
        int_out=("1 if found (active set) else 0",),
    ),
    "IF_FIND": OpcodeDoc(
        summary="Find interface component",
        int_in=("component",),
        int_out=("1 if found (active set) else 0",),
    ),
    # --- CC setters (active component) ---
    "CC_SETHIDE": OpcodeDoc(
        summary="Hide active child",
        int_in=("hide",),
    ),
    "CC_SETTEXT": OpcodeDoc(
        summary="Set text on child component",
        operand="0 = active component, 1 = dot component",
        str_in=("text",),
    ),
    "CC_SETTEXTFONT": OpcodeDoc(
        summary="Set font on active child",
        int_in=("font_id",),
    ),
    "CC_SETTEXTALIGN": OpcodeDoc(
        summary="Set text alignment",
        int_in=("x_align", "y_align", "line_height"),
    ),
    "CC_SETTEXTSHADOW": OpcodeDoc(
        summary="Set text shadow",
        int_in=("shadowed",),
    ),
    "CC_SETCOLOUR": OpcodeDoc(
        summary="Set colour on active child",
        int_in=("colour",),
    ),
    "CC_SETFILL": OpcodeDoc(
        summary="Set rectangle fill",
        int_in=("filled",),
    ),
    "CC_SETARC": OpcodeDoc(
        summary="Set the arc's start and end angle on the active child",
        int_in=("start_angle", "end_angle"),
        notes=(
            "Widget type 10 only. 65536 is a full turn, 0 is straight up, and "
            "the sweep runs clockwise. Drawn as an annulus sector; script 5480 "
            "builds the overlay countdown pie from three of them."
        ),
    ),
    "IF_SETARC": OpcodeDoc(
        summary="Set the arc's start and end angle",
        int_in=("start_angle", "end_angle", "component"),
        notes="The by-id form of CC_SETARC; same angle units.",
    ),
    "CC_SETTRANS": OpcodeDoc(
        summary="Set transparency",
        operand="0 = active component, 1 = dot component",
        int_in=("trans",),
        notes="0-255 opacity (255 = fully transparent)",
    ),
    "CC_SETNOCLICKTHROUGH": OpcodeDoc(
        summary="Set no-click-through",
        operand="0 = active component, 1 = dot component",
        int_in=("enabled",),
    ),
    "CC_SETOP": OpcodeDoc(
        summary="Set right-click op",
        operand="0 = active component, 1 = dot component",
        str_in=("text",),
        int_in=("index",),
        notes="index 1-10 maps to actions[index - 1]",
    ),
    "CC_SETOPBASE": OpcodeDoc(
        summary="Set context-menu target label (op base)",
        str_in=("text",),
        notes=(
            "Op base is the right-hand target text in Choose Option menus "
            "(e.g. spell name on Cast). Stored as widget opBase."
        ),
    ),
    "CC_SETTARGETVERB": OpcodeDoc(
        summary="Set target verb on the active/dot component",
        str_in=("text",),
    ),
    "CC_CLEAROPS": OpcodeDoc(
        summary="Clear all ops on active child",
    ),
    "CC_SETDRAGGABLE": OpcodeDoc(
        summary="Set draggable parent/child",
        int_in=("parent_uid", "child_index"),
    ),
    "CC_SETDRAGRENDERBEHAVIOUR": OpcodeDoc(
        summary="Set drag behavior",
        operand="0 = active component, 1 = dot component",
        int_in=("behavior",),
        notes="behavior 1 sets isScrollBar",
    ),
    "CC_SETDRAGDEADZONE": OpcodeDoc(
        summary="Set drag dead zone pixels",
        int_in=("zone",),
    ),
    "CC_SETDRAGDEADTIME": OpcodeDoc(
        summary="Set drag dead time ms",
        int_in=("time",),
    ),
    "CC_SETGRAPHIC": OpcodeDoc(
        summary="Set sprite graphic",
        int_in=("graphic_id",),
    ),
    "CC_SETCLICKMASK": OpcodeDoc(
        summary="Set secondary sprite graphic",
        int_in=("graphic_id",),
    ),
    "CC_SETBLENDTRANS": OpcodeDoc(
        summary="Set bottom transparency",
        int_in=("trans",),
    ),
    "CC_SETBLENDMODE": OpcodeDoc(
        summary="Set fill mode",
        int_in=("fill_mode",),
    ),
    "CC_SETPOSITION": OpcodeDoc(
        summary="Set position modes",
        int_in=("x", "y", "x_mode", "y_mode"),
    ),
    "CC_SETSIZE": OpcodeDoc(
        summary="Set size modes",
        int_in=("w", "h", "w_mode", "h_mode"),
    ),
    "CC_SETTILING": OpcodeDoc(
        summary="Set sprite tiling",
        int_in=("tiled",),
    ),
    "CC_SETOUTLINE": OpcodeDoc(
        summary="Set sprite outline",
        int_in=("outline",),
    ),
    "CC_SETGRAPHICSHADOW": OpcodeDoc(
        summary="Set sprite shadow",
        int_in=("shadow",),
    ),
    "CC_SETOBJECT": OpcodeDoc(
        summary="Set object icon on active child",
        int_in=("obj_count", "obj_id"),
    ),
    "CC_SETOBJECT_ALWAYSNUM": OpcodeDoc(
        summary="Set object icon always showing qty",
        int_in=("obj_count", "obj_id"),
    ),
    "CC_SETOBJECT_NONUM": OpcodeDoc(
        summary="Set the object icon, never drawing its count",
        int_in=("obj_id", "count"),
    ),
    "CC_SETPARAM": OpcodeDoc(
        summary="Write a param onto the component's runtime param table",
        operand="0 = active component, 1 = dot component",
        int_in=("param_id", "value", "kind"),
        notes=(
            "OldSchool-era, distinct from CC_GETBLENDMODE (1613): the table lives on "
            "the component at runtime and starts empty (IF3 files carry no param "
            "section). VARIABLE ARITY, so the counts above are the kind == 0 case "
            "only: `kind` names the ParamType's type, and kind == 2 means the value "
            "was pushed on the STRING stack, leaving just (param_id, kind) on the "
            "int stack — script 9581 writes param 1017, declared `s`, that way. "
            "Popping three ints unconditionally steals an unrelated int from under "
            "it. Dedicated dispatch in cs2vm2.c handles both shapes, so this never "
            "reaches StackMetaStub with the wrong one."
        ),
    ),
    # --- CC getters (active component) ---
    "CC_PARAM": OpcodeDoc(
        summary="Read a param off the component's runtime param table",
        operand="0 = active component, 1 = dot component",
        int_in=("param_id",),
        int_out=("value",),
        notes=(
            "Answers with what CC_SETPARAM wrote, else the ParamType's "
            "default_int — which is what makes the scripts' `= -1` guards mean "
            "\"never tagged\"."
        ),
    ),
    "CC_GETID": OpcodeDoc(
        summary="Get active component id",
        int_out=("active_component",),
    ),
    "CC_GETX": OpcodeDoc(
        summary="Get relative X of child component",
        operand="0 = active component, 1 = dot component",
        int_out=("x",),
    ),
    "CC_GETY": OpcodeDoc(
        summary="Get relative Y of child component",
        operand="0 = active component, 1 = dot component",
        int_out=("y",),
    ),
    "CC_GETLAYER": OpcodeDoc(
        summary="Get parent component id",
        int_out=("parent_id",),
    ),
    "CC_GETOP": OpcodeDoc(
        summary="Get op text",
        int_in=("op_index",),
        str_out=("op text",),
    ),
    "CC_GETOPBASE": OpcodeDoc(
        summary="Get op base text",
        str_out=("op_base",),
    ),
    "CC_GETTEXT": OpcodeDoc(
        summary="Get text",
        str_out=("text",),
    ),
    "CC_GETWIDTH": OpcodeDoc(
        summary="Get layout width",
        operand="0 = active component, 1 = dot component",
        int_out=("width",),
    ),
    "CC_GETHEIGHT": OpcodeDoc(
        summary="Get layout height",
        operand="0 = active component, 1 = dot component",
        int_out=("height",),
    ),
    "CC_GETHIDE": OpcodeDoc(
        summary="Get hidden flag",
        int_out=("hidden ? 1 : 0",),
    ),
    "CC_GETSCROLLX": OpcodeDoc(
        summary="Get scroll X (stub)",
        int_out=("0",),
    ),
    "CC_GETSCROLLY": OpcodeDoc(
        summary="Get scroll Y (stub)",
        int_out=("0",),
    ),
    "CC_GETSCROLLWIDTH": OpcodeDoc(
        summary="Get scroll content width",
        int_out=("scroll_width",),
    ),
    "CC_GETSCROLLHEIGHT": OpcodeDoc(
        summary="Get scroll content height",
        int_out=("scroll_height",),
    ),
    # --- IF setters ---
    "IF_SETNOCLICKTHROUGH": OpcodeDoc(
        summary="Set no-click-through",
        int_in=("component", "enabled"),
    ),
    "IF_SETTRANS": OpcodeDoc(
        summary="Set transparency",
        int_in=("component", "trans"),
    ),
    "IF_SETOP": OpcodeDoc(
        summary="Set op text",
        str_in=("text",),
        int_in=("index", "component"),
    ),
    "IF_SETDRAGGABLE": OpcodeDoc(
        summary="Set draggable",
        int_in=("component", "parent_uid", "child_index"),
    ),
    "IF_SETDRAGRENDERBEHAVIOUR": OpcodeDoc(
        summary="Set drag behavior",
        int_in=("component", "behavior"),
    ),
    "IF_SETHIDE": OpcodeDoc(
        summary="Set hidden",
        int_in=("component", "hide"),
    ),
    "IF_SETTEXT": OpcodeDoc(
        summary="Set text",
        str_in=("text",),
        int_in=("component",),
    ),
    "IF_SETTEXTFONT": OpcodeDoc(
        summary="Set font",
        int_in=("component", "font_id"),
    ),
    "IF_SETTEXTALIGN": OpcodeDoc(
        summary="Set text alignment",
        int_in=("x_align", "y_align", "line_height", "component"),
    ),
    "IF_SETTEXTSHADOW": OpcodeDoc(
        summary="Set text shadow",
        int_in=("component", "shadow"),
    ),
    "IF_SETFILL": OpcodeDoc(
        summary="Set fill",
        int_in=("component", "filled"),
    ),
    "IF_SETGRAPHIC": OpcodeDoc(
        summary="Set graphic",
        int_in=("graphic_id", "component"),
    ),
    "IF_SETCLICKMASK": OpcodeDoc(
        summary="Set secondary sprite graphic",
        int_in=("graphic_id", "component"),
    ),
    "IF_SETBLENDTRANS": OpcodeDoc(
        summary="Set bottom transparency",
        int_in=("trans", "component"),
    ),
    "IF_SETBLENDMODE": OpcodeDoc(
        summary="Set fill mode",
        int_in=("fill_mode", "component"),
    ),
    "IF_SETALWAYSLEFTCLICK": OpcodeDoc(
        summary="Set click mask",
        int_in=("click_mask", "component"),
    ),
    "IF_SETCOLOUR": OpcodeDoc(
        summary="Set colour",
        int_in=("component", "colour"),
    ),
    "IF_SETOUTLINE": OpcodeDoc(
        summary="Set sprite outline (border type)",
        int_in=("outline", "component"),
        notes="Sets widget borderType for sprite outline rendering.",
    ),
    "IF_SETPOSITION": OpcodeDoc(
        summary="Set position",
        int_in=("x", "y", "x_mode", "y_mode", "component"),
        notes="component is top of int stack.",
    ),
    "IF_SETSIZE": OpcodeDoc(
        summary="Set size",
        int_in=("width", "height", "width_mode", "height_mode", "component"),
        notes="component is top of int stack.",
    ),
    "IF_SETSCROLLSIZE": OpcodeDoc(
        summary="Set scroll size",
        int_in=("scroll_h", "scroll_w", "component"),
    ),
    "IF_SETSCROLLPOS": OpcodeDoc(
        summary="Set scroll position",
        int_in=("scroll_y", "scroll_x", "component"),
    ),
    "IF_SETOBJECT": OpcodeDoc(
        summary="Set object icon",
        int_in=("obj_id", "obj_count", "component"),
    ),
    "IF_SETOBJECT_ALWAYSNUM": OpcodeDoc(
        summary="Set object icon always showing qty",
        int_in=("obj_id", "obj_count", "component"),
    ),
    "IF_SETOBJECT_NONUM": OpcodeDoc(
        summary="Set object icon without qty",
        int_in=("obj_id", "obj_count", "component"),
    ),
    "IF_SETMODEL": OpcodeDoc(
        summary="Set model id",
        int_in=("model_id", "component"),
    ),
    "IF_SETMODELTRANSPARENT": OpcodeDoc(
        summary="Set model transparency",
        int_in=("transparent", "component"),
    ),
    "IF_SETOPBASE": OpcodeDoc(
        summary="Set context-menu target label (op base)",
        str_in=("text",),
        int_in=("component",),
        notes=(
            "Op base is the right-hand target text in Choose Option menus "
            "(e.g. spell name on Cast). Stored as widget opBase."
        ),
    ),
    "IF_SETTARGETVERB": OpcodeDoc(
        summary="Set target verb on a named component",
        str_in=("text",),
        int_in=("component",),
    ),
    "IF_CLEAROPS": OpcodeDoc(
        summary="Clear ops",
        int_in=("component",),
    ),
    "IF_SETSUBOP": OpcodeDoc(
        summary="Set op submenu label",
        str_in=("text",),
        int_in=("op_index", "sub_index", "component"),
        notes="op_index and sub_index are 1-based in script",
    ),
    "IF_SETOPPRIORITY": OpcodeDoc(
        summary="Set target priority (stub)",
        int_in=("component", "priority"),
    ),
    "IF_SETDRAGDEADZONE": OpcodeDoc(
        summary="Set drag dead zone",
        int_in=("component", "zone"),
    ),
    "IF_SETDRAGDEADTIME": OpcodeDoc(
        summary="Set drag dead time",
        int_in=("component", "time"),
    ),
    # --- IF getters ---
    "IF_GETWIDTH": OpcodeDoc(
        summary="Get layout width",
        int_in=("component",),
        int_out=("width",),
    ),
    "IF_GETHEIGHT": OpcodeDoc(
        summary="Get layout height",
        int_in=("component",),
        int_out=("height",),
    ),
    "IF_GETX": OpcodeDoc(
        summary="Get relative X",
        int_in=("component",),
        int_out=("x",),
    ),
    "IF_GETY": OpcodeDoc(
        summary="Get relative Y",
        int_in=("component",),
        int_out=("y",),
    ),
    "IF_GETLAYER": OpcodeDoc(
        summary="Get parent component id",
        int_in=("component",),
        int_out=("parent_id",),
    ),
    "IF_GETSCROLLHEIGHT": OpcodeDoc(
        summary="Get scroll content height",
        int_in=("component",),
        int_out=("scroll_height",),
    ),
    "IF_GETHIDE": OpcodeDoc(
        summary="Get hidden flag",
        int_in=("component",),
        int_out=("hidden ? 1 : 0",),
    ),
    "IF_GETSCROLLX": OpcodeDoc(
        summary="Get scroll X (stub)",
        int_in=("component",),
        int_out=("0",),
    ),
    "IF_GETSCROLLY": OpcodeDoc(
        summary="Get scroll Y (stub)",
        int_in=("component",),
        int_out=("0",),
    ),
    "IF_GETSCROLLWIDTH": OpcodeDoc(
        summary="Get scroll content width",
        int_in=("component",),
        int_out=("scroll_width",),
    ),
    "IF_GETTOP": OpcodeDoc(
        summary="Get root component id",
        int_out=("top component or -1",),
    ),
    "IF_GETOP": OpcodeDoc(
        summary="Get op text",
        int_in=("op_index", "component"),
        str_out=("op text",),
        notes=(
            "The rev-239 handler pops the explicit component first, then the "
            "one-based op index."
        ),
    ),
    "IF_GETOPBASE": OpcodeDoc(
        summary="Get op base text",
        int_in=("component",),
        str_out=("op_base",),
    ),
    "IF_GETTEXT": OpcodeDoc(
        summary="Get text",
        int_in=("component",),
        str_out=("text",),
    ),
    # --- Inventory ---
    "INV_GETOBJ": OpcodeDoc(
        summary="Get inventory item id",
        int_in=("inv_id", "slot"),
        int_out=("obj_id or -1 if empty",),
    ),
    "INV_GETNUM": OpcodeDoc(
        summary="Get inventory stack size",
        int_in=("inv_id", "slot"),
        int_out=("count",),
    ),
    "INV_SIZE": OpcodeDoc(
        summary="Get inventory capacity",
        int_in=("inv_id",),
        int_out=("slot_count",),
    ),
    "INV_TOTAL": OpcodeDoc(
        summary="Count item across inventory",
        int_in=("inv_id", "item_id"),
        int_out=("total qty",),
    ),
    # --- SETON hooks ---
    "CC_SETONINVTRANSMIT": OpcodeDoc(
        summary="Register inv-transmit script on active child",
        operand="script id",
        notes="signature args on stack",
    ),
    "CC_SETONCLICK": OpcodeDoc(
        summary="Set onClick handler on active child",
        operand="0 = active component, 1 = dot component",
        notes="signature args on stack",
    ),
    "CC_SETONHOLD": OpcodeDoc(
        summary="Set onHold handler on active child",
        operand="0 = active component, 1 = dot component",
        notes="signature args on stack",
    ),
    "CC_SETONMOUSEOVER": OpcodeDoc(
        summary="Set onMouseOver handler on active child",
        operand="0 = active component, 1 = dot component",
        notes="signature args on stack",
    ),
    "CC_SETONMOUSELEAVE": OpcodeDoc(
        summary="Set onMouseLeave handler on active child",
        operand="0 = active component, 1 = dot component",
        notes="signature args on stack",
    ),
    "CC_SETONDRAG": OpcodeDoc(
        summary="Set onDrag handler on active child",
        operand="0 = active component, 1 = dot component",
        notes="signature args on stack",
    ),
    "CC_SETONSCROLLWHEEL": OpcodeDoc(
        summary="Set onScroll handler on active child",
        operand="0 = active component, 1 = dot component",
        notes=(
            "Stores onScroll (not onScrollWheel); wheel in opcode name is the trigger.\n"
            "signature args on stack"
        ),
    ),
    "CC_SETONKEY": OpcodeDoc(
        summary="Set onKey handler on active child",
        operand="0 = active component, 1 = dot component",
        notes="signature args on stack",
    ),
    "CC_SETONOP": OpcodeDoc(
        summary="Set onOp handler on active child",
        operand="0 = active component, 1 = dot component",
        notes="signature args on stack",
    ),
    "CC_SETONDRAGCOMPLETE": OpcodeDoc(
        summary="Set onDragComplete handler on active child",
        operand="0 = active component, 1 = dot component",
        notes="signature args on stack",
    ),
    "IF_SETONINVTRANSMIT": OpcodeDoc(
        summary="Register inv-transmit script",
        operand="script id",
        int_in=("component",),
        notes="signature args on stack",
    ),
    "IF_SETONMOUSEOVER": OpcodeDoc(
        summary="Set onMouseOver handler",
        int_in=("component",),
        notes="signature args on stack",
    ),
    "IF_SETONTIMER": OpcodeDoc(
        summary="Set onTimer handler",
        int_in=("component",),
        notes="signature args on stack",
    ),
    "IF_SETONSCROLLWHEEL": OpcodeDoc(
        summary="Set onScroll handler",
        int_in=("component",),
        notes=(
            "Stores onScroll (not onScrollWheel); wheel in opcode name is the trigger.\n"
            "signature args on stack"
        ),
    ),
    # --- String/math host ---
    "TOSTRING": OpcodeDoc(
        summary="Int to string",
        int_in=("value",),
        str_out=("decimal string",),
    ),
    "APPEND": OpcodeDoc(
        summary="Append string",
        str_in=("dest", "src"),
        str_out=("dest + src",),
    ),
    "APPEND_NUM": OpcodeDoc(
        summary="Append int as decimal",
        str_in=("dest",),
        int_in=("value",),
        str_out=("dest + value",),
    ),
    "APPEND_SIGNNUM": OpcodeDoc(
        summary="Append signed int",
        str_in=("dest",),
        int_in=("value",),
        str_out=("dest + signed value",),
    ),
    "APPEND_CHAR": OpcodeDoc(
        summary="Append char",
        str_in=("dest",),
        int_in=("ch",),
        str_out=("dest + char",),
    ),
    "STRING_LENGTH": OpcodeDoc(
        summary="String length",
        str_in=("str",),
        int_out=("strlen",),
    ),
    "PARAWIDTH": OpcodeDoc(
        summary="Wrapped max line width",
        str_in=("text",),
        int_in=("max_width", "font_id"),
        int_out=("pixels",),
    ),
    "PARAHEIGHT": OpcodeDoc(
        summary="Wrapped line count",
        str_in=("text",),
        int_in=("max_width", "font_id"),
        int_out=("lines",),
    ),
    "SCALE": OpcodeDoc(
        summary="Scale interpolate (c*a)/b",
        int_in=("a", "b", "c"),
        int_out=("result",),
        notes="b == 0 yields 0",
    ),
    "INTERPOLATE": OpcodeDoc(
        summary="Linear interpolate",
        int_in=("a", "b", "c", "d", "e"),
        int_out=("a + (b - a) * (e - c) / (d - c)",),
    ),
    "RANDOM": OpcodeDoc(
        summary="Random exclusive",
        int_in=("max",),
        int_out=("rand() % max",),
        notes=(
            "Returns 0 when max <= 0. LostCity engine.rs2 documents the range "
            "as 0 through max - 1; the input is required for stack balance."
        ),
    ),
    "RANDOMINC": OpcodeDoc(
        summary="Random inclusive",
        int_in=("max",),
        int_out=("rand() % (max + 1)",),
    ),
    "CLEARBIT": OpcodeDoc(
        summary="Clear bit in value",
        int_in=("value", "bit"),
        int_out=("value with bit cleared",),
    ),
    "SETBIT": OpcodeDoc(
        summary="Set bit in value",
        int_in=("value", "bit"),
        int_out=("value with bit set",),
    ),
    # --- Config / client ---
    "OC_UNPLACEHOLDER": OpcodeDoc(
        summary="Resolve placeholder item",
        int_in=("item_id",),
        int_out=("underlying id or item_id",),
    ),
    "RUNWEIGHT_VISIBLE": OpcodeDoc(
        summary="Get visible player weight",
        int_out=("weight kg (0 default)",),
    ),
    "CLIENTCLOCK": OpcodeDoc(
        summary="Get client tick counter",
        int_out=("clock_ticks",),
    ),
    "COORD": OpcodeDoc(
        summary="Get player coord packed (stub)",
        int_out=("0",),
    ),
    "COORDX": OpcodeDoc(
        summary="Extract X from packed coord",
        int_in=("packed",),
        int_out=("(packed >> 14) & 0x3FFF",),
    ),
    "MAP_WORLD": OpcodeDoc(
        summary="Get world id (stub)",
        int_out=("301",),
    ),
    "MAP_MEMBERS": OpcodeDoc(
        summary="Is members world (stub)",
        int_out=("1",),
    ),
    "ON_MOBILE": OpcodeDoc(
        summary="Is mobile client (stub)",
        int_out=("0",),
    ),
    "CLIENTTYPE": OpcodeDoc(
        summary="Get client type",
        int_out=("client_type",),
        notes=(
            "Client type values (OSRS):\n"
            "  1 Desktop (legacy Java client)\n"
            "  2 Android\n"
            "  3 iOS\n"
            "  4 Enhanced (RuneLite / C++ client)\n"
            "  5 Mac\n"
            "  7 Mobile (generic)\n"
            " 10 Steam / enhanced variant"
        ),
    ),
    "ENUM_GETOUTPUTCOUNT": OpcodeDoc(
        summary="Get enum output count",
        int_in=("enum_id",),
        int_out=("count",),
    ),
    "STRUCT_PARAM": OpcodeDoc(
        summary="Read struct param",
        int_in=("struct_id", "param_id"),
        int_out=("param value",),
        str_out=("param value (string)",),
        notes="pushes int or str depending on param type",
    ),
    "CC_CLEARSUBOPS": OpcodeDoc(
        summary="Clear submenu entries for one op slot",
        operand="0 = active component, 1 = dot component",
        int_in=("op_index",),
        notes="op_index is 1-based (1..10).",
    ),
    "CC_COPY": OpcodeDoc(
        summary="Clone a dynamic child into another slot under the same parent",
        int_in=("parent", "src_sub", "dst_sub"),
        notes="sets active to the copy; used by the bank tab strip builder",
    ),
    "CC_SETPINCH": OpcodeDoc(
        summary="Client stub that discards one int",
        int_in=("value",),
    ),
    "CC_SETALWAYSLEFTCLICK": OpcodeDoc(
        summary="Force left-click to execute the op without opening the menu",
        operand="0 = active component, 1 = dot component",
        int_in=("flag",),
        notes="flag == 1 enables; any other value disables.",
    ),
    "CC_SETOPKEY": OpcodeDoc(
        summary="Bind up to 5 (keychar, keycode) pairs to an op slot on the active child",
        int_in=("opindex", "k0_char", "k0_code", "k1_char", "k1_code", "k2_char", "k2_code", "k3_char", "k3_code", "k4_char", "k4_code"),
        notes=(
            "opindex is 1-based (1..10). Pairs are read bottom-up and stop at the\n"
            "first negative keychar; a negative k0_char clears the slot."
        ),
    ),
    "CC_SETOPKEYIGNOREHELD": OpcodeDoc(
        summary="Suppress auto-repeat while the key is held",
        int_in=("opindex",),
    ),
    "CC_SETOPKEYRATE": OpcodeDoc(
        summary="Set auto-repeat rate for an op key slot",
        int_in=("opindex", "keyrate", "tickrate"),
        notes="tickrate == 0 disables repeat.",
    ),
    "CC_SETSUBOP": OpcodeDoc(
        summary="Set a submenu entry label",
        operand="0 = active component, 1 = dot component",
        int_in=("op_index", "sub_index"),
        str_in=("text",),
        notes="op_index and sub_index are 1-based in script.",
    ),
    "CC_SETOPTKEY": OpcodeDoc(
        summary="Bind one (keychar, keycode) pair to the typed-key slot (op 10)",
        int_in=("keychar", "keycode"),
    ),
    "CC_SETOPTKEYIGNOREHELD": OpcodeDoc(
        summary="Suppress auto-repeat on the typed-key slot (op 10)",
    ),
    "CC_SETOPTKEYRATE": OpcodeDoc(
        summary="Set auto-repeat rate for the typed-key slot (op 10)",
        int_in=("tickrate", "keyrate"),
        notes=(
            "reference pops these in the opposite order to CC_SETOPKEYRATE. The\n"
            "values are unused downstream, so only the count matters; mirrored\n"
            "rather than \"corrected\" without a real-cache trace."
        ),
    ),
    "CC_SETOPPRIORITY": OpcodeDoc(
        summary="Set target priority",
        operand="0 = active component, 1 = dot component",
        int_in=("priority",),
        notes="-1 resets to 4; 1..32 stores value-1.",
    ),
    "CHAR_ISALPHA": OpcodeDoc(
        summary="ASCII letter?",
        int_in=("char",),
        int_out=("bool",),
    ),
    "CHAR_ISALPHANUMERIC": OpcodeDoc(
        summary="ASCII letter or digit?",
        int_in=("char",),
        int_out=("bool",),
    ),
    "CHAR_ISNUMERIC": OpcodeDoc(
        summary="ASCII digit?",
        int_in=("char",),
        int_out=("bool",),
    ),
    "CHAR_ISPRINTABLE": OpcodeDoc(
        summary="Can this character code be drawn?",
        int_in=("char",),
        int_out=("bool",),
        notes=(
            "printable ASCII + Latin-1 supplement, plus the cp1252 stragglers\n"
            "(euro, OE/oe, em dash, Y-diaeresis). Filters keyboard input."
        ),
    ),
    "COORDY": OpcodeDoc(
        summary="Extract the plane from packed coord. RuneScript's axes are x/y/z with y as the level, so \"y\" here is the plane and COORDZ is the second tile axis — not the other way round",
        int_in=("packed",),
        int_out=("(packed >> 28) & 0x3",),
    ),
    "COORDZ": OpcodeDoc(
        summary="Extract Z (the second tile axis) from packed coord",
        int_in=("packed",),
        int_out=("packed & 0x3FFF",),
    ),
    "ESCAPE": OpcodeDoc(
        summary="Neutralise markup so the text renders literally",
        str_in=("text",),
        str_out=("escaped text",),
        notes=(
            "'<' -> \"<lt>\", '>' -> \"<gt>\" — the escapes ToriDraw_Font decodes back.\n"
            "Scripts call this before showing player-supplied text so it cannot\n"
            "inject <col=...>/<img=...> formatting."
        ),
    ),
    "SETKEYINPUTMODE_ACTIVECOMPONENT": OpcodeDoc(
        summary="Route keyboard input to the active component",
        notes="rev-239 Statics 3140 sets the key-input mode and takes the active (or dot) component; nothing on the stacks.",
    ),
    "IF_INPUT_SETPLACEHOLDERTEXT": OpcodeDoc(
        summary="Set an input field's placeholder text",
        int_in=("component",),
        str_in=("text",),
    ),
    "IF_INPUT_SETACCEPTMODE": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETFOCUS": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETCARET": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETWRAPMODE": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETFOCUSABLE": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETSELECTION": OpcodeDoc(
        summary="Set an input field's selected range",
        int_in=("start", "end", "component"),
    ),
    "IF_INPUT_SETLINEWIDTHLIMIT": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETSUBMITMODE": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETLINEWRAPPINGWIDTH": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETLINECOUNTLIMIT": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETSELECTBGCOLOUR": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETSELECTCOLOUR": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_INPUT_SETPLACEHOLDERTEXTCOLOUR": OpcodeDoc(
        summary="",
        int_in=("value", "component"),
    ),
    "IF_SETPINCH": OpcodeDoc(
        summary="Client stub: pop component + one int and discard",
        int_in=("value", "component"),
    ),
    "IF_SETOPKEY": OpcodeDoc(
        summary="Bind one (keychar, keycode) pair to an op slot by component uid",
        int_in=("opindex", "keychar", "keycode", "component"),
        notes="component is on top (popped first). opindex is 1-based (1..10).",
    ),
    "IF_SETOPKEYIGNOREHELD": OpcodeDoc(
        summary="Suppress auto-repeat while the key is held",
        int_in=("opindex", "component"),
    ),
    "IF_SETOPKEYRATE": OpcodeDoc(
        summary="Set auto-repeat rate for an op key slot by component uid",
        int_in=("opindex", "keyrate", "tickrate", "component"),
        notes="tickrate == 0 disables repeat.",
    ),
    "IF_SETOPTKEY": OpcodeDoc(
        summary="Bind one (keychar, keycode) pair to the typed-key slot (op 10)",
        int_in=("keychar", "keycode", "component"),
    ),
    "IF_SETOPTKEYIGNOREHELD": OpcodeDoc(
        summary="Suppress auto-repeat on the typed-key slot (op 10)",
        int_in=("component",),
    ),
    "IF_SETOPTKEYRATE": OpcodeDoc(
        summary="Set auto-repeat rate for the typed-key slot (op 10)",
        int_in=("tickrate", "keyrate", "component"),
    ),
    "KEYHELD": OpcodeDoc(
        summary="Is the given key currently held down?",
        int_in=("keycode",),
        int_out=("held",),
        notes="keycode is an OSRS internal key code (see torirs_keymap.h), not ASCII.",
    ),
    "KEYPRESSED": OpcodeDoc(
        summary="Was the given key pressed during this frame?",
        int_in=("keycode",),
        int_out=("pressed",),
        notes="edge-triggered; cleared each frame. OSRS internal key code.",
    ),
    "NOTIFICATIONS_SENDLOCAL": OpcodeDoc(
        summary="Schedule a local notification",
        int_in=("id", "delay_ms"),
        str_in=("title", "body"),
        int_out=("handle",),
        notes=(
            "pushes a handle for NOTIFICATIONS_SENDGROUPEDLOCAL. script 5360\n"
            "(proc,local_notification) POP_INT_LOCALs it straight after the call, so\n"
            "the push is required or that store underflows."
        ),
    ),
    "NOTIFICATIONS_SENDGROUPEDLOCAL": OpcodeDoc(
        summary="Schedule a grouped mobile notification",
        int_in=("x4", "x5", "x6"),
        str_in=("x1", "x2", "x3"),
        int_out=("handle (0 here: desktop has no notification centre)",),
    ),
    "NOTIFICATIONS_CANCELLOCAL": OpcodeDoc(
        summary="Cancel one scheduled mobile notification",
        int_in=("handle",),
    ),
    "NOTIFICATIONS_ISLOCALSCHEDULED": OpcodeDoc(
        summary="Is a mobile notification scheduled?",
        int_in=("handle",),
        int_out=("0 here",),
    ),
    "MAX": OpcodeDoc(
        summary="Maximum of two ints.  int in: a, b (b = top)  int out: max(a, b)",
    ),
    "MEC_CATEGORY": OpcodeDoc(
        summary="Map element category (-1 when uncategorised)",
        int_in=("mecId",),
        int_out=("category",),
    ),
    "MEC_SPRITE": OpcodeDoc(
        summary="Map element icon sprite id (-1 when none)",
        int_in=("mecId",),
        int_out=("spriteId",),
    ),
    "MEC_TEXT": OpcodeDoc(
        summary="Map element label",
        int_in=("mecId",),
        str_out=("text",),
    ),
    "MEC_TEXTSIZE": OpcodeDoc(
        summary="Map element label size",
        int_in=("mecId",),
        int_out=("size",),
    ),
    "MIN": OpcodeDoc(
        summary="Minimum of two ints.  int in: a, b (b = top)  int out: min(a, b)",
    ),
    "MOBILE_BATTERYCHARGING": OpcodeDoc(
        summary="Is the device charging",
        int_out=("charging",),
        notes="Desktop is always on mains power.",
    ),
    "MOBILE_BATTERYLEVEL": OpcodeDoc(
        summary="Battery charge percentage (0..100)",
        int_out=("percent",),
        notes="Desktop has no battery; we report a full charge.",
    ),
    "MOBILE_WIFIAVAILABLE": OpcodeDoc(
        summary="Is a wifi (non-metered) connection available",
        int_out=("available",),
        notes="Desktop is treated as an unmetered connection.",
    ),
    "MOVECOORD": OpcodeDoc(
        summary="Offset a packed coord by (x, y, z), where y is the plane",
        int_in=("packed", "x", "plane", "z"),
        int_out=("packed + ((plane << 28) | (x << 14) | z)",),
    ),
    "SETFREECAMSPEED": OpcodeDoc(
        summary="Set the free camera's speed",
        int_in=("x1", "x2"),
        notes="Not implemented here; the stack stub pops both.",
    ),
    "SETKEYINPUTMODE_ALL": OpcodeDoc(
        summary="Release keyboard capture (input dialog type 0)",
        notes=(
            "takes no args despite the SET prefix — the doc comment is required to\n"
            "stop the generator's \"SET* pops one\" heuristic guessing wrong."
        ),
    ),
    "SETKEYINPUTMODE_NONE": OpcodeDoc(
        summary="Capture keyboard for a dialog (input dialog type 1)",
        notes="takes no args despite the SET prefix (see SETKEYINPUTMODE_ALL).",
    ),
    "UPPERCASE": OpcodeDoc(
        summary="ASCII-uppercase a string",
        str_in=("text",),
        str_out=("uppercased text",),
    ),
    "WORLDMAP_COORDINMAP": OpcodeDoc(
        summary="Does a map area cover a world coord",
        int_in=("mapId", "coord"),
        int_out=("inMap",),
    ),
    "WORLDMAP_DISABLEELEMENT": OpcodeDoc(
        summary="Enable/disable a single element",
        int_in=("elementId", "enabled"),
    ),
    "WORLDMAP_DISABLEELEMENTCATEGORY": OpcodeDoc(
        summary="Enable/disable an element category",
        int_in=("categoryId", "enabled"),
    ),
    "WORLDMAP_DISABLEELEMENTS": OpcodeDoc(
        summary="Master switch for drawing map elements",
        int_in=("enabled",),
    ),
    "MEL_TYPE": OpcodeDoc(
        summary="Element id of the map element event being handled",
        int_out=("elementId",),
    ),
    "MEL_DISPLAYCOORD": OpcodeDoc(
        summary="Second coord of the map element event",
        int_out=("coord",),
    ),
    "MEL_SOURCECOORD": OpcodeDoc(
        summary="First coord of the map element event",
        int_out=("coord",),
    ),
    "WORLDMAP_FLASHELEMENT": OpcodeDoc(
        summary="Start flashing one map element",
        int_in=("elementId",),
    ),
    "WORLDMAP_FLASHELEMENTCATEGORY": OpcodeDoc(
        summary="Start flashing an element category",
        int_in=("categoryId",),
    ),
    "WORLDMAP_GETCONFIGBOUNDS": OpcodeDoc(
        summary="Tile bounds of a map area",
        int_in=("mapId",),
        int_out=("minX", "minY", "maxX", "maxY"),
    ),
    "WORLDMAP_GETCONFIGORIGIN": OpcodeDoc(
        summary="Packed origin coord of a map area",
        int_in=("mapId",),
        int_out=("coord",),
    ),
    "WORLDMAP_GETCONFIGSIZE": OpcodeDoc(
        summary="Size of a map area in tiles",
        int_in=("mapId",),
        int_out=("width", "height"),
    ),
    "WORLDMAP_GETCONFIGZOOM": OpcodeDoc(
        summary="Default zoom percentage of a map area",
        int_in=("mapId",),
        int_out=("zoom",),
    ),
    "WORLDMAP_GETCURRENTMAP": OpcodeDoc(
        summary="Id of the current map area (-1 when none)",
        int_out=("mapId",),
    ),
    "WORLDMAP_GETDISABLEELEMENT": OpcodeDoc(
        summary="Is one element enabled",
        int_in=("elementId",),
        int_out=("enabled",),
    ),
    "WORLDMAP_GETDISABLEELEMENTCATEGORY": OpcodeDoc(
        summary="Is an element category enabled",
        int_in=("categoryId",),
        int_out=("enabled",),
    ),
    "WORLDMAP_GETDISABLEELEMENTS": OpcodeDoc(
        summary="Is element drawing enabled",
        int_out=("enabled",),
    ),
    "WORLDMAP_GETDISPLAYCOORD": OpcodeDoc(
        summary="Map a world coord to a display position",
        int_in=("coord",),
        int_out=("x", "y"),
    ),
    "WORLDMAP_GETSOURCEPOSITION": OpcodeDoc(
        summary="World coord under the view centre",
        int_out=("x", "y"),
    ),
    "WORLDMAP_GETDISPLAYPOSITION": OpcodeDoc(
        summary="Centre of the view, in display tiles",
        int_out=("x", "y"),
    ),
    "WORLDMAP_GETMAP": OpcodeDoc(
        summary="Map area covering a world coord (-1 when none)",
        int_in=("coord",),
        int_out=("mapId",),
    ),
    "WORLDMAP_GETMAPNAME": OpcodeDoc(
        summary="External (display) name of a map area",
        int_in=("mapId",),
        str_out=("name",),
    ),
    "WORLDMAP_FINDNEARESTELEMENT": OpcodeDoc(
        summary="Display coord of the nearest icon of an element",
        int_in=("elementId", "sourceCoord"),
        int_out=("coord",),
    ),
    "WORLDMAP_GETSIZE": OpcodeDoc(
        summary="Visible size of the map surface, in tiles",
        int_out=("width", "height"),
    ),
    "WORLDMAP_GETSOURCECOORD": OpcodeDoc(
        summary="Map a display coord back to a world coord",
        int_in=("coord",),
        int_out=("coord",),
    ),
    "WORLDMAP_GETZOOM": OpcodeDoc(
        summary="Current zoom percentage (25/37/50/75/100/200)",
        int_out=("zoom",),
    ),
    "WORLDMAP_JUMPTOPLAYER": OpcodeDoc(
        summary="Select the map area containing the player and centre on it",
    ),
    "WORLDMAP_ISLOADED": OpcodeDoc(
        summary="Are the world map area configs available",
        int_out=("loaded",),
    ),
    "WORLDMAP_JUMPTODISPLAYCOORD": OpcodeDoc(
        summary="Pan towards a display coord",
        int_in=("coord",),
    ),
    "WORLDMAP_JUMPTODISPLAYCOORD_INSTANT": OpcodeDoc(
        summary="Snap to a display coord",
        int_in=("coord",),
    ),
    "WORLDMAP_SETMAP_COORD": OpcodeDoc(
        summary="Switch map area, panning to the player when it is in range and to the fallback coord otherwise",
        int_in=("mapId", "fallbackCoord"),
    ),
    "WORLDMAP_SETMAP_COORD_OVERRIDE": OpcodeDoc(
        summary="JUMPTOMAP, always using the fallback coord",
        int_in=("mapId", "fallbackCoord"),
    ),
    "WORLDMAP_JUMPTOSOURCECOORD": OpcodeDoc(
        summary="Pan towards a world coord",
        int_in=("coord",),
    ),
    "WORLDMAP_JUMPTOSOURCECOORD_INSTANT": OpcodeDoc(
        summary="Snap to a world coord",
        int_in=("coord",),
    ),
    "WORLDMAP_LISTELEMENT_NEXT": OpcodeDoc(
        summary="Continue iterating visible icons",
        int_out=("element", "coord"),
    ),
    "WORLDMAP_LISTELEMENT_START": OpcodeDoc(
        summary="Begin iterating visible icons",
        int_out=("element", "coord"),
        notes="yields (-1, -1) when the iteration is exhausted.",
    ),
    "WORLDMAP_PERPETUALFLASH": OpcodeDoc(
        summary="Flash forever instead of maxFlashCount times",
        int_in=("enabled",),
    ),
    "WORLDMAP_SETFLASHTICS_DEFAULT": OpcodeDoc(
        summary="Restore the default flash rate",
    ),
    "WORLDMAP_SETFLASHLOOPS_DEFAULT": OpcodeDoc(
        summary="Restore the default flash count",
    ),
    "WORLDMAP_SETFLASHTICS": OpcodeDoc(
        summary="Client cycles between flash toggles",
        int_in=("cycles",),
    ),
    "WORLDMAP_SETMAP": OpcodeDoc(
        summary="Make a map area current (resets zoom + position)",
        int_in=("mapId",),
    ),
    "WORLDMAP_SETFLASHLOOPS": OpcodeDoc(
        summary="How many times a flashing element blinks",
        int_in=("count",),
    ),
    "WORLDMAP_SETZOOM": OpcodeDoc(
        summary="Set the zoom percentage",
        int_in=("zoom",),
    ),
    "WORLDMAP_STOPCURRENTFLASHES": OpcodeDoc(
        summary="Clear every active flash",
    ),
    # --- Rev-239 component/native extensions recovered locally ---
    "CC_CREATE_ENTITYOVERLAY": OpcodeDoc(
        summary="Create a dynamic child in a scripted entity overlay layer",
        int_in=("overlay", "type", "child_index"),
        notes=(
            "The parent is an overlay index, not a component id. Sets the active "
            "component to the new child; dynamic layers (type 0) and child-slot "
            "gaps are rejected. See game/rs_entity_overlay.h."
        ),
    ),
    "CC_DELETEALL_ENTITYOVERLAY": OpcodeDoc(
        summary="Delete every dynamic child from a scripted entity overlay layer",
        int_in=("overlay",),
    ),
    "IF_FIND_ENTITYOVERLAY": OpcodeDoc(
        summary="Make a scripted entity overlay layer the active component",
        int_in=("overlay",),
        int_out=("1 if found (active set) else 0",),
        notes=(
            "This is opcode 202 even though the vendored decompiler maps both "
            "_202 and _203 to 202. Rev-239 call sites pass one argument; treating "
            "it as the old guessed CC_FINDROOT leaks an int."
        ),
    ),
    "CC_FIND_ENTITYOVERLAY": OpcodeDoc(
        summary="Find a dynamic child inside a scripted entity overlay layer",
        int_in=("overlay", "sub"),
        int_out=("1 if found (active set) else 0",),
        notes="Opcode 203; completes the reference overlay-layer family.",
    ),
    "IF_QUERY_NEXTID": OpcodeDoc(
        summary="Advance the children iterator and push the next child sub-id",
        int_out=("next collected sub-id, or -1 once the iterator is exhausted",),
        notes=(
            "Opcode 214. rev-239 Statics.method7953(class332): "
            "`cursor >= count ? -1 : ids[cursor++]` over the id list that "
            "IF_QUERY (211) and CC_QUERY (212) fill. "
            "It shares that cursor with IF_QUERY_NEXT (213), which "
            "resolves the same id to a component and makes it active instead "
            "of pushing it."
        ),
    ),
    "IF_PARAM": OpcodeDoc(
        summary="Read a runtime param from a named component",
        operand="unused",
        int_in=("param", "component", "fallback"),
        int_out=("component param value, or fallback on a miss",),
        notes=(
            "Absent from both vendored tables. All 16 rev-239 call sites push "
            "three ints and use literal -1 as the fallback; see the derivation "
            "in local_opcodes.py."
        ),
    ),
    "IF_SETPARAM": OpcodeDoc(
        summary="Write a runtime param onto a named component",
        int_in=("param_id", "value", "component_uid", "child_index", "type"),
        str_in=("value when type names a string",),
        notes=(
            "Variable arity: type 2/115 takes the value from the string stack, "
            "so the integer `value` is absent. child_index -1 names the component "
            "itself. Rev-239 call sites identify this opcode; IF_HASCHILD_MODAL is "
            "retained only as a legacy source alias."
        ),
    ),
    "IF_SCRIPT_TRIGGER": OpcodeDoc(
        summary="Synthesize a server component click with typed arguments",
        int_in=("crc", "component", "child_index", "typed ints"),
        str_in=("signature (plus any typed strings it describes)",),
        notes=(
            "Variable arity is described by the signature. The rev-239 wire op is "
            "IF_SCRIPT_TRIGGER; this client adapts it to IF_BUTTON1."
        ),
    ),
    "SOUND_SYNTH": OpcodeDoc(
        summary="Play a cache sound effect",
        int_in=("synth", "loops", "delay"),
        notes=(
            "About 600 rev-239 call sites use sound_synth(synth, 1, 0); these are "
            "the interface interaction sounds."
        ),
    ),
    "SOUND_SONG": OpcodeDoc(
        summary="Play a song with fade-out and fade-in settings",
        int_in=(
            "id",
            "fade_out_delay",
            "fade_out_speed",
            "fade_in_delay",
            "fade_in_speed",
        ),
        notes=(
            "The CS2 twin of MIDI_SONG_V2. Script 9630 and RSProt's MidiSongV2 "
            "agree on the default fade tuple 0/60/60/0."
        ),
    ),
    "SOUND_JINGLE": OpcodeDoc(
        summary="Play a MIDI jingle",
        int_in=("id", "delay"),
    ),
    "SOUND_SONG_WITHSECONDARY": OpcodeDoc(
        summary="Play a song with a secondary track and cross-fade settings",
        int_in=(
            "primary",
            "secondary",
            "fade_out_delay",
            "fade_out_speed",
            "fade_in_delay",
            "fade_in_speed",
        ),
        notes=(
            "Named _3221 upstream. Script 9630 falls back to SOUND_SONG when its "
            "secondary lookup returns -1, which identifies the operation."
        ),
    ),
    "LOC_FIND": OpcodeDoc(
        summary="Find a location of a given type at a tile and make it active",
        int_in=("coord", "loc_type"),
        int_out=("1 if found (active loc set) else 0",),
        notes=(
            "Static-overlay scripts use this as their scene-presence gate; later "
            "active-loc and OVERLAY_LOC operations address the selected location."
        ),
    ),
    "TILE_FIND": OpcodeDoc(
        summary="Test whether a packed coordinate is inside the loaded scene",
        int_in=("coord",),
        int_out=("1 if inside the build area else 0",),
        notes=(
            "The coordinate-anchored twin of LOC_FIND; overlays recheck it as the "
            "scene window moves."
        ),
    ),
    "P_FINDSELF": OpcodeDoc(
        summary="Make the local player the active player",
        int_out=("1 if a local player exists else -1",),
        notes=(
            "The only setter in the 6901..6905 active-player block. The NXT "
            "reference selects m_localPlayerIndex before pushing the result."
        ),
    ),
    "ENTITYOVERLAY_CREATE_NPC": OpcodeDoc(
        summary="Attach an overlay to the active NPC",
        int_in=("slot", "band", "width", "height", "source_coord"),
        int_out=("overlay index (-1 when none)",),
    ),
    "ENTITYOVERLAY_CREATE_LOC": OpcodeDoc(
        summary="Attach an overlay to the active location",
        int_in=("slot", "band", "width", "height", "source_coord"),
        int_out=("overlay index (-1 when none)",),
        notes=(
            "Anchored at the location coord and layer, so separate locations on "
            "one tile retain separate overlays."
        ),
    ),
    "ENTITYOVERLAY_CREATE_PLAYER": OpcodeDoc(
        summary="Attach an overlay to the active player",
        int_in=("slot", "band", "width", "height", "source_coord"),
        int_out=("overlay index (-1 when none)",),
    ),
    "ENTITYOVERLAY_CREATE_COORD": OpcodeDoc(
        summary="Attach an overlay to a bare tile",
        int_in=("coord", "slot", "band", "width", "height", "source_coord"),
        int_out=("overlay index (-1 when none)",),
    ),
    "ENTITYOVERLAY_GET_NPC": OpcodeDoc(
        summary="Get one overlay attached to the active NPC",
        int_in=("slot",),
        int_out=("overlay index (-1 when none)",),
        notes=(
            "The vendored signature incorrectly recorded zero inputs; the slot "
            "must be popped or the integer stack leaks."
        ),
    ),
    "ENTITYOVERLAY_GET_LOC": OpcodeDoc(
        summary="Get one overlay attached to the active location",
        int_in=("slot",),
        int_out=("overlay index (-1 when none)",),
    ),
    "ENTITYOVERLAY_GET_PLAYER": OpcodeDoc(
        summary="Get one overlay attached to the active player",
        int_in=("slot",),
        int_out=("overlay index (-1 when none)",),
    ),
    "ENTITYOVERLAY_GET_COORD": OpcodeDoc(
        summary="Get one overlay attached to a tile",
        int_in=("coord", "slot"),
        int_out=("overlay index (-1 when none)",),
    ),
    "ENTITYOVERLAY_DELETE_NPC": OpcodeDoc(
        summary="Destroy one overlay attached to the active NPC",
        int_in=("slot",),
    ),
    "ENTITYOVERLAY_DELETE_LOC": OpcodeDoc(
        summary="Destroy one overlay attached to the active location",
        int_in=("slot",),
    ),
    "ENTITYOVERLAY_DELETE_PLAYER": OpcodeDoc(
        summary="Destroy one overlay attached to the active player",
        int_in=("slot",),
    ),
    "ENTITYOVERLAY_DELETE_COORD": OpcodeDoc(
        summary="Destroy one overlay attached to a tile",
        int_in=("coord", "slot"),
    ),
    "LOOTTRACKER_SOURCECOUNT": OpcodeDoc(
        summary="Get the recorded kill count for one loot source",
        str_in=("source_name",),
        int_out=("kill_count",),
        notes=(
            "The historical name says TOTALVAL, but scripts use this as a source "
            "kill count. GP totals are calculated from item widgets."
        ),
    ),
    "LOOTTRACKER_LOOTADD": OpcodeDoc(
        summary="Write one kill-drop row into the native loot store",
        int_in=("obj", "qty", "event_id"),
        str_in=("source_name",),
        notes=(
            "event_id batches multi-item kills so each event increments the kill "
            "count once; rows merge by (source name, object id)."
        ),
    ),
    "ARRAY_SORT": OpcodeDoc(
        summary="Sort two paired arrays by the first array",
        str_in=("primary handle", "secondary handle"),
        notes=(
            "Sorts primary ascending (lexically for strings, numerically otherwise) "
            "and applies the same permutation to secondary. Array handles travel "
            "on the string stack at this revision."
        ),
    ),
    "ARRAY_SIZE": OpcodeDoc(
        summary="Get the element count of an array handle",
        str_in=("array handle",),
        int_out=("length",),
    ),
    "STRING_SPLIT": OpcodeDoc(
        summary="Split a string into a new string-array handle",
        str_in=("text", "separator"),
        str_out=("array handle",),
    ),
    "STRING_JOIN": OpcodeDoc(
        summary="Join a string array with a separator",
        str_in=("array handle", "separator"),
        str_out=("joined text",),
    ),
    "ARRAY_CREATE": OpcodeDoc(
        summary="Create a typed array handle",
        int_in=("type_code", "length", "capacity"),
        str_out=("array handle",),
    ),
    "ARRAY_RESIZE": OpcodeDoc(
        summary="Resize an array handle",
        int_in=("length",),
        str_in=("array handle",),
    ),
    "ARRAY_PUSH": OpcodeDoc(
        summary="Append a typed value to an array handle",
        int_in=("typed value", "value_type"),
        str_in=("array handle", "typed value when string"),
        notes="Variable arity: value_type selects the value stack.",
    ),
    # --- Entity highlight (7000..7044) ---
    #
    # Eight subjects, five opcodes each, always in the same order: SETUP, ON,
    # OFF, GET, CLEAR. A `group` is one highlight style: SETUP says what group N
    # looks like, ON/OFF put a subject into or out of it, GET asks whether one is
    # in it, CLEAR empties the group. Only the ON/OFF pair of each group is named
    # in the vendored Opcodes.kt -- that pair is what identifies the subject, and
    # the other three follow from the fixed order and are confirmed by their
    # arity in the decompiler table.
    #
    # The SETUP arguments past the colour are read off the call sites, not off a
    # client: script 4763 turns mouse-over entity highlight on with
    # (6, colour, 2, 50, 90) and off with (6, -1, 0, 0, 64); script 5198 uses
    # (5, colour, 0, 70, 10) and ORs 16 into the last for its second toggle. So a
    # colour of -1 disables, and the last argument is a bit set rather than a
    # count. `flags` on ON/OFF/GET is likewise only ever a small constant (0 or 1)
    # at every call site in the rev-239 cache.
    "HIGHLIGHT_NPC_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags",),
    ),
    "HIGHLIGHT_NPC_ON": OpcodeDoc(
        summary="Put one npc into a highlight group",
        int_in=("npc_uid", "coord", "group",),
    ),
    "HIGHLIGHT_NPC_OFF": OpcodeDoc(
        summary="Take one npc out of a highlight group",
        int_in=("npc_uid", "coord", "group",),
    ),
    "HIGHLIGHT_NPC_GET": OpcodeDoc(
        summary="Is this npc in the highlight group",
        int_in=("npc_uid", "coord", "group",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_NPC_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    "HIGHLIGHT_NPCTYPE_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags",),
    ),
    "HIGHLIGHT_NPCTYPE_ON": OpcodeDoc(
        summary="Put one npc type into a highlight group",
        int_in=("npc_type", "group",),
    ),
    "HIGHLIGHT_NPCTYPE_OFF": OpcodeDoc(
        summary="Take one npc type out of a highlight group",
        int_in=("npc_type", "group",),
    ),
    "HIGHLIGHT_NPCTYPE_GET": OpcodeDoc(
        summary="Is this npc type in the highlight group",
        int_in=("npc_type", "group",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_NPCTYPE_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    "HIGHLIGHT_LOC_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags",),
    ),
    "HIGHLIGHT_LOC_ON": OpcodeDoc(
        summary="Put one loc into a highlight group",
        int_in=("loc_type", "coord", "group", "flags",),
    ),
    "HIGHLIGHT_LOC_OFF": OpcodeDoc(
        summary="Take one loc out of a highlight group",
        int_in=("loc_type", "coord", "group", "flags",),
    ),
    "HIGHLIGHT_LOC_GET": OpcodeDoc(
        summary="Is this loc in the highlight group",
        int_in=("loc_type", "coord", "group", "flags",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_LOC_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    "HIGHLIGHT_LOCTYPE_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags",),
    ),
    "HIGHLIGHT_LOCTYPE_ON": OpcodeDoc(
        summary="Put one loc type into a highlight group",
        int_in=("loc_type", "group",),
    ),
    "HIGHLIGHT_LOCTYPE_OFF": OpcodeDoc(
        summary="Take one loc type out of a highlight group",
        int_in=("loc_type", "group",),
    ),
    "HIGHLIGHT_LOCTYPE_GET": OpcodeDoc(
        summary="Is this loc type in the highlight group",
        int_in=("loc_type", "group",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_LOCTYPE_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    "HIGHLIGHT_OBJ_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags",),
    ),
    "HIGHLIGHT_OBJ_ON": OpcodeDoc(
        summary="Put one obj into a highlight group",
        int_in=("obj_type", "coord", "group", "flags",),
    ),
    "HIGHLIGHT_OBJ_OFF": OpcodeDoc(
        summary="Take one obj out of a highlight group",
        int_in=("obj_type", "coord", "group", "flags",),
    ),
    "HIGHLIGHT_OBJ_GET": OpcodeDoc(
        summary="Is this obj in the highlight group",
        int_in=("obj_type", "coord", "group", "flags",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_OBJ_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    "HIGHLIGHT_OBJTYPE_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags",),
    ),
    "HIGHLIGHT_OBJTYPE_ON": OpcodeDoc(
        summary="Put one obj type into a highlight group",
        int_in=("obj_type", "group",),
    ),
    "HIGHLIGHT_OBJTYPE_OFF": OpcodeDoc(
        summary="Take one obj type out of a highlight group",
        int_in=("obj_type", "group",),
    ),
    "HIGHLIGHT_OBJTYPE_GET": OpcodeDoc(
        summary="Is this obj type in the highlight group",
        int_in=("obj_type", "group",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_OBJTYPE_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    "HIGHLIGHT_PLAYER_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags",),
    ),
    "HIGHLIGHT_PLAYER_ON": OpcodeDoc(
        summary="Put one player into a highlight group",
        int_in=("group",),
        str_in=("name",),
    ),
    "HIGHLIGHT_PLAYER_OFF": OpcodeDoc(
        summary="Take one player out of a highlight group",
        int_in=("group",),
        str_in=("name",),
    ),
    "HIGHLIGHT_PLAYER_GET": OpcodeDoc(
        summary="Is this player in the highlight group",
        int_in=("group",),
        str_in=("name",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_PLAYER_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    "HIGHLIGHT_TILE_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags",),
    ),
    # The player block's four route/uid getters, read out of the reference's
    # ScriptRunnerImpl_6900To6999.cpp (its own LogAssert strings name the
    # fields). They are NOT client-op context getters despite sitting beside
    # _6900: they are about the ACTIVE PLAYER, which the client sets before
    # firing a per-player trigger and MINIMENU_FINDPLAYER sets from the menu.
    "P_ROUTELENGTH": OpcodeDoc(
        summary="Active player's route length",
        int_out=("m_routeLength (0..9)",),
        notes="The queue of tiles the server has put the player on that the\n"
        "client has not walked through yet. 0 means standing still, and\n"
        "clientscript 5203 reads it exactly that way: with a route it marks\n"
        "P_ROUTE(0), without one it marks `coord`.",
    ),
    "P_ROUTE": OpcodeDoc(
        summary="Active player's route coord at an index",
        int_in=("index",),
        int_out=("coord or -1",),
        notes="Index 0 is the NEWEST entry -- ClientPlayer::AddRoutePoint\n"
        "shifts the queue up and writes the new tile at 0 -- so it is the\n"
        "player's server-side tile, ahead of the rendered position while\n"
        "walking. The reference packs it as plane << 28 | x << 14 | z after\n"
        "WorldCoordFromBuildCoord, and asserts index < m_routeLength.",
    ),
    "UID": OpcodeDoc(
        summary="Active player's uid",
        int_out=("uid or -1",),
    ),
    "SELF_PLAYER_UID": OpcodeDoc(
        summary="Local player's uid",
        int_out=("uid or -1",),
        notes="`UID = SELF_PLAYER_UID` is how a per-player\n"
        "trigger script asks whether the player it fired for is this client's\n"
        "own -- clientscript 5203 (the current-tile indicator) is the cache's\n"
        "only user of either.",
    ),
    "HIGHLIGHT_TILE_ON": OpcodeDoc(
        summary="Put one tile into a highlight group",
        int_in=("coord", "group", "flags",),
    ),
    "HIGHLIGHT_TILE_OFF": OpcodeDoc(
        summary="Take one tile out of a highlight group",
        int_in=("coord", "group", "flags",),
    ),
    "HIGHLIGHT_TILE_GET": OpcodeDoc(
        summary="Is this tile in the highlight group",
        int_in=("coord", "group", "flags",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_TILE_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    # 7040..7044: the OpGroup highlight family, shaped exactly like the PLAYER
    # one (SETUP, then a name-keyed ON/OFF/GET, then CLEAR). The reference calls
    # HighlightManager's Add/Remove/IsOpGroupHighlighted methods. Arities are
    # from the cache's own call sites and match the decompiler's table.
    "HIGHLIGHT_GROUP_SETUP": OpcodeDoc(
        summary="Define what highlight group N looks like",
        int_in=("group", "colour", "style", "opacity", "flags"),
    ),
    "HIGHLIGHT_GROUP_ON": OpcodeDoc(
        summary="Put one named operation group into a highlight group",
        int_in=("group",),
        str_in=("name",),
    ),
    "HIGHLIGHT_GROUP_OFF": OpcodeDoc(
        summary="Take one named operation group out of a highlight group",
        int_in=("group",),
        str_in=("name",),
    ),
    "HIGHLIGHT_GROUP_GET": OpcodeDoc(
        summary="Is this named operation group in the highlight group",
        int_in=("group",),
        str_in=("name",),
        int_out=("highlighted",),
    ),
    "HIGHLIGHT_GROUP_CLEAR": OpcodeDoc(
        summary="Empty a whole highlight group",
        int_in=("group",),
    ),
    # --- canonical instructions of their own: OldSchool V1 versions and the RS2 634 section ---
    "MOBILE_KEYBOARDSHOWSTRING_V1": OpcodeDoc(
        summary="Open the soft keyboard on a line of text",
        int_in=("limit",),
        str_in=("text",),
        notes="MOBILE_KEYBOARDSHOWSTRING (6522) through rev 242: the text and the length limit (the chatbox's line being typed). The host says what a keyboard is on this platform.",
    ),
    "MOBILE_KEYBOARDSHOWSTRING_V2": OpcodeDoc(
        summary="Open the soft keyboard on a line of text, with a third int",
        int_in=("limit", "unknown_243"),
        str_in=("text",),
        notes="MOBILE_KEYBOARDSHOWSTRING (6522) from rev 243: V1 and one more int, pushed last (script 1838 passes a constant 0). Its meaning is not read yet; the host gets V1's request.",
    ),
    # OldSchool rev 1 (the launch client, ScriptRunner.executeScript): the V1 of
    # each family its stack shape differs from the later client's in.
    "CC_SETPOSITION_V1": OpcodeDoc(
        summary="Set position, absolute (no modes)",
        operand="0 = active component, 1 = dot component",
        int_in=("x", "y"),
        notes="CC_SETPOSITION (1000) at rev 1: no layout modes, the two ints are the position. The host gets CC_SETPOSITION with both modes 0 (absolute from the top left), which is what rev 1 sets.",
    ),
    "CC_SETSIZE_V1": OpcodeDoc(
        summary="Set size, absolute (no modes)",
        operand="0 = active component, 1 = dot component",
        int_in=("w", "h"),
        notes="CC_SETSIZE (1001) at rev 1: no layout modes. The host gets CC_SETSIZE with both modes 0 (absolute).",
    ),
    "IF_SETPOSITION_V1": OpcodeDoc(
        summary="Set position, absolute (no modes)",
        int_in=("x", "y", "component"),
        notes="IF_SETPOSITION (2000) at rev 1: no layout modes; component is top of int stack. The host gets IF_SETPOSITION with both modes 0.",
    ),
    "IF_SETSIZE_V1": OpcodeDoc(
        summary="Set size, absolute (no modes)",
        int_in=("width", "height", "component"),
        notes="IF_SETSIZE (2001) at rev 1: no layout modes; component is top of int stack. The host gets IF_SETSIZE with both modes 0.",
    ),
    "SOUND_SONG_V1": OpcodeDoc(
        summary="Play a song (no fades)",
        int_in=("id",),
        notes="SOUND_SONG (3201) at rev 1 (Client.playSongs): the song id alone, -1 stops the music. The host gets SOUND_SONG with every fade 0.",
    ),
    "FRIEND_GETNAME_V1": OpcodeDoc(
        summary="Friend's name by index",
        int_in=("index",),
        str_out=("name",),
        notes="FRIEND_GETNAME (3601) at rev 1: the name alone (no previous name), \"\" past the list or before the friend server is up.",
    ),
    "IGNORE_GETNAME_V1": OpcodeDoc(
        summary="Ignored player's name by index",
        int_in=("index",),
        str_out=("name",),
        notes="IGNORE_GETNAME (3622) at rev 1: the name alone (no previous name).",
    ),
    "CHAT_SENDPUBLIC_V1": OpcodeDoc(
        summary="Say a line in public chat",
        str_in=("mes",),
        notes="CHAT_SENDPUBLIC (5008) at rev 1: the line alone. A line starting \"::\" is a cheat (sent without the \"::\"); otherwise the colour and effect prefixes (\"red:\", \"wave:\", ...) are read off it when the message is built, as rev 1 does. The host gets CHAT_SENDPUBLIC with chat type 0.",
    ),
    "CHAT_GETHISTORYLENGTH_V1": OpcodeDoc(
        summary="Lines ever added to the chat history",
        int_out=("count",),
        notes="CHAT_GETHISTORYLENGTH (5017) at rev 1 (Client.chatHistoryLength): pops no type; counts every line added, not the lines held, so a script keeps it in a varc to see a new line arrive.",
    ),
    "OSRS1_CHAT_GETHISTORYTEXT": OpcodeDoc(
        summary="Text of a chat history line",
        int_in=("line",),
        str_out=("text",),
        notes="Rev 1's 5003 (Client.chatText[line]): line 0 is the newest of the last 100 lines of every type. \"\" past the end.",
    ),
    "OSRS1_CHAT_GETHISTORYTYPE": OpcodeDoc(
        summary="Type of a chat history line",
        int_in=("line",),
        int_out=("type",),
        notes="Rev 1's 5004 (Client.chatType[line]): -1 past the end.",
    ),
    "OSRS1_CHAT_GETHISTORYNAME": OpcodeDoc(
        summary="Sender of a chat history line",
        int_in=("line",),
        str_out=("name",),
        notes="Rev 1's 5010 (Client.chatUsername[line]): the name as printed, a staff crown's <img=n> included; \"\" for a system line or past the end.",
    ),
    "OSRS1_CHAT_GETHISTORYCHANNEL": OpcodeDoc(
        summary="Channel of a chat history line",
        int_in=("line",),
        str_out=("channel",),
        notes="Rev 1's 5011 (Client.chatScreenName[line]): the clan channel's name for a clan line (type 9), \"\" otherwise or past the end.",
    ),
    "CC_CREATE_V1": OpcodeDoc(
        summary="Create dynamic child component, three arguments",
        operand="0 = active component, 1 = dot component",
        int_in=("parent", "type", "child_index"),
        notes="CC_CREATE (100) where the cache era pushes no is_nested flag: RS2 634 (Class66.method710) and OldSchool through 229. CC_CREATE_V1 is what wire 100 means there (the dialect's table); is_nested reaches the host as 0.",
    ),
    "DEFINE_ARRAY_V1": OpcodeDoc(
        summary="Define an int array in one of the run's numbered arrays",
        operand="(array number << 16) | element type char",
        int_in=("size",),
        notes="DEFINE_ARRAY (44) where arrays are numbered and shared by every frame of a run (OldSchool through 230).",
    ),
    "PUSH_ARRAY_INT_V1": OpcodeDoc(
        summary="Read an element of one of the run's numbered arrays",
        operand="array number",
        int_in=("index",),
        int_out=("value",),
        notes="PUSH_ARRAY_INT (45) over numbered arrays (OldSchool through 230). A string array pushes onto the string stack instead.",
    ),
    "POP_ARRAY_INT_V1": OpcodeDoc(
        summary="Write an element of one of the run's numbered arrays",
        operand="array number",
        int_in=("index", "value"),
        notes="POP_ARRAY_INT (46) over numbered arrays (OldSchool through 230). A string array takes its value off the string stack.",
    ),
    "UNDEFINED_WIRE_ID": OpcodeDoc(
        summary="A wire id the script's dialect does not define",
        notes="Not a command of any cache. CS2VM2_ScriptResolveDialect puts it where a script holds a wire id its dialect's table has no row for and keeps the wire id beside the script (undefined_wires). Run, it takes the path of an instruction with no stack signature, naming the wire id: a report and an assert, a report and nothing else under NDEBUG, one survey line under TORIRS_CS2_SURVEY. A script that never reaches it runs as any other.",
    ),
    "RS2_CC_GETPARAM": OpcodeDoc(
        summary="Read a param off the active widget (RS2 634)",
        int_in=("param_id",),
        int_out=("value",),
        notes="Wire 1613 at 634, where OldSchool's 1613 is CC_GETBLENDMODE. Type-polymorphic: the ParamType decides whether an int or a string comes back. No 634-era widget carries a param table, so the answer is the ParamType's default. The RS2 634 dialect maps wire 1613 here.",
    ),
    "RS2_IF_REMOVEFROMGROUP": OpcodeDoc(
        summary="RS2 634 command 202, stubbed to its 634 signature",
        int_in=("a1",),
        notes="Remove a widget from its group array (Class66.method714); canonical 202 is IF_FIND_ENTITYOVERLAY. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 202 here."
    ),
    "RS2_CC_SETGRAPHICFLAG": OpcodeDoc(
        summary="RS2 634 command 1122, stubbed to its 634 signature",
        int_in=("a1",),
        notes="CC_ set of the type-5 flag bit 1 (Class46.aBoolean745). Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 1122 here."
    ),
    "RS2_CC_SETANINT713": OpcodeDoc(
        summary="RS2 634 command 1311, stubbed to its 634 signature",
        int_in=("a1",),
        notes="A one-int widget setter (Class46.anInt713); canonical 1311 is CC_SETSUBOP. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 1311 here."
    ),
    "RS2_IF_SETGRAPHICFLAG": OpcodeDoc(
        summary="RS2 634 command 2122, stubbed to its 634 signature",
        int_in=("a1", "a2"),
        notes="IF_ set of the type-5 flag bit 1; pops the component id first (Class66:2731). Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 2122 here."
    ),
    "RS2_IF_SETANINT719": OpcodeDoc(
        summary="RS2 634 command 2314, stubbed to its 634 signature",
        int_in=("a1", "a2"),
        notes="A one-int widget setter on an explicit component (Class46.anInt719); canonical 2314 is IF_SETOPPRIORITY. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 2314 here."
    ),
    "RS2_IF_GETDYNAMICCHILDCOUNT": OpcodeDoc(
        summary="RS2 634 command 2703, stubbed to its 634 signature",
        int_in=("a1",),
        int_out=("r1",),
        notes="Count of a widget's dynamic children (Class46.aClass46Array798). Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 2703 here."
    ),
    "RS2_GETABOOLEAN5233": OpcodeDoc(
        summary="RS2 634 command 3329, stubbed to its 634 signature",
        int_out=("r1",),
        notes="Class50_Sub2.aBoolean5233. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 3329 here."
    ),
    "RS2_GETLANGUAGE": OpcodeDoc(
        summary="RS2 634 command 3335, stubbed to its 634 signature",
        int_out=("r1",),
        notes="Language index (Class348_Sub33.anInt6967). Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 3335 here."
    ),
    "RS2_GETABOOLEAN2329": OpcodeDoc(
        summary="RS2 634 command 3340, stubbed to its 634 signature",
        int_out=("r1",),
        notes="Class175.aBoolean2329. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 3340 here."
    ),
    "RS2_GETMOUSEBUTTONS": OpcodeDoc(
        summary="RS2 634 command 3351, stubbed to its 634 signature",
        int_out=("r1", "r2", "r3"),
        notes="Three mouse-button booleans, one call. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 3351 here."
    ),
    "RS2_FRIEND_TEST": OpcodeDoc(
        summary="RS2 634 command 3609, stubbed to its 634 signature",
        str_in=("s1",),
        int_out=("r1",),
        notes="Friend test by display name (the canonical command takes an int). Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 3609 here."
    ),
    "RS2_FRIENDSCHAT_JOINCHAT": OpcodeDoc(
        summary="RS2 634 command 3619, stubbed to its 634 signature",
        str_in=("s1",),
        notes="Join clan chat by owner name (the canonical command takes an int). Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 3619 here."
    ),
    "RS2_TOSTRING_GROUPED": OpcodeDoc(
        summary="RS2 634 command 4124, stubbed to its 634 signature",
        int_in=("a1", "a2"),
        str_out=("t1",),
        notes="(value, comma-group) -> formatted number; OldSchool 239 script 5031 calls canonical 4124 with an empty stack. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 4124 here."
    ),
    "RS2_STRINGWIDTH": OpcodeDoc(
        summary="RS2 634 command 4125, stubbed to its 634 signature",
        int_in=("a1",),
        str_in=("s1",),
        int_out=("r1",),
        notes="(font, text) -> rendered width. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 4125 here."
    ),
    "RS2_FRIENDRECORD_GETTEXT_A": OpcodeDoc(
        summary="RS2 634 command 5003, stubbed to its 634 signature",
        int_in=("a1",),
        str_out=("t1",),
        notes="Friend/ignore record field by list index (s.method3985); canonical 5003.. is the chat history family. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5003 here."
    ),
    "RS2_FRIENDRECORD_GETINT_A": OpcodeDoc(
        summary="RS2 634 command 5004, stubbed to its 634 signature",
        int_in=("a1",),
        int_out=("r1",),
        notes="Friend/ignore record field by list index. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5004 here."
    ),
    "RS2_FRIENDRECORD_GETTEXT_B": OpcodeDoc(
        summary="RS2 634 command 5010, stubbed to its 634 signature",
        int_in=("a1",),
        str_out=("t1",),
        notes="Friend/ignore record field by list index. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5010 here."
    ),
    "RS2_FRIENDRECORD_GETTEXT_C": OpcodeDoc(
        summary="RS2 634 command 5011, stubbed to its 634 signature",
        int_in=("a1",),
        str_out=("t1",),
        notes="Friend/ignore record field by list index. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5011 here."
    ),
    "RS2_FRIENDRECORD_GETINT_B": OpcodeDoc(
        summary="RS2 634 command 5012, stubbed to its 634 signature",
        int_in=("a1",),
        int_out=("r1",),
        notes="Friend/ignore record field by list index. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5012 here."
    ),
    "RS2_FRIENDRECORD_GETTEXT_D": OpcodeDoc(
        summary="RS2 634 command 5019, stubbed to its 634 signature",
        int_in=("a1",),
        str_out=("t1",),
        notes="Friend/ignore record field by list index. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5019 here."
    ),
    "RS2_FRIENDRECORD_GETINT_C": OpcodeDoc(
        summary="RS2 634 command 5024, stubbed to its 634 signature",
        int_in=("a1",),
        int_out=("r1",),
        notes="Friend/ignore record field by list index. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5024 here."
    ),
    "RS2_ARRAY_GETLENGTH": OpcodeDoc(
        summary="RS2 634 command 5056, stubbed to its 634 signature",
        int_in=("a1",),
        int_out=("r1",),
        notes="Array length or 0. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5056 here."
    ),
    "RS2_KEY_ISDOWN": OpcodeDoc(
        summary="RS2 634 command 5102, stubbed to its 634 signature",
        int_out=("r1",),
        notes="Key-down test. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5102 here."
    ),
    "RS2_GETINT_A": OpcodeDoc(
        summary="RS2 634 command 5420, stubbed to its 634 signature",
        int_out=("r1",),
        notes="An int query. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5420 here."
    ),
    "RS2_CHAT_SETSCROLLBARSKIN": OpcodeDoc(
        summary="RS2 634 command 5424, stubbed to its 634 signature",
        int_in=("a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8", "a9", "a10", "a11"),
        notes="Chat scrollbar skin: four geometry values, five sprite ids the client preloads, two more. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5424 here."
    ),
    "RS2_GETINT_OF2_A": OpcodeDoc(
        summary="RS2 634 command 5428, stubbed to its 634 signature",
        int_in=("a1", "a2"),
        int_out=("r1",),
        notes="A two-int query. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5428 here."
    ),
    "RS2_CAM_FORCEANGLE": OpcodeDoc(
        summary="RS2 634 command 5504, stubbed to its 634 signature",
        int_in=("a1", "a2"),
        notes="CAM_FORCEANGLE. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5504 here."
    ),
    "RS2_CAM_GETANGLE_XA": OpcodeDoc(
        summary="RS2 634 command 5505, stubbed to its 634 signature",
        int_out=("r1",),
        notes="CAM_GETANGLE_XA. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5505 here."
    ),
    "RS2_CAM_GETANGLE_YA": OpcodeDoc(
        summary="RS2 634 command 5506, stubbed to its 634 signature",
        int_out=("r1",),
        notes="CAM_GETANGLE_YA. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5506 here."
    ),
    "RS2_CAM_ACTION_A": OpcodeDoc(
        summary="RS2 634 command 5507, stubbed to its 634 signature",
        notes="A camera command with no stack effect. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5507 here."
    ),
    "RS2_CAM_ACTION_B": OpcodeDoc(
        summary="RS2 634 command 5508, stubbed to its 634 signature",
        notes="A camera command with no stack effect. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5508 here."
    ),
    "RS2_CAM_ACTION_C": OpcodeDoc(
        summary="RS2 634 command 5509, stubbed to its 634 signature",
        notes="A camera command with no stack effect. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5509 here."
    ),
    "RS2_CAM_ACTION_D": OpcodeDoc(
        summary="RS2 634 command 5510, stubbed to its 634 signature",
        notes="A camera command with no stack effect. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5510 here."
    ),
    "RS2_GETINT_B": OpcodeDoc(
        summary="RS2 634 command 5547, stubbed to its 634 signature",
        int_out=("r1",),
        notes="An int query. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 5547 here."
    ),
    "RS2_WORLDLIST_SPECIFIC": OpcodeDoc(
        summary="RS2 634 command 6506, stubbed to its 634 signature",
        int_in=("a1",),
        int_out=("r1", "r2", "r3", "r4"),
        str_out=("t1", "t2", "t3"),
        notes="WORLDLIST_SPECIFIC(world) -> id, name, loc-id, loc-name, flags, players, activity; OldSchool 239 script 6918 stores 4 ints + 2. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 6506 here."
    ),
    "RS2_GETINT_C": OpcodeDoc(
        summary="RS2 634 command 6510, stubbed to its 634 signature",
        int_out=("r1",),
        notes="An int query. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 6510 here."
    ),
    "RS2_GETINT_D": OpcodeDoc(
        summary="RS2 634 command 6900, stubbed to its 634 signature",
        int_out=("r1",),
        notes="An int query; canonical 6900 is P_NAME. Not implemented: the stack stays balanced and every result is 0 or empty. The RS2 634 dialect maps wire 6900 here."
    ),
}
