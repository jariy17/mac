#ifndef VIDEO_DECODER_H
#define VIDEO_DECODER_H

#include <algorithm>            // min (clamp clip dimensions for the memory estimate)
#include <cctype>               // tolower (extension sniffing)
#include <cmath>                // ceil (seconds <-> ms, frame counts)
#include <cstddef>              // size_t
#include <cstdlib>              // strtod, atoi (parsing ffprobe output)
#include <utility>              // pair (clip dimensions)
#include <filesystem>           // path, exists, temp_directory_path, remove_all
#include <memory>               // shared_ptr (RenderSurface frames)
#include <stdexcept>            // runtime_error
#include <string>               // string (paths, ffmpeg args)
#include <system_error>         // error_code (noexcept filesystem removal)
#include <unordered_map>        // unordered_map (probe caches)
#include <vector>               // vector (frames, argv, retained temp dirs)
#include "MacMeme.h"            // meme::MacMeme (resolveTemplate, hasTraversal, scriptDir, binaryDir)
#include "Platform.h"           // platform::spawnWrite, platform::spawnProbe, platform::getProcessId
#include "RenderSurface.h"      // meme::RenderSurface (RGBA frame buffer)
#include "VideoEncoder.h"       // meme::VideoEncoder (ffmpegAvailable, VIDEO_FPS)
#include "stb/stb_image.h"      // stbi_load, stbi_image_free

namespace meme {

    // Reading video in. The mirror image of VideoEncoder: mac decodes nothing
    // itself, it asks ffmpeg to write PNG frames into a temp directory and
    // loads those back as RenderSurfaces. Every spawn goes through argv, never
    // a shell string, because clip paths come from user scripts.
    class VideoDecoder {
    public:
        // Sampled frames plus, when the clip has one, an extracted audio track
        // ready to be handed to VideoEncoder as a SoundCue path.
        struct SampledClip {
            std::vector<std::shared_ptr<RenderSurface>> frames;
            std::string audioPath;   // empty when the clip has no audio stream
        };

        static const char* missingFfmpegMessage() {
            return "Reading a video clip requires ffmpeg. Install it, or use a still image instead.";
        }

        // Extensions mac will hand to ffmpeg as a clip. Same sniffing shape
        // VideoEncoder::isVideoPath uses so routing stays consistent.
        static bool isVideoSource(const std::string& path) {
            auto pos = path.rfind('.');
            if (pos == std::string::npos) return false;
            std::string ext = path.substr(pos + 1);
            for (auto& c : ext)
                if (static_cast<unsigned char>(c) < 0x80)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return ext == "mp4" || ext == "mov" || ext == "m4v" ||
                   ext == "webm" || ext == "mkv" || ext == "avi";
        }

        // Resolve a user-supplied clip path. The containment logic is not
        // reimplemented here: MacMeme::resolveTemplate already owns it
        // (script-relative, then binary-relative, canonical isUnder guard,
        // "uploads/" trusted prefix) and hands the input back unchanged when
        // nothing resolved safely. A miss throws rather than returning the raw
        // name, because a clip that silently does not exist renders an empty
        // video instead of reporting the typo.
        static std::string resolveClip(const std::string& path) {
            if (path.empty()) {
                throw std::runtime_error("clip path is empty.");
            }
            if (MacMeme::hasTraversal(path)) {
                throw std::runtime_error("clip \"" + path +
                    "\" - path traversal is not allowed; clips must stay under the script directory.");
            }
            std::filesystem::path requested(path);
            if (requested.is_absolute()) {
                // Absolute paths are honored for CLI users, same as
                // MacSound::resolveSound and => "/tmp/x.mp4".
                if (std::filesystem::exists(requested)) return path;
                throw std::runtime_error("clip \"" + path + "\" - file not found.");
            }
            auto resolved = MacMeme::resolveTemplate(path);
            if (resolved != path && std::filesystem::exists(resolved)) return resolved;
            throw std::runtime_error("clip \"" + path +
                "\" - file not found, or it resolves outside the script directory (looked in " +
                MacMeme::scriptDir() + " and " + MacMeme::binaryDir() + ").");
        }

        // Clip length in milliseconds, via ffprobe. Modeled on
        // MacSound::durationMs: same argv spawn, same per-path cache, same
        // refusal to guess - a wrong duration produces a clip that is subtly
        // the wrong length, which is worse than a hard error.
        static double durationMs(const std::string& resolvedPath) {
            static std::unordered_map<std::string, double> cache;
            auto it = cache.find(resolvedPath);
            if (it != cache.end()) return it->second;

            std::string output;
            bool ok = platform::spawnWrite(
                {"ffprobe", "-v", "error", "-show_entries", "format=duration",
                 "-of", "csv=p=0", resolvedPath},
                [](const platform::SpawnWriter&) { return true; }, output);
            // spawnWrite captures the child's stdout and stderr together, so
            // `output` holds the duration on success and ffprobe's own
            // complaint on failure.
            trimNewlines(output);

            if (!ok) {
                throw std::runtime_error("could not read the duration of " + resolvedPath +
                    (output.empty() ? " (is ffprobe installed?)" : " - " + output));
            }
            double seconds = std::strtod(output.c_str(), nullptr);
            if (seconds <= 0) {
                throw std::runtime_error("ffprobe reported no usable duration for " +
                    resolvedPath + " (got \"" + output + "\").");
            }
            double ms = seconds * 1000.0;
            cache[resolvedPath] = ms;
            return ms;
        }

