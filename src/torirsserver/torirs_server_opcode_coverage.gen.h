/*
 * GENERATED FILE — do not edit.
 *
 * The ServerScript opcodes this server implements, derived from the
 * `case SS_OP_*:` labels in the sources that dispatch them. Regenerate with:
 *
 *     python3 torirsserver/gen_opcode_coverage.py
 *
 * `make -C src test-torirsserver-coverage` fails when this file is stale.
 *
 * Coverage by layer:
 *     64  VM core
 *    456  host commands
 *      9  host commands (db)
 *     11  host commands (inv)
 *      8  host commands (loc)
 *      8  host commands (npc)
 *     14  host commands (obj)
 *      2  host commands (param)
 *      8  host commands (player)
 *     18  host commands (poh)
 *    598  total, of 644 declared opcodes
 */

#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_OPCODE_COVERAGE_GEN_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_OPCODE_COVERAGE_GEN_H

#include <stdint.h>

#define TORIRSSERVER_OPCODE_COVERAGE_COUNT 598
#define TORIRSSERVER_OPCODE_DECLARED_COUNT 644

/*
 * One past the highest opcode *value*, which is nothing like the number of
 * opcodes: RuneScript numbers them sparsely and the host commands start at
 * 4000, so 396 declared opcodes span values up to 10003. Anything sizing an
 * array by opcode wants this, not the count — using the count silently
 * treats every real opcode as out of range.
 */
#define TORIRSSERVER_OPCODE_VALUE_LIMIT 11392

