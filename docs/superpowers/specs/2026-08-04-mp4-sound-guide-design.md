# MP4, Sound Bites, and Agent-Authored Guides - Design

Status: proposal
Date: 2026-08-04
Target: v0.14.0 (minor - new syntax, new native functions, new CLI mode)

## Problem

Three gaps, one theme: Mac can produce a silent GIF and nothing else.

1. **No MP4.** GIF is 256 colors, no audio, and huge. Every place a meme
   actually gets shared (Slack, Teams, phones, docs, Chorus) prefers MP4.
2. **No sound.** A transition between panels is the natural place for a
   whoosh/ding/riser, and there is nowhere to put one. GIF cannot carry audio
   at all, so sound and MP4 are the same feature - sound forces MP4.
3. **No step-by-step construct.** An agent asked to "make a tutorial video"
   today has to hand-roll a `timeline`, hand-number the steps, and separately
   write the prose. The numbering drifts from the narration on the first edit.

## Correction: there is no `timeline` block

An earlier draft of this document used `timeline { ... }` throughout. **That syntax
does not exist.** Verified against the built binary: `timeline {` is a parse error
(`Expected ';' after expression`). `src/Parser.cpp:561` only dispatches `gif` and
`grid`; the comment on line 558 saying "gif, timeline, grid" is stale, and
`tests/timeline/basic.mac` states "unified - replaces timeline". `MacTimeline` is an
internal C++ class auto-selected by `visitGifBlockExpr` when an entry carries a
`--- transition ---`.

All examples below therefore use `gif { }`. Sound cues, transitions, and MP4 output
all attach to `gifBlock()` / `GifBlockExpr`. The README's "Timeline Block" section
documents syntax that does not work and should be fixed separately.

## Non-goals

- Writing an H.264 encoder. Mac shells out to `ffmpeg`.
- Audio mixing, ducking, EQ, music beds. One sound bite per cue, that is it.
- Speech synthesis / narration voiceover.
- Per-sound volume and offset knobs (see Deferred).

---

## Feature 1: MP4 output

Extension-driven, like the existing GIF/PNG split in `SaveFunction`. No new
syntax, no new block.

```mac
gif loop {
    @dark 480x480 "3" : 500ms
    @dark 480x480 "2" : 500ms
    @dark 480x480 "GO!" : 1s
} => "countdown.mp4";        // <- was .gif, everything else identical
```

Works anywhere `=> "x.gif"` works: `gif` blocks, `timeline` blocks,
`Gif().save("x.mp4")`, and `expr |> save("x.mp4")`.

### Implementation

`MacGif::save` / `MacTimeline::save` already own the frame walk.
Add a sibling `saveVideo(path)` that reuses `renderFrames()` and pipes
raw RGBA to ffmpeg's stdin:

```
ffmpeg -y -f rawvideo -pix_fmt rgba -s <W>x<H> -r 30 -i - \
       -c:v libx264 -pix_fmt yuv420p -crf 20 -movflags +faststart <out>
```

Variable per-frame delays become frame repeats at a constant 30fps -
`repeat = round(delayCs * 30 / 100)`, minimum 1. This is the same
normalization the GIF encoder already does in reverse (`ms -> centiseconds`).

Three details that are easy to get wrong:

- **yuv420p needs even dimensions.** `@dark 481x481` silently fails to encode.
  Pad to even with the existing `layout` helpers before handing frames over.
- **ffmpeg may be absent.** Probe once, cache the result. If missing:
  `MP4 output requires ffmpeg. Install it, or save as .gif instead.` Never a
  silent fallback to GIF - a wrong-format file is worse than an error.
- **Command injection.** Output paths come from user scripts. Reuse
  `toOutputPath()` sanitization and pass argv without a shell
  (`posix_spawn`/`CreateProcess`), not `popen` with a built string.
  `platform::popenRead` is read-only and single-string; this needs a new
  `platform::spawnWrite(argv, stdinBytes)`.

### Customer example

