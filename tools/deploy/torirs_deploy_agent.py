#!/usr/bin/env python3
"""Deploy the latest v3 to torirs.mrobertevers.com as an agent, with two
device authorizations a person approves in their own browser.

The site sits behind the mrobertevers.com IaP (auth.mrobertevers.com), so an
agent needs TWO tokens, asked for in this order:

  1. the IaP's, scope app:torirs: gets the request through the proxy at all
     (Authorization: Bearer iapat_...; the proxy strips it before torirs).
  2. torirs's own, scope deploy: approved on torirs's /device page by a STAFF
     web login (src/websiteserver/website_gate.h "OAuth device grant"); sent
     as X-ToriRS-Authorization: Bearer ..., beside the IaP's.

Each authorization is two commands, so the agent can show the person the code
before it blocks waiting:

  torirs_deploy_agent.py iap-start      prints "Open <url> and enter the code XXXX-XXXX"
  torirs_deploy_agent.py iap-wait       waits (up to 10 min) for the approval
  torirs_deploy_agent.py torirs-start   the same, for torirs (needs the IaP token)
  torirs_deploy_agent.py torirs-wait
  torirs_deploy_agent.py status [--wait]          what is live, the last deploy, its log
  torirs_deploy_agent.py deploy [--kick-players]  start one (then: status --wait)
  torirs_deploy_agent.py logout                   revoke the IaP grant, forget both

Device codes and tokens are kept in ~/.config/torirs-deploy/ (mode 0600) and
never printed: only the line for the person goes to stdout. Python stdlib only.

Options: --site (https://torirs.mrobertevers.com), --issuer
(https://auth.mrobertevers.com), --client (what this agent calls itself on both
approval pages), --direct (no IaP: the site's own address on the LAN, e.g.
--site http://10.0.0.8:8088 --direct, sending the torirs token as
Authorization).
"""
import argparse
import json
import os
import socket
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

STATE_DIR = os.path.join(os.path.expanduser("~"), ".config", "torirs-deploy")
STATE_FILE = os.path.join(STATE_DIR, "state.json")
DEVICE_GRANT = "urn:ietf:params:oauth:grant-type:device_code"


class Fail(Exception):
    pass


def load():
    try:
        with open(STATE_FILE, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save(state):
    os.makedirs(STATE_DIR, mode=0o700, exist_ok=True)
    tmp = STATE_FILE + ".tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(state, f, indent=2)
    os.chmod(tmp, 0o600)
    os.replace(tmp, STATE_FILE)


def http(method, url, form=None, headers=None, timeout=30):
    """(status, parsed JSON or {"_text": ...}, response headers). Never raises on HTTP status."""
    data = urllib.parse.urlencode(form).encode() if form is not None else None
    req = urllib.request.Request(url, data=data, method=method, headers=dict(headers or {}))
    if data is not None:
        req.add_header("Content-Type", "application/x-www-form-urlencoded")
    req.add_header("Accept", "application/json")

    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *a, **k):
            return None

    opener = urllib.request.build_opener(NoRedirect)
    try:
        with opener.open(req, timeout=timeout) as res:
            status, body, hdrs = res.status, res.read(), res.headers
    except urllib.error.HTTPError as e:
        status, body, hdrs = e.code, e.read(), e.headers
    try:
        parsed = json.loads(body.decode("utf-8")) if body else {}
    except ValueError:
        parsed = {"_text": body.decode("utf-8", "replace")[:300]}
    return status, parsed, hdrs


def describe(status, data, hdrs):
    err = data.get("error") if isinstance(data, dict) else None
    desc = data.get("error_description", "") if isinstance(data, dict) else ""
    www = hdrs.get("WWW-Authenticate", "") if hdrs else ""
    where = hdrs.get("Location", "") if hdrs else ""
    out = f"HTTP {status}"
    if err:
        out += f" {err}"
    if desc:
        out += f": {desc}"
    if where:
        out += f" (redirect to {where})"
    if www and not err:
        out += f" [{www}]"
    if not err and isinstance(data, dict) and "_text" in data:
        out += f" {data['_text'][:120]!r}"
    return out


# --- the IaP -------------------------------------------------------------------

def iap_meta(args):
    status, meta, hdrs = http("GET", args.issuer.rstrip("/") + "/.well-known/openid-configuration")
    if status != 200:
        raise Fail("IaP discovery: " + describe(status, meta, hdrs))
    return meta


