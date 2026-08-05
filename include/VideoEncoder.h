#ifndef VIDEO_ENCODER_H
#define VIDEO_ENCODER_H

#include <algorithm>            // max
#include <cctype>               // tolower (extension sniffing)
#include <cmath>                // llround
#include <cstddef>              // size_t
#include <exception>            // exception_ptr, current_exception, rethrow_exception
#include <filesystem>           // remove (discard a partial file on failure)
#include <system_error>         // error_code
#include <optional>             // optional (cached ffmpeg probe)
#include <stdexcept>            // runtime_error
#include <string>               // string (output path, ffmpeg args)
#include <vector>               // vector (pixel data, argv)
#include "GifLimits.h"          // meme::MAX_VIDEO_FRAMES
#include "MacSound.h"           // meme::SoundCue (bite path + start offset)
#include "Platform.h"           // platform::spawnWrite, platform::spawnProbe, platform::SpawnWriter

namespace meme {

    // H.264 MP4 output. Mac does not encode video itself - it streams raw RGBA
    // into ffmpeg's stdin over an argv-spawned pipe (never a shell string, since
    // output paths come from user scripts).
    class VideoEncoder {
    public:
        static constexpr int VIDEO_FPS = 30;

        // How many times one timeline step repeats at VIDEO_FPS, advancing the
        // caller's running accumulator. Rounding each step independently drifts
        // long (800ms of timeline became 1267ms), so the count comes from
        // elapsed time. Both the encode and --plan walk the same delay stream
        // through this one function, so a planned frame count is what ffmpeg
        // actually receives.
        static long long repeatFor(int delayCs, double& elapsedCs, long long& emitted) {
            elapsedCs += delayCs;
            long long want = std::llround(elapsedCs * VIDEO_FPS / 100.0);
            long long repeat = std::max(1LL, want - emitted);
            emitted += repeat;
            return repeat;
        }

        // The installed ffmpeg's version string, or "" when ffmpeg is missing.
        // One probe answers both this and ffmpegAvailable(), cached because
        // --catalog=formats and every save would otherwise re-fork ffmpeg.
        static const std::string& ffmpegVersion() {
            static std::optional<std::string> cached;
            if (!cached) {
                std::string output;
                bool ok = platform::spawnWrite({"ffmpeg", "-version"},
                    [](const platform::SpawnWriter&) { return true; }, output);
                cached = ok ? parseVersion(output) : std::string();
            }
            return *cached;
        }

        static bool ffmpegAvailable() {
            return !ffmpegVersion().empty();
        }

        static const char* missingFfmpegMessage() {
            return "MP4 output requires ffmpeg. Install it, or save as .gif instead.";
        }

        // True when the save path asks for video. Same extension sniffing shape
        // MemeRenderer::saveImage uses, so .gif and .png keep their routing.
        static bool isVideoPath(const std::string& path) {
            auto pos = path.rfind('.');
            if (pos == std::string::npos) return false;
            std::string ext = path.substr(pos + 1);
            for (auto& c : ext)
                if (static_cast<unsigned char>(c) < 0x80)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return ext == "mp4";
        }