        // True when the clip carries at least one audio stream. ffprobe prints
        // one line per matching stream and nothing at all when there are none,
        // so an empty capture is the answer. Cached per path.
        static bool hasAudio(const std::string& resolvedPath) {
            static std::unordered_map<std::string, bool> cache;
            auto it = cache.find(resolvedPath);
            if (it != cache.end()) return it->second;

            std::string output;
            bool ok = platform::spawnWrite(
                {"ffprobe", "-v", "error", "-select_streams", "a",
                 "-show_entries", "stream=index", "-of", "csv=p=0", resolvedPath},
                [](const platform::SpawnWriter&) { return true; }, output);
            trimNewlines(output);
            // A failed probe means "no usable audio", not an error: a video-only
            // clip is a normal thing to put in an edit block.
            bool result = ok && !output.empty();
            cache[resolvedPath] = result;
            return result;
        }

        // The clip's native pixel dimensions, via ffprobe. Cached per path like
        // durationMs. Used to bound resident memory BEFORE sampling: the frame
        // COUNT cap alone does not, since 9000 frames times a large resolution
        // still exhausts memory. Returns {0,0} if ffprobe cannot read a size,
        // which the caller treats as "cannot bound, skip the estimate" rather
        // than guessing.
        static std::pair<int, int> dimensions(const std::string& resolvedPath) {
            static std::unordered_map<std::string, std::pair<int, int>> cache;
            auto it = cache.find(resolvedPath);
            if (it != cache.end()) return it->second;

            std::string output;
            bool ok = platform::spawnWrite(
                {"ffprobe", "-v", "error", "-select_streams", "v:0",
                 "-show_entries", "stream=width,height", "-of", "csv=p=0:s=x", resolvedPath},
                [](const platform::SpawnWriter&) { return true; }, output);
            trimNewlines(output);
            std::pair<int, int> result{0, 0};
            if (ok) {
                auto x = output.find('x');
                if (x != std::string::npos) {
                    result.first = std::atoi(output.substr(0, x).c_str());
                    result.second = std::atoi(output.substr(x + 1).c_str());
                }
            }
            cache[resolvedPath] = result;
            return result;
        }

        // Bytes a sampled clip will hold resident: one RGBA buffer per frame at
        // the resolution sample() will decode to (clamped to CLIP_MAX_DIM on the
        // longer side, matching the scale filter). Longer side clamped, aspect
        // ignored, so this never under-estimates - safe for a budget check.
        static std::size_t residentBytes(const std::string& resolvedPath, std::size_t frames) {
            auto [w, h] = dimensions(resolvedPath);
            if (w <= 0 || h <= 0) return 0;  // unknown size: caller skips the check
            std::size_t cw = static_cast<std::size_t>(std::min(w, CLIP_MAX_DIM));
            std::size_t ch = static_cast<std::size_t>(std::min(h, CLIP_MAX_DIM));
            return cw * ch * 4 * frames;
        }

        // Longer-side ceiling for a decoded clip frame, matching the still-image
        // clamp in MemeRenderer. Sample()'s scale filter enforces it; residentBytes
        // estimates against it.
        static constexpr int CLIP_MAX_DIM = 4096;

