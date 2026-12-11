---
name: deploy-torirs
description: Deploy the latest v3 code and content to the live ToriRS world on the mrobertevers server (torirs.mrobertevers.com, the NUC) through its deploy API, with device authorizations a person approves — first the mrobertevers IaP's, then ToriRS's own. Also how to read which commit is live. Trigger on "deploy", "deploy to the server", "deploy to mrobertevers", "push it live", "update the live world", "what commit is live", "what is the server on".
---

# Deploying ToriRS to the mrobertevers server

The live world is `https://torirs.mrobertevers.com`, behind the **mrobertevers
IaP** (identity-aware proxy, `https://auth.mrobertevers.com`). You deploy it by
calling the site's own deploy API. You never ssh in to run build.sh by hand for
this. The API needs **two** device authorizations, **in this order**:

1. **The IaP first.** Nothing reaches torirs without an IaP token (scope
   `app:torirs`). Any account the IaP lets into torirs can approve it.
2. **ToriRS second.** A torirs agent token (scope `deploy`), approved on
   torirs's own `/device` page by a **staff** web login (one with a linked
   admin player account). The server refuses approval by anyone else and
   checks staff again on every call.

Both are RFC 8628 device grants. You never see a password. The device codes
and tokens stay in `~/.config/torirs-deploy/state.json` (0600). Never print,
cat, or paste that file. The only thing you pass to the person is the
"Open … and enter the code …" line.

## The tool

`tools/deploy/torirs_deploy_agent.py` (Python stdlib). Every step:

```sh
T=tools/deploy/torirs_deploy_agent.py

# 1. IaP device authorization
python3 $T iap-start         # prints: Open https://auth.mrobertevers.com/device and enter the code XXXX-XXXX
#    -> tell the person that line, word for word, and ask them to approve
python3 $T iap-wait          # blocks until approved (<= 10 min); run with a 600000 ms timeout

# 2. ToriRS device authorization (only after step 1 succeeded)
python3 $T torirs-start      # prints: Open https://torirs.mrobertevers.com/device and enter the code YYYY-YYYY
#    -> tell the person; it must be approved by a STAFF torirs login
python3 $T torirs-wait

# 3. Deploy and follow it
python3 $T status            # live commit/content, the last deploy, its log tail
python3 $T deploy            # add --kick-players only if the person said players may be kicked
python3 $T status --wait     # until done/failed/refused (~6-8 min; the site drops during the restart)
```

Send the `*-start` line to the person, then run `*-wait` in a separate call.
That way they see the code while you wait. Each token lasts an hour. If one
runs out, run that pair again; asking twice for a fresh one is fine.

## Before you deploy

- **The work must be on origin.** The server deploys `origin/v3` and the
  OSRS-Content commit that v3's gitlink names, nothing local. Push both repos
  first, and only with the owner's word for that push. A content commit that
  isn't pushed fails at "checking out the content".
- **Ask other sessions first.** Run ListAgents and ask the busy peers whether
  anyone is building or deploying the NUC. The server also holds
  `~/torirs/deploy.lock`, but a hand-run build.sh doesn't take it.
- **Players.** By default the deploy is *refused* when anyone is connected to
  the game port. Pass `--kick-players` only when the owner has said so for
  this deploy. Kicked players keep their saves.

## What the server does (tools/deploy/autodeploy.sh)

The site runs `autodeploy.sh start`. It hands the work to its own systemd user
unit, `torirs-autodeploy`, so the restart cannot kill it. The steps:

- Fast-forward the NUC checkout to origin/v3 (refused if it isn't on v3, has
  tracked changes, or diverged).
- Check out the content gitlink.
- Stop with "nothing to deploy" when that pair is already live.
- Run `~/torirs/build.sh`. It's refused on a failed exit, any `error:` or
  `WARNING` line in the build log, a stage whose VERSION.txt names another
  commit, or a stage missing live's directories or more than 5% of its files.
- Check for players again.
- Back up the saves to `~/torirs/saves.bak-<date>-<commit>`.
- Run `~/torirs/deploy.sh` (rsync + restart `torirs.service`).
- Verify that live/VERSION.txt names the commit, the unit is active, and the
  site answers.

The status says `done`, `failed` or `refused`, and gives the reason.

**The saves at the first start after the names change.** Saves used to hold
numeric ids; the server now writes names. Every start of the world runs
`bin/torirsserver --migrate-saves saves` before any server (the package's
torirsd.ini `[before.migrate_saves]`), so nothing can log in or write a save
while it runs. The first start rewrites every save in `live/saves/` and
`live/saves/worlds/<world>/` through the real loader and writer, each only
after its rewrite loads back as the same player; each original is kept byte
for byte in `live/saves/pre-names-migration/` (and the whole directory is in
the deploy's `saves.bak-*`). A save it cannot rewrite exactly is left as it
was (the server still reads ids), and a name the content lacks is held under
`[kept.<section>]`, never dropped. It then writes `live/saves/save-format.txt`,
and every later start stops at that in a fraction of a second. Its report is
`live/logs/migrate_saves.log` (one `migrate-saves: N saves: ...` summary
line); a failure is a `STEP FAILED` line in `live/logs/torirsd.log` and never
keeps the world down. By hand on the NUC, from `~/torirs/live`:
`./torirsctl migrate-saves --dry-run` (reads only; fine while the world runs)
or, with the world stopped, `./torirsctl migrate-saves [--force]`.

## Reading what is live

- Staff in a browser: every `/admin/*` page shows `Live: commit … · content …
  · built …` under the tabs. `/admin/deploy` has the last deploy, its log and
  a Deploy button.
- An agent: `python3 $T status`. Its JSON source is `GET /api/deploy`.

## After a deploy

Report the result in the words `status` gives: state, live commit and content,
and the saves backup. If it failed, quote the message and the last log lines,
and don't retry blindly. A failed build or stage check leaves the old world
running untouched. Then record the deploy in the `torirs-nuc-deployment`
memory, as earlier deploys were.

## Wire details (if the tool can't be used)

- IaP: `POST https://auth.mrobertevers.com/oauth/device_authorization`
  (`client_id`, `scope=app:torirs`), poll `/oauth/token`. Send its token as
  `Authorization: Bearer iapat_…`. The proxy strips it before torirs.
- ToriRS: through the proxy with that header, `POST /oauth/device_authorization`
  (`client_id`, `scope=deploy`), poll `POST /oauth/token`
  (`grant_type=urn:ietf:params:oauth:grant-type:device_code`, `device_code`,
  the same `client_id`). Send the torirs token as
  `X-ToriRS-Authorization: Bearer …`, because `Authorization` is the IaP's.
- `GET /api/deploy` returns the status JSON. `POST /api/deploy`
  (`kick_players=1` optional) returns 202, or 409 with the reason.
- On the LAN without the proxy (`--site http://10.0.0.8:8088 --direct`), the
  torirs token goes in `Authorization` and no IaP token is needed.