```mac
effect cinematic = contrast(1.15) >> vignette;

gif loop {
    @two_panel { top: "Sprint planning" bottom: "2 points, easy" } |> cinematic : 3s
    --- crossfade 400ms easeInOut ---
    @two_panel { top: "Day 4"          bottom: "why is it 13 points" } |> cinematic : 3s
    --- fadeBlack 500ms ---
    @dark "ship it" : 2s
} => "sprint.mp4";
```

Output: 8.9s H.264, ~180 KB. The same timeline as a GIF is ~4 MB.

---

## Feature 2: Sound bites on frames and transitions

`sound` is a contextual keyword (parsed as an identifier and checked in the
parser), exactly like the existing `loop`, `gif`, and `grid`. No scanner change.

### Syntax

```
<meme> : <duration> [sound <name-or-path>]
--- <transition> <duration> [easing] [sound <name-or-path>] ---
```

A bare name resolves from the built-in bite library; a quoted path resolves
relative to the script directory, the same rule `@"photo.png"` already uses.
See "Custom sounds" below - customer-supplied audio is a first-class case,
not an escape hatch.

```mac
gif {
    @meme.shrek_smirk "step one" : 2s  sound ding
    --- slideLeft 300ms easeOut sound whoosh ---
    @meme.girl_side_eye "step two" : 2s
    --- zoom 400ms bounce sound "assets/mine/airhorn.wav" ---
    @dark "done" : 2s  sound chime
} => "steps.mp4";
```

### Semantics

- A frame cue starts at that frame's start time. A transition cue starts at
  the transition's start time. That is the whole timing model.
- Cues are not clipped to their frame. A 2s riser under a 500ms transition
  keeps playing over the next frame, which is the musically correct behavior
  and also the lazy one.
- **Saving to `.gif` with cues present is a warning, not an error:**
  `2 sound cues ignored - GIF cannot carry audio. Save as .mp4 to keep them.`
  Warn rather than fail so `=> "x.gif"` stays a valid quick preview.

### Implementation

`MacTimeline` gains `std::vector<Cue> cues` where `Cue { int atMs; std::string path; }`.
Frame start times are already implicit in the `holds`/`transitions` walk in
`emitFrames` - thread a running `elapsedMs` through it and the offsets fall out.
`saveVideo` then adds one `-i <bite>` per cue and one `adelay`/`amix` chain:

```
-filter_complex "[1:a]adelay=0|0[a1];[2:a]adelay=2000|2000[a2];
                 [a1][a2]amix=inputs=2:normalize=0[out]" -map 0:v -map "[out]"
```

`normalize=0` matters - ffmpeg's default `amix` normalization makes every bite
quieter as you add more cues, which reads as a bug.

### Sound-driven duration

Cutting on a beat is the whole reason to attach audio to a transition, and
hand-typing `--- crossfade 340ms ---` to match a 340ms whoosh is exactly the
kind of number that rots the first time the bite is re-cut. So durations can be
delegated to the sound: write `sound` where a duration goes.

```
--- <transition> sound <bite> [easing] ---     // transition lasts the bite
<meme> : sound <bite> [sound <bite>]           // frame holds for the bite
```

```mac
gif {
    @"step1.png" "1. Install" : 2s  sound click
    --- crossfade sound whoosh easeOut ---     // 340ms, however long whoosh is
    @"step2.png" "2. Configure" : sound "audio/narration_02.wav"
    --- wipe 250ms ease ---                    // explicit still works
    @"step3.png" "3. Ship it" : 3s  sound chime
} => "guide.mp4";
```

The frame form is the more valuable of the two: `: sound "narration_02.wav"`
means a step holds exactly as long as its voiceover, which is the single most
tedious number to maintain by hand in a long guide.

Implementation is small because the duration is *known before rendering*.
`parseDuration` (`Parser.cpp:961`) gains a sibling that returns a
duration-or-cue-reference, and the interpreter resolves the reference by probing
the file:

```
ffprobe -v error -show_entries format=duration -of csv=p=0 <bite>
```

ffprobe ships with ffmpeg, which sound already requires, so no new dependency.
Probe results cache per path - a bite used twelve times is probed once. When
probing fails, error rather than guess: a silently-wrong 2s default would be
worse than a missing file, because the render succeeds and looks subtly off.

