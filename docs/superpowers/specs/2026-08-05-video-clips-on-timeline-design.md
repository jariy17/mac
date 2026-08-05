# Video clips on the timeline — design

**Status:** proposed
**Date:** 2026-08-05
**Decision:** Phased. **Phase A** ships now (clips as sampled frames on the existing
RGBA timeline, reusing the whole current pipeline). **Phase B** later layers a real
ffmpeg-filtergraph NLE on top. This doc specs A in full and sketches B's shape.

---

## Goal

Let a Mac program place a video clip on a timeline the way it already places a meme,
so `edit { clip "a.mp4"  --- xfade ---  clip "b.mp4"  caption "hi" } => "out.mp4"`
produces an MP4 where the clips play as motion, with transitions and captions.

Today the engine is a **slideshow compositor**: every keyframe is one still
`RenderSurface`; `MacTimeline` generates in-between frames and streams raw RGBA to
ffmpeg. A clip is continuous motion, not a still — so the only question A answers is
**how a clip becomes stills the timeline can hold.** Answer: sample it with ffmpeg.

---

## Phase A — clips as sampled frames

### The one new idea: a clip expands to many keyframes

A `clip "x.mp4"` entry is decoded to N stills (one ffmpeg call), and each still is
added to the timeline as an ordinary keyframe with a short hold. Sampled at 30fps
with a 1-frame-time hold each, the keyframes *are* the clip's frames in order, so it
plays as true motion. Everything downstream — transitions, captions, encoder,
`--plan`, the frame cap — is unchanged because it only ever sees `RenderSurface`s.

```
clip "demo.mp4" trim 2s..8s
      │  ffmpeg -ss 2 -to 8 -i demo.mp4 -vf fps=30 %05d.png   (temp dir)
      ▼
   [png, png, png, ...]        180 stills for a 6s clip
      │  stbi_load (existing)  →  RenderSurface each
      ▼
   addKeyframe + addHold(33ms) per frame        (existing MacTimeline API)
```

No new decoder, no new Platform primitive (extraction is `spawnProbe` — run to exit
code, files land on disk), no change to the encoder or transition code.

### Syntax

Reuse the block engine; add an `edit { }` block that is `gif { }` plus a `clip` entry.
(`gif`/`grid` are contextual keywords checked in `Parser.cpp:561`; `edit` joins them.)

```mac
edit {
    clip "intro.mp4"                 // whole clip, sampled at 30fps
    --- crossfade 300ms easeOut ---  // existing transition, between clips
    clip "demo.mp4" trim 2s..8s      // only seconds 2–8
    @dark "the end" : 2s             // stills still allowed, same as gif
} => "out.mp4";
```

- `clip "<path>"` — path resolves exactly like `@"path"` today: script-relative,
  canonical-containment via `MacMeme::isUnder`, `uploads/` trusted prefix. **Reuse
  `MacMeme::resolveTemplate`'s path logic — do not fork it.**
- `trim A..B` — optional; A/B are durations (`2s`, `500ms`) parsed by the existing
  `parseDuration`. Maps to ffmpeg `-ss A -to B`. Omitted = whole clip.
- Mixing `clip` and `@meme` entries in one block is allowed and free (both are just
  keyframes).
- `caption "text"` **ships in A.** Attached after a `clip`, it draws onto every
  sampled frame of that clip via `MemeRenderer::drawMemeText` (which draws in place
  on an RGBA buffer, independent of image load — confirmed at `MemeRenderer.h:483`).
  Standalone (no preceding clip) = a text card on a blank background, same as
  `@blank "text"`. 30fps is the fixed sample rate.

### Audio

The clip's own audio is the natural cue. Extract it once to a temp `.aac`/`.wav`
(`ffmpeg -i clip.mp4 -vn -ss A -to B clip.aac`) and hand it to the encoder as a
`SoundCue{atMs = clip's start offset on the timeline, path = temp audio}`. The
existing `adelay + amix` chain in `VideoEncoder` places it correctly. A clip with no
audio track just contributes no cue. **Reuse `SoundCue`; add no new audio path.**

### Where the code goes

| Layer | File | Change |
|---|---|---|
| Scanner | `Scanner.h` | nothing — `edit`/`clip`/`trim` are contextual (identifiers checked in parser), same as `gif`/`loop`/`sound` |
| Parser | `Parser.cpp` `gifBlock()` + dispatch at :561 | accept `edit`; parse `clip <string> [trim dur..dur]` as a new `Entry` kind; `..` range token |
| AST | `Expr.h` `GifBlockExpr::Entry` | add optional `clipPath` + `trimStart/trimEnd`; a normal entry keeps `meme`, a clip entry sets `clipPath` |
| Decode | **new** `include/VideoDecoder.h` | `sampleFrames(path, trimStart, trimEnd, fps) -> vector<RenderSurface>` via ffmpeg-to-temp-PNGs + `stbi_load`; `extractAudio(...) -> temp path or ""`. Temp dir cleaned on scope exit (RAII) |
| Interpreter | `Interpreter.h` `visitGifBlockExpr` | for a clip entry: call `VideoDecoder::sampleFrames`, `addKeyframe`+`addHold(1000/fps)` per frame, register the audio cue at the running offset |
| Limits | `GifLimits.h` | **DECIDED (b):** clips sample at full fps; raise the source-frame cap for `edit` blocks. `gif`/`grid` keep `MAX_GIF_FRAMES=500`; add a separate `MAX_EDIT_SOURCE_FRAMES` (set to `MAX_VIDEO_FRAMES=9000`, the encoded ceiling, so the encoded cap is what actually bites — ~5min at 30fps). `MacTimeline` takes the applicable source cap as a field so `edit` and `gif` differ without a second timeline class |
| `--plan` | `MacPlan.h` | a clip's frame count needs ffprobe duration × fps; report it so plan still equals encode |
| Analyzer | `AnalyzerWalk.h` | walk the clip entry (path is a literal), no type inference change |
| Catalog | `MacCatalog.h` | add `clip`/`trim` to the keyword surface if the LSP lists them |
| Docs/tests | `docs/reference/`, `tests/` | `edit` block page, syntax + error + integration tests (missing clip, bad trim range, no-ffmpeg) |

