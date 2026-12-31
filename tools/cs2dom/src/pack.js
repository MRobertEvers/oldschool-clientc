/* Shared parsing for cachepack's `id=name [hash provenance]` symbol files. */

import { readFileSync } from 'node:fs';
import { join } from 'node:path';

/**
 * The content tree's own revision folder, `<contentDir>/pack/<rev>`, with
 * `rev` meta.ini's `[cache] rev_name` (3rd/rscache/src/rscache_nameids.h,
 * RSCache_TreePackDir). It holds the tree's pack files and name tables; there
 * is no pack/ root. Throws when the tree names no revision.
 */
export function treePackDir(contentDir) {
    const meta = readFileSync(join(contentDir, 'meta.ini'), 'utf8');
    let section = '';
    for( const raw of meta.split(/\r?\n/) ) {
        const line = raw.replace(/[;#].*$/, '').trim();
        const header = /^\[(.*)\]$/.exec(line);
        if( header ) { section = header[1].trim(); continue; }
        const pair = /^([^=]+?)\s*=\s*(.+)$/.exec(line);
        if( section === 'cache' && pair && pair[1] === 'rev_name' ) return join(contentDir, 'pack', pair[2]);
    }
    throw new Error(`${join(contentDir, 'meta.ini')} names no [cache] rev_name: its pack/<rev>/ is not known`);
}

/* `name [hashname("..")|hashcode(N)] [file("path")]`: the file() field, when
 * present, is last (docs/PACK_REVCONFIG.md). */
const PACK_SUFFIX = /^(.*?)((?:\s+hash(?:name|code)\s*\((?:"[^"]*"|[^)]*)\))?(?:\s+file\s*\("([^"]*)"\))?)\s*$/;

/**
 * Split the canonical asset name from cachepack's optional hash annotation and
 * file() field. `suffix` is everything after the name, kept verbatim so a
 * rewritten line keeps both; `file` is the file() path or ''.
 */
export function splitPackName(value) {
    const text = String(value ?? '').trim();
    const match = PACK_SUFFIX.exec(text);
    return match
        ? { name: match[1].trim(), suffix: match[2], file: match[3] ?? '' }
        : { name: text, suffix: '', file: '' };
}

/**
 * The file() a pack line gives `name` in the index pack at `pack`, or ''
 * when no line names it (or its line names no file).
 */
export function packLineFile(pack, name) {
    for( const raw of readFileSync(pack, 'utf8').split('\n') ) {
        const line = raw.replace(/\/\/.*$/, '').trim();
        if( line.startsWith(';') || line.startsWith('#') ) continue;
        const split = line.indexOf('=');
        if( split < 1 ) continue;
        const parsed = splitPackName(line.slice(split + 1));
        if( parsed.name !== name ) continue;
        return parsed.file;
    }
    return '';
}

/**
 * Where an asset's source lives: `<contentDir>/<folder>/<file>.<ext>`, with
 * `<file>` the file() of its line in the index pack `packFile` (`osrs243/<name>`,
 * `osrs1/<n>` -- Jagex assets sit in the folder of the first cache that had
 * them). With `world`, the pack is the world's, pack/<world>/<packFile>, and an
 * asset no line places is the world's new file, `<folder>/<world>/<name>`
 * (tools/content_layout.py); without one, the tree's revision folder's pack
 * and the top of `<folder>`.
 */
export function assetPath(contentDir, packFile, folder, name, ext, world = null) {
    const pack = world ? join(contentDir, 'pack', world, packFile) : join(treePackDir(contentDir), packFile);
    const stem = packLineFile(pack, name) || (world ? `${world}/${name}` : name);
    return join(contentDir, folder, `${stem}.${ext}`);
}

/** Where an interface's source lives (assetPath over 3_interfaces.pack). */
export function interfacePath(contentDir, name, ext, world = null) {
    return assetPath(contentDir, '3_interfaces.pack', 'interfaces', name, ext, world);
}

/** Where a clientscript's source lives (assetPath over 12_clientscripts.pack). */
export function clientscriptPath(contentDir, name, world = null) {
    return assetPath(contentDir, '12_clientscripts.pack', 'clientscripts', name, 'cs2', world);
}

/** Return only the canonical name used by source filenames and runtime lookup. */
export function packName(value) {
    return splitPackName(value).name;
}