Two guardrails:

- **Clamp long bites.** A 4-minute mp3 as a transition duration would generate
  7200 frames and blow `MAX_GIF_FRAMES`. Clamp to a `MAX_SOUND_DRIVEN_MS`
  (10s proposed) and warn: `whoosh is 4m12s - clamped transition to 10s`.
- **A frame hold is not clipped, a transition is.** Frame cues already overrun
  into the next frame by design (see Semantics); a sound-driven *transition*
  duration is different - the transition ends when the bite does, which is the
  point.

### Effects, and why they are not included

"Finish the effect based on the sound" does not have a small answer, because
**effects have no time axis at all today.** Every function in `MemeEffects.h`
is `(pixels, w, h, amount)` - a single still-image transform with no notion of
progress. `|> glitch` on a timeline entry applies identically to every frame of
that entry. There is nothing to stretch to a sound's length.

Making `|> pixelate(4) over sound riser` work means introducing animated
effects: an effect that takes `t` in 0..1 and interpolates its parameters
across a frame range. That is a genuinely bigger feature than sound cues - new
AST, per-frame effect application (currently effects run once per entry, not
once per frame, so it is also a real cost increase), and a decision about what
"animating" means for each of the 19 existing effects.

Worth doing, and it pairs beautifully with audio - a `riser` under a
`pixelate(1) -> pixelate(20)` ramp is a genuinely good moment. But it is a
separate proposal, and folding it in here would double the size of this one.
Recommend shipping sound-driven *transition and frame* durations now, and
animated effects as a follow-on that reuses the same probe machinery.

### Bite library

New `assets/sounds/`, sibling to the existing `assets/emoji`, `assets/fonts`,
`assets/templates`. Resolution mirrors `MacMeme::resolveTemplate`, including
its canonical-path traversal check.

| Name | Use |
|---|---|
| `whoosh` | panel-to-panel slide |
| `ding` | step complete |
| `chime` | sequence complete |
| `riser` | build tension into a reveal |
| `boom` | punchline landing |
| `record_scratch` | the "wait, what?" beat |
| `click` | UI action in a tutorial |
| `error` | the thing that went wrong |

**Licensing is a real constraint, not a footnote.** These must be CC0 /
public-domain sourced with provenance recorded in `assets/sounds/CREDITS.md`.
The repo currently ships no audio and has no precedent for it, so this is the
one part of the proposal that needs a human to approve the sourcing.

### Custom sounds

Customers must be able to use their own audio. Three forms, in the order
`resolveSound` tries them. Their precedent in the image path differs per form,
so it is spelled out rather than asserted:

| Form | Image equivalent today |
|---|---|
| quoted path | exact - `@"photo.png"`, `scriptDir()` + canonical guard |
| dotted name | code path exists, but resolves against the *install* dir or CWD, not the script dir (see caveat) |
| `sounds` block | none - no user syntax declares a template. `style`/`effect` are the precedent instead |

**1. Quoted path - script-relative.** The everyday case.

```mac
gif {
    @dark "our quarterly numbers" : 3s  sound "audio/fanfare.wav"
    --- crossfade 300ms sound "audio/record_scratch.wav" ---
    @dark "before the reorg" : 3s
} => "numbers.mp4";
```

Resolution and the traversal guard are identical to `resolveTemplate`:
canonical path must stay under `scriptDir()`, so `sound "../../.ssh/id_rsa"`
is rejected. Absolute paths are honored for CLI users, same as `=> "/tmp/x.mp4"`.

**2. Dotted name - a personal bite library.** `@meme.shrek_smirk` resolves
`assets/templates/meme/shrek_smirk.png` from a dotted name, filesystem-driven
with no registration step. Sounds reuse that lookup against `assets/sounds/`:

```mac
// drop files in assets/sounds/acme/, then reference them by name
@caption_bar "Deploy complete" : 2s  sound acme.jingle
@caption_bar "Rollback"        : 2s  sound acme.sad_trombone
```

