import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';

const read = (path) => readFileSync(new URL(path, import.meta.url));

try {
    const { version } = JSON.parse(read('./package.json'));
    const { PACKAGE_VERSION, FILES } = await import('./wf-build.js');
    if (PACKAGE_VERSION !== version)
        throw new Error(`The staged runtime was built for ${PACKAGE_VERSION}, expected ${version}.`);
    if (!read('./LICENSE.FrostFace').length || !read('./wf-core.js').includes('_wf_face_load'))
        throw new Error('The staged runtime must include FrostFace facial animation and its license.');

    for (const [path, { hash }] of Object.entries(FILES)) {
        const actual = createHash('sha256').update(read('./' + path)).digest('hex').slice(0, 12);
        if (actual !== hash) throw new Error(`The staged file ${path} does not match wf-build.js.`);
    }
} catch (error) {
    console.error(error.message);
    console.error('Build wf_web with FrostFace enabled, then pack or publish build-web/web/whiteout-js-viewer.');
    process.exitCode = 1;
}
