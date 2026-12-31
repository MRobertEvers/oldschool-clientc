#!/usr/bin/env python3
"""The local RSProx index server (rsprox-index, ~/Documents/git_repos/rsprox-index):
find recordings by content, and turn one into a transcript in one step.

    python3 tools/rsprox/rsprox_index.py stats
    python3 tools/rsprox/rsprox_index.py latest [N]                 # newest uploads (the owner's own recordings)
    python3 tools/rsprox/rsprox_index.py search npc 7569 [seq 8056 ...] [--any] [--sort NEWEST]
    python3 tools/rsprox/rsprox_index.py counts <idx> [npc|seq|...]  # one session's index rows
    python3 tools/rsprox/rsprox_index.py get <idx|net:N> ... [--all-players] [--raw] [--bas] [--force]

`get` prints the transcript path of each session, downloading the recording from
the server and transcribing it on first use. Transcripts are kept for every later
session in ~/.rsprox-index-cache/<variant>/.rsprox/binary/archive/idx<idx>.txt.

IDS. The index numbers its sessions itself. A session imported from the public
archive has `source` "rsprox.net:<N>", and N is NOT its index id (index 819 is
rsprox.net 820). The docs cite rsprox.net ids; `net:820` names one that way.
Files are named idx<idx> because the shared ~/.rsprox/binary/archive/<N>.txt
uses rsprox.net numbering: archive/4288.txt is a rev-239 public recording,
index 4288 the owner's rev-241 Tutorial Island.

VARIANTS (each its own RSProx home, so the shared transcripts are untouched):
    (none)         as ~/.rsprox/settings: the recorder only, instance tiles translated to the template
    --all-players  every player's movement, seqs and graphics (party rules)
    --raw          TRANSLATE_INSTANCED_COORDS=false: raw instance tiles, one frame for raider and npc
                   (anything measured between a player and an npc in a turned room)
    --bas          the player's base animation set, worn equipment and overhead/skull icons (filtered out by default)

SERVER: $RSPROX_INDEX_URL, default http://127.0.0.1:8370 (from another machine on
the LAN: http://192.168.1.148:8370). From anywhere: https://rsprox.mrobertevers.com,
behind the mrobertevers IaP. Its token is an RFC 8628 device grant a person approves
(scope app:rsprox):

    python3 tools/rsprox/rsprox_index.py iap-start   # prints "Open ... and enter the code ..." for the person
    python3 tools/rsprox/rsprox_index.py iap-wait    # until approved; the token is refreshed after that
    RSPROX_INDEX_URL=https://rsprox.mrobertevers.com python3 tools/rsprox/rsprox_index.py stats

The tokens stay in ~/.config/rsprox-index/state.json (0600): never print that file. The server indexes with the vendored C RSProt;
transcripts are made here by rsprox-c, RSProx decoding through that same RSProt
($RSPROX_CLASSPATH, default ~/rsprox-index-data/rsprox-c.classpath: the build in
~/Documents/git_repos/rsprox-c, every revision RSProt has, 242 included) under
JDK 21 ($RSPROX_JAVA).
"""
import argparse
import fcntl
import gzip
import json
import os
import re
import shutil
import subprocess
import sys
import socket
import time
import urllib.error
import urllib.parse
import urllib.request

SERVER = os.environ.get("RSPROX_INDEX_URL", "http://127.0.0.1:8370").rstrip("/")
HOME = os.path.expanduser("~")
CACHE = os.path.join(HOME, ".rsprox-index-cache")
SHARED = os.path.join(HOME, ".rsprox")
CLASSPATH = os.environ.get("RSPROX_CLASSPATH", os.path.join(HOME, "rsprox-index-data", "rsprox-c.classpath"))
JAVA = os.environ.get("RSPROX_JAVA", "/Library/Java/JavaVirtualMachines/temurin-21.jdk/Contents/Home/bin/java")
TYPES = ("NPC", "OBJ", "LOC", "MAPSQUARE", "MESSAGE_GAME", "VARP", "VARBIT", "INTERFACE", "SEQ", "SPOTANIM",
         "MIDI", "SYNTH", "JINGLE", "CLIENTSCRIPTS", "TEXT", "AMBIENCE")
