# Saving Output

## Save Operator

The `=>` operator saves a meme or GIF to a file.

```
expression => "filename.ext"
```

```
@blank "Hello" => "hello.png";
@blank "Photo" => "photo.jpg";
gif { @blank "A" : 500ms @blank "B" : 500ms } => "anim.gif";
```

The save operator returns `true` on success.

## save() Function

Equivalent to `=>` but as a function call.

```
var m = @blank "Hello";
save(m, "hello.png");
```

## Output Paths

When `MAC_OUTPUT_DIR` is not set, Mac resolves save paths like this:

| Input | Output path |
|-------|-------------|
| `"hello.png"` | `~/mac/output/hello.png` |
| `"sub/hello.png"` | `./sub/hello.png` (relative to cwd) |
| `"/tmp/hello.png"` | `/tmp/hello.png` (absolute) |

Any missing parent directories are created automatically on save.

## MAC_OUTPUT_DIR

Set `MAC_OUTPUT_DIR` to force all saves into a specific directory:

```bash
MAC_OUTPUT_DIR=/tmp/mac-out mac script.mac
```

When this override is set, Mac keeps only the filename portion of the requested path:

| Requested path | Actual output path |
|----------------|--------------------|
| `"hello.png"` | `/tmp/mac-out/hello.png` |
| `"sub/hello.png"` | `/tmp/mac-out/hello.png` |
| `"/tmp/hello.png"` | `/tmp/mac-out/hello.png` |

This is mainly useful for hosts like playgrounds, editors, and web apps that need all generated files to stay in one managed directory.

## Supported Formats

| Extension | Format |
|-----------|--------|
| `.png` | PNG (lossless, default) |
| `.jpg` / `.jpeg` | JPEG (lossy) |
| `.gif` | GIF (animated or static) |
| `.mp4` | H.264 MP4 (animations only, requires ffmpeg) |

## MP4 Output

Any animation that can be saved as `.gif` can be saved as `.mp4` instead. The
extension is the only change:

```
gif loop {
    @dark 480x480 "3" : 500ms
    @dark 480x480 "2" : 500ms
    @dark 480x480 "GO!" : 1s
} => "countdown.mp4";
```

This works everywhere `.gif` does - `gif { }` blocks with and without
transitions, `Gif().save("x.mp4")`, and `expr |> save("x.mp4")`.

MP4 is H.264 at a constant 30fps, CRF 20, with `+faststart` for streaming.
Per-frame durations become frame repeats, so the output duration matches the
declared timeline. Odd dimensions are padded up by one pixel because H.264's
`yuv420p` pixel format requires even width and height (`481x481` encodes as
`482x482`).

Encoding shells out to `ffmpeg`, which must be on your `PATH`. When it is
missing the save fails with:

```
MP4 output requires ffmpeg. Install it, or save as .gif instead.
```

Mac never falls back to writing a GIF under an `.mp4` name - a wrong-format
file is worse than an error. For the same reason a still image cannot be saved
as `.mp4`; use a `gif { }` block or save as `.png`.

MP4 is also the only format that carries audio. See
[Sound Cues](./gif.md#sound-cues) for attaching sound bites to frames and
transitions; saving a cue-bearing animation as `.gif` warns and drops the audio.

## Confirmation

On every successful save, the actual absolute output path is printed to stderr:

```
  Saved /Users/you/mac/output/hello.png
```

This appears in REPL, file execution, and piped modes without interfering with stdout.

## See Also

- [Meme Literals](./meme_literal.md)
- [GIF Animation](./gif.md)
- [Command-Line Flags](../cli/flags.md)