def iap_token(args, state):
    """The live IaP access token, refreshed when it has run out and a refresh token is held."""
    tok = state.get("iap")
    if not tok:
        raise Fail("No IaP token: run iap-start, have the person approve, then iap-wait.")
    if time.time() < tok["obtained_at"] + tok.get("expires_in", 3600) - 60:
        return tok["access_token"]
    if not tok.get("refresh_token"):
        raise Fail("The IaP token has run out (an hour): run iap-start / iap-wait again.")
    meta = iap_meta(args)
    status, data, hdrs = http("POST", meta["token_endpoint"], {
        "grant_type": "refresh_token", "refresh_token": tok["refresh_token"], "client_id": tok["client_id"]})
    if status != 200:
        raise Fail("IaP refresh: " + describe(status, data, hdrs) + " (run iap-start again)")
    data["obtained_at"] = time.time()
    data["client_id"] = tok["client_id"]
    state["iap"] = data
    save(state)
    return data["access_token"]


def device_start(name, endpoint, form, headers, state):
    status, data, hdrs = http("POST", endpoint, form, headers)
    if status != 200:
        raise Fail(f"{name} device authorization: " + describe(status, data, hdrs))
    state[f"{name}_pending"] = {
        "device_code": data["device_code"], "client_id": form["client_id"],
        "interval": data.get("interval", 5), "expires_at": time.time() + data.get("expires_in", 600)}
    save(state)
    # The one line for the chat. Never the device code.
    print(f"Open {data['verification_uri']} and enter the code {data['user_code']}")
    if data.get("verification_uri_complete"):
        print(f"(or open {data['verification_uri_complete']})")


def device_wait(name, endpoint, headers_fn, state):
    pending = state.get(f"{name}_pending")
    if not pending:
        raise Fail(f"Nothing pending for {name}: run {name}-start first.")
    interval = pending["interval"]
    while time.time() < pending["expires_at"]:
        time.sleep(interval)
        status, data, hdrs = http("POST", endpoint, {
            "grant_type": DEVICE_GRANT, "device_code": pending["device_code"],
            "client_id": pending["client_id"]}, headers_fn())
        if status == 200:
            data["obtained_at"] = time.time()
            data["client_id"] = pending["client_id"]
            state[name] = data
            state.pop(f"{name}_pending", None)
            save(state)
            print(f"{name}: approved, scope {data.get('scope', '?')}, for {data.get('expires_in', '?')} s")
            return
        err = data.get("error") if isinstance(data, dict) else None
        if err == "slow_down":
            interval += 5
        elif err != "authorization_pending":
            state.pop(f"{name}_pending", None)
            save(state)
            raise Fail(f"{name}: " + describe(status, data, hdrs))
    state.pop(f"{name}_pending", None)
    save(state)
    raise Fail(f"{name}: the code expired before it was approved; start again.")


# --- torirs --------------------------------------------------------------------

def site_headers(args, state, with_torirs):
    h = {}
    if not args.direct:
        h["Authorization"] = "Bearer " + iap_token(args, state)
    if with_torirs:
        tok = state.get("torirs")
        if not tok:
            raise Fail("No torirs token: run torirs-start, have a staff login approve, then torirs-wait.")
        if time.time() >= tok["obtained_at"] + tok.get("expires_in", 3600) - 30:
            raise Fail("The torirs token has run out (an hour): run torirs-start / torirs-wait again.")
        h["Authorization" if args.direct else "X-ToriRS-Authorization"] = "Bearer " + tok["access_token"]
    return h


def api_deploy(args, state, method, form=None):
    return http(method, args.site.rstrip("/") + "/api/deploy", form, site_headers(args, state, True))


def print_status(data):
    live = data.get("live", {})
    dep = data.get("deploy")
    print(f"live: commit {live.get('commit') or '?'} content {live.get('content') or '?'} "
          f"built {live.get('built') or '?'}")
    if not data.get("configured"):
        print("deploys: NOT set up on the server (no TORIRS_DEPLOY_CMD)")
    if dep:
        print(f"last deploy: {dep.get('state')} -- {dep.get('step')}")
        print(f"  by {dep.get('by')} via {dep.get('client')}, {dep.get('from')} -> {dep.get('target') or '?'}, "
              f"started {dep.get('started')}, finished {dep.get('finished') or '-'}")
        if dep.get("message"):
            print(f"  {dep['message']}")
    else:
        print("last deploy: none")
    tail = (data.get("log_tail") or "").rstrip().splitlines()[-15:]
    if tail:
        print("log (last lines):")
        for line in tail:
            print("  " + line)