BAS_FILTER = "version=0\ncreationtime=1\nname=bas\nactive=true\nPLAYER_APPEARANCE_BAS=true\nPLAYER_APPEARANCE_EQUIPMENT=true\nPLAYER_APPEARANCE_STATUS=true\n"


ISSUER = "https://auth.mrobertevers.com"
STATE_FILE = os.path.join(HOME, ".config", "rsprox-index", "state.json")
DEVICE_GRANT = "urn:ietf:params:oauth:grant-type:device_code"


def load_state():
    try:
        with open(STATE_FILE, encoding="utf-8") as handle:
            return json.load(handle)
    except FileNotFoundError:
        return {}


def save_state(state):
    os.makedirs(os.path.dirname(STATE_FILE), mode=0o700, exist_ok=True)
    tmp = STATE_FILE + ".tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as handle:
        json.dump(state, handle)
    os.replace(tmp, STATE_FILE)


def post_form(url, form):
    request = urllib.request.Request(url, data=urllib.parse.urlencode(form).encode(),
                                     headers={"Content-Type": "application/x-www-form-urlencoded"})
    try:
        with urllib.request.urlopen(request, timeout=60) as response:
            return response.status, json.load(response)
    except urllib.error.HTTPError as error:
        try:
            return error.code, json.load(error)
        except ValueError:
            return error.code, {}


def iap_meta():
    with urllib.request.urlopen(ISSUER + "/.well-known/openid-configuration", timeout=60) as response:
        return json.load(response)


def iap_token():
    """The IaP bearer for a server behind the proxy, refreshed when it has run out."""
    state = load_state()
    token = state.get("iap")
    if not token:
        sys.exit("%s is behind the IaP: run `rsprox_index.py iap-start`, have the person approve, "
                 "then `iap-wait`." % SERVER)
    if time.time() < token["obtained_at"] + token.get("expires_in", 3600) - 60:
        return token["access_token"]
    if not token.get("refresh_token"):
        sys.exit("The IaP token has run out: run iap-start / iap-wait again.")
    status, data = post_form(iap_meta()["token_endpoint"], {
        "grant_type": "refresh_token", "refresh_token": token["refresh_token"], "client_id": token["client_id"]})
    if status != 200:
        sys.exit("IaP refresh failed (HTTP %d %s): run iap-start again." % (status, data.get("error", "")))
    data["obtained_at"] = time.time()
    data["client_id"] = token["client_id"]
    state["iap"] = data
    save_state(state)
    return data["access_token"]


def server_headers():
    if SERVER.startswith("https://"):
        return {"Authorization": "Bearer " + iap_token()}
    return {}


def iap_start():
    meta = iap_meta()
    client = ("claude-code-rsprox-" + socket.gethostname().split(".")[0])[:64]
    status, data = post_form(meta["device_authorization_endpoint"],
                             {"client_id": client, "scope": "app:rsprox offline_access"})
    if status != 200:
        sys.exit("IaP device authorization failed (HTTP %d %s)" % (status, data.get("error", "")))
    state = load_state()
    state["pending"] = {"device_code": data["device_code"], "client_id": client,
                        "interval": data.get("interval", 5), "expires_at": time.time() + data.get("expires_in", 600)}
    save_state(state)
    print("Open %s and enter the code %s" % (data["verification_uri"], data["user_code"]))


def iap_wait():
    state = load_state()
    pending = state.get("pending")
    if not pending:
        sys.exit("Nothing pending: run iap-start first.")
    endpoint = iap_meta()["token_endpoint"]
    interval = pending["interval"]
    while time.time() < pending["expires_at"]:
        time.sleep(interval)
        status, data = post_form(endpoint, {"grant_type": DEVICE_GRANT, "device_code": pending["device_code"],
                                            "client_id": pending["client_id"]})
        if status == 200:
            data["obtained_at"] = time.time()
            data["client_id"] = pending["client_id"]
            state["iap"] = data
            state.pop("pending", None)
            save_state(state)
            print("approved, scope %s, refresh %s" % (data.get("scope", "?"), "yes" if data.get("refresh_token") else "no"))
            return
        error = data.get("error")
        if error == "slow_down":
            interval += 5
        elif error != "authorization_pending":
            state.pop("pending", None)
            save_state(state)
            sys.exit("IaP: %s" % error)
    sys.exit("The code expired before it was approved; run iap-start again.")


