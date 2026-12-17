-- First written by tools/gen_tob_nylo_waves.py (2026-08-17, retired) from
-- docs/minigames/theater_of_blood/sources/blert_nylocas-waves.json (and the
-- measured tiles and supports). Kept by hand.
--
-- The Nylocas solver's wave clock (ROOM_SOLVERS.md 4.3): QD.NYLO_WAVES[n] =
-- { stall, spawns = { { lane, lx, lz, big, aggro, styles = {s1, s2, s3},
-- support } } }, tiles room-local; styles are the spawn style and the two
-- flicker styles (all three alike for a nylocas that does not flicker).
QD.NYLO_WAVES = {
    [1] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NW" },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "NE" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = true, styles = { "ranged", "ranged", "ranged" }, support = nil },
    } },
    [2] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = true, styles = { "melee", "melee", "melee" }, support = nil },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "NE" },
    } },
    [3] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SE" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NE" },
    } },
    [4] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "magic", "magic", "magic" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "NW" },
    } },
    [5] = { stall = 16, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "NE" },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "SE" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SW" },
    } },
    [6] = { stall = 4, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "melee", "melee", "melee" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "NW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "NE" },
    } },
    [7] = { stall = 12, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NW" },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = true, styles = { "ranged", "ranged", "ranged" }, support = nil },
    } },
    [8] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
    } },
    [9] = { stall = 12, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = true, styles = { "ranged", "ranged", "ranged" }, support = nil },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NE" },
    } },
    [10] = { stall = 8, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = true, styles = { "ranged", "ranged", "ranged" }, support = nil },
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "NE" },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = true, styles = { "ranged", "ranged", "ranged" }, support = nil },
    } },
    [11] = { stall = 8, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "NE" },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "SW" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
    } },
    [12] = { stall = 8, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = true, styles = { "melee", "melee", "melee" }, support = nil },
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "melee", "melee", "melee" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = true, styles = { "melee", "melee", "melee" }, support = nil },
    } },
    [13] = { stall = 8, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = true, styles = { "melee", "melee", "melee" }, support = nil },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
    } },
    [14] = { stall = 8, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = true, styles = { "ranged", "ranged", "ranged" }, support = nil },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "magic", "magic", "magic" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = true, styles = { "melee", "melee", "melee" }, support = nil },
    } },
    [15] = { stall = 8, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "magic", "magic", "magic" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "melee", "melee", "melee" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = true, styles = { "ranged", "ranged", "ranged" }, support = nil },
    } },
    [16] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "magic", "melee", "ranged" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "melee", "magic", "ranged" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "ranged", "magic", "ranged" }, support = "NW" },
    } },
    [17] = { stall = 12, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "magic", "melee", "magic" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "magic", "melee", "magic" }, support = "SE" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = false, styles = { "magic", "melee", "magic" }, support = "SW" },
    } },
    [18] = { stall = 8, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "ranged", "magic", "ranged" }, support = "NW" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "ranged", "magic", "ranged" }, support = "SW" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = true, styles = { "ranged", "magic", "ranged" }, support = nil },
    } },
    [19] = { stall = 12, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = true, styles = { "magic", "melee", "magic" }, support = nil },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "magic", "melee", "magic" }, support = "SE" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = false, styles = { "magic", "melee", "magic" }, support = "NE" },
    } },
    [20] = { stall = 16, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "melee", "ranged", "melee" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = true, styles = { "magic", "ranged", "melee" }, support = nil },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = false, styles = { "melee", "ranged", "melee" }, support = "NW" },
    } },
    [21] = { stall = 8, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = false, styles = { "ranged", "melee", "ranged" }, support = "NE" },
        { lane = "E", lx = 46, lz = 24, big = false, aggro = true, styles = { "ranged", "melee", "ranged" }, support = nil },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "melee", "magic", "melee" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = true, styles = { "melee", "ranged", "melee" }, support = nil },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "magic", "ranged", "magic" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = false, styles = { "magic", "melee", "ranged" }, support = "SW" },
    } },
    [22] = { stall = 12, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = true, styles = { "magic", "ranged", "melee" }, support = nil },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "ranged", "magic", "melee" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "magic", "ranged", "melee" }, support = "SW" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = false, styles = { "melee", "ranged", "melee" }, support = "SW" },
    } },
    [23] = { stall = 8, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "magic", "ranged", "melee" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = true, styles = { "ranged", "magic", "melee" }, support = nil },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "magic", "ranged", "melee" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = false, styles = { "ranged", "magic", "ranged" }, support = "SW" },
    } },
    [24] = { stall = 8, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = true, styles = { "melee", "melee", "melee" }, support = nil },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = true, styles = { "ranged", "magic", "melee" }, support = nil },
    } },
    [25] = { stall = 8, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "magic", "melee", "magic" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "ranged", "ranged", "ranged" }, support = "SW" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = true, styles = { "melee", "melee", "melee" }, support = nil },
    } },
    [26] = { stall = 4, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "magic", "magic", "magic" }, support = "NE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "melee", "magic", "melee" }, support = "SW" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
    } },
    [27] = { stall = 8, spawns = {
        { lane = "E", lx = 45, lz = 24, big = true, aggro = false, styles = { "magic", "melee", "magic" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = true, styles = { "melee", "magic", "ranged" }, support = nil },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = false, styles = { "magic", "magic", "magic" }, support = "NW" },
    } },
    [28] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = false, styles = { "magic", "melee", "magic" }, support = "NE" },
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "ranged", "magic", "melee" }, support = "SE" },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "melee", "ranged", "melee" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "magic", "melee", "ranged" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "melee", "magic", "melee" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = true, styles = { "ranged", "melee", "magic" }, support = nil },
    } },
    [29] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = false, styles = { "magic", "ranged", "melee" }, support = "NE" },
        { lane = "E", lx = 46, lz = 24, big = false, aggro = true, styles = { "ranged", "melee", "magic" }, support = nil },
        { lane = "S", lx = 31, lz = 9, big = true, aggro = false, styles = { "melee", "melee", "melee" }, support = "SE" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = true, styles = { "melee", "ranged", "magic" }, support = nil },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = false, styles = { "ranged", "melee", "ranged" }, support = "SW" },
    } },
    [30] = { stall = 4, spawns = {
        { lane = "E", lx = 46, lz = 24, big = true, aggro = true, styles = { "magic", "magic", "magic" }, support = nil },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "melee", "ranged", "melee" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "magic", "ranged", "melee" }, support = "SW" },
        { lane = "W", lx = 17, lz = 24, big = true, aggro = false, styles = { "ranged", "melee", "ranged" }, support = "SW" },
    } },
    [31] = { stall = 0, spawns = {
        { lane = "E", lx = 46, lz = 25, big = false, aggro = false, styles = { "magic", "ranged", "magic" }, support = "NE" },
        { lane = "E", lx = 46, lz = 24, big = false, aggro = false, styles = { "ranged", "melee", "ranged" }, support = "SE" },
        { lane = "S", lx = 32, lz = 9, big = false, aggro = false, styles = { "melee", "magic", "ranged" }, support = "SE" },
        { lane = "S", lx = 31, lz = 9, big = false, aggro = false, styles = { "magic", "melee", "ranged" }, support = "SW" },
        { lane = "W", lx = 17, lz = 25, big = false, aggro = false, styles = { "melee", "ranged", "magic" }, support = "NW" },
        { lane = "W", lx = 17, lz = 24, big = false, aggro = false, styles = { "ranged", "magic", "ranged" }, support = "SW" },
    } },
}
