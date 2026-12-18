// The build's identity. FILES holds, per file the viewer fetches, a short hash
// it puts in the URL as `?v=` (so a browser may keep the file until it
// changes) and the size progress is counted against. This is the source
// tree's copy; the build writes the real one beside wf-core.wasm
// (stage-build-id.cmake).
export const BUILD_ID = 'dev';
export const FILES = {};