def call(path, body=None):
    data = json.dumps(body).encode() if body is not None else None
    headers = {"Content-Type": "application/json"}
    headers.update(server_headers())
    request = urllib.request.Request(SERVER + path, data=data, headers=headers)
    with urllib.request.urlopen(request, timeout=120) as response:
        return json.load(response)


def row(session, matches=None):
    source = session["source"] or ""
    net = source[len("rsprox.net:"):] if source.startswith("rsprox.net:") else "-"
    revision = "%s.%s" % (session["revision"], session["sub_revision"]) if session["revision"] else "?"
    text = "%5d  net %-5s rev %-5s  w%-3s %-10s %-9s %-28s %s" % (
        session["id"], net, revision, session["world"] or "?",
        (session["recorded_on"] or "")[:10], session["status"], (session["activity"] or "-")[:28],
        session["description"] or ("" if net != "-" else source))
    return text if matches is None else "%s  [%d]" % (text, matches)


def search(pairs, mode, sort):
    assert len(pairs) % 2 == 0, "conditions come in pairs: <type> <query>"
    conditions = []
    for kind, query in zip(pairs[0::2], pairs[1::2]):
        assert kind.upper() in TYPES, "type must be one of " + ", ".join(TYPES)
        conditions.append({"type": kind.upper(), "query": query})
    page, out = 0, []
    while True:  # pages are 0-based; page 1 of a one-page answer is empty
        answer = call("/api/search", {"conditions": conditions, "mode": mode, "page": page, "limit": 500, "sort": sort})
        out.extend(answer["results"])
        page += 1
        if page >= answer["totalPages"]:
            return out


def resolve(name):
    """An index id, or `net:N` for the session imported from rsprox.net submission N."""
    if not name.startswith("net:"):
        return int(name)
    wanted = "rsprox.net:" + name[4:]
    table_path = os.path.join(CACHE, "net_ids.json")
    table = {}
    if os.path.isfile(table_path):
        with open(table_path, "r", encoding="utf-8") as handle:
            table = json.load(handle)
    if wanted not in table:  # the server has no lookup by source: page the session list once
        page = 0
        while True:
            answer = call("/api/sessions?page=%d&limit=500" % page)
            for session in answer["results"]:
                if session["source"]:
                    table[session["source"]] = session["id"]
            page += 1
            if page * 500 >= answer["total"]:
                break
        os.makedirs(CACHE, exist_ok=True)
        with open(table_path, "w", encoding="utf-8") as handle:
            json.dump(table, handle)
    assert wanted in table, "the index holds no session from " + wanted
    return table[wanted]


def write_bas_filter(rsprox):
    """The --bas filter file, rewritten when it is not BAS_FILTER's text. A transcript
    made under the old one keeps it until `get --force` (pass --force after a change)."""
    path = os.path.join(rsprox, "filters", "filters-1.txt")
    if os.path.isfile(path):
        with open(path, "r", encoding="utf-8") as handle:
            if handle.read() == BAS_FILTER:
                return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(BAS_FILTER)


