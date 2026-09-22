# stb_vorbis (sezero fork)

`stb_vorbis.c` is one file, vendored **unmodified**, from Ozkan Sezer's
maintained fork of Sean Barrett's Ogg Vorbis decoder:

| | |
|---|---|
| Branch | <https://github.com/sezero/stb/tree/stb_vorbis-sezero> |
| Commit | `dd0c5eccaf092012b531d69d595fb587ece79571` (2026-07-13) |
| SHA-256 | `6f4805310469cd087e771c30866d5259a0725905a8eff06cfcb406c0ce41e68c` |

The hash is over the file as published, with LF line endings. A Windows
checkout with `core.autocrlf` turns it into CRLF, so check the committed blob
instead: `git show HEAD:externals/stb_vorbis/stb_vorbis.c | sha256sum`.

**Licence:** the file's own, at its bottom: MIT or public domain, whichever you
prefer. Copyright (c) 2017 Sean Barrett.

**Why the fork and not `nothings/stb`:** upstream v1.22 has not changed since
2021 and carries eleven unfixed CVEs (CVE-2023-45675 … 45682, CVE-2026-5316,
-5317, -89266). It fails 13 sanitizer reproducers under AddressSanitizer; this
commit fails none, and decodes Warcraft III's Vorbis bit-identically to
upstream. SDL_mixer and SDL_sound take their copies from this branch.

**Who includes it:** only [tools/common/audio_decode.cpp](../../tools/common/audio_decode.cpp),
which includes it twice: once at the top as a header, and once as that file's
last line for the implementation. The comment there says why it must stay last.
The file does not compile with `STB_VORBIS_NO_INTEGER_CONVERSION`, because the
fork's `fixup_current_playback_loc` sits inside that option's `#ifndef`, so that
option stays off.

**How to update:**
1. Take the branch tip and replace `stb_vorbis.c` with it, unmodified.
2. Re-run the reproducer arm of G-A1 in `AUDIO_OGG_PLAN.md`. It fetches the
   fork's `TESTS-VORBIS/` at the new commit, plus the CVE-2026-5316/5317 PoCs,
   and runs them under AddressSanitizer. Expect zero reports.
3. Run `audio_decode_test`, with `WDX_AUDIO_CORPUS_SWEEP=1` if a Warcraft III
   install is present.
4. Record the new commit and hash in the table above.