        // Frames [trimStartMs, trimEndMs) of a clip will sample to at `fps`, with
        // the trim clamped exactly as sample() clamps it. The single source of
        // that arithmetic: --plan calls this to report a frame count, and
        // sample() calls it to produce one, so a planned count cannot disagree
        // with a rendered one. Throws on a range that cannot be sampled.
        //
        // ceil, not llround: ffmpeg's `fps=N` filter emits a frame at the window
        // start and one every 1/N s up to (not including) the window end, which
        // is ceil(lengthSeconds * N) frames - it rounds the fractional last
        // frame UP, never to nearest. llround disagreed with the real encode by
        // a frame whenever the trim length's fractional frame was under half a
        // frame (e.g. a 1016ms trim: llround 30, ffmpeg 31). sample() then pins
        // the encode to exactly this count with -frames:v, so the two match.
        static std::size_t frameCount(const std::string& resolvedPath,
                                      double trimStartMs, double trimEndMs, int fps) {
            if (fps <= 0) throw std::runtime_error("clip sample rate must be positive.");
            // Checked before the probe, not after: durationMs shells out to
            // ffprobe, so without ffmpeg installed this would otherwise report
            // "could not read the duration" instead of naming the real problem.
            if (!VideoEncoder::ffmpegAvailable()) {
                throw std::runtime_error(missingFfmpegMessage());
            }
            double clipMs = durationMs(resolvedPath);
            double startMs = trimStartMs < 0 ? 0.0 : trimStartMs;
            double endMs = trimEndMs <= 0 ? clipMs : trimEndMs;

            if (startMs >= clipMs) {
                throw std::runtime_error("clip " + resolvedPath + " starts at " +
                    humanMs(startMs) + " but the clip is only " + humanMs(clipMs) + " long.");
            }
            if (endMs <= startMs) {
                throw std::runtime_error("clip " + resolvedPath + " has an empty range: " +
                    humanMs(startMs) + ".." + humanMs(endMs) +
                    " - the end must come after the start.");
            }
            if (endMs > clipMs) endMs = clipMs;
            return static_cast<std::size_t>(std::ceil((endMs - startMs) * fps / 1000.0));
        }

        // Sample [trimStartMs, trimEndMs) of a clip into RGBA frames at `fps`.
        // trimStartMs < 0 means from the start; trimEndMs <= 0 means to the end.
        // Throws rather than downsampling when the sample would exceed
        // frameBudget - a silently shortened clip is not a render, it is a bug.
        static SampledClip sample(const std::string& resolvedPath,
                                  double trimStartMs, double trimEndMs,
                                  int fps, std::size_t frameBudget) {
            if (!VideoEncoder::ffmpegAvailable()) {
                throw std::runtime_error(missingFfmpegMessage());
            }

            double clipMs = durationMs(resolvedPath);
            double startMs = trimStartMs < 0 ? 0.0 : trimStartMs;
            double endMs = trimEndMs <= 0 ? clipMs : trimEndMs;
            if (endMs <= 0 || endMs > clipMs) endMs = clipMs;

            auto expected = frameCount(resolvedPath, trimStartMs, trimEndMs, fps);
            if (expected > frameBudget) {
                throw std::runtime_error("clip " + resolvedPath + " would sample " +
                    std::to_string(expected) + " frames at " + std::to_string(fps) +
                    "fps (limit " + std::to_string(frameBudget) +
                    "). Trim it shorter - mac will not silently drop frames.");
            }

            TempDir temp(makeTempDir());
            auto pattern = (temp.path / "f_%05d.png").string();

            std::vector<std::string> argv = {"ffmpeg", "-y", "-loglevel", "error"};
            // -ss and -to go BEFORE -i: that is the fast input seek, and it is
            // frame-accurate enough for sampling while avoiding a full decode
            // of everything before the trim point.
            appendSeek(argv, startMs, endMs, clipMs);
            // -frames:v pins the output to exactly `expected` frames. Without it
            // a fractional -ss seek can make ffmpeg emit one extra wobble frame,
            // which would put the encode a frame ahead of the count --plan and
            // the cap guard computed from frameCount(). Capping the emit at the
            // predicted count keeps the planned frame count and the rendered one
            // identical by construction; ffmpeg silently stops early at EOF if
            // the clip is shorter, so this never pads.
            // scale clamps each frame to 4096 on its longer side, the same
            // ceiling MemeRenderer puts on a still (its 4096 clamp is on the
            // image-load path clips never touch). Without it a clip's native
            // resolution flows straight into a RenderSurface, so a 1080p clip at
            // the 9000-frame cap would hold ~75GB resident and OOM inside the
            // documented limits. force_original_aspect_ratio=decrease keeps the
            // aspect and only ever shrinks, so a normal-size clip is untouched.
            argv.insert(argv.end(), {"-i", resolvedPath,
                                     "-vf", "fps=" + std::to_string(fps) +
                                         ",scale='min(4096,iw)':'min(4096,ih)':"
                                         "force_original_aspect_ratio=decrease",
                                     "-frames:v", std::to_string(expected),
                                     "-start_number", "0", pattern});
            if (!platform::spawnProbe(argv)) {
                throw std::runtime_error("ffmpeg could not read frames from " + resolvedPath +
                    " (is it a video mac can decode?).");
            }

            SampledClip out;
            // Frames were written as f_00000.png upward, so counting up is the
            // sorted numeric order - no directory listing to sort. Each PNG is
            // deleted right after it is decoded, so a 9000 frame clip never has
            // 9000 PNGs on disk at once.
            for (std::size_t i = 0;; i++) {
                auto framePath = (temp.path / numbered(i)).string();
                if (!std::filesystem::exists(framePath)) break;
                out.frames.push_back(loadRgba(framePath));
                std::error_code ec;
                std::filesystem::remove(framePath, ec);
            }
            if (out.frames.empty()) {
                throw std::runtime_error("ffmpeg produced no frames for " + resolvedPath +
                    " over " + humanMs(startMs) + ".." + humanMs(endMs) + ".");
            }

            if (hasAudio(resolvedPath)) {
                auto audioPath = (temp.path / "audio.m4a").string();
                std::vector<std::string> audioArgv = {"ffmpeg", "-y", "-loglevel", "error"};
                appendSeek(audioArgv, startMs, endMs, clipMs);
                audioArgv.insert(audioArgv.end(), {"-i", resolvedPath, "-vn",
                                                   "-c:a", "aac", audioPath});
                // A clip whose audio will not extract still renders silently;
                // that beats failing a whole edit block over one odd track.
                if (platform::spawnProbe(audioArgv) && std::filesystem::exists(audioPath)) {
                    out.audioPath = audioPath;
                    // Ownership: the frames are already in memory but this file
                    // is not - VideoEncoder opens it as a SoundCue input long
                    // after sample() returns. So the guard is released to the
                    // process-lifetime reaper instead of being destroyed here:
                    // the directory outlives every encode and is still removed
                    // exactly once, at exit. Nothing leaks, and nothing deletes
                    // a file the encoder still needs.
                    reaper().dirs.push_back(temp.release());
                }
            }
            return out;
        }