def variant_home(all_players, raw, bas, wire=False):
    if wire:
        # every filter on (rebuilds, packet groups, world entities): the home is made by hand,
        # memory wire-diff-ours-vs-jagex; its filters-1.txt has everything but mouse moves
        home = os.path.join(CACHE, "home-wire")
        assert os.path.isdir(os.path.join(home, ".rsprox", "settings")), "no " + home + " (see memory wire-diff-ours-vs-jagex)"
        return home
    parts = [p for p, on in (("all", all_players), ("raw", raw), ("bas", bas)) if on]
    home = os.path.join(CACHE, "home-" + ("-".join(parts) or "default"))
    rsprox = os.path.join(home, ".rsprox")
    if os.path.isdir(os.path.join(rsprox, "settings")):
        if bas:
            write_bas_filter(rsprox)  # a filter added since the home was made reaches it too
        return home
    os.makedirs(os.path.join(rsprox, "binary", "archive"), exist_ok=True)
    if not os.path.lexists(os.path.join(rsprox, "caches")):
        os.symlink(os.path.join(SHARED, "caches"), os.path.join(rsprox, "caches"))  # historic caches, shared
    settings = [f for f in os.listdir(os.path.join(SHARED, "settings")) if f.startswith("settings-")]
    assert settings, "no ~/.rsprox/settings/settings-*.txt to copy"
    with open(os.path.join(SHARED, "settings", sorted(settings)[-1]), "r", encoding="utf-8") as handle:
        text = handle.read()
    if all_players:
        text = text.replace("PLAYER_INFO_LOCAL_PLAYER_ONLY=true", "PLAYER_INFO_LOCAL_PLAYER_ONLY=false")
    if raw:
        text = text.replace("TRANSLATE_INSTANCED_COORDS=true", "TRANSLATE_INSTANCED_COORDS=false")
    if bas:
        write_bas_filter(rsprox)
    staging = os.path.join(rsprox, "settings.part")
    os.makedirs(staging, exist_ok=True)
    with open(os.path.join(staging, "settings-1.txt"), "w", encoding="utf-8") as handle:
        handle.write(text)
    os.replace(staging, os.path.join(rsprox, "settings"))
    return home


def fetch_bin(session):
    path = os.path.join(CACHE, "bin", "idx%d.bin" % session["id"])
    if os.path.isfile(path):
        return path
    os.makedirs(os.path.dirname(path), exist_ok=True)
    temporary = path + ".%d.part" % os.getpid()
    request = urllib.request.Request(SERVER + "/api/sessions/%d/download" % session["id"], headers=server_headers())
    with urllib.request.urlopen(request, timeout=600) as response:
        with gzip.open(response, "rb") as source, open(temporary, "wb") as target:
            shutil.copyfileobj(source, target, 1 << 20)  # RSProx reads the recording raw
    os.replace(temporary, path)
    return path


# RSProx 1.0.8 renamed prots (upstream's "Prot standardization"). Every tool here, and every
# transcript cached before it, uses the older headings, and a tool that looks for
# "[player_info]" finds nothing without an error. So new transcripts are written with the old
# names. Derived 2026-12-23 by transcribing 39 cached sessions of revisions 223..243 again.
# loc_add_change_v4 was v2 in most of the old rev 242+ transcripts and v3 in a few.
OLD_HEADINGS = {
    "player_info_v2": "player_info", "sound_area_v2": "sound_area",
    "map_projanim_v4": "map_projanim_v1", "map_projanim_v5": "map_projanim_v2",
    "loc_add_change_v2": "loc_add_change_v1", "loc_add_change_v3": "loc_add_change_v2",
    "loc_add_change_v4": "loc_add_change_v2",
    "obj_add_v3": "obj_add", "obj_del_v3": "obj_del", "obj_count_v2": "obj_count",
    "if_setevents": "if_setevents_v1", "cam_lookat": "cam_lookat_v1", "cam_moveto": "cam_moveto_v1",
    "examine_loc": "oploc6", "examine_npc": "opnpc6", "examine_obj_v2": "opobj6",
    "oploct_v2": "oploct", "oploct_v3": "oploct_v2", "opnpct_v2": "opnpct", "opobjt_v2": "opobjt",
    "opobj3": "opobj3_v1", "update_stockmarket_slot": "update_stockmarket_slot_v1",
    "update_tradingpost": "update_tradingpost_v1",
    **{"%s%d" % (op, n): "%s%d_v1" % (op, n) for op in ("oploc", "opnpc") for n in range(1, 6)},
}
HEADING = re.compile(r"^(\s+\[)(%s)(\])" % "|".join(sorted(OLD_HEADINGS, key=len, reverse=True)), re.M)


def old_headings(path):
    """Rewrites a fresh transcript with the headings the tools read (OLD_HEADINGS)."""
    with open(path, encoding="utf-8", errors="surrogateescape", newline="") as handle:
        text = handle.read()
    text = HEADING.sub(lambda m: m.group(1) + OLD_HEADINGS[m.group(2)] + m.group(3), text)
    with open(path + ".tmp", "w", encoding="utf-8", errors="surrogateescape", newline="") as handle:
        handle.write(text)
    os.replace(path + ".tmp", path)


