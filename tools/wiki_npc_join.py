#!/usr/bin/env python3
"""Which cached wiki monster page speaks for an npc: joined by id, never by name.

An npc's id is its pin in the world's id table, `pack/<world>/npc.pack`
(`id=name`); a page's ids are its `Infobox Monster` versions' `|id=` lists
(wiki_infobox.parse_page), over every page wiki/manifest.tsv names. An npc whose
id no page lists has no page. This is the join the per-npc stats ledgers once
recorded (`// Source: OSRS Wiki '<Title>' (version ids include <id>)`); the
ledgers were deleted on 2026-12-17 and this gives the same title for every npc
one named.

    from wiki_npc_join import title_of, gamevals_by_title
    title_of(content, "dungeon_rat")        # ("Dungeon rat", [2865])
    gamevals_by_title(content)["Black demon"]  # ["black_demon", ...]
"""
from __future__ import annotations

import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import name_ids  # noqa: E402
import wiki_infobox as wi  # noqa: E402

_CACHE: dict[tuple[str, str], tuple[dict[str, int], dict[int, str]]] = {}


def _page_file(content: str, title: str) -> str:
    # wiki_fetch.safe_filename's rule.
    return os.path.join(content, "wiki", "monsters", re.sub(r"[^A-Za-z0-9._ -]", "_", title).strip() + ".wikitext")


def _titles(content: str) -> list[str]:
    path = os.path.join(content, "wiki", "manifest.tsv")
    assert os.path.isfile(path), "%s: no wiki manifest" % path
    with open(path, encoding="utf-8") as f:
        next(f, None)
        return [line.split("\t", 1)[0] for line in f if line.strip()]


def _index(content: str, world: str) -> tuple[dict[str, int], dict[int, str]]:
    key = (os.path.abspath(content), world)
    if key in _CACHE:
        return _CACHE[key]
    table = name_ids.table_path(content, "npc", world)
    assert os.path.isfile(table), "%s: the world has no npc id table" % table
    ids = {name: ident for name, ident, pinned, _t in name_ids.name_ids(content, "npc", world=table) if pinned}
    pages: dict[int, str] = {}
    for title in _titles(content):
        path = _page_file(content, title)
        if not os.path.isfile(path):
            continue
        with open(path, encoding="utf-8") as f:
            text = f.read()
        for version in wi.parse_page(text):
            for ident in version["ids"]:
                # The first page in manifest order keeps an id two pages list.
                pages.setdefault(ident, title)
    _CACHE[key] = (ids, pages)
    return ids, pages


def title_of(content: str, gameval: str, world: str = "osrs243") -> tuple[str, list[int]] | None:
    """(page title, [the npc's id]) of the page whose infobox lists the npc's
    id, or None (no pin, or no page lists it)."""
    ids, pages = _index(content, world)
    ident = ids.get(gameval)
    if ident is None or ident not in pages:
        return None
    return pages[ident], [ident]


def gamevals_by_title(content: str, world: str = "osrs243") -> dict[str, list[str]]:
    """page title -> [gameval] of every pinned npc whose id the page lists."""
    ids, pages = _index(content, world)
    out: dict[str, list[str]] = collections.defaultdict(list)
    for gameval, ident in sorted(ids.items()):
        if ident in pages:
            out[pages[ident]].append(gameval)
    return out
