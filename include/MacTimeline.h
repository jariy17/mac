#ifndef MAC_TIMELINE_H
#define MAC_TIMELINE_H

#include <algorithm>            // min, max
#include <cmath>                // sin, cos, pow (easing curves), llround (clip frame holds)
#include <cstring>              // memcpy (pixel blending)
#include <iostream>             // cerr (dropped-cue warning on GIF output)
#include <memory>               // shared_ptr
#include <stdexcept>            // runtime_error
#include <string>               // string (output path)
#include <vector>               // vector (keyframes, transitions)
#include "GifLimits.h"          // meme::MAX_GIF_FRAMES
#include "GifEncoder.h"         // meme::GifEncoder (LZW encoding, file writing)
#include "MacSound.h"           // meme::SoundCue (resolved bite + offset)
#include "MemeLayout.h"         // layout::resizePixels (frame scaling)
#include "RenderSurface.h"      // meme::RenderSurface (pixel data)
#include "VideoEncoder.h"       // meme::VideoEncoder (H.264 MP4 output)

namespace meme {

    class MacTimeline {
    public:
        struct Keyframe {
            int timeMs;
            std::shared_ptr<RenderSurface> surface;
        };

        struct Transition {
            int durationMs;
            std::string type;    // "crossfade", "slideLeft", "slideRight", "slideUp", "slideDown", "wipe", "fadeBlack", "zoom"
            std::string easing;  // "linear", "ease", "easeIn", "easeOut", "easeInOut"
        };

        struct HoldEvent {
            int durationMs;
        };

        // A sound cue as declared, before the timing walk gives it an offset.
        // Frame cues start at their keyframe; transition cues at the transition.
        struct PendingCue {
            std::size_t keyframeIndex;
            bool onTransition;
            std::string path;
        };

        // Events in order: keyframe, then optional transition/hold before next keyframe
        std::vector<Keyframe> keyframes;
        std::vector<Transition> transitions;  // transitions[i] is between keyframe[i] and keyframe[i+1]
        std::vector<int> holds;                // hold durations after each keyframe (ms)
        std::vector<PendingCue> pendingCues;   // sound bites, offsets resolved at render time
        int loopCount = 0;  // 0 = infinite
        // Source-frame ceiling. gif/grid keep the GIF limit; an edit block raises
        // this to MAX_EDIT_SOURCE_FRAMES because it samples footage at full fps.
        std::size_t maxSourceFrames = MAX_GIF_FRAMES;

        void addKeyframe(const std::shared_ptr<RenderSurface>& surface) {
            keyframes.push_back({static_cast<int>(keyframes.size()), surface});
        }

        // The transition after the keyframe added most recently. `transitions`
        // is kept keyframe-indexed (sized to keyframes, zero-duration meaning
        // "no transition here") because emitFrames reads transitions[i] as the
        // i -> i+1 transition. Appending instead would desynchronize the two
        // the moment one entry carries no transition, rendering the transition
        // on the wrong pair.
        void setTransition(int durationMs, const std::string& type,
                           const std::string& easing = "linear") {
            if (keyframes.empty()) return;
            transitions.resize(keyframes.size());
            transitions[keyframes.size() - 1] = {durationMs, type, easing};
        }

        void addHold(int durationMs) {
            holds.push_back(durationMs);
        }

        // Hold for frame `index` (0-based) of a clip sampled at `fps`.
        //
        // A clip frame lasts 1000/fps ms, which at 30fps is 33.333ms - not
        // representable, because planSteps quantizes a hold to centiseconds
        // (holdMs / 10). Rounding each frame independently to 33ms drifts short
        // by 1% and compounds: a 30 second clip would plan 29.7s while the
        // encode wrote 30s, so --plan and the mp4 would disagree by ten frames.
        //
        // So the hold comes from a running total instead of a per-frame rate,
        // the same trick VideoEncoder::repeatFor uses on the way out: the
        // cumulative centisecond mark after each frame is rounded once, and the
        // hold is the difference between consecutive marks. At 30fps that emits
        // 30,40,30,30,40,30... ms, which sums to exactly 1000ms per 30 frames
        // and lands each frame on its own 30fps slot on the way through
        // repeatFor. Static because --plan needs the identical numbers without
        // decoding a single frame.
        static int clipFrameHoldMs(std::size_t index, int fps) {
            auto markCs = [fps](std::size_t frames) {
                return static_cast<long long>(
                    std::llround(static_cast<double>(frames) * 100.0 / fps));
            };
            return static_cast<int>((markCs(index + 1) - markCs(index)) * 10);
        }