        // Encode to H.264 MP4 at VIDEO_FPS. `walk` is the caller's frame walk,
        // invoked as walk(emit) with emit(rgba, byteCount, delayCs) - mirroring
        // the Emit callback MacTimeline::emitFrames already takes, so frames
        // stream one at a time instead of all being materialized. Every frame
        // must be width x height RGBA. Throws with ffmpeg's own stderr on
        // failure: a wrong-format or missing file must never report "Saved".
        template <typename Walk>
        static bool encode(Walk walk, int width, int height, const std::string& outputPath,
                           const std::vector<SoundCue>& cues = {}) {
            if (width <= 0 || height <= 0) return false;
            if (!ffmpegAvailable()) throw std::runtime_error(missingFfmpegMessage());

            std::string size = std::to_string(width) + "x" + std::to_string(height);
            std::vector<std::string> argv = {
                "ffmpeg", "-y", "-loglevel", "error",
                "-f", "rawvideo", "-pix_fmt", "rgba", "-s", size,
                "-r", std::to_string(VIDEO_FPS), "-i", "-"
            };
            // One -i per cue, then an adelay chain into amix. Input 0 is the
            // raw video on stdin, so cue N is input N+1.
            for (auto& cue : cues) {
                argv.push_back("-i");
                argv.push_back(cue.path);
            }
            if (!cues.empty()) {
                std::string filter, mixInputs;
                for (std::size_t i = 0; i < cues.size(); i++) {
                    auto label = "[a" + std::to_string(i) + "]";
                    filter += "[" + std::to_string(i + 1) + ":a]adelay=delays=" +
                              std::to_string(std::max(0, cues[i].atMs)) + ":all=1" + label + ";";
                    mixInputs += label;
                }
                // normalize=0 matters: ffmpeg's default amix normalization makes
                // every bite quieter as cues are added, which reads as a bug.
                filter += mixInputs + "amix=inputs=" + std::to_string(cues.size()) +
                          ":normalize=0[aout]";
                argv.push_back("-filter_complex");
                argv.push_back(filter);
                argv.push_back("-map");
                argv.push_back("0:v");
                argv.push_back("-map");
                argv.push_back("[aout]");
                argv.push_back("-c:a");
                argv.push_back("aac");
                // No -shortest: a cue near the end simply extends the audio
                // stream, which is the "cues are not clipped" behavior.
            }
            argv.insert(argv.end(), {
                "-c:v", "libx264",
                // yuv420p needs even dimensions; one pad filter costs nothing on
                // even input and keeps an odd-sized meme from failing to encode.
                "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2",
                "-pix_fmt", "yuv420p", "-crf", "20",
                "-movflags", "+faststart", outputPath
            });

            std::exception_ptr walkError;
            bool wroteAny = false;
            std::string err;
            bool ok = platform::spawnWrite(argv, [&](const platform::SpawnWriter& write) {
                // Variable per-frame delays become frame repeats at a constant
                // fps, counted by repeatFor so --plan reports what ffmpeg gets.
                double elapsedCs = 0.0;
                long long emitted = 0;
                bool alive = true;
                auto emit = [&](const unsigned char* rgba, std::size_t byteCount, int delayCs) {
                    if (!alive) return;
                    long long repeat = repeatFor(delayCs, elapsedCs, emitted);
                    if (emitted > static_cast<long long>(MAX_VIDEO_FRAMES)) {
                        throw std::runtime_error("Video frame limit exceeded (max " +
                            std::to_string(MAX_VIDEO_FRAMES) + " frames at " +
                            std::to_string(VIDEO_FPS) + "fps).");
                    }
                    for (long long r = 0; r < repeat; r++) {
                        if (!write(rgba, byteCount)) { alive = false; return; }
                    }
                    wroteAny = true;
                };
                // The walk can throw (frame limits, bad frames). Stash it and
                // close the pipe cleanly rather than unwinding past the child.
                try {
                    walk(emit);
                } catch (...) {
                    walkError = std::current_exception();
                    return false;
                }
                return alive;
            }, err);

            // Any failure leaves ffmpeg's truncated container on disk. Remove it
            // so a failed save never leaves an unplayable .mp4 sitting there.
            if (walkError || !ok) {
                std::error_code ec;
                std::filesystem::remove(outputPath, ec);
            }
            if (walkError) std::rethrow_exception(walkError);
            if (!wroteAny) return false;
            if (!ok) {
                while (!err.empty() && (err.back() == '\n' || err.back() == '\r')) err.pop_back();
                throw std::runtime_error(err.empty()
                    ? "ffmpeg failed to encode " + outputPath
                    : "ffmpeg failed: " + err);
            }
            return true;
        }

    private:
        // `ffmpeg -version` opens with "ffmpeg version 7.0.2 Copyright ...".
        // Take the third word; anything unrecognized falls back to "unknown"
        // rather than "" so a present-but-odd build still reads as available.
        static std::string parseVersion(const std::string& output) {
            const std::string marker = "ffmpeg version ";
            auto pos = output.find(marker);
            if (pos == std::string::npos) return "unknown";
            pos += marker.size();
            auto end = output.find_first_of(" \t\r\n", pos);
            auto version = output.substr(pos, end == std::string::npos ? end : end - pos);
            return version.empty() ? "unknown" : version;
        }
    };

} // namespace meme

#endif // VIDEO_ENCODER_H