    private:
        // Removes a temp directory on destruction unless ownership was handed
        // off via release().
        struct TempDir {
            std::filesystem::path path;
            bool owned = true;

            explicit TempDir(std::filesystem::path p) : path(std::move(p)) {}
            TempDir(const TempDir&) = delete;
            TempDir& operator=(const TempDir&) = delete;
            ~TempDir() { if (owned) wipe(path); }

            std::filesystem::path release() { owned = false; return path; }
        };

        // Deletes every released clip directory when the process exits, so an
        // extracted audio track lives exactly as long as it can be needed.
        struct TempReaper {
            std::vector<std::filesystem::path> dirs;
            ~TempReaper() { for (auto& dir : dirs) wipe(dir); }
        };

        static TempReaper& reaper() {
            static TempReaper instance;
            return instance;
        }

        static void wipe(const std::filesystem::path& dir) {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }

        static std::filesystem::path makeTempDir() {
            // Under the system temp dir, never the output dir: sampled frames
            // are scratch and must not show up next to a customer's meme.
            static int counter = 0;
            auto base = std::filesystem::temp_directory_path();
            for (int attempt = 0; attempt < 100; attempt++) {
                auto dir = base / ("mac-clip-" + std::to_string(platform::getProcessId()) +
                                   "-" + std::to_string(counter++));
                std::error_code ec;
                if (std::filesystem::create_directory(dir, ec)) return dir;
            }
            throw std::runtime_error("could not create a temp directory for clip frames under " +
                base.string() + ".");
        }

        // ffmpeg wants seconds. -ss is omitted at 0 and -to at the clip end so
        // an untrimmed clip gets the plain single-input command line.
        static void appendSeek(std::vector<std::string>& argv,
                               double startMs, double endMs, double clipMs) {
            if (startMs > 0) {
                argv.push_back("-ss");
                argv.push_back(seconds(startMs));
            }
            if (endMs < clipMs) {
                argv.push_back("-to");
                argv.push_back(seconds(endMs));
            }
        }

        static std::string seconds(double ms) {
            // to_string on a double is fixed notation with six decimals, which
            // ffmpeg parses; scientific notation would not be.
            return std::to_string(ms / 1000.0);
        }

        static std::string numbered(std::size_t i) {
            auto digits = std::to_string(i);
            return "f_" + std::string(digits.size() < 5 ? 5 - digits.size() : 0, '0') +
                   digits + ".png";
        }

        // Deliberately not MemeRenderer's cached loader: that cache is keyed by
        // path and never evicts, so hundreds of one-shot temp PNGs would sit in
        // it forever after the files themselves are gone. (It is also private.)
        static std::shared_ptr<RenderSurface> loadRgba(const std::string& path) {
            int w = 0, h = 0, channels = 0;
            unsigned char* data = stbi_load(path.c_str(), &w, &h, &channels, 4);
            if (!data) {
                throw std::runtime_error("could not decode the sampled frame " + path + ".");
            }
            auto surface = std::make_shared<RenderSurface>(
                std::vector<unsigned char>(data, data + static_cast<std::size_t>(w) * h * 4), w, h);
            stbi_image_free(data);
            return surface;
        }

        static void trimNewlines(std::string& s) {
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        }

        static std::string humanMs(double ms) {
            return std::to_string(static_cast<long long>(std::llround(ms))) + "ms";
        }
    };

} // namespace meme

#endif // VIDEO_DECODER_H
