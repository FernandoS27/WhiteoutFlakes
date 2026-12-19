// Bundle check: the shader bundles the web core asks for by name, against
// packages/whiteout-js-viewer/shader-bundles.txt, the list the package ships.
// A name the engine asks for and the list lacks is a bundle the viewer would
// never fetch; a listed bundle no code names is shipped for nothing.
//
// Usage: node tools/web_viewer/gate/bundle-check.mjs [--build <dir>]
//
// Reads the sources the web build compiles from <dir>/build.ninja (default
// build-web), so code a switch leaves out is not counted. Names built at run
// time (the Diablo retail programs) are not seen; their games are off on web.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const REPO = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../../..');
const argv = process.argv.slice(2);
const at = argv.indexOf('--build');
const BUILD = path.resolve(REPO, at >= 0 ? argv[at + 1] : 'build-web');

const listed = new Map(); // 'vs/sprite' -> family
const manifest = path.join(REPO, 'packages/whiteout-js-viewer/shader-bundles.txt');
for (const line of fs.readFileSync(manifest, 'utf8').split(/\r?\n/)) {
    const m = /^\s*([a-z]+)\s+([a-z0-9_/]+)\s*$/.exec(line);
    if (m) listed.set(m[2], m[1]);
}

const ninja = fs.readFileSync(path.join(BUILD, 'build.ninja'), 'utf8');
const sources = new Set();
for (const m of ninja.matchAll(/^build [^\n]*?\.(?:cpp|cc)\.o: CXX_COMPILER__\S+ (\S+\.(?:cpp|cc))/gm)) {
    const src = path.resolve(BUILD, m[1].replace(/\$:/g, ':').replace(/\$ /g, ' '));
    if (src.startsWith(path.join(REPO, 'src')) || src.startsWith(path.join(REPO, 'packages'))) sources.add(src);
}
if (!sources.size) {
    console.error('no sources found in ' + path.join(BUILD, 'build.ninja'));
    process.exit(2);
}

const asked = new Map(); // 'vs/sprite' -> 'file:line'
const STAGE = { Vertex: 'vs', Pixel: 'ps' };
for (const src of sources) {
    const text = fs.readFileSync(src, 'utf8');
    const where = (index) => path.relative(REPO, src).replace(/\\/g, '/') + ':' +
                             (text.slice(0, index).split('\n').length);
    for (const m of text.matchAll(/Acquire\(\s*gfx::ShaderStage::(Vertex|Pixel)\s*,\s*"([^"]+)"/g)) {
        asked.set(STAGE[m[1]] + '/' + m[2].toLowerCase(), where(m.index));
    }
    // A program's definition: {bls::GxShaderID::X, "VS", "PS"}.
    for (const m of text.matchAll(/\{\s*bls::GxShaderID::\w+\s*,\s*"([^"]+)"\s*,\s*"([^"]+)"/g)) {
        asked.set('vs/' + m[1].toLowerCase(), where(m.index));
        asked.set('ps/' + m[2].toLowerCase(), where(m.index));
    }
}

const missing = [...asked].filter(([name]) => !listed.has(name));
const unused = [...listed.keys()].filter((name) => !asked.has(name));
console.log(`${sources.size} sources compiled into the web core ask for ${asked.size} bundles; ` +
            `shader-bundles.txt lists ${listed.size}.`);
for (const [name, from] of missing) console.log(`  MISSING from the list: ${name} (asked at ${from})`);
for (const name of unused) console.log(`  LISTED, never asked for: ${name}`);
if (missing.length || unused.length) process.exit(1);
console.log('  every bundle asked for is listed, and every listed one is asked for');