def cmd_status(args, state):
    deadline = time.time() + args.timeout
    last_step = None
    while True:
        try:
            status, data, hdrs = api_deploy(args, state, "GET")
        except (urllib.error.URLError, socket.timeout, ConnectionError) as e:
            status, data, hdrs = 0, {"error": "unreachable", "error_description": str(e)}, {}
        if status == 200:
            dep = data.get("deploy") or {}
            busy = dep.get("state") in ("queued", "running")
            if not args.wait or not busy:
                print_status(data)
                if dep.get("state") in ("failed", "refused"):
                    return 1
                return 0
            if dep.get("step") != last_step:
                print(f"... {dep.get('state')}: {dep.get('step')}", flush=True)
                last_step = dep.get("step")
        elif not args.wait or status in (401, 403):
            raise Fail("status: " + describe(status, data, hdrs))
        else:
            # The site is down while the world restarts (502/503 from the proxy, or no answer).
            if last_step != "_restart":
                print(f"... site not answering ({describe(status, data, hdrs)}): the world is restarting", flush=True)
                last_step = "_restart"
        if time.time() > deadline:
            raise Fail(f"status --wait: still not finished after {args.timeout} s")
        time.sleep(15)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("iap-start", "iap-wait", "torirs-start", "torirs-wait",
                                        "status", "deploy", "logout"))
    ap.add_argument("--site", default="https://torirs.mrobertevers.com")
    ap.add_argument("--issuer", default="https://auth.mrobertevers.com")
    # The IaP refuses a client_id with spaces ("1 to 64 printable ASCII characters,
    # no spaces", 2026-12-09).
    ap.add_argument("--client", default=f"claude-code-deploy-{socket.gethostname().split('.')[0]}"[:64])
    ap.add_argument("--direct", action="store_true", help="no IaP in front (the LAN address)")
    ap.add_argument("--offline", action="store_true", help="iap-start: also ask for offline_access")
    ap.add_argument("--kick-players", action="store_true", help="deploy: restart even with players on")
    ap.add_argument("--wait", action="store_true", help="status: until the deploy finishes")
    ap.add_argument("--timeout", type=int, default=1500, help="status --wait: give up after this many s")
    args = ap.parse_args()
    state = load()

    if args.command == "iap-start":
        meta = iap_meta(args)
        scope = "app:torirs" + (" offline_access" if args.offline else "")
        device_start("iap", meta["device_authorization_endpoint"],
                     {"client_id": args.client, "scope": scope}, {}, state)
    elif args.command == "iap-wait":
        meta = iap_meta(args)
        device_wait("iap", meta["token_endpoint"], lambda: {}, state)
    elif args.command == "torirs-start":
        base = args.site.rstrip("/")
        device_start("torirs", base + "/oauth/device_authorization",
                     {"client_id": args.client, "scope": "deploy"}, site_headers(args, state, False), state)
    elif args.command == "torirs-wait":
        base = args.site.rstrip("/")
        device_wait("torirs", base + "/oauth/token", lambda: site_headers(args, state, False), state)
    elif args.command == "status":
        return cmd_status(args, state)
    elif args.command == "deploy":
        status, data, hdrs = api_deploy(args, state, "POST", {"kick_players": "1" if args.kick_players else "0"})
        if status not in (200, 202):
            raise Fail("deploy: " + describe(status, data, hdrs))
        print("deploy started; follow it with: status --wait")
        print_status(data)
    elif args.command == "logout":
        tok = state.get("iap")
        if tok:
            try:
                meta = iap_meta(args)
                http("POST", meta["revocation_endpoint"],
                     {"token": tok.get("refresh_token") or tok["access_token"], "client_id": tok["client_id"]})
            except Fail:
                pass
        # The torirs token is stateless and ends within the hour; forgetting it is all there is.
        save({})
        print("Signed out of both.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Fail as e:
        print(f"torirs_deploy_agent: {e}", file=sys.stderr)
        sys.exit(1)