/* Ascending, so a lookup can binary-search. */
static const uint16_t TORIRSSERVER_OPCODE_COVERAGE[TORIRSSERVER_OPCODE_COVERAGE_COUNT] = {
    0, /* SS_OP_PUSH_CONSTANT_INT (VM core) */
    1, /* SS_OP_PUSH_VARP (host commands) */
    2, /* SS_OP_POP_VARP (host commands) */
    3, /* SS_OP_PUSH_CONSTANT_STRING (VM core) */
    4, /* SS_OP_PUSH_VARN (host commands) */
    5, /* SS_OP_POP_VARN (host commands) */
    6, /* SS_OP_BRANCH (VM core) */
    7, /* SS_OP_BRANCH_NOT (VM core) */
    8, /* SS_OP_BRANCH_EQUALS (VM core) */
    9, /* SS_OP_BRANCH_LESS_THAN (VM core) */
    10, /* SS_OP_BRANCH_GREATER_THAN (VM core) */
    11, /* SS_OP_PUSH_VARS (host commands) */
    12, /* SS_OP_POP_VARS (host commands) */
    21, /* SS_OP_RETURN (VM core) */
    22, /* SS_OP_GOSUB (VM core) */
    23, /* SS_OP_JUMP (VM core) */
    24, /* SS_OP_SWITCH (VM core) */
    25, /* SS_OP_PUSH_VARBIT (host commands) */
    27, /* SS_OP_POP_VARBIT (host commands) */
    31, /* SS_OP_BRANCH_LESS_THAN_OR_EQUALS (VM core) */
    32, /* SS_OP_BRANCH_GREATER_THAN_OR_EQUALS (VM core) */
    33, /* SS_OP_PUSH_INT_LOCAL (VM core) */
    34, /* SS_OP_POP_INT_LOCAL (VM core) */
    35, /* SS_OP_PUSH_STRING_LOCAL (VM core) */
    36, /* SS_OP_POP_STRING_LOCAL (VM core) */
    37, /* SS_OP_JOIN_STRING (VM core) */
    38, /* SS_OP_POP_INT_DISCARD (VM core) */
    39, /* SS_OP_POP_STRING_DISCARD (VM core) */
    40, /* SS_OP_GOSUB_WITH_PARAMS (VM core) */
    41, /* SS_OP_JUMP_WITH_PARAMS (VM core) */
    44, /* SS_OP_DEFINE_ARRAY (VM core) */
    45, /* SS_OP_PUSH_ARRAY_INT (VM core) */
    46, /* SS_OP_POP_ARRAY_INT (VM core) */
    1000, /* SS_OP_COORDX (host commands) */
    1001, /* SS_OP_COORDY (host commands) */
    1002, /* SS_OP_COORDZ (host commands) */
    1003, /* SS_OP_DISTANCE (host commands) */
    1004, /* SS_OP_INZONE (host commands) */
    1005, /* SS_OP_LINEOFSIGHT (host commands) */
    1006, /* SS_OP_LINEOFWALK (host commands) */
    1007, /* SS_OP_MAP_BLOCKED (host commands) */
    1008, /* SS_OP_MAP_CLOCK (host commands) */
    1009, /* SS_OP_MAP_FINDSQUARE (host commands) */
    1013, /* SS_OP_MAP_LOC (host commands) */
    1014, /* SS_OP_MAP_MEMBERS (host commands) */
    1015, /* SS_OP_MAP_MULTIWAY (host commands) */
    1016, /* SS_OP_MAP_PLAYERCOUNT (host commands) */
    1017, /* SS_OP_MOVECOORD (host commands) */
    1018, /* SS_OP_PLAYERCOUNT (host commands) */
    1019, /* SS_OP_PROJANIM_MAP (host commands) */
    1021, /* SS_OP_SPOTANIM_MAP (host commands) */
    1022, /* SS_OP_WORLD_DELAY (host commands) */
    1023, /* SS_OP_MIDI_LENGTH (host commands) */
    2002, /* SS_OP_ANIM (host commands) */
    2004, /* SS_OP_BUILDAPPEARANCE (host commands) */
    2005, /* SS_OP_BUSY (host commands) */
    2006, /* SS_OP_BUSY2 (host commands) */
    2007, /* SS_OP_CAM_LOOKAT (host commands) */
    2008, /* SS_OP_CAM_MOVETO (host commands) */
    2009, /* SS_OP_CAM_RESET (host commands) */
    2010, /* SS_OP_CAM_SHAKE (host commands) */
    2011, /* SS_OP_CLEARQUEUE (host commands) */
    2012, /* SS_OP_CLEARSOFTTIMER (host commands) */
    2013, /* SS_OP_CLEARTIMER (host commands) */
    2014, /* SS_OP_COORD (host commands) */
    2015, /* SS_OP_DAMAGE (host commands) */
    2016, /* SS_OP_DISPLAYNAME (host commands) */
    2017, /* SS_OP_FACESQUARE (host commands) */
    2019, /* SS_OP_FINDUID (host commands) */
    2020, /* SS_OP_GENDER (host commands) */
    2021, /* SS_OP_GETQUEUE (host commands) */
    2022, /* SS_OP_GETTIMER (host commands) */
    2023, /* SS_OP_GETWALKTRIGGER (host commands) */
    2024, /* SS_OP_HEADICONS_GET (host commands) */
    2025, /* SS_OP_HEADICONS_SET (host commands) */
    2026, /* SS_OP_HEALENERGY (host commands) */
    2027, /* SS_OP_HINT_COORD (host commands) */
    2028, /* SS_OP_HINT_NPC (host commands) */
    2029, /* SS_OP_HINT_PL (host commands) */
    2030, /* SS_OP_HINT_STOP (host commands) */
    2031, /* SS_OP_HUNTALL (host commands) */
    2032, /* SS_OP_HUNTNEXT (host commands) */
    2033, /* SS_OP_IF_CLOSE (host commands) */
    2034, /* SS_OP_IF_OPENCHAT (host commands) */
    2035, /* SS_OP_IF_OPENMAIN_SIDE (host commands) */
    2036, /* SS_OP_IF_OPENMAIN (host commands) */
    2037, /* SS_OP_IF_OPENOVERLAY (host commands) */
    2039, /* SS_OP_IF_SETANIM (host commands) */
    2040, /* SS_OP_IF_SETCOLOUR (host commands) */
    2041, /* SS_OP_IF_SETHIDE (host commands) */
    2042, /* SS_OP_IF_SETMODEL (host commands) */
    2043, /* SS_OP_IF_SETNPCHEAD (host commands) */
    2044, /* SS_OP_IF_SETOBJECT (host commands) */
    2045, /* SS_OP_IF_SETPLAYERHEAD (host commands) */
    2046, /* SS_OP_IF_SETPOSITION (host commands) */
    2047, /* SS_OP_IF_ADDRESUMEBUTTON (host commands) */
    2048, /* SS_OP_IF_SETSCROLLPOS (host commands) */
    2051, /* SS_OP_IF_SETTEXT (host commands) */
    2052, /* SS_OP_LAST_COM (host commands) */
    2053, /* SS_OP_LAST_INT (host commands) */
    2054, /* SS_OP_LAST_ITEM (host commands) */
    2056, /* SS_OP_LAST_SLOT (host commands) */
    2057, /* SS_OP_LAST_TARGETSLOT (host commands) */
    2058, /* SS_OP_LAST_USEITEM (host commands) */
    2059, /* SS_OP_LAST_USESLOT (host commands) */
    2060, /* SS_OP_LONGQUEUE (host commands) */
    2061, /* SS_OP_LONGQUEUEVARARG (host commands) */
    2063, /* SS_OP_MES (host commands) */
    2064, /* SS_OP_MIDI_JINGLE (host commands) */
    2065, /* SS_OP_MIDI_SONG (host commands) */
    2066, /* SS_OP_MINIMAP_TOGGLE (host commands) */
    2067, /* SS_OP_NAME (host commands) */
    2068, /* SS_OP_P_ANIMPROTECT (host commands (player)) */
    2069, /* SS_OP_P_APRANGE (host commands) */
    2070, /* SS_OP_P_ARRIVEDELAY (host commands) */
    2072, /* SS_OP_P_COUNTDIALOG (host commands) */
    2073, /* SS_OP_P_DELAY (host commands) */
    2074, /* SS_OP_P_EXACTMOVE (host commands) */
    2075, /* SS_OP_P_FINDUID (host commands) */
    2076, /* SS_OP_P_LOCMERGE (host commands) */
    2077, /* SS_OP_P_LOGOUT (host commands) */
    2079, /* SS_OP_P_OPLOC (host commands (player)) */
    2080, /* SS_OP_P_OPNPC (host commands) */
    2081, /* SS_OP_P_OPNPCT (host commands) */
    2082, /* SS_OP_P_OPOBJ (host commands (player)) */
    2083, /* SS_OP_P_OPPLAYER (host commands (player)) */
    2085, /* SS_OP_P_PAUSEBUTTON (host commands) */
    2086, /* SS_OP_P_PREVENTLOGOUT (host commands) */
    2088, /* SS_OP_P_TEMPRUN (host commands (player)) */
    2089, /* SS_OP_P_STOPACTION (host commands) */
    2090, /* SS_OP_P_TELEJUMP (host commands) */
    2091, /* SS_OP_P_TELEPORT (host commands) */
    2092, /* SS_OP_P_TRANSMOGRIFY (host commands) */
    2093, /* SS_OP_P_WALK (host commands) */
    2095, /* SS_OP_PROJANIM_PL (host commands) */
    2096, /* SS_OP_QUEUE (host commands) */
    2097, /* SS_OP_QUEUEVARARG (host commands) */
    2098, /* SS_OP_READYANIM (host commands) */
    2099, /* SS_OP_RUNANIM (host commands) */
    2100, /* SS_OP_RUNENERGY (host commands) */
    2101, /* SS_OP_SAY (host commands) */
    2102, /* SS_OP_SESSION_LOG (host commands) */
    2103, /* SS_OP_SET_PLAYER_OP (host commands) */
    2104, /* SS_OP_SETGENDER (host commands) */
    2105, /* SS_OP_SETIDKIT (host commands) */
    2107, /* SS_OP_SETIDKCOLOUR (host commands) */
    2108, /* SS_OP_SETTIMER (host commands) */
    2109, /* SS_OP_SOFTTIMER (host commands) */
    2110, /* SS_OP_SOUND_SYNTH (host commands) */
    2111, /* SS_OP_SPOTANIM_PL (host commands) */
    2112, /* SS_OP_STAFFMODLEVEL (host commands) */
    2113, /* SS_OP_STAT_ADD (host commands) */
    2114, /* SS_OP_STAT_ADVANCE (host commands) */
    2115, /* SS_OP_STAT_BASE (host commands) */
    2116, /* SS_OP_STAT_BOOST (host commands) */
    2117, /* SS_OP_STAT_DRAIN (host commands) */
    2118, /* SS_OP_STAT_HEAL (host commands) */
    2119, /* SS_OP_STAT_RANDOM (host commands) */
    2120, /* SS_OP_STAT_SUB (host commands) */
    2121, /* SS_OP_STAT_TOTAL (host commands) */
    2122, /* SS_OP_STAT (host commands) */
    2123, /* SS_OP_STRONGQUEUE (host commands) */
    2124, /* SS_OP_STRONGQUEUEVARARG (host commands) */
    2125, /* SS_OP_TURNANIM (host commands) */
    2129, /* SS_OP_UID (host commands) */
    2130, /* SS_OP_WALKANIM_B (host commands) */
    2131, /* SS_OP_WALKANIM_L (host commands) */
    2132, /* SS_OP_WALKANIM_R (host commands) */
    2133, /* SS_OP_WALKANIM (host commands) */
    2134, /* SS_OP_WALKTRIGGER (host commands) */
    2135, /* SS_OP_WEAKQUEUE (host commands) */
    2136, /* SS_OP_WEAKQUEUEVARARG (host commands) */
    2138, /* SS_OP_WEIGHT (host commands) */
    2500, /* SS_OP_NPC_ADD (host commands) */
    2501, /* SS_OP_NPC_ANIM (host commands) */
    2502, /* SS_OP_NPC_ARRIVEDELAY (host commands) */
    2503, /* SS_OP_NPC_ATTACKRANGE (host commands) */
    2504, /* SS_OP_NPC_BASESTAT (host commands) */
    2505, /* SS_OP_NPC_CATEGORY (host commands (npc)) */
    2506, /* SS_OP_NPC_CHANGETYPE_KEEPALL (host commands) */
    2507, /* SS_OP_NPC_CHANGETYPE (host commands) */
    2508, /* SS_OP_NPC_COORD (host commands) */
    2509, /* SS_OP_NPC_DAMAGE (host commands) */
    2510, /* SS_OP_NPC_DEL (host commands) */
    2511, /* SS_OP_NPC_DELAY (host commands) */
    2512, /* SS_OP_NPC_FACESQUARE (host commands) */
    2513, /* SS_OP_NPC_FIND (host commands) */
    2514, /* SS_OP_NPC_FINDALL (host commands) */
    2515, /* SS_OP_NPC_FINDALLANY (host commands) */
    2516, /* SS_OP_NPC_FINDALLZONE (host commands (npc)) */
    2517, /* SS_OP_NPC_FINDCAT (host commands (npc)) */
    2518, /* SS_OP_NPC_FINDEXACT (host commands) */
    2519, /* SS_OP_NPC_FINDHERO (host commands) */
    2520, /* SS_OP_NPC_FINDNEXT (host commands) */
    2521, /* SS_OP_NPC_FINDUID (host commands) */
    2522, /* SS_OP_NPC_GETMODE (host commands) */
    2523, /* SS_OP_NPC_HASOP (host commands (npc)) */
    2525, /* SS_OP_NPC_HUNT (host commands (npc)) */
    2526, /* SS_OP_NPC_HUNTALL (host commands (npc)) */
    2529, /* SS_OP_NPC_NAME (host commands) */
    2530, /* SS_OP_NPC_PARAM (host commands (npc)) */
    2531, /* SS_OP_NPC_QUEUE (host commands) */
    2532, /* SS_OP_NPC_RANGE (host commands) */
    2533, /* SS_OP_NPC_SAY (host commands) */
    2535, /* SS_OP_NPC_SETHUNTMODE (host commands) */
    2536, /* SS_OP_NPC_SETMODE (host commands) */
    2537, /* SS_OP_NPC_SETTIMER (host commands) */
    2538, /* SS_OP_NPC_STAT (host commands) */
    2539, /* SS_OP_NPC_STATADD (host commands) */
    2540, /* SS_OP_NPC_STATHEAL (host commands) */
    2541, /* SS_OP_NPC_STATSUB (host commands) */
    2542, /* SS_OP_NPC_TELE (host commands) */
    2543, /* SS_OP_NPC_TYPE (host commands) */
    2544, /* SS_OP_NPC_UID (host commands) */
    2545, /* SS_OP_NPC_WALK (host commands) */
    2547, /* SS_OP_PROJANIM_NPC (host commands) */
    2548, /* SS_OP_SPOTANIM_NPC (host commands) */
    3000, /* SS_OP_LOC_ADD (host commands) */
    3001, /* SS_OP_LOC_ANGLE (host commands) */
    3002, /* SS_OP_LOC_ANIM (host commands) */
    3003, /* SS_OP_LOC_CATEGORY (host commands (loc)) */
    3004, /* SS_OP_LOC_CHANGE (host commands) */
    3005, /* SS_OP_LOC_COORD (host commands) */
    3006, /* SS_OP_LOC_DEL (host commands) */
    3007, /* SS_OP_LOC_FIND (host commands) */
    3008, /* SS_OP_LOC_FINDALLZONE (host commands) */
    3009, /* SS_OP_LOC_FINDNEXT (host commands) */
    3010, /* SS_OP_LOC_NAME (host commands (loc)) */
    3011, /* SS_OP_LOC_PARAM (host commands (loc)) */
    3012, /* SS_OP_LOC_SHAPE (host commands) */
    3013, /* SS_OP_LOC_TYPE (host commands) */
    3500, /* SS_OP_OBJ_ADD (host commands) */
    3501, /* SS_OP_OBJ_ADDALL (host commands (obj)) */
    3502, /* SS_OP_OBJ_COORD (host commands (obj)) */
    3503, /* SS_OP_OBJ_COUNT (host commands (obj)) */
    3504, /* SS_OP_OBJ_DEL (host commands (obj)) */
    3505, /* SS_OP_OBJ_FIND (host commands (obj)) */
    3508, /* SS_OP_OBJ_NAME (host commands) */
    3510, /* SS_OP_OBJ_TAKEITEM (host commands (obj)) */
    3511, /* SS_OP_OBJ_TYPE (host commands (obj)) */
    4000, /* SS_OP_NC_CATEGORY (host commands (npc)) */
    4001, /* SS_OP_NC_DEBUGNAME (host commands) */
    4003, /* SS_OP_NC_NAME (host commands) */
    4004, /* SS_OP_NC_OP (host commands) */
    4005, /* SS_OP_NC_PARAM (host commands) */
    4006, /* SS_OP_NC_SIZE (host commands) */
    4007, /* SS_OP_NC_VISLEVEL (host commands) */
    4100, /* SS_OP_LC_CATEGORY (host commands (loc)) */
    4101, /* SS_OP_LC_DEBUGNAME (host commands (loc)) */
    4103, /* SS_OP_LC_LENGTH (host commands (loc)) */
    4104, /* SS_OP_LC_NAME (host commands (loc)) */
    4106, /* SS_OP_LC_PARAM (host commands (param)) */
    4107, /* SS_OP_LC_WIDTH (host commands (loc)) */
    4200, /* SS_OP_OC_CATEGORY (host commands) */
    4201, /* SS_OP_OC_CERT (host commands) */
    4202, /* SS_OP_OC_COST (host commands (obj)) */
    4203, /* SS_OP_OC_DEBUGNAME (host commands) */
    4204, /* SS_OP_OC_DESC (host commands) */
    4206, /* SS_OP_OC_MEMBERS (host commands (obj)) */
    4207, /* SS_OP_OC_NAME (host commands) */
    4209, /* SS_OP_OC_PARAM (host commands) */
    4210, /* SS_OP_OC_STACKABLE (host commands) */
    4211, /* SS_OP_OC_TRADEABLE (host commands (obj)) */
    4212, /* SS_OP_OC_UNCERT (host commands) */
    4213, /* SS_OP_OC_WEARPOS (host commands (obj)) */
    4214, /* SS_OP_OC_WEARPOS2 (host commands (obj)) */
    4215, /* SS_OP_OC_WEARPOS3 (host commands (obj)) */
    4301, /* SS_OP_BOTH_MOVEINV (host commands (inv)) */
    4302, /* SS_OP_INV_ADD (host commands) */
    4303, /* SS_OP_INV_ALLSTOCK (host commands (inv)) */
    4304, /* SS_OP_INV_CHANGESLOT (host commands (inv)) */
    4305, /* SS_OP_INV_CLEAR (host commands) */
    4306, /* SS_OP_INV_DEBUGNAME (host commands) */
    4307, /* SS_OP_INV_DEL (host commands) */
    4308, /* SS_OP_INV_DELSLOT (host commands) */
    4309, /* SS_OP_INV_DROPALL (host commands (inv)) */
    4310, /* SS_OP_INV_DROPITEM_DELAYED (host commands (inv)) */
    4311, /* SS_OP_INV_DROPITEM (host commands) */
    4312, /* SS_OP_INV_DROPSLOT (host commands (inv)) */
    4313, /* SS_OP_INV_FREESPACE (host commands) */
    4314, /* SS_OP_INV_GETNUM (host commands) */
    4315, /* SS_OP_INV_GETOBJ (host commands) */
    4316, /* SS_OP_INV_ITEMSPACE (host commands) */
    4317, /* SS_OP_INV_ITEMSPACE2 (host commands) */
    4318, /* SS_OP_INV_MOVEFROMSLOT (host commands (inv)) */
    4319, /* SS_OP_INV_MOVEITEM_CERT (host commands (inv)) */
    4320, /* SS_OP_INV_MOVEITEM_UNCERT (host commands (inv)) */
    4321, /* SS_OP_INV_MOVEITEM (host commands (inv)) */
    4322, /* SS_OP_INV_MOVETOSLOT (host commands) */
    4323, /* SS_OP_INV_SETSLOT (host commands) */
    4324, /* SS_OP_INV_SIZE (host commands) */
    4325, /* SS_OP_INV_STOCKBASE (host commands (inv)) */
    4326, /* SS_OP_INV_STOPTRANSMIT (host commands) */
    4327, /* SS_OP_INV_TOTAL (host commands) */
    4328, /* SS_OP_INV_TOTALCAT (host commands) */
    4331, /* SS_OP_INV_TRANSMIT (host commands) */
    4332, /* SS_OP_INVOTHER_TRANSMIT (host commands) */
    4400, /* SS_OP_ENUM (host commands) */
    4401, /* SS_OP_ENUM_GETOUTPUTCOUNT (host commands) */
    4500, /* SS_OP_APPEND_NUM (VM core) */
    4501, /* SS_OP_APPEND (VM core) */
    4502, /* SS_OP_APPEND_SIGNNUM (VM core) */
    4503, /* SS_OP_LOWERCASE (VM core) */
    4504, /* SS_OP_TEXT_GENDER (host commands) */
    4505, /* SS_OP_TOSTRING (VM core) */
    4506, /* SS_OP_COMPARE (VM core) */
    4507, /* SS_OP_TEXT_SWITCH (VM core) */
    4508, /* SS_OP_APPEND_CHAR (VM core) */
    4509, /* SS_OP_STRING_LENGTH (VM core) */
    4510, /* SS_OP_SUBSTRING (VM core) */
    4511, /* SS_OP_STRING_INDEXOF_CHAR (VM core) */
    4512, /* SS_OP_STRING_INDEXOF_STRING (VM core) */
    4513, /* SS_OP_SPLIT_GET (host commands) */
    4514, /* SS_OP_SPLIT_GETANIM (host commands) */
    4515, /* SS_OP_SPLIT_INIT (host commands) */
    4516, /* SS_OP_SPLIT_LINECOUNT (host commands) */
    4517, /* SS_OP_SPLIT_PAGECOUNT (host commands) */
    4600, /* SS_OP_ADD (VM core) */
    4601, /* SS_OP_SUB (VM core) */
    4602, /* SS_OP_MULTIPLY (VM core) */
    4603, /* SS_OP_DIVIDE (VM core) */
    4604, /* SS_OP_RANDOM (VM core) */
    4605, /* SS_OP_RANDOMINC (VM core) */
    4606, /* SS_OP_INTERPOLATE (VM core) */
    4607, /* SS_OP_ADDPERCENT (VM core) */
    4608, /* SS_OP_SETBIT (VM core) */
    4609, /* SS_OP_CLEARBIT (VM core) */
    4610, /* SS_OP_TESTBIT (VM core) */
    4611, /* SS_OP_MODULO (VM core) */
    4612, /* SS_OP_POW (VM core) */
    4613, /* SS_OP_INVPOW (VM core) */
    4614, /* SS_OP_AND (VM core) */
    4615, /* SS_OP_OR (VM core) */
    4616, /* SS_OP_MIN (VM core) */
    4617, /* SS_OP_MAX (VM core) */
    4618, /* SS_OP_SCALE (VM core) */
    4619, /* SS_OP_BITCOUNT (VM core) */
    4620, /* SS_OP_TOGGLEBIT (VM core) */
    4621, /* SS_OP_SETBIT_RANGE (VM core) */
    4622, /* SS_OP_CLEARBIT_RANGE (VM core) */
    4623, /* SS_OP_GETBIT_RANGE (VM core) */
    4624, /* SS_OP_SETBIT_RANGE_TOINT (VM core) */
    4627, /* SS_OP_ATAN2_DEG (VM core) */
    4628, /* SS_OP_ABS (VM core) */
    4629, /* SS_OP_DATE_MINUTES (host commands) */
    4630, /* SS_OP_DATE_RUNEDAY (host commands) */
    4700, /* SS_OP_STRUCT_PARAM (host commands (param)) */
    7500, /* SS_OP_DB_FIND_WITH_COUNT (host commands (db)) */
    7501, /* SS_OP_DB_FINDNEXT (host commands (db)) */
    7502, /* SS_OP_DB_GETFIELD (host commands (db)) */
    7503, /* SS_OP_DB_GETFIELDCOUNT (host commands (db)) */
    7504, /* SS_OP_DB_LISTALL_WITH_COUNT (host commands (db)) */
    7505, /* SS_OP_DB_GETROWTABLE (host commands (db)) */
    7506, /* SS_OP_DB_FINDBYINDEX (host commands (db)) */
    7508, /* SS_OP_DB_FIND (host commands (db)) */
    7510, /* SS_OP_DB_LISTALL (host commands (db)) */
    10000, /* SS_OP_CONSOLE (host commands) */
    10001, /* SS_OP_ERROR (host commands) */
    11000, /* SS_OP_IF_SETEVENTS (host commands) */
    11001, /* SS_OP_IF_OPENSUB (host commands) */
    11002, /* SS_OP_RUNCLIENTSCRIPT_SS (host commands) */
    11003, /* SS_OP_RUNCLIENTSCRIPTVARARG (host commands) */
    11004, /* SS_OP_P_COUNTDIALOG_NOPROMPT (host commands) */
    11005, /* SS_OP_IF_CLOSESUB (host commands) */
    11006, /* SS_OP_IF_OPENTOP (host commands) */
    11007, /* SS_OP_IF_MOVESUB (host commands) */
    11008, /* SS_OP_IF_GETMAIN (host commands) */
    11009, /* SS_OP_MAP_INSTANCE_ALLOC (host commands) */
    11010, /* SS_OP_MAP_INSTANCE_SETCHUNK (host commands) */
    11011, /* SS_OP_MAP_INSTANCE_BUILD (host commands) */
    11012, /* SS_OP_MAP_INSTANCE_COORD (host commands) */
    11013, /* SS_OP_MAP_INSTANCE_FREE (host commands) */
    11014, /* SS_OP_MAP_INSTANCE_FIND (host commands) */
    11015, /* SS_OP_NPC_SETRESPAWN (host commands) */
    11016, /* SS_OP_INV_SETVAR (host commands) */
    11017, /* SS_OP_INV_GETVAR (host commands) */
    11018, /* SS_OP_NPC_FREEZE (host commands) */
    11019, /* SS_OP_NPC_FROZEN (host commands) */
    11020, /* SS_OP_OC_PLACEHOLDER (host commands) */
    11021, /* SS_OP_OC_UNPLACEHOLDER (host commands) */
    11022, /* SS_OP_NPC_SETOWNER (host commands) */
    11023, /* SS_OP_NPC_OWNER (host commands) */
    11024, /* SS_OP_NPC_FINDOWNED (host commands) */
    11025, /* SS_OP_NPC_VAR_GET (host commands) */
    11026, /* SS_OP_NPC_VAR_SET (host commands) */
    11027, /* SS_OP_PLAYER_LOCK (host commands) */
    11028, /* SS_OP_PLAYER_UNLOCK (host commands) */
    11029, /* SS_OP_WALKSTEP_COORD (host commands) */
    11030, /* SS_OP_NPC_FINDCOMBAT (host commands) */
    11031, /* SS_OP_NPC_FINDOWNED2 (host commands) */
    11032, /* SS_OP_OBJ_ADD_PRIVATE (host commands) */
    11033, /* SS_OP_NPC_POISON (host commands) */
    11034, /* SS_OP_NPC_ATTACKNPC (host commands) */
    11035, /* SS_OP_NPC_ATTACKPLAYER (host commands) */
    11036, /* SS_OP_NPC_HASTARGET (host commands) */
    11037, /* SS_OP_NPC_ATTACKDELAY (host commands) */
    11038, /* SS_OP_AMBIENTSOUND (host commands) */
    11039, /* SS_OP_LAST_SUBOP (host commands) */
    11040, /* SS_OP_NPC_COMBATPLAYER (host commands) */
    11041, /* SS_OP_COMBAT_ASSIST_SINGLES (host commands) */
    11042, /* SS_OP_NPC_SETFOLLOWER (host commands) */
    11043, /* SS_OP_NPC_FINDFOLLOWER (host commands) */
    11044, /* SS_OP_TRIGGER_DECLINE (host commands) */
    11045, /* SS_OP_NPC_FACING_COORD (host commands) */
    11046, /* SS_OP_POH_STATE_RESET (host commands (poh)) */
    11047, /* SS_OP_POH_STATE_GET (host commands (poh)) */
    11048, /* SS_OP_POH_STATE_SET (host commands (poh)) */
    11049, /* SS_OP_POH_ROOM_ADD (host commands (poh)) */
    11050, /* SS_OP_POH_ROOM_COUNT (host commands (poh)) */
    11051, /* SS_OP_POH_ROOM_GET (host commands (poh)) */
    11052, /* SS_OP_POH_DECOR_SET (host commands (poh)) */
    11053, /* SS_OP_POH_DECOR_GET (host commands (poh)) */
    11054, /* SS_OP_POH_STATE_COMMIT (host commands (poh)) */
    11055, /* SS_OP_POH_ROOM_SET (host commands (poh)) */
    11056, /* SS_OP_POH_ROOM_REMOVE (host commands (poh)) */
    11057, /* SS_OP_LOC_ADD_OP (host commands) */
    11058, /* SS_OP_REMOTE_VIEW_START (host commands (player)) */
    11059, /* SS_OP_REMOTE_VIEW_END (host commands (player)) */
    11060, /* SS_OP_STAT_XP (host commands) */
    11061, /* SS_OP_HITMARK (host commands) */
    11062, /* SS_OP_MAP_INSTANCE_OWNER (host commands) */
    11063, /* SS_OP_NPC_RESPAWN_REMAINING (host commands) */
    11064, /* SS_OP_MAP_INSTANCE_FLAG_GET (host commands) */
    11065, /* SS_OP_MAP_INSTANCE_FLAG_SET (host commands) */
    11066, /* SS_OP_LAST_STEP_COORD (host commands) */
    11067, /* SS_OP_MAP_INSTANCE_VAR_GET (host commands) */
    11068, /* SS_OP_MAP_INSTANCE_VAR_SET (host commands) */
    11069, /* SS_OP_P_NAMEDIALOG (host commands) */
    11070, /* SS_OP_LAST_STRING (host commands) */
    11071, /* SS_OP_P_FINDMUTUALFRIEND (host commands) */
    11072, /* SS_OP_INV_TRANSMIT_FROM (host commands) */
    11073, /* SS_OP_P_FINDVISIBLEPLAYER (host commands) */
    11074, /* SS_OP_P_ISFRIEND (host commands) */
    11075, /* SS_OP_MAP_INSTANCE_FIND_OWNER (host commands) */
    11076, /* SS_OP_MAP_INSTANCE_PLAYERCOUNT (host commands) */
    11077, /* SS_OP_P_OVERHIT (host commands) */
    11078, /* SS_OP_NPC_SETMOVESPEED (host commands) */
    11079, /* SS_OP_MAP_INSTANCE_FINDFLAG (host commands) */
    11080, /* SS_OP_NPC_HITMARK (host commands) */
    11081, /* SS_OP_P_STUN (host commands) */
    11082, /* SS_OP_P_STUNNED (host commands) */
    11083, /* SS_OP_MAP_CANSTEP (host commands) */
    11084, /* SS_OP_MAP_INSTANCE_SETLINGER (host commands) */
    11085, /* SS_OP_MAP_INSTANCE_LINGER (host commands) */
    11086, /* SS_OP_MAP_INSTANCE_SETLINGERGROUP (host commands) */
    11087, /* SS_OP_NPC_SETMAXHP (host commands) */
    11088, /* SS_OP_VESSEL_SPAWN (host commands) */
    11089, /* SS_OP_VESSEL_SETTARGET (host commands) */
    11090, /* SS_OP_VESSEL_SETHEADING (host commands) */
    11091, /* SS_OP_VESSEL_SETSPEED (host commands) */
    11092, /* SS_OP_VESSEL_POS (host commands) */
    11093, /* SS_OP_VESSEL_FREE (host commands) */
    11094, /* SS_OP_VESSEL_HERE (host commands) */
    11095, /* SS_OP_VESSEL_SAILS (host commands) */
    11096, /* SS_OP_VESSEL_HELM (host commands) */
    11097, /* SS_OP_VESSEL_NEAREST (host commands) */
    11098, /* SS_OP_VESSEL_BOARD (host commands) */
    11099, /* SS_OP_VESSEL_DISEMBARK (host commands) */
    11100, /* SS_OP_VESSEL_HP (host commands) */
    11101, /* SS_OP_VESSEL_DAMAGE (host commands) */
    11102, /* SS_OP_VESSEL_FACILITY (host commands) */
    11103, /* SS_OP_VESSEL_CONTROL (host commands) */
    11104, /* SS_OP_VESSEL_CARGO (host commands) */
    11105, /* SS_OP_VESSEL_CARGO_TRANSFER (host commands) */
    11106, /* SS_OP_VESSEL_FURNISH (host commands) */
    11107, /* SS_OP_VESSEL_INFO (host commands) */
    11108, /* SS_OP_VESSEL_GETFACILITY (host commands) */
    11109, /* SS_OP_VESSEL_STAT (host commands) */
    11110, /* SS_OP_VESSEL_OWNED (host commands) */
    11111, /* SS_OP_VESSEL_RECOVER (host commands) */
    11112, /* SS_OP_VESSEL_SLOT (host commands) */
    11113, /* SS_OP_VESSEL_PROJECT (host commands) */
    11114, /* SS_OP_IF_SETANGLE (host commands) */
    11115, /* SS_OP_IF_SETROTATESPEED (host commands) */
    11116, /* SS_OP_LAST_TRIGGER_INT (host commands) */
    11117, /* SS_OP_NPC_SETHEADBARRESERVE (host commands) */
    11118, /* SS_OP_NPC_HUDBAR_CHECK (host commands) */
    11119, /* SS_OP_NPC_DIE (host commands) */
    11120, /* SS_OP_NPC_MAXHIT_ROLLED (host commands) */
    11121, /* SS_OP_POH_BOARD_ADD (host commands (poh)) */
    11122, /* SS_OP_POH_BOARD_REMOVE (host commands (poh)) */
    11123, /* SS_OP_POH_BOARD_COUNT (host commands (poh)) */
    11124, /* SS_OP_POH_BOARD_GET (host commands (poh)) */
    11125, /* SS_OP_POH_BOARD_NAME (host commands (poh)) */
    11126, /* SS_OP_POH_VISIT_LAST_SET (host commands (poh)) */
    11127, /* SS_OP_POH_VISIT_LAST_GET (host commands (poh)) */
    11128, /* SS_OP_P_NAMEDIALOG_WAIT (host commands) */
    11129, /* SS_OP_VESSEL_BERTH (host commands) */
    11130, /* SS_OP_OBJ_IRONMAN_BLOCKED (host commands (obj)) */
    11131, /* SS_OP_NPC_DEFEND (host commands) */
    11132, /* SS_OP_SOUND_AREA (host commands) */
    11133, /* SS_OP_MIDI_HOLD (host commands) */
    11134, /* SS_OP_SPOTANIM_NPC_SLOT (host commands) */
    11135, /* SS_OP_NPC_HEADICON (host commands) */
    11136, /* SS_OP_NPC_BODYMODEL (host commands) */
    11137, /* SS_OP_MIDI_SONG_HERE (host commands) */
    11138, /* SS_OP_WORLD_EVENT (host commands) */
    11139, /* SS_OP_WORLD_EVENT_SET (host commands) */
    11140, /* SS_OP_NPC_SETOPS (host commands) */
    11141, /* SS_OP_MES_SPAM (host commands) */
    11142, /* SS_OP_MIDI_SONG_ENVELOPE (host commands) */
    11143, /* SS_OP_NPC_SETDEATHTYPE (host commands) */
    11144, /* SS_OP_NPC_SETDEATHANIMNOW (host commands) */
    11145, /* SS_OP_NPC_EXACTMOVE (host commands) */
    11146, /* SS_OP_NPC_HEADBAR_FROM (host commands) */
    11147, /* SS_OP_HPBAR_HUD_NPC (host commands) */
    11150, /* SS_OP_HIDENPCOPS (host commands) */
    11151, /* SS_OP_HIDELOCOPS (host commands) */
    11152, /* SS_OP_HIDEOBJOPS (host commands) */
    11153, /* SS_OP_NPC_APPROACH (host commands) */
    11154, /* SS_OP_SOUND_AREA_SIZE (host commands) */
    11155, /* SS_OP_NPC_PROJANIM_PL (host commands) */
    11156, /* SS_OP_NPC_PROJANIM_NPC (host commands) */
    11157, /* SS_OP_NPC_PROJANIM_MAP (host commands) */
    11158, /* SS_OP_SPOTANIM_MAP_SPECIFIC (host commands) */
    11159, /* SS_OP_P_TINT (host commands) */
    11160, /* SS_OP_LOC_ADD_REVERT (host commands) */
    11161, /* SS_OP_NPC_ROUTEAPPROACH (host commands) */
    11162, /* SS_OP_NPC_TINT (host commands) */
    11170, /* SS_OP_HITMARK_BAR (host commands) */
    11171, /* SS_OP_NPC_FACEDIR (host commands) */
    11172, /* SS_OP_NPC_SETBLOCKWALK (host commands) */
    11180, /* SS_OP_NPC_SETBASESTAT (host commands) */
    11200, /* SS_OP_NPC_VENOM (host commands) */
    11210, /* SS_OP_SPOTANIM_PL_SLOT (host commands) */
    11220, /* SS_OP_CAM_MOVETO_CYCLES (host commands) */
    11221, /* SS_OP_CAM_ROTATETO_COORDINATE (host commands) */
    11222, /* SS_OP_MES_TYPED (host commands) */
    11223, /* SS_OP_P_RUNBLOCK (host commands (player)) */
    11224, /* SS_OP_LOC_ADD_OPFLAGS (host commands) */
    11225, /* SS_OP_NPC_TRANSPARENCY (host commands) */
    11226, /* SS_OP_NPC_HEADBAR_TIMED (host commands) */
    11227, /* SS_OP_NPC_FACEANGLE (host commands) */
    11228, /* SS_OP_NPC_FACERESET (host commands) */
    11229, /* SS_OP_NPC_SETLEVEL (host commands) */
    11230, /* SS_OP_NPC_FACEWALKTYPE (host commands) */
    11231, /* SS_OP_NPC_FACESQUAREINSTANT (host commands) */
    11232, /* SS_OP_NPC_FACENPC (host commands) */
    11233, /* SS_OP_NPC_FACEPLAYER (host commands) */
    11234, /* SS_OP_NPC_FACEPLAYERINSTANT (host commands) */
    11235, /* SS_OP_P_DODGEWINDOW (host commands) */
    11236, /* SS_OP_SPOTANIM_NPC_SLOT_LOOP (host commands) */
    11250, /* SS_OP_NPC_BIND (host commands) */
    11260, /* SS_OP_NPC_BASREADY (host commands) */
    11261, /* SS_OP_NPC_BASRESET (host commands) */
    11262, /* SS_OP_NPC_SCRIPTEDPROJ_PL (host commands) */
    11263, /* SS_OP_NPC_TELEJUMP (host commands) */
    11264, /* SS_OP_NPC_BASTURN (host commands) */
    11265, /* SS_OP_NPC_TELESLIDE (host commands) */
    11266, /* SS_OP_NPC_BASWALK (host commands) */
    11267, /* SS_OP_NPC_BODYHIDE (host commands) */
    11280, /* SS_OP_P_FACEANGLE (host commands) */
    11281, /* SS_OP_P_TRANSPARENCY (host commands) */
    11282, /* SS_OP_P_DODGEZONE (host commands) */
    11283, /* SS_OP_P_DODGETICK (host commands) */
    11284, /* SS_OP_SOUND_AREA_LOOPS (host commands) */
    11285, /* SS_OP_CAM_UNLOCK (host commands) */
    11286, /* SS_OP_NPC_APPROACHED (host commands) */
    11287, /* SS_OP_PROJANIM_MAP_RAW (host commands) */
    11288, /* SS_OP_PROJANIM_PL_RAW (host commands) */
    11289, /* SS_OP_PROJANIM_NPC_RAW (host commands) */
    11290, /* SS_OP_P_HEADBAR_CLEAR (host commands) */
    11291, /* SS_OP_NPC_SETPASSTHRU (host commands) */
    11292, /* SS_OP_ADVENTURE_LOG (host commands) */
    11293, /* SS_OP_DISPLAYNAME_CHECK (host commands) */
    11294, /* SS_OP_DISPLAYNAME_SET (host commands) */
    11295, /* SS_OP_WORLDMAP_OPEN (host commands) */
    11320, /* SS_OP_MAP_INSTANCE_SPAWNNPCS (host commands) */
    11321, /* SS_OP_STOCKMARKET_SLOT (host commands) */
    11322, /* SS_OP_GE_OFFER_PLACE (host commands) */
    11323, /* SS_OP_GE_OFFER_ABORT (host commands) */
    11324, /* SS_OP_GE_OFFER_GET (host commands) */
    11325, /* SS_OP_GE_OFFER_COLLECT (host commands) */
    11326, /* SS_OP_SEND_VARP_LONG (host commands) */
    11327, /* SS_OP_P_ORIENTATION (host commands) */
    11360, /* SS_OP_FRIENDCHAT_PREFIX (host commands) */
    11361, /* SS_OP_FRIENDCHAT_ENABLED (host commands) */
    11362, /* SS_OP_FRIENDCHAT_ENTERRANK (host commands) */
    11363, /* SS_OP_FRIENDCHAT_TALKRANK (host commands) */
    11364, /* SS_OP_FRIENDCHAT_KICKRANK (host commands) */
    11365, /* SS_OP_FRIENDCHAT_SETENTERRANK (host commands) */
    11366, /* SS_OP_FRIENDCHAT_SETTALKRANK (host commands) */
    11367, /* SS_OP_FRIENDCHAT_SETKICKRANK (host commands) */
    11368, /* SS_OP_FRIENDCHAT_SETPREFIX (host commands) */
    11369, /* SS_OP_FRIENDCHAT_DISABLE (host commands) */
    11370, /* SS_OP_FRIENDCHAT_REJOINNAME (host commands) */
    11371, /* SS_OP_FRIENDCHAT_CURRENT (host commands) */
    11372, /* SS_OP_P_FACERESET (host commands) */
    11373, /* SS_OP_IF_RESUMEBUTTON (host commands) */
    11374, /* SS_OP_NPC_FREEZE_IMMUNE (host commands) */
    11375, /* SS_OP_LOC_LIFETIME (host commands) */
    11376, /* SS_OP_LOC_SETLIFETIME (host commands) */
    11377, /* SS_OP_VESSEL_RESTORE_OWNED (host commands) */
    11378, /* SS_OP_PLAYER_ACTIVE (host commands) */
    11379, /* SS_OP_REPORT_READY (host commands) */
    11380, /* SS_OP_REPORT_SENT (host commands) */
    11390, /* SS_OP_MES_FROM (host commands) */
    11391, /* SS_OP_RUNCLIENTSCRIPT_LONGVARARG (host commands) */
};

#endif