### Landmines (call these out to implementers)

1. **Frame explosion vs. the cap — DECIDED (b).** Clips sample at full fps; `edit`
   uses a raised source cap (`MAX_EDIT_SOURCE_FRAMES = 9000`), so the *encoded* cap
   (`MAX_VIDEO_FRAMES=9000`, ~5min at 30fps) is the real ceiling and a clip over it
   errors clearly rather than being silently downsampled. `gif`/`grid` keep 500. Pass
   the cap into `MacTimeline` as a field; the `>= cap` check in `emitFrames` reads it
   instead of the constant. Memory: 9000 × W×H×4 bytes streams one frame at a time
   (not all held), so the cap bounds duration, not RAM.
2. **Re-encode quality/size.** Every clip frame becomes uncompressed RGBA → libx264.
   That's lossy-in, lossy-out and slow for HD. Document it as A's ceiling; it's the
   reason B exists.
3. **Resolution mismatch.** `MacTimeline` resizes every keyframe to keyframe[0]'s
   size. A portrait clip after a landscape one gets squished. Existing behavior, but
   clips make it common — document, and let B handle fit/letterbox.
4. **Temp file lifetime.** Sampling a clip can write hundreds of PNGs. RAII temp dir,
   removed even on throw. Use `$TMPDIR`, not the output dir.
5. **ffprobe/ffmpeg required at runtime** for any `edit` block — same dependency MP4
   already has; error clearly if absent (reuse `VideoEncoder::missingFfmpegMessage`
   shape).
6. **`trim` validation.** B < A, or B past clip end → clear runtime error anchored to
   the clip token, not a silent empty sample.

### Test plan (Phase A)

- Unit-ish: `edit { clip "tiny.mp4" } => "o.mp4"` → ffprobe shows h264, duration ≈ clip.
- Trim: `trim 1s..2s` → output ≈ 1s.
- Clip + transition + `@` still in one block → encodes, frame count matches `--plan`.
- Clip audio → ffprobe shows an aac stream; silent clip → no audio stream, no crash.
- Errors: missing file, `trim 5s..2s`, ffmpeg absent — each a clean anchored error.
- Regression: existing `gif`/mp4/sound tests stay green (124/60 baseline).

### What A deliberately is NOT

- Not native motion — clips are re-sampled + re-encoded (that's B).
- No picture-in-picture, no speed change, no per-frame effects (that's B). Captions
  ARE in A (single caption per clip, drawn on every frame); animated/positioned
  overlays are B.
- No multi-track — one linear sequence, like `gif` today.

`// ponytail:` A reuses the entire still pipeline; the only genuinely new code is
VideoDecoder (a thin ffmpeg-to-PNG shim) and one Entry kind. Ceiling: re-encode cost
+ no per-frame effects. Upgrade path is B.

---

## Phase B — filtergraph NLE (sketch, not specced here)

When A's ceiling (re-encode cost, no native motion, no per-frame overlay) starts to
matter, Mac stops being the pixel engine and instead **emits one ffmpeg
`filter_complex`**: clips are `-i` inputs; `trim`/`setpts` cut and speed; `xfade`
(ffmpeg's ~50 transitions) between clips; `drawtext`/`overlay` for captions and PiP;
native audio mapped through. This is what CapCut/Premiere do internally — clips keep
their own frames and framerate, so there's no re-sample and no quality loss.

Cost: retires the hand-written transition loops and the `stb` text renderer in favor
of ffmpeg filters, new output path, meaningfully bigger surface. Worth its own doc
when we get there. A's `edit { }` syntax is designed to survive the swap — same block,
same `clip`/`trim`/`--- transition ---`, different engine underneath.

---

## Open questions

1. ~~Source-frame cap policy for `edit`~~ — **DECIDED (b):** raise the cap
   (`MAX_EDIT_SOURCE_FRAMES = 9000`), sample at full fps, error past the encoded
   ceiling rather than downsample.
2. ~~Default sample fps~~ — **DECIDED: 30fps.**
3. ~~Does `caption` ship in A~~ — **DECIDED: yes, in A.** `caption "text"` on a clip
   draws the text onto every sampled frame of that clip via the existing
   `MemeRenderer::drawMemeText` seam (text-draw is already separable from image load).
   Bare `caption "text"` with no preceding clip = a still text card (blank bg), same
   as an `@blank` frame.
