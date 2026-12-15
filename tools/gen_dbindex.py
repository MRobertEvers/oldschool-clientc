#!/usr/bin/env python3
"""Regenerate cache dbtable inverted indexes from their dbrow records.

The existing .dbi entry order is retained as an encoding-order hint; all row
membership is re-derived. New values are appended in a deterministic order.
This keeps a pristine tree byte-identical while making omitted or stale rows a
loud check failure.

A world (docs/PACK_REVCONFIG.md, "No root: one folder per world") that adds
rows to a cache table has its own index for that table: the tree's rows plus
the `*.dbrow` files directly in its configs world folders, at the ids its own
dbrow.names pins, written to `dbindex/<world>/dbindex_<table>.{dbi,compack}`.
tools/pack_revconfig_init.py names that file on the world's index-21 line, so
the world's client finds its rows with DB_FIND as the cache's own. A table the
world adds nothing to has no world file. With no --world the tree and every
world under pack/ are checked or written.
"""

from __future__ import annotations

import argparse
import sys
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

import config_text


HEADER = """// A dbtable's inverted indexes — what DB_FIND scans.
//
// [master] is file 0, every row id in the table, which DB_FINDALL returns.
// [column_N] is file N+1, the index for that column. A column with several
// typed fields gets one tuple position per field.
//
//   base=<pos>:<int|long|string>   declared for every position, empty or not
//   index=<pos>:<value>:<row>,...  entries in binary order; DB_FIND is linear
//
// Derived from the dbrows rather than authored — a readable view, not a
// source of truth. {stem}.compack ties each block to its file id.

"""


@dataclass(frozen=True)
class Schema:
    table_id: int
    columns: dict[int, tuple[str, ...]]
    defaults: dict[int, tuple[int | str, ...]]
    table: config_text.DbTable


