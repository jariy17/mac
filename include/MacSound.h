#ifndef MAC_SOUND_H
#define MAC_SOUND_H

#include <algorithm>            // find (extension check)
#include <cmath>                // llround (seconds -> ms)
#include <cstdlib>              // strtod (parsing ffprobe output)
#include <filesystem>           // path, exists, canonical (bite resolution)
#include <iostream>             // cerr (clamp warning)
#include <stdexcept>            // runtime_error
#include <string>               // string (bite names, paths)
#include <unordered_map>        // unordered_map (probe cache)
#include <vector>               // vector (extensions, paths tried)
#include "MacMeme.h"            // meme::MacMeme (scriptDir, binaryDir, isUnder, hasTraversal)
#include "Platform.h"           // platform::spawnWrite (ffprobe over argv, never a shell)

namespace meme {

    // A resolved sound cue: where in the timeline the bite starts, and the
    // file to feed ffmpeg. Cues are not clipped - a bite longer than its
    // frame keeps playing over the next one.
    struct SoundCue {
        int atMs;
        std::string path;
    };

    // Sound bite resolution and duration probing. Resolution mirrors
    // MacMeme::resolveTemplate, including its canonical containment guard,
    // with two deliberate differences: dotted names also consult scriptDir()
    // so a customer's own bite library works, and a total miss throws instead
    // of returning the unresolved name (a missing bite must be an error, not
    // a render that quietly has no audio).
    class MacSound {
    public:
        // A sound-driven duration comes from a file, so it is unbounded input.
        // A 4-minute mp3 as a transition length would generate thousands of
        // frames and blow the frame limit, so clamp and say so.
        static constexpr int MAX_SOUND_DRIVEN_MS = 10000;

        // Whatever ffmpeg decodes. Mac never transcodes - the bite is an -i input.
        static const std::vector<std::string>& extensions() {
            static const std::vector<std::string> exts =
                {"wav", "mp3", "m4a", "aac", "ogg", "flac"};
            return exts;
        }

        // Resolve a cue reference to a playable file.
        //   quoted  -> script-relative path (or absolute), canonical guard
        //   dotted  -> assets/sounds/<category>/<base>.<ext>
        //   bare    -> assets/sounds/<name>.<ext>
        // Throws naming every path tried when nothing matches.
        static std::string resolveSound(const std::string& name, bool quoted) {
            std::vector<std::string> tried;

            if (quoted) {
                if (MacMeme::hasTraversal(name)) {
                    throw std::runtime_error("sound \"" + name +
                        "\" - path traversal is not allowed; bites must stay under the script directory.");
                }
                std::filesystem::path requested(name);
                if (requested.is_absolute()) {
                    // Absolute paths are honored for CLI users, same as => "/tmp/x.mp4".
                    if (std::filesystem::exists(requested)) return name;
                    tried.push_back(name);
                } else {
                    auto hit = underScriptDir(name, tried);
                    if (!hit.empty()) return hit;
                }
                throw notFound("\"" + name + "\"", tried);
            }

            // Dotted name -> a category directory of bites (sound acme.jingle).
            auto dot = name.find('.');
            if (dot != std::string::npos) {
                auto category = name.substr(0, dot);
                auto base = name.substr(dot + 1);
                if (isSafeName(category) && isSafeName(base)) {
                    auto hit = search("assets/sounds/" + category + "/" + base, tried);
                    if (!hit.empty()) return hit;
                }
                throw notFound(name, tried);
            }

            if (isSafeName(name)) {
                auto hit = search("assets/sounds/" + name, tried);
                if (!hit.empty()) return hit;
            }
            throw notFound(name, tried);
        }