**Caveat - the image version is not actually script-relative.** Read
`MacMeme.h:108-116`: the dotted branch tries `binaryDir() + "/assets/templates/<cat>/"`
then the bare relative `assets/templates/<cat>/` (i.e. the process CWD). It
never consults `scriptDir()`, and `assets/templates/` ships only `meme/`. So a
customer dropping `assets/templates/acme/` next to their *script* gets a miss
unless they happen to run from that directory - dotted names are effectively a
bundled-asset mechanism today, not a bring-your-own one.

Two options, and this one is a genuine decision rather than a default:

- **(a)** Have `resolveSound` also try `scriptDir()`, making dotted sounds
  work the way customers will expect, and accept that sounds and images
  disagree until images are fixed to match.
- **(b)** Match the image behavior exactly - bundled-only - and let form 1 and
  form 3 carry the custom case.

Recommend (a): a bring-your-own bite library is the whole point of the form,
and (b) makes it dead weight. It does mean `@meme.*` and `sound *.*` differ in
search path, which is a wart worth fixing on the image side separately.

**3. `sounds` block - naming bites once, at the top.** For scripts that reuse
the same cue in twelve places, so a path change is one edit:

```mac
sounds {
    fanfare: "audio/fanfare.wav"
    oof:     "audio/oof.mp3"
}

guide "Quarterly review" {
    step "The good news" : 3s  sound fanfare { @dark "revenue up" }
    step "The other news" : 3s sound oof     { @dark "costs up more" }
}  => "review.mp4";
```

This is deliberately the same shape as the existing `effect name = ...;` and
`style name { ... }` declarations (`Stmt.h:196` `StyleStmt`, `Stmt.h:229`
`EffectStmt`) - a customer who has written a `style` block already knows this
syntax. Names declared in `sounds` shadow built-ins, so a customer can override
`whoosh` with their own without renaming their cues.

**No image equivalent exists.** There is no `templates { ... }` block - the
only way to name an image is the built-in map or an inline `@"path"`.
`MacMeme::addTemplate` exists but has zero callers outside the analyzer's
separate same-named method, so it is dead code from the language's point of
view. So `sounds` is new surface area justified by cue reuse (the same bite
lands in a dozen places in a long guide, where an image usually appears once),
not by symmetry with images. If that reuse argument does not land, cut this
form and keep 1 and 2 - it is the most droppable piece of the proposal.

### Accepted formats

Whatever ffmpeg decodes: wav, mp3, m4a/aac, ogg, flac. No transcode step in
Mac - the bite is an `-i` input and ffmpeg handles it.

Validation happens at resolve time, not encode time, so an agent finds out
about a bad path from `mac --plan` rather than 40 seconds into a render:

- Missing file: `sound "audio/fanfare.wav" - file not found (looked in
  <scriptDir>/audio/fanfare.wav)`. Lists the paths tried, like a good
  import error.
- Undecodable file: report ffmpeg's own stderr line rather than swallowing it.
- Traversal or symlink escaping `scriptDir()`: rejected, no fallback.

Custom sounds appear in `mac --catalog=sounds` alongside the built-ins, tagged
`"source": "custom"` with their resolved path, so an agent inspecting a
customer's project sees the real available set rather than assuming the
built-in eight.

### Customer example

```mac
// Onboarding: three beats, each with its own cue
gif {
    @caption_bar "1. Install the CLI"    : 2500ms  sound click
    --- wipe 250ms ease sound whoosh ---
    @caption_bar "2. Run `mac init`"     : 2500ms  sound click
    --- wipe 250ms ease sound whoosh ---
    @caption_bar "3. Ship your first meme" : 3s    sound chime
} => "onboarding.mp4";
```

---

## Feature 3: `guide` block - CUT

A `guide` block (one declaration emitting an .mp4 plus .guide.json and
.guide.md sidecars, with auto step badges) was proposed here and cut by the
user before implementation. Not built, not scoped.

The underlying need - an agent authoring a step-by-step guide - is served by
`timeline` + `sound` + `.mp4`, which is what this proposal now delivers. If
the sidecar/numbering drift problem it addressed becomes real, it can be
revived from git history of this file.

## Feature 4: Two small agent affordances

Both extend machinery that already exists, and both are cheap.