        // Cues attach to the keyframe added most recently, same as setTransition.
        void addFrameCue(const std::string& path) {
            if (keyframes.empty()) return;
            pendingCues.push_back({keyframes.size() - 1, false, path});
        }

        void addTransitionCue(const std::string& path) {
            if (keyframes.empty()) return;
            pendingCues.push_back({keyframes.size() - 1, true, path});
        }

        void setLoop(int count) {
            loopCount = count;
        }

        // One emitted frame, described without any pixels: which keyframes it
        // sits between, how long it shows, and how far through the transition
        // it is. `mac --plan` totals these up, so a planned duration and frame
        // count are exactly what an encode produces rather than a second copy
        // of the quantization arithmetic below.
        struct Step {
            std::size_t fromIndex;
            std::size_t toIndex;      // == fromIndex for a hold
            int delayCs;
            float t = 0;              // eased blend position, 0 for a hold
            std::string type;         // transition type, empty for a hold
            bool isTransition = false;
            bool groupStart = false;  // first frame of its hold/transition - where a cue fires
        };

        // The timing walk. Pure arithmetic over the declared holds and
        // transitions, shared by emitFrames and --plan.
        std::vector<Step> planSteps() const {
            std::vector<Step> steps;
            auto addTransition = [&](std::size_t from, std::size_t to, const Transition& trans) {
                int transMs = trans.durationMs;
                int fps = 15;
                int frameCount = std::max(2, transMs * fps / 1000);
                int frameDelayCs = std::max(1, transMs / (frameCount * 10));
                for (int f = 1; f < frameCount; f++) {
                    steps.push_back({from, to, frameDelayCs,
                                     applyEasing(static_cast<float>(f) / frameCount, trans.easing),
                                     trans.type, true, f == 1});
                }
            };

            for (std::size_t i = 0; i < keyframes.size(); i++) {
                int holdMs = (i < holds.size()) ? holds[i] : 0;
                if (holdMs <= 0) holdMs = 2000;
                steps.push_back({i, i, std::max(1, holdMs / 10), 0, "", false, true});

                if (i + 1 < keyframes.size() && i < transitions.size() &&
                    transitions[i].durationMs > 0) {
                    addTransition(i, i + 1, transitions[i]);
                }
            }

            // A looping timeline transitions from the last keyframe back to the
            // first so the wrap-around is not a hard cut.
            if (loopCount != 1 && keyframes.size() > 1) {
                std::size_t lastIdx = keyframes.size() - 1;
                if (lastIdx < transitions.size() && transitions[lastIdx].durationMs > 0) {
                    addTransition(lastIdx, 0, transitions[lastIdx]);
                }
            }
            return steps;
        }

        // Cue start offsets against the emitted delay stream, not the declared
        // hold/transition ms: the transition walk quantizes to 15fps (a declared
        // 300ms emits 210ms), so declared offsets would put every cue after the
        // first transition ahead of picture, cumulatively.
        std::vector<SoundCue> resolvedCues() const {
            std::vector<SoundCue> out;
            if (pendingCues.empty()) return out;
            int elapsedMs = 0;
            for (const auto& step : planSteps()) {
                if (step.groupStart) {
                    for (const auto& cue : pendingCues) {
                        if (cue.keyframeIndex == step.fromIndex &&
                            cue.onTransition == step.isTransition) {
                            out.push_back({elapsedMs, cue.path});
                        }
                    }
                }
                elapsedMs += step.delayCs * 10;
            }
            return out;
        }

        // Render all frames for a GIF at ~30fps
        // Returns vector of RGBA frames + delay per frame (in centiseconds)
        struct OutputFrame {
            std::vector<unsigned char> pixels;
            int width;
            int height;
            int delayCs;
        };

        // Extension dispatch: .mp4 streams to ffmpeg, everything else stays GIF.
        bool save(const std::string& path) const {
            if (keyframes.empty()) return false;

            int targetW = keyframes[0].surface->width;
            int targetH = keyframes[0].surface->height;

            if (VideoEncoder::isVideoPath(path)) {
                // Cue offsets come from the same timing walk the frames do, so
                // audio lands where the picture does. Frames still stream one at
                // a time - only the offsets are computed up front.
                auto cues = resolvedCues();
                return VideoEncoder::encode([&](auto emit) {
                    emitFrames(targetW, targetH,
                               [&](const std::vector<unsigned char>& pixels, int delayCs) {
                        emit(pixels.data(), pixels.size(), delayCs);
                    });
                }, targetW, targetH, path, cues);
            }

            // A GIF cannot carry audio. Warn rather than fail so => "x.gif"
            // stays a valid quick preview of a timeline that has cues.
            if (!pendingCues.empty()) {
                std::cerr << pendingCues.size() << " sound cue"
                          << (pendingCues.size() == 1 ? "" : "s")
                          << " ignored - GIF cannot carry audio. Save as .mp4 to keep them."
                          << std::endl;
            }

            GifEncoder enc(path, targetW, targetH);
            emitFrames(targetW, targetH, [&](const std::vector<unsigned char>& pixels, int delayCs) {
                enc.addFrame(pixels.data(), delayCs);
            });
            enc.finish();
            return true;
        }

