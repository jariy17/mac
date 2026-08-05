# Command-Line Flags

## Usage

```
mac [script]
mac --analyze <file>
mac --plan <file>
mac --catalog[=<selector[,selector]>]
mac --uninstall [--purge]
mac --version | -v
mac --help | -h
```

Pass `--help` to any command for detailed usage (e.g. `mac --catalog --help`).

## Modes

### Run Script

```bash
mac script.mac
```

Execute a `.mac` file. Bare filenames save to `~/mac/output/` by default, while explicit relative and absolute paths are respected. Temporary effect files are cleaned up after execution.

### Environment

#### `MAC_OUTPUT_DIR`

```bash
MAC_OUTPUT_DIR=/tmp/mac-out mac script.mac
```

Redirect all saves into a single directory. When this is set, Mac strips any path components from the requested save path and writes the file into `MAC_OUTPUT_DIR` using only its filename.

This is primarily intended for hosts like web apps and editors that need to control where generated files land. The saved confirmation still prints the actual absolute path so users can find the output immediately.

### Interactive REPL

```bash
mac
```

Start the interactive prompt. See [REPL](./repl.md).

### Analyze (LSP)

```bash
mac --analyze file.mac
```

Output a JSON analysis of the file to stdout. Used by the VS Code extension for IDE features (diagnostics, completions, hover info, semantic highlighting).

The JSON contains 11 categories: `symbols`, `references`, `diagnostics`, `properties`, `foldingRanges`, `semanticTokens`, `paramHints`, `chainHints`, `signatures`, `classes`, `templates`.

### Catalog

```bash
mac --catalog
mac --catalog=assets:meme
mac --catalog=layouts,style_presets,allowed_names
```

Output runtime catalog metadata as JSON. `mac --catalog` returns the full catalog; `--catalog=<selector>` returns one or more comma-separated subsets. Supported selectors include `templates`, `assets`, `assets:<category>`, `effects`, `effect_definitions`, `layouts`, `style_presets`, `limits`, `allowed_names`, `sounds`, `formats`, and `transitions`.

Asset entries include stable IDs such as `meme.distracted_boyfriend`, display names, relative asset paths such as `assets/templates/meme/distracted_boyfriend.jpg`, searchable tags, moods, subjects, aliases, caption guidance, and optional comedy metadata such as `comedicName`, `comedicRead`, and `antiPatterns`. Image bytes are not embedded.

#### `sounds`

Every sound bite a `sound` cue can name: the bundled ones next to the binary plus any the script directory adds under `assets/sounds/`. Each entry carries an `id` (the name you cue), a probed `durationMs`, a `suggestedUse`, a `source` of `builtin` or `custom`, and the resolved `path`. Durations are read with `ffprobe`; `durationMs` is `null` when `ffprobe` is unavailable, never a guess.

#### `formats`

What this machine can actually write:

```json
{"gif": {"available": true, "audio": false, "maxFrames": 500},
 "mp4": {"available": true, "ffmpeg": "7.0.2", "audio": true,
         "codec": "libx264", "fps": 30, "maxFrames": 9000}}
```

`mp4.available` is a real ffmpeg probe. Check it before generating a script whose only output is a video, since MP4 (and therefore every sound cue) needs ffmpeg installed. When it is `false`, `ffmpeg` is `null` and `description` says what to do about it.

#### `transitions`

Transition types and easing curves for `--- type duration [easing] ---`, with a one-line description each. This is generated from the implementation, so it is the authoritative list.

### Plan

```bash
mac --plan script.mac
```

Report what the script would produce, as JSON, without rendering a pixel or writing a file. Useful while iterating: a typo'd asset path shows up here instead of after a full encode.

```json
{"outputs": [{"path": "guide.mp4", "format": "mp4", "durationMs": 1510,
              "dimensions": [480, 480], "frames": 45, "cues": 3,
              "estimatedBytes": 71539}],
 "assets": {"missing": ["screens/slack.png", "sound nonexistent_bite"]},
 "warnings": []}
```

- **`outputs`** - one entry per `expr => "path"` whose path is a literal string. `durationMs`, `frames`, and `cues` appear for `gif { }` blocks; they come from the same timing walk the encoders use, so a planned frame count is what an encode produces. `dimensions` appears only when the first frame gives an explicit `WxH`, since otherwise the template's native size wins and that needs the image decoded. `estimatedBytes` is order-of-magnitude only - content dominates real encoded size.
- **`assets.missing`** - image templates and sound bites that did not resolve. Sound bites are prefixed `sound `.
- **`warnings`** - anything else worth knowing before an encode: ffmpeg unavailable, sound cues on a `.gif` output (which drops them), a still saved as `.mp4`, a frame count over the limit, or a save path only known at runtime.

A save path computed at runtime cannot be planned, and is reported as a warning rather than guessed at.

### Version

```bash
mac --version
mac -v
```

Print the version string (e.g., `Mac v0.13.0`).

### Uninstall

```bash
mac --uninstall           # keeps ~/mac/output/
mac --uninstall --purge   # also removes generated output
```

Remove the Mac installation. Generated output files in `~/mac/output/` are kept unless `--purge` is passed. See [Installation](./install.md#uninstall).

### Help

```bash
mac --help
mac -h
```

Print usage information and available commands.

## See Also

- [Saving Output](../meme/save.md)
