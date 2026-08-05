# GIF Animation

GIF blocks create animated GIFs from a sequence of frames with individual timing and optional transitions between them.

## Syntax

```
gif {
    frame1 : duration
    frame2 : duration
    ...
}
```

Duration is specified in milliseconds (`ms`) or seconds (`s`).

## Example

```
gif {
    @blank "Frame 1" : 500ms
    @blank "Frame 2" : 500ms
    @blank "Frame 3" : 1s
} => "animation.gif";
```

## Duration Units

| Unit | Example | Description |
|------|---------|-------------|
| `ms` | `500ms` | Milliseconds |
| `s` | `1.5s` | Seconds (converted to ms) |

## Transitions

Use `---` separators between frames to add transitions. The syntax is:

```
gif {
    frame1 : hold_duration
    --- transition_type duration ---
    frame2 : hold_duration
    ...
}
```

### Example

```
gif {
    @blank "Scene 1" : 2s
    --- crossfade 500ms ---
    @blank "Scene 2" : 2s
    --- fadeBlack 300ms ---
    @blank "Scene 3" : 2s
} => "movie.gif";
```

### Transition Types

| Transition | Description |
|-----------|-------------|
| `crossfade` | Blend between frames |
| `slideLeft` | New frame slides in from right |
| `slideRight` | New frame slides in from left |
| `slideUp` | New frame slides in from bottom |
| `slideDown` | New frame slides in from top |
| `wipe` | Horizontal wipe reveal |
| `fadeBlack` | Fade through black |
| `zoom` | Zoom into new frame |

### Easing Curves

Add an easing curve after the transition duration:

```
gif {
    @blank "Start" : 1s
    --- crossfade 500ms easeInOut ---
    @blank "End" : 1s
} => "eased.gif";
```

| Easing | Description |
|--------|-------------|
| `linear` | Constant speed (default) |
| `ease` | Smoothstep - gentle at both ends |
| `easeIn` | Accelerate from rest |
| `easeOut` | Decelerate to rest |
| `easeInOut` | Accelerate then decelerate |
| `bounce` | Overshoot and settle back |

`mac --catalog=transitions` returns this table plus the transition types as JSON.

### Loop-Back Transition

The last `---` transition applies when the GIF loops back from the final frame to the first, creating seamless loops.

```
gif {
    @blank "A" : 1s
    --- slideLeft 300ms ---
    @blank "B" : 1s
    --- slideLeft 300ms ---
    @blank "C" : 1s
    --- crossfade 500ms ---
} => "seamless.gif";
// The crossfade at the end transitions C back to A on loop
```

### Mixed Mode

Transitions are optional between any pair of frames. Frames without a `---` separator simply cut to the next frame with no transition:

```
gif {
    @blank "Intro" : 1s
    --- crossfade 500ms ---
    @blank "Main" : 2s
    @blank "Quick Cut" : 500ms
    --- fadeBlack 300ms ---
    @blank "Outro" : 1s
} => "mixed.gif";
```

## With Effects

Each frame can be processed independently:

```
gif {
    @blank "Normal" : 400ms
    @blank "Sepia" |> sepia : 400ms
    @blank "Inverted" |> invert : 400ms
} => "effects.gif";
```

Frames with transitions can also have effects:

```
gif {
    @blank "Day" : 2s
    --- crossfade 500ms ---
    @blank "Night" |> vignette |> brightness(0.5) : 2s
} => "day_night.gif";
```

## With Grids

Grid layouts can be used as GIF frames:

```
gif {
    grid 2x1 { @blank "A" @blank "B" } : 500ms
    --- wipe 300ms ---
    grid 2x1 { @blank "C" @blank "D" } : 500ms
} => "grid_anim.gif";
```

## Programmatic GIFs

Use the `animate()` function to create GIFs from an array of frames where
every frame has the same duration. The duration argument must be a
`Duration` instance, not a raw number.

```
var frames = [
    @blank "One",
    @blank "Two",
    @blank "Three"
];
animate(frames, Duration(500)) => "uniform.gif";
```

For GIFs with per-frame durations, build up a `Gif` with `reduce`:

```
var gif = frames
    |> reduce((g, m) -> g.frame(m, Duration(500)), Gif());
gif.save("uniform.gif");
```

## Looping

GIFs loop infinitely by default.

## MP4 Output

Save with a `.mp4` extension to get H.264 video instead of a GIF - smaller,
full color, and what most places prefer for sharing:

```
gif loop {
    @dark 480x480 "3" : 500ms
    @dark 480x480 "2" : 500ms
    @dark 480x480 "GO!" : 1s
} => "countdown.mp4";
```