        std::vector<OutputFrame> renderFrames() const {
            std::vector<OutputFrame> output;
            if (keyframes.empty()) return output;

            int targetW = keyframes[0].surface->width;
            int targetH = keyframes[0].surface->height;
            emitFrames(targetW, targetH, [&](const std::vector<unsigned char>& pixels, int delayCs) {
                output.push_back({pixels, targetW, targetH, delayCs});
            });

            return output;
        }

        std::string toString() const {
            return "<timeline " + std::to_string(keyframes.size()) + " keyframes>";
        }

    private:
        // Renders what planSteps described. The timing lives there so --plan and
        // the encoders cannot drift apart.
        //
        // Frames are resized to target on the way past, one at a time, rather
        // than materializing a whole second resized copy of every keyframe up
        // front. An edit block holds thousands of decoded clip frames resident
        // already; a pre-resized parallel array would double that and OOM a clip
        // that is within the documented 9000-frame cap. A hold reuses the
        // keyframe's own pixels when no resize is needed; only a transition and
        // an actual resize allocate, and both are transient per step.
        template <typename Emit>
        void emitFrames(int targetW, int targetH, Emit emit) const {
            std::size_t emittedFrames = 0;
            auto atTarget = [&](std::size_t i) {
                return resizeToTarget(keyframes[i].surface->pixels,
                                      keyframes[i].surface->width,
                                      keyframes[i].surface->height,
                                      targetW, targetH);
            };
            for (const auto& step : planSteps()) {
                if (emittedFrames >= maxSourceFrames) {
                    // An edit block is mp4-only, so naming the GIF limit there
                    // would point at the wrong ceiling.
                    throw std::runtime_error(
                        std::string(maxSourceFrames == MAX_GIF_FRAMES ? "GIF frame" : "Frame")
                        + " limit exceeded (max " + std::to_string(maxSourceFrames) + " frames).");
                }
                if (step.isTransition) {
                    emit(renderTransitionFrame(atTarget(step.fromIndex), atTarget(step.toIndex),
                                               targetW, targetH, step.t, step.type),
                         step.delayCs);
                } else {
                    // The common edit-block case: a clip frame already at target
                    // size is emitted from its own buffer, so nothing is copied.
                    const auto& surface = *keyframes[step.fromIndex].surface;
                    if (surface.width == targetW && surface.height == targetH) {
                        emit(surface.pixels, step.delayCs);
                    } else {
                        emit(atTarget(step.fromIndex), step.delayCs);
                    }
                }
                emittedFrames++;
            }
        }

        static std::vector<unsigned char> resizeToTarget(
                const std::vector<unsigned char>& src, int srcW, int srcH,
                int dstW, int dstH) {
            if (srcW == dstW && srcH == dstH) return src;
            return layout::resizePixels(src.data(), srcW, srcH, dstW, dstH);
        }

        // Easing functions
        static float applyEasing(float t, const std::string& easing) {
            if (easing == "ease") {
                // Cubic bezier approximation (0.25, 0.1, 0.25, 1.0)
                return t * t * (3.0f - 2.0f * t); // smoothstep
            } else if (easing == "easeIn") {
                return t * t * t;
            } else if (easing == "easeOut") {
                float u = 1.0f - t;
                return 1.0f - u * u * u;
            } else if (easing == "easeInOut") {
                return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
            } else if (easing == "bounce") {
                // easeOutBounce (Robert Penner): the transition lands, overshoots
                // slightly, settles, overshoots again, settles. Parameters are
                // the canonical ones used by most CSS/JS animation libraries.
                const float n1 = 7.5625f;
                const float d1 = 2.75f;
                if (t < 1.0f / d1) {
                    return n1 * t * t;
                } else if (t < 2.0f / d1) {
                    float u = t - 1.5f / d1;
                    return n1 * u * u + 0.75f;
                } else if (t < 2.5f / d1) {
                    float u = t - 2.25f / d1;
                    return n1 * u * u + 0.9375f;
                } else {
                    float u = t - 2.625f / d1;
                    return n1 * u * u + 0.984375f;
                }
            }
            return t; // linear (default)
        }

