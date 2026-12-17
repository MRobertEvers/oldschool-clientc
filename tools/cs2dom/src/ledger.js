/*
 * Ids.
 *
 * An interface id and a script id are not properties of a build — they are
 * properties of the content tree, and other things point at them: the server sends
 * a component uid, a varc binding names a script, a saved layout remembers an
 * interface. So ids are allocated once, written down, and never reused. The pack
 * files are where they are written down, because they are already the world's
 * authority: `pack/<world>/3_interfaces.pack` and `pack/<world>/12_clientscripts.pack`
 * are what cachepack reads to decide what an archive id means and which file it
 * packs, and a name with no line in them is an asset that does not get written at
 * all. A new name's line names the world's new file, `file("<world>/<name>")`.
 *
 * A pack file is hand-kept source: a new name appends its one line, and no other
 * line of the file changes.
 *
 * Allocation only ever appends past the highest id in the file. A name that
 * disappears from the sources keeps its line, and its id stays spent: recycling it
 * would silently hand one script's id to a different script, and everything that
 * remembered the old one would then be pointing at the new one.
 */

import { readFileSync, writeFileSync, existsSync } from 'node:fs';
import { join } from 'node:path';

import { splitPackName } from './pack.js';

export class PackFile {
    /** `world`: a new name's line names its file, file("<world>/<name>"). */
    constructor(path, world = null) {
        this.path = path;
        this.world = world;
        this.byName = new Map();
        this.byId = new Map();
        this.added = [];
        this.text = '';
        this.spaced = false;

        if( existsSync(path) ) {
            this.text = readFileSync(path, 'utf8');
            for( const rawLine of this.text.split('\n') ) {
                const line = rawLine.trim();
                if( !line ) continue;
                if( line.startsWith('//') || line.startsWith(';') || line.startsWith('#') ) continue;
                const split = line.indexOf('=');
                if( split < 0 ) continue;
                const id = Number.parseInt(line.slice(0, split), 10);
                const { name } = splitPackName(line.slice(split + 1));
                if( Number.isNaN(id) ) continue;
                if( /\s=\s/.test(line) ) this.spaced = true;
                this.byName.set(name, id);
                this.byId.set(id, name);
            }
        }
    }

    /** The id this name already has, or the next free one. */
    idFor(name) {
        const existing = this.byName.get(name);
        if( existing !== undefined ) return existing;

        let id = 0;
        for( const known of this.byId.keys() )
            if( known >= id ) id = known + 1;

        this.byName.set(name, id);
        this.byId.set(id, name);
        this.added.push(id);
        return id;
    }

    has(name) {
        return this.byName.has(name);
    }

    /** Append the new names' lines; every line already there stays as it is. */
    write() {
        if( !this.added.length ) return false;
        const eol = this.text.includes('\r\n') ? '\r\n' : '\n';
        const equals = this.spaced ? ' = ' : '=';
        const lines = this.added.map((id) => {
            const name = this.byId.get(id);
            const file = this.world ? ` file("${this.world}/${name}")` : '';
            return `${id}${equals}${name}${file}`;
        });
        const head = this.text && !this.text.endsWith('\n') ? this.text + eol : this.text;
        writeFileSync(this.path, head + lines.join(eol) + eol);
        this.text = head + lines.join(eol) + eol;
        this.added = [];
        return true;
    }
}

export class Ledger {
    /** The world's ids: its pack/<world>/ index packs. */
    constructor(contentDir, world) {
        if( !world )
            throw new Error('Ledger: a world is required (its pack/<world>/ holds the ids)');
        const pack = join(contentDir, 'pack', world);
        this.interfaces = new PackFile(join(pack, '3_interfaces.pack'), world);
        this.scripts = new PackFile(join(pack, '12_clientscripts.pack'), world);
    }

    interfaceId(name) {
        return this.interfaces.idFor(name);
    }

    scriptId(name) {
        return this.scripts.idFor(name);
    }

    write() {
        const wrote = [];
        if( this.interfaces.write() ) wrote.push(this.interfaces.path);
        if( this.scripts.write() ) wrote.push(this.scripts.path);
        return wrote;
    }
}