Requires `ffmpeg` on your `PATH`. See [Saving Output](./save.md#mp4-output).

## Sound Cues

Attach a sound bite to a frame or a transition with `sound`. Since GIF cannot
carry audio, cues only reach the output when you save as `.mp4`:

```
gif {
    @meme.shrek_smirk "step one" : 2s  sound ding
    --- slideLeft 300ms easeOut sound whoosh ---
    @meme.girl_side_eye "step two" : 2s
    --- zoom 400ms bounce sound "audio/airhorn.wav" ---
    @dark "done" : 2s  sound chime
} => "steps.mp4";
```

The syntax is:

```
<meme> : <duration> [sound <name-or-path>]
--- <transition> <duration> [easing] [sound <name-or-path>] ---
```

A frame cue starts at that frame's start time; a transition cue starts at the
transition's start time. That is the whole timing model. Cues are **not clipped**
to their frame - a 2s riser under a 500ms transition keeps playing over the next
frame, which is usually what you want musically.

Saving a cue-bearing animation to `.gif` is a **warning, not an error**, so
`=> "x.gif"` stays a valid quick preview:

```
2 sound cues ignored - GIF cannot carry audio. Save as .mp4 to keep them.
```

### Built-in Bites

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

The bundled files are currently **generated placeholders** pending CC0 sourcing;
see `assets/sounds/CREDITS.md`.

### Custom Sounds

Two forms, both first-class:

**Quoted path**, resolved relative to the script directory exactly like
`@"photo.png"`:

```
@dark "our quarterly numbers" : 3s  sound "audio/fanfare.wav"
```

The canonical resolved path must stay under the script directory, so
`sound "../../.ssh/id_rsa"` is rejected, as is a symlink pointing outside it.
Absolute paths are honored for CLI users.

**Dotted name**, a personal bite library. Drop files in
`assets/sounds/<category>/` next to your script (or next to the interpreter) and
reference them by name, with no registration step:

```
@caption_bar "Deploy complete" : 2s  sound acme.jingle
@caption_bar "Rollback"        : 2s  sound acme.sad_trombone
```

Unlike dotted *image* names, dotted sound names do consult the script directory,
so a bring-your-own bite library works from wherever you run `mac`.

### Accepted Formats

Whatever `ffmpeg` decodes: `wav`, `mp3`, `m4a`, `aac`, `ogg`, `flac`. Mac never
transcodes - the bite is handed to ffmpeg as an input. Extensions are tried in
that order when resolving a bare or dotted name.

A missing bite is an error naming the paths tried, not a silent render with no
audio:

```
sound no_such_bite - file not found (looked in .../assets/sounds/no_such_bite.{wav,mp3,m4a,aac,ogg,flac}, ...)
```

### Sound-Driven Duration

Write `sound` where a duration goes and the bite's own length becomes the
duration. This is the number most worth not maintaining by hand - a step that
holds exactly as long as its voiceover:

```
gif {
    @"step1.png" "1. Install" : 2s  sound click
    --- crossfade sound whoosh easeOut ---     // as long as whoosh is
    @"step2.png" "2. Configure" : sound "audio/narration_02.wav"
    --- wipe 250ms ease ---                    // explicit still works
    @"step3.png" "3. Ship it" : 3s  sound chime
} => "guide.mp4";
```

Durations are read with `ffprobe` (which ships with ffmpeg) and cached per path,
so a bite used twelve times is probed once. When probing fails Mac errors rather
than guessing: a silently-wrong duration renders successfully and looks subtly
off, which is harder to notice than a missing file.

Sound-driven durations are clamped to **10 seconds** with a warning, since a
4-minute mp3 would otherwise blow the 500-frame cap:

```
audio/long.wav is 30s - clamped to 10s
```

To hold for one bite's length while playing a different one, give both:

```
@dark "narrated" : sound narration sound ding   // holds for narration, plays ding
```

## Composition Type

`gif` produces a sequence type (Gif). Sequence types:
- Can be saved directly
- Cannot be placed inside grids or other frames
- Cannot be nested inside other gifs

## Operational Limits

- **Frame cap: 500 total frames per GIF.** This includes transition
  frames, which are rendered at 15 fps. A 500ms `crossfade` between two
  keyframes contributes ~7 interpolated frames on top of the keyframes
  themselves. Exceeding 500 frames raises `GIF frame limit exceeded`.
- **Transition frame rate: 15 fps.** A 200ms transition is only 3 frames
  and will look stepped; target 400-800ms for smooth transitions.
- **Image dimensions capped at 4096x4096.** Larger values are clamped.
- **MP4 frame cap: 9000 encoded frames** (5 minutes at 30fps). The 500-frame
  GIF cap counts source frames; a held frame expands to many video frames.

## See Also

- [Video Clips](./edit.md) -- `edit { }`, the same block with video footage
- [Saving Output](./save.md)
- [Grid Layout](./grid.md) -- grid frames in GIFs
- [Effects](./effects.md)
