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

const HASH_SUFFIX = /^(.*?)(\s+hash(?:name|code)\s*\([\s\S]*\))\s*$/;

/** Split the canonical asset name from cachepack's optional hash annotation. */
export function splitPackName(value) {
    const text = String(value ?? '').trim();
    const match = HASH_SUFFIX.exec(text);
    return match
        ? { name: match[1].trim(), suffix: match[2] }
        : { name: text, suffix: '' };
}

/** Return only the canonical name used by source filenames and runtime lookup. */
export function packName(value) {
    return splitPackName(value).name;
}
