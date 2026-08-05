# Video Clips

An `edit` block is a `gif` block that can also take video footage. It samples
clips into frames, lets you trim and caption them, keeps their audio, and mixes
them freely with still meme frames and transitions.

```
edit {
    clip "footage.mp4" 2s..8s caption "when the build goes green"
    --- crossfade 300ms ---
    @dark 480x480 "the end" : 1s
} => "reaction.mp4";
```

## Requires ffmpeg

Mac does not decode or encode video itself. Every clip is read by shelling out
to `ffmpeg` and `ffprobe`, so both must be on your `PATH`:

```
$ ffmpeg -version
```

Without them, a block containing a clip fails with
`Reading a video clip requires ffmpeg. Install it, or use a still image
instead.` and writes nothing. This is deliberate - a partial or empty output
file that looks like a successful render is worse than an error.

## Entries

### `clip` - video footage

```
clip "<path>" [[trim] <start>..<end>] [caption "<text>"] [sound <bite>]
```

The path is resolved the same way a `@"custom.png"` template is: relative to
the script's directory first, then the binary's, and a path that escapes either
one is refused. Recognized extensions are `mp4`, `mov`, `m4v`, `webm`, `mkv`
and `avi`.

A clip has no `: duration` slot. Its length comes from the footage.

```
edit {
    clip "intro.mp4"
    clip "outro.mov"
} => "cut.mp4";
```

### Trim ranges

Two dots between two durations select a span of the footage. The `trim` keyword
is optional and reads better in longer scripts:

```
clip "footage.mp4" 2s..8s          // the same thing
clip "footage.mp4" trim 2s..8s
```

Both ends are required, the end must come after the start, and an end past the
footage is clamped to its last frame. A start past the end of the footage is an
error naming both lengths.

### `caption` on a clip

`caption "text"` after a clip burns that text onto **every** sampled frame of
that clip, bottom-aligned over the lower half - the sitcom-subtitle look. It
uses the standard meme text style: white, uppercase, black outline, wrapped and
auto-shrunk to fit.

```
clip "footage.mp4" 0ms..3s caption "it compiles"
```

### `caption` on its own - a text card

A `caption` with no clip in front of it is a text card on a blank background,
sized to match the footage around it. It takes an optional `: duration` and
defaults to **2 seconds**.

```
edit {
    caption "three weeks earlier" : 1s
    clip "footage.mp4"
} => "flashback.mp4";
```

### Still frames and transitions

Still meme frames and `---` transitions work exactly as they do in a
[`gif` block](./gif.md), including easing and sound cues:

```
edit loop {
    @dark 480x480 "before" : 800ms
    --- wipe 400ms easeInOut ---
    clip "after.mp4" 0ms..2s caption "after"
} => "before_after.mp4";
```

A transition written after a clip runs from the clip's **last** frame into
whatever follows it.

## Audio

A clip's own audio track comes along automatically, aligned to the point in the
timeline where the clip starts. Nothing is needed to opt in:

```
edit { clip "speech.mp4" } => "speech.mp4";   // keeps the speech
```

A clip with no audio track renders silently rather than failing, and the output
simply has no audio stream.

An explicit `sound <bite>` after a clip plays **on top of** the clip's own
audio, starting at the same point:

```
clip "footage.mp4" caption "boom" sound boom
```

Audio only survives to `.mp4`. Saving an edit block as `.gif` works and drops
the audio with a warning on stderr, since the GIF format cannot carry it.

## Sampling and Quality

Clips are sampled at a fixed **30 fps**, matching the MP4 encoder's frame rate.
This has two honest consequences:

- **Footage above 30 fps loses frames.** A 60fps clip is sampled down to 30fps;
  motion in it will be less smooth than the source.
- **Every clip is re-encoded.** Frames are decoded to raw pixels, captioned,
  put through the timeline, and re-encoded to H.264 at CRF 20. That is one
  generation of lossy re-compression even for a clip you did not trim or
  caption. Mac is a meme compiler, not a mastering tool - if you need the
  original bitstream untouched, use ffmpeg directly.

## Operational Limits

- **Source frame cap: 9000 frames per block** (5 minutes at 30fps). Because
  clips sample at full frame rate, their source frames *are* their output
  frames. Going over is an error naming the real counts:
  `clip x.mp4 would sample 9150 frames at 30fps (limit 9000). Trim it shorter -
  mac will not silently drop frames.` Nothing is ever quietly downsampled or
  truncated.
- **MP4 frame cap: 9000 encoded frames**, as for any video output.
- **Transition frame rate: 15 fps**, as in a `gif` block. A transition into or
  out of a clip is still rendered at 15fps, so it will look slightly softer than
  the 30fps footage on either side.
- **Image dimensions capped at 4096x4096.**

Output dimensions come from the first frame in the block, and everything else is
scaled to match. Put your largest clip first, or lead with a sized still frame
like `@blank 1280x720 "" : 1ms` to pin the canvas.

## Planning a Render

`mac --plan` reports a clip's real frame count and duration without decoding a
single frame - it probes the footage length with `ffprobe` and walks the same
timing code an encode does, so the planned frame count is exactly what you get:

```
$ mac --plan cut.mac
{"outputs":[{"path":"cut.mp4","frames":90,"durationMs":3000,"cues":1,...}]}
```

A clip it cannot find is reported under `assets.missing` as
`clip <path>`, and the duration keys are omitted rather than guessed.

## See Also

- [GIF Animation](./gif.md) - transitions, easing, and sound cues in detail
- [Saving Output](./save.md)
- [Command-Line Flags](../cli/flags.md) - `--plan`