def get(name, all_players, raw, bas, force, wire=False):
    index_id = resolve(name)
    session = call("/api/sessions/%d" % index_id)
    if session["status"] != "indexed":
        # a failed or queued session is invisible to search, but its recording transcribes
        print("note: session %d is %s, so search cannot find it%s" % (
            index_id, session["status"], ": " + session["error"][:200] if session["error"] else ""), file=sys.stderr)
    home = variant_home(all_players, raw, bas, wire)
    archive = os.path.join(home, ".rsprox", "binary", "archive")
    transcript = os.path.join(archive, "idx%d.txt" % index_id)
    with open(os.path.join(archive, "idx%d.lock" % index_id), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)  # another session may be transcribing the same one
        if os.path.isfile(transcript) and os.path.getsize(transcript) > 0 and not force:
            return transcript
        binary = fetch_bin(session)
        link = os.path.join(archive, "idx%d.bin" % index_id)
        if not os.path.lexists(link):
            os.symlink(binary, link)
        assert os.path.isfile(CLASSPATH), "no RSProx classpath at " + CLASSPATH
        with open(CLASSPATH, "r", encoding="utf-8") as handle:
            classpath = handle.read().strip()
        log = os.path.join(archive, "idx%d.log" % index_id)
        with open(log, "w") as handle:
            done = subprocess.run([JAVA, "-Duser.home=" + home, "-cp", classpath,
                                   "net.rsprox.proxy.cli.TranscribeCommandKt", "-name", "archive/idx%d" % index_id],
                                  stdout=handle, stderr=subprocess.STDOUT)
        if done.returncode != 0 or not os.path.isfile(transcript) or os.path.getsize(transcript) == 0:
            with open(log, "r", encoding="utf-8", errors="replace") as handle:
                tail = handle.readlines()[-15:]
            sys.exit("transcribing session %d failed (exit %d), log %s:\n%s" % (
                index_id, done.returncode, log, "".join(tail)))
        old_headings(transcript)
    return transcript


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("stats")
    sub.add_parser("iap-start")
    sub.add_parser("iap-wait")
    latest = sub.add_parser("latest")
    latest.add_argument("n", nargs="?", type=int, default=10)
    find = sub.add_parser("search")
    find.add_argument("pairs", nargs="+", help="<type> <query> ...")
    find.add_argument("--any", action="store_true", help="sessions meeting any condition (default: all)")
    find.add_argument("--sort", default="MATCHES")
    counts = sub.add_parser("counts")
    counts.add_argument("session")
    counts.add_argument("type", nargs="?")
    fetch = sub.add_parser("get")
    fetch.add_argument("sessions", nargs="+", help="index ids, or net:N for rsprox.net submission N")
    fetch.add_argument("--all-players", action="store_true")
    fetch.add_argument("--raw", action="store_true")
    fetch.add_argument("--bas", action="store_true")
    fetch.add_argument("--force", action="store_true", help="transcribe again")
    fetch.add_argument("--wire", action="store_true",
                       help="every filter on: rebuild_region and its build_area, packet groups, world entities")
    args = parser.parse_args()

    if args.command == "iap-start":
        iap_start()
    elif args.command == "iap-wait":
        iap_wait()
    elif args.command == "stats":
        print(json.dumps(call("/api/stats"), indent=1))
    elif args.command == "latest":
        for session in call("/api/sessions?page=0&limit=%d" % args.n)["results"]:
            print(row(session))
    elif args.command == "search":
        results = search(args.pairs, "ANY" if args.any else "ALL", args.sort.upper())
        stats = call("/api/stats")["sessions"]
        print("%d sessions (index: %s)" % (len(results), ", ".join("%s %d" % kv for kv in sorted(stats.items()))))
        for result in results:
            print(row(result["session"], result["matches"]))
    elif args.command == "counts":
        query = "?type=" + args.type.upper() if args.type else ""
        for count in call("/api/sessions/%d/counts%s" % (resolve(args.session), query)):
            print("%-13s %-8s %6d" % (count["type"], count["ikey"] if count["skey"] is None else count["skey"],
                                      count["count"]))
    else:
        for name in args.sessions:
            print(get(name, args.all_players, args.raw, args.bas, args.force, args.wire))


if __name__ == "__main__":
    main()