        // Duration of a bite in milliseconds, via ffprobe. Cached per path so a
        // bite used twelve times is probed once. Never guesses: a silently wrong
        // duration renders successfully and looks subtly off, which is worse
        // than a hard error.
        static int durationMs(const std::string& path) {
            static std::unordered_map<std::string, int> cache;
            auto it = cache.find(path);
            if (it != cache.end()) return it->second;

            std::string output;
            bool ok = platform::spawnWrite(
                {"ffprobe", "-v", "error", "-show_entries", "format=duration",
                 "-of", "csv=p=0", path},
                [](const platform::SpawnWriter&) { return true; }, output);
            // spawnWrite captures the child's stdout and stderr together, so
            // `output` holds the duration on success and ffprobe's own
            // complaint on failure.
            while (!output.empty() && (output.back() == '\n' || output.back() == '\r'))
                output.pop_back();

            if (!ok) {
                throw std::runtime_error("could not read the duration of " + path +
                    (output.empty() ? " (is ffprobe installed?)" : " - " + output));
            }
            double seconds = std::strtod(output.c_str(), nullptr);
            if (seconds <= 0) {
                throw std::runtime_error("ffprobe reported no usable duration for " +
                    path + " (got \"" + output + "\").");
            }
            int ms = static_cast<int>(std::llround(seconds * 1000.0));
            cache[path] = ms;
            return ms;
        }

        // Duration for a sound-driven frame hold or transition, clamped.
        static int drivenDurationMs(const std::string& ref, const std::string& path) {
            int ms = durationMs(path);
            if (ms > MAX_SOUND_DRIVEN_MS) {
                std::cerr << ref << " is " << humanLength(ms) << " - clamped to "
                          << (MAX_SOUND_DRIVEN_MS / 1000) << "s" << std::endl;
                return MAX_SOUND_DRIVEN_MS;
            }
            return ms;
        }

    private:
        static bool isSafeName(const std::string& s) {
            return !s.empty() && s.find("..") == std::string::npos &&
                   s.find('/') == std::string::npos && s.find('\\') == std::string::npos;
        }

        // Script-relative lookup with the same canonical containment check
        // resolveTemplate uses, so sound "../../.ssh/id_rsa" and a symlink
        // pointing outside the script directory are both rejected.
        static std::string underScriptDir(const std::string& relative,
                                          std::vector<std::string>& tried) {
            auto candidate = MacMeme::scriptDir() + "/" + relative;
            tried.push_back(candidate);
            if (!std::filesystem::exists(candidate)) return "";
            try {
                auto resolved = std::filesystem::canonical(candidate);
                auto base = std::filesystem::canonical(MacMeme::scriptDir());
                if (MacMeme::isUnder(resolved, base)) return resolved.string();
            } catch (...) {}
            return "";
        }

        // Try every accepted extension for a bundled bite, then for a
        // customer-supplied one next to the script, then relative to the CWD.
        // `tried` records one entry per directory rather than per extension:
        // six extensions across three roots is eighteen paths, which buries the
        // useful part of the message.
        static std::string search(const std::string& stem,
                                  std::vector<std::string>& tried) {
            std::vector<std::string> ignored;
            for (auto& ext : extensions()) {
                auto relative = stem + "." + ext;
                auto binPath = MacMeme::binaryDir() + "/" + relative;
                if (std::filesystem::exists(binPath)) return binPath;

                auto hit = underScriptDir(relative, ignored);
                if (!hit.empty()) return hit;

                if (std::filesystem::exists(relative)) return relative;
            }
            std::string suffix = stem + ".{";
            for (std::size_t i = 0; i < extensions().size(); i++) {
                if (i) suffix += ",";
                suffix += extensions()[i];
            }
            suffix += "}";
            tried.push_back(MacMeme::binaryDir() + "/" + suffix);
            tried.push_back(MacMeme::scriptDir() + "/" + suffix);
            return "";
        }

        static std::runtime_error notFound(const std::string& ref,
                                           const std::vector<std::string>& tried) {
            std::string message = "sound " + ref + " - file not found (looked in ";
            for (std::size_t i = 0; i < tried.size(); i++) {
                if (i) message += ", ";
                message += tried[i];
            }
            message += ")";
            return std::runtime_error(message);
        }

        static std::string humanLength(int ms) {
            int seconds = ms / 1000;
            if (seconds < 60) return std::to_string(seconds) + "s";
            return std::to_string(seconds / 60) + "m" + std::to_string(seconds % 60) + "s";
        }
    };

} // namespace meme

#endif // MAC_SOUND_H