        static std::vector<unsigned char> renderTransitionFrame(
                const std::vector<unsigned char>& from,
                const std::vector<unsigned char>& to,
                int w, int h, float t,
                const std::string& type) {
            std::vector<unsigned char> result(w * h * 4);

            if (type == "crossfade") {
                int n = w * h * 4;
                for (int i = 0; i < n; i++) {
                    result[i] = static_cast<unsigned char>(
                        from[i] * (1.0f - t) + to[i] * t);
                }
            } else if (type == "slideLeft") {
                int offset = static_cast<int>(w * t);
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        int di = (y * w + x) * 4;
                        int srcX = x + offset;
                        if (srcX < w) {
                            int si = (y * w + srcX) * 4;
                            std::memcpy(&result[di], &from[si], 4);
                        } else {
                            int si = (y * w + (srcX - w)) * 4;
                            std::memcpy(&result[di], &to[si], 4);
                        }
                    }
                }
            } else if (type == "slideRight") {
                int offset = static_cast<int>(w * t);
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        int di = (y * w + x) * 4;
                        int srcX = x - offset;
                        if (srcX >= 0) {
                            int si = (y * w + srcX) * 4;
                            std::memcpy(&result[di], &from[si], 4);
                        } else {
                            int si = (y * w + (w + srcX)) * 4;
                            std::memcpy(&result[di], &to[si], 4);
                        }
                    }
                }
            } else if (type == "slideUp") {
                int offset = static_cast<int>(h * t);
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        int di = (y * w + x) * 4;
                        int srcY = y + offset;
                        if (srcY < h) {
                            int si = (srcY * w + x) * 4;
                            std::memcpy(&result[di], &from[si], 4);
                        } else {
                            int si = ((srcY - h) * w + x) * 4;
                            std::memcpy(&result[di], &to[si], 4);
                        }
                    }
                }
            } else if (type == "slideDown") {
                int offset = static_cast<int>(h * t);
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        int di = (y * w + x) * 4;
                        int srcY = y - offset;
                        if (srcY >= 0) {
                            int si = (srcY * w + x) * 4;
                            std::memcpy(&result[di], &from[si], 4);
                        } else {
                            int si = ((h + srcY) * w + x) * 4;
                            std::memcpy(&result[di], &to[si], 4);
                        }
                    }
                }
            } else if (type == "wipe") {
                int boundary = static_cast<int>(w * t);
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        int di = (y * w + x) * 4;
                        if (x < boundary) {
                            std::memcpy(&result[di], &to[di], 4);
                        } else {
                            std::memcpy(&result[di], &from[di], 4);
                        }
                    }
                }
            } else if (type == "fadeBlack") {
                // Fade to black then fade in from black
                int n = w * h * 4;
                if (t < 0.5f) {
                    float fade = 1.0f - t * 2.0f; // 1→0 in first half
                    for (int i = 0; i < n; i += 4) {
                        result[i + 0] = static_cast<unsigned char>(from[i + 0] * fade);
                        result[i + 1] = static_cast<unsigned char>(from[i + 1] * fade);
                        result[i + 2] = static_cast<unsigned char>(from[i + 2] * fade);
                        result[i + 3] = 255;
                    }
                } else {
                    float fade = (t - 0.5f) * 2.0f; // 0→1 in second half
                    for (int i = 0; i < n; i += 4) {
                        result[i + 0] = static_cast<unsigned char>(to[i + 0] * fade);
                        result[i + 1] = static_cast<unsigned char>(to[i + 1] * fade);
                        result[i + 2] = static_cast<unsigned char>(to[i + 2] * fade);
                        result[i + 3] = 255;
                    }
                }
            } else if (type == "zoom") {
                // Zoom out from center of 'from', zoom in to 'to'
                float scale = t < 0.5f ? 1.0f + t : 2.0f - t; // 1→1.5→1
                auto& src = t < 0.5f ? from : to;
                int cx = w / 2, cy = h / 2;
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        int sx = cx + static_cast<int>((x - cx) / scale);
                        int sy = cy + static_cast<int>((y - cy) / scale);
                        int di = (y * w + x) * 4;
                        if (sx >= 0 && sx < w && sy >= 0 && sy < h) {
                            int si = (sy * w + sx) * 4;
                            std::memcpy(&result[di], &src[si], 4);
                        } else {
                            result[di] = result[di+1] = result[di+2] = 0;
                            result[di+3] = 255;
                        }
                    }
                }
            } else {
                // Default: crossfade
                int n = w * h * 4;
                for (int i = 0; i < n; i++) {
                    result[i] = static_cast<unsigned char>(
                        from[i] * (1.0f - t) + to[i] * t);
                }
            }

            return result;
        }
    };

} // namespace meme

#endif // MAC_TIMELINE_H
