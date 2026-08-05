# Sound bite credits

## STATUS: GENERATED PLACEHOLDERS - NOT RELEASE READY

Every `.wav` in this directory is a **synthetic placeholder generated with
ffmpeg's `lavfi` sources** (sine tones, pink/brown noise, tremolo). None of it
is sourced audio, none of it has provenance, and none of it sounds good. They
exist so the `sound` cue feature has something to resolve and so the tests can
assert a real audio stream in the output.

**These files must be replaced with CC0 / public-domain audio before release.**

**Licensing sign-off is pending.** The repo had shipped no audio before this,
so there is no precedent to follow. A human needs to approve the sourcing, and
this file must then record per-file provenance (source URL, author, license,
date retrieved) for each replacement bite.

## The bites

| Name | Suggested use | Placeholder generated from | Length |
|---|---|---|---|
| `whoosh` | panel-to-panel slide | pink noise, highpass 300Hz, swept gain | 0.34s |
| `ding` | step complete | 1760Hz sine, exponential decay | 0.30s |
| `chime` | sequence complete | 1046.5Hz sine, slow decay | 0.80s |
| `riser` | build tension into a reveal | 200Hz sine, rising gain | 1.20s |
| `boom` | punchline landing | 70Hz sine, fast decay | 0.50s |
| `record_scratch` | the "wait, what?" beat | brown noise, lowpass 1800Hz, 7Hz wobble | 0.60s |
| `click` | UI action in a tutorial | 2200Hz sine, very fast decay | 0.06s |
| `error` | the thing that went wrong | 180Hz sine, 14Hz tremolo | 0.45s |

All are mono, 22050Hz, 16-bit PCM WAV. Total 196 KB.

## Replacing a bite

Drop the replacement in this directory under the same base name. Any extension
ffmpeg decodes works (`wav`, `mp3`, `m4a`, `aac`, `ogg`, `flac`) - resolution
tries them in that order, so remove the old `.wav` when replacing it with a
different format. Record its provenance in the table above.