### 4a. Catalog selectors

`mac --catalog` is already the discovery surface for agents. Add three
selectors so a freshly-started agent can enumerate the new features instead of
guessing at them:

```bash
mac --catalog=sounds       # bite names, durations, suggested use
mac --catalog=formats      # {"gif": {...}, "mp4": {"available": true, "ffmpeg": "7.1"}}
mac --catalog=transitions  # types + easings, currently only in prose docs
```

`formats` is the important one: it is how an agent learns MP4 is unavailable
*before* generating a 40-line script that cannot be saved.

### 4b. `mac --plan <file>`

Parse, resolve, and report the render plan as JSON without rendering a pixel.

```bash
$ mac --plan deploy_guide.mac
{
  "outputs": [
    {"path": "deploy_guide.mp4", "format": "mp4", "durationMs": 10200,
     "dimensions": [1280, 720], "frames": 306, "cues": 4,
     "estimatedBytes": 412000}
  ],
  "assets": {"missing": ["screens/slack.png"]},
  "warnings": []
}
```

An agent iterating on a 30-step guide currently pays a full encode to find out
it typo'd an asset path. `--plan` makes that loop ~free. It reuses the
resolution work `--analyze` already does.

---

## Layer checklist

Per `AGENTS.md`, tracked per feature:

| Layer | MP4 | Sound | `guide` | Affordances |
|---|---|---|---|---|
| Scanner | - | - (contextual) | - (contextual) | - |
| Parser | - | yes (cue + `sounds` block) | yes | - |
| AST (`Expr.h`) | - | yes (cue on entry) | yes | - |
| Interpreter | - | yes | yes | - |
| Resolver | - | - | yes | - |
| AstPrinter | - | yes | yes | - |
| NativeFunctions/Registry | `_video_save` | - | `_guide_json`, `_guide_md` | - |
| Runtime tests | yes | yes | yes | yes |
| Analyzer + snapshots | - | yes | yes | - |
| tmLanguage | - | `sound`, `sounds` | `guide`, `step`, `note` | - |
| Catalog | `formats` | `sounds` | - | `transitions` |
| Docs (mdBook) | yes | yes | yes | yes |
| `main.cpp` | - | - | - | `--plan` |

New files: `include/VideoEncoder.h`, `include/MacSound.h`,
`include/GuideEmitter.h`, `assets/sounds/*`, `assets/sounds/CREDITS.md`.

## Deferred

Each of these is a real want with no current caller. Marked so they get added
when something actually needs them, not before.

- Per-cue `volume 0.6` and `at 250ms` offset. Add when a real script needs a
  bite that is not full-volume at the cue point.
- Codec/CRF/fps overrides (`=> "x.mp4" { crf: 18 }`). Defaults until someone
  complains about quality.
- WebM/AV1. One video format first.
- Music beds and audio ducking. Genuinely a different feature.
- **Animated effects** (`|> pixelate(1..20) over sound riser`). Needs a time
  axis in `MemeEffects.h` and per-frame effect application. Separate proposal;
  reuses this one's ffprobe machinery.
- `guide` HTML output. The markdown is what docs pipelines consume.

## Risks

| Risk | Mitigation |
|---|---|
| ffmpeg not installed | probe + cache, explicit error, `--catalog=formats` |
| Command injection via paths | argv spawn, no shell, reuse `toOutputPath` |
| Sound asset licensing | CC0 only, `CREDITS.md`, needs human sign-off. Only applies to bundled bites - customer audio is the customer's call |
| Traversal via `sound "../.."` | same canonical-path guard as `resolveTemplate` |
| Dotted sounds and dotted images disagree on search path | deliberate, documented above; fix images separately |
| Repo size from audio | bites are <50 KB each, ~400 KB total |
| Odd dimensions break yuv420p | pad to even before encode |
| Long bite as duration blows frame limit | clamp to `MAX_SOUND_DRIVEN_MS` (10s) + warn |
| ffprobe returns garbage duration | error, never a silent default - a wrong duration renders successfully and looks subtly off |
| `amix` quiets bites as cues grow | `normalize=0` |