def parse_id_map(path: Path) -> dict[str, int]:
    result: dict[str, int] = {}
    for lineno, raw in enumerate(path.read_text(encoding="latin-1").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("//") or line.startswith("#"):
            continue
        if "=" not in line:
            raise ValueError(f"{path}:{lineno}: expected id=name")
        raw_id, name = line.split("=", 1)
        result[name.strip()] = int(raw_id.strip(), 0)
    return result


def base_type(type_name: str) -> str:
    if type_name == "string":
        return "string"
    if type_name == "long":
        return "long"
    return "int"


def load_schemas(content: Path) -> tuple[dict[int, Schema], dict[str, int]]:
    """Every dbtable in `configs/<rev>/all.dbtable` (LostCity's grammar: a column's id
    is its position, an ABSENT column a hole), keyed by its id."""
    table_ids = table_pins(content, "dbtable")
    tables = config_text.parse_dbtables(
        (records(content) / "all.dbtable").read_text(encoding="latin-1"), unique=True)
    names = config_text.Names(content)
    schemas: dict[int, Schema] = {}
    for name, table_id in table_ids.items():
        table = tables.get(name)
        if table is None:
            raise ValueError(f"dbtable id {table_id} names missing block [{name}]")
        columns: dict[int, tuple[str, ...]] = {}
        defaults: dict[int, tuple[int | str, ...]] = {}
        for column in table.columns:
            if column.absent:
                continue
            if not column.types:
                raise ValueError(f"[{name}] column={column.name} declares no type")
            columns[column.id] = tuple(base_type(t) for t in column.types)
            # One `default=` line per tuple; the last stands, as the machine
            # form's `defaults=<col>:<tuple>:` did.
            for fields in column.defaults:
                defaults[column.id] = typed_tuple(name, column, fields, names)
        schemas[table_id] = Schema(table_id, columns, defaults, table)
    return schemas, table_ids


def typed_tuple(owner: str, column: config_text.DbColumn, fields, names) -> tuple[int | str, ...]:
    """One `default=` / `data=` tuple as the cache stores it: a string as text,
    every other field a number (a name resolved, a coord packed, `null` -1)."""
    if len(fields) != len(column.types):
        raise ValueError(
            f"[{owner}] column {column.name}: {len(fields)} values for {len(column.types)} fields"
        )
    try:
        return config_text.db_tuple_ints(column.types, fields, names)
    except (KeyError, ValueError) as error:
        raise ValueError(f"[{owner}] column {column.name}: {error}") from error


def records(content: Path) -> Path:
    """The tree's config records, configs/<rev>/ (its meta.ini rev_name;
    docs/PACK_REVCONFIG.md, "First seen")."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import name_ids  # noqa: E402
    return content / "configs" / name_ids.tree_rev(str(content))


def table_pins(content: Path, ns: str) -> dict[str, int]:
    """{name: id} of the tree revision's id table's pins (pack/<rev>/<ns>.pack:
    the records its cache holds)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import name_ids  # noqa: E402
    return {name: ident for name, ident, pinned, _t in name_ids.name_ids(str(content), ns) if pinned}


def world_folders(content: Path) -> set[Path]:
    """`configs/<world>/` folders (each holds a `.revision`): a world's own
    records, never the tree's."""
    configs = content / "configs"
    return {path for path in configs.iterdir() if (path / ".revision").is_file()}


def world_config_roots(content: Path, world: str) -> list[Path]:
    """The configs world folders pack/<world>/pack_revconfig_<world>.ini's
    `[sources] configs` lists, in its order (the last is the world's own)."""
    ini = content / "pack" / world / f"pack_revconfig_{world}.ini"
    if not ini.is_file():
        raise ValueError(f"{ini}: no pack revconfig for world {world}")
    section = ""
    roots: list[Path] = []
    for raw in ini.read_text(encoding="utf-8").splitlines():
        line = raw.split(";", 1)[0].strip()
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
        elif section == "sources" and line.startswith("configs") and "=" in line:
            for rel in line.split("=", 1)[1].split():
                path = content / rel
                if (path / ".revision").is_file() and path.parent == content / "configs":
                    roots.append(path)
    if not roots or roots[-1].name != world:
        raise ValueError(f"{ini}: [sources] configs names no configs/{world}/ world folder last")
    return roots


def tree_dbindex(content: Path) -> Path:
    """The tree's own indexes: dbindex/<rev>/, the revision whose cache they were
    first seen in (docs/PACK_REVCONFIG.md, "First seen"). A world's are
    dbindex/<world>/."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import name_ids  # noqa: E402
    return Path(name_ids.tree_asset_dir(str(content), "dbindex"))


def worlds(content: Path) -> list[str]:
    """Every world under pack/ with configs world folders: not the tree's own
    revision folder, not a `.revision` one (osrs1)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import name_ids  # noqa: E402
    tree = name_ids.tree_rev(str(content))
    out = []
    for path in sorted((content / "pack").iterdir()):
        if not path.is_dir() or path.name == tree or (path / ".revision").exists():
            continue
        if (path / f"pack_revconfig_{path.name}.ini").is_file() and \
                (content / "configs" / path.name / ".revision").is_file():
            out.append(path.name)
    return out


def load_rows(
    content: Path,
    table_ids: dict[str, int],
    world: str | None = None,
) -> dict[int, list[tuple[int, dict[int, list[tuple[int | str, ...]]]]]]:
    base_path = records(content) / "all.dbrow"
    if world is None:
        excluded = world_folders(content)
        extra_paths = sorted(
            path for path in (content / "configs").rglob("*.dbrow")
            if path != base_path and not any(folder in path.parents for folder in excluded))
        world_paths: list[Path] = []
    else:
        # The tree's own extra rows are the tree's; a world reads them too.
        excluded = world_folders(content)
        extra_paths = sorted(
            path for path in (content / "configs").rglob("*.dbrow")
            if path != base_path and not any(folder in path.parents for folder in excluded))
        world_paths = sorted(path for root in world_config_roots(content, world)
                             for path in root.glob("*.dbrow"))
    schemas, _ = load_schemas(content)
    tables = {name: schemas[table_id].table for name, table_id in table_ids.items()}
    names = config_text.Names(content)
    blocks: dict[str, config_text.DbRow] = {}
    extra_names: dict[Path, list[str]] = {}
    for path in [base_path, *extra_paths, *world_paths]:
        try:
            parsed = config_text.parse_dbrows(
                path.read_text(encoding="latin-1"), tables, unique=True)
        except ValueError as error:
            raise ValueError(f"{path}: {error}") from error
        extra_names[path] = list(parsed)
        for name, row in parsed.items():
            if name in blocks:
                raise ValueError(f"{path}: duplicate dbrow block [{name}] across sources")
            blocks[name] = row
    row_ids = table_pins(content, "dbrow")
    if extra_paths:
        # An authored client row is pinned (`id=name`) in the tree revision's
        # table, pack/<rev>/dbrow.pack: the client cache holds it at that id
        # (tools/name_ids.py). A bare name is server-only and has no place in
        # a client index.
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import name_ids  # noqa: E402
        names_path = Path(name_ids.table_path(str(content), "dbrow"))
        if not names_path.is_file():
            raise ValueError(f"authored client dbrows require {names_path}")
        pinned = name_ids.pinned(str(content), "dbrow")
        allocated = {name: ident for name, ident in name_ids.id_map(str(content), "dbrow").items()
                     if name in pinned}
        for path in extra_paths:
            for name in extra_names[path]:
                if name not in allocated:
                    raise ValueError(f"{path}: dbrow [{name}] is not pinned in {names_path}")
                if name in row_ids and row_ids[name] != allocated[name]:
                    raise ValueError(f"dbrow [{name}] has conflicting cache/pinned ids")
                row_ids[name] = allocated[name]
    if world_paths:
        # A world's client rows are pinned in its own table, which restates
        # every name it packs (pack/<world>/dbrow.pack).
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import name_ids  # noqa: E402
        names_path = Path(name_ids.world_table(str(content), world, "dbrow"))
        world_pinned = name_ids.pinned(str(content), "dbrow", world)
        world_ids = name_ids.id_map(str(content), "dbrow", world)
        for path in world_paths:
            for name in extra_names[path]:
                if name not in world_pinned:
                    raise ValueError(f"{path}: dbrow [{name}] is not pinned in {names_path}")
                if name in row_ids and row_ids[name] != world_ids[name]:
                    raise ValueError(f"dbrow [{name}] has conflicting cache/pinned ids")
                row_ids[name] = world_ids[name]
    indexed_columns: dict[int, set[int]] = defaultdict(set)
    for compack in tree_dbindex(content).glob("dbindex_*.compack"):
        table_id = int(compack.stem.split("_", 1)[1])
        for file_id, _name in parse_compack(compack):
            if file_id > 0:
                indexed_columns[table_id].add(file_id - 1)
    rows: dict[int, list[tuple[int, dict[int, list[tuple[int | str, ...]]]]]] = defaultdict(list)

    for name, row_id in row_ids.items():
        row = blocks.get(name)
        if row is None:
            raise ValueError(f"dbrow id {row_id} names missing block [{name}]")
        table_name = row.table
        if table_name is None or table_name not in table_ids:
            raise ValueError(f"dbrow [{name}] has unknown table={table_name}")
        table_id = table_ids[table_name]
        schema = schemas[table_id]
        values: dict[int, list[tuple[int | str, ...]]] = defaultdict(list)
        for column_name, fields in row.data:
            column = schema.table.column(column_name)
            if column is None or column.absent:
                raise ValueError(f"dbrow [{name}] data for undeclared column {column_name}")
            if column.id not in indexed_columns[table_id]:
                continue
            values[column.id].append(typed_tuple(name, column, fields, names))
        for column in indexed_columns[table_id]:
            if column not in values and column in schema.defaults:
                values[column].append(schema.defaults[column])
        rows[table_id].append((row_id, values))

    for table_rows in rows.values():
        table_rows.sort(key=lambda row: row[0])
    return rows


def parse_compack(path: Path) -> list[tuple[int, str]]:
    members: list[tuple[int, str]] = []
    for lineno, raw in enumerate(path.read_text(encoding="latin-1").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("//") or line.startswith("#"):
            continue
        if "=" not in line:
            raise ValueError(f"{path}:{lineno}: expected id=name")
        raw_id, name = line.split("=", 1)
        members.append((int(raw_id), name.strip()))
    return members


def parse_template_order(path: Path) -> dict[str, dict[int, list[int | str]]]:
    order: dict[str, dict[int, list[int | str]]] = defaultdict(lambda: defaultdict(list))
    current = ""
    bases: dict[tuple[str, int], str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1]
        elif line.startswith("base="):
            raw_pos, kind = line[5:].split(":", 1)
            bases[(current, int(raw_pos))] = kind
        elif line.startswith("index="):
            raw_pos, remainder = line[6:].split(":", 1)
            pos = int(raw_pos)
            kind = bases.get((current, pos), "int")
            if kind == "string":
                if not remainder.startswith('"'):
                    raise ValueError(f"{path}: unquoted string index")
                escaped = False
                chars: list[str] = []
                end = -1
                for i, char in enumerate(remainder[1:], 1):
                    if escaped:
                        chars.append(char)
                        escaped = False
                    elif char == "\\":
                        escaped = True
                    elif char == '"':
                        end = i
                        break
                    else:
                        chars.append(char)
                if end < 0 or remainder[end + 1 : end + 2] != ":":
                    raise ValueError(f"{path}: malformed quoted string index")
                value: int | str = "".join(chars)
            else:
                raw_value, _rows = remainder.split(":", 1)
                value = int(raw_value, 0)
            order[current][pos].append(value)
    return order


def template_blocks(path: Path) -> set[str]:
    """The blocks a committed index has: the cache's files for its table. A
    .compack can name more (243's table 0 dropped column 38's file and kept its
    name); a name with no block is not a file to write."""
    return {line.strip()[1:-1] for line in path.read_text(encoding="utf-8").splitlines()
            if line.strip().startswith("[") and line.strip().endswith("]")}


def quote_value(value: int | str, kind: str) -> str:
    if kind != "string":
        return str(value)
    escaped = str(value).replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def derive_file(
    table_rows: list[tuple[int, dict[int, list[tuple[int | str, ...]]]]],
    schema: Schema,
    file_id: int,
) -> tuple[tuple[str, ...], list[dict[int | str, list[int]]]]:
    if file_id == 0:
        row_ids = [row_id for row_id, _values in table_rows]
        return ("int",), [{0: row_ids} if row_ids else {}]
    column = file_id - 1
    kinds = schema.columns.get(column)
    if kinds is None:
        raise ValueError(f"table {schema.table_id} indexes undeclared column {column}")
    indexes: list[dict[int | str, list[int]]] = [defaultdict(list) for _ in kinds]
    for row_id, values in table_rows:
        for occurrence in values.get(column, []):
            for pos, value in enumerate(occurrence):
                indexes[pos][value].append(row_id)
    return kinds, [dict(index) for index in indexes]


def ordered_values(
    derived: dict[int | str, list[int]],
    hint: list[int | str],
) -> list[int | str]:
    kept = [value for value in hint if value in derived]
    seen = set(kept)
    added = sorted(value for value in derived if value not in seen)
    return kept + added


def render_table(
    stem: str,
    members: list[tuple[int, str]],
    schema: Schema,
    table_rows: list[tuple[int, dict[int, list[tuple[int | str, ...]]]]],
    hint: dict[str, dict[int, list[int | str]]],
    blocks: set[str] | None = None,
) -> str:
    output = [HEADER.format(stem=stem)]
    for file_id, block_name in members:
        if blocks is not None and block_name not in blocks:
            continue
        kinds, indexes = derive_file(table_rows, schema, file_id)
        output.append(f"[{block_name}]\n")
        for pos, kind in enumerate(kinds):
            output.append(f"base={pos}:{kind}\n")
        for pos, (kind, entries) in enumerate(zip(kinds, indexes)):
            for value in ordered_values(entries, hint.get(block_name, {}).get(pos, [])):
                rows = ",".join(str(row) for row in sorted(entries[value]))
                output.append(f"index={pos}:{quote_value(value, kind)}:{rows}\n")
        output.append("\n")
    return "".join(output)


def main() -> int:
    repo = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--content", type=Path, default=repo / "OSRS-Content/osrs-content"
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="fail if any committed index is stale")
    mode.add_argument("--write", action="store_true", help="rewrite stale index files")
    parser.add_argument(
        "--world", action="append",
        help="only this world's indexes besides the tree's (default: every world under pack/)")
    args = parser.parse_args()

    content = args.content.resolve()
    schemas, table_ids = load_schemas(content)
    rows = load_rows(content, table_ids)
    checked = 0
    stale: list[Path] = []
    tree_text: dict[Path, str] = {}

    for path in sorted(tree_dbindex(content).glob("dbindex_*.dbi")):
        table_id = int(path.stem.split("_", 1)[1])
        if table_id not in schemas:
            raise ValueError(f"{path}: no dbtable schema for table {table_id}")
        compack = path.with_suffix(".compack")
        members = parse_compack(compack)
        generated = render_table(
            path.stem, members, schemas[table_id], rows.get(table_id, []), parse_template_order(path),
            template_blocks(path))
        tree_text[path] = generated
        checked += 1
        if generated.encode("utf-8") != path.read_bytes():
            stale.append(path)
            if args.write:
                path.write_text(generated, encoding="utf-8")

    # Each world's own indexes: a table whose rows differ from the tree's.
    for world in (args.world or worlds(content)):
        world_rows = load_rows(content, table_ids, world)
        folder = content / "dbindex" / world
        wanted: dict[Path, tuple[str, bytes]] = {}
        for path in sorted(tree_dbindex(content).glob("dbindex_*.dbi")):
            table_id = int(path.stem.split("_", 1)[1])
            generated = render_table(
                path.stem, parse_compack(path.with_suffix(".compack")), schemas[table_id],
                world_rows.get(table_id, []), parse_template_order(path), template_blocks(path))
            if generated != tree_text[path]:
                wanted[folder / path.name] = (generated, path.with_suffix(".compack").read_bytes())
        have = set(folder.glob("dbindex_*.dbi")) if folder.is_dir() else set()
        for path, (text, compack) in sorted(wanted.items()):
            checked += 1
            if not path.is_file() or path.read_bytes() != text.encode("utf-8") or \
                    path.with_suffix(".compack").read_bytes() != compack:
                stale.append(path)
                if args.write:
                    folder.mkdir(exist_ok=True)
                    path.write_text(text, encoding="utf-8")
                    path.with_suffix(".compack").write_bytes(compack)
        for path in sorted(have - set(wanted)):
            # The world adds nothing to this table any more.
            stale.append(path)
            if args.write:
                path.unlink()
                path.with_suffix(".compack").unlink(missing_ok=True)

    if checked == 0:
        print("gen_dbindex: ERROR: checked zero indexes", file=sys.stderr)
        return 1
    if stale and not args.write:
        print(f"gen_dbindex: {len(stale)} stale of {checked} index files", file=sys.stderr)
        for path in stale[:20]:
            print(f"  {path}", file=sys.stderr)
        return 1
    action = "rewrote" if args.write else "verified"
    print(f"gen_dbindex: {action} {checked} index files; stale={len(stale)}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError) as error:
        print(f"gen_dbindex: ERROR: {error}", file=sys.stderr)
        raise SystemExit(1)
