#ifndef MAC_GIF_H
#define MAC_GIF_H

#include <cstddef>              // size_t
#include <memory>               // shared_ptr
#include <stdexcept>            // runtime_error
#include <string>               // string (output path)
#include <vector>               // vector (frames)
#include "GifLimits.h"          // meme::MAX_GIF_FRAMES
#include "GifEncoder.h"         // meme::GifEncoder (LZW encoding, file writing)
#include "MemeLayout.h"         // layout::resizePixels (frame scaling)
#include "RenderSurface.h"      // meme::RenderSurface (pixel data)
#include "VideoEncoder.h"       // meme::VideoEncoder (H.264 MP4 output)

namespace meme {

    class MacGif {
    public:
        struct Frame {
            std::shared_ptr<RenderSurface> surface;
            int durationMs;
        };

        std::vector<Frame> frames;

        // Chainable - returns shared_ptr to self
        std::shared_ptr<MacGif> addFrame(const std::shared_ptr<RenderSurface>& surface, int durationMs) {
            if (frames.size() >= MAX_GIF_FRAMES) {
                throw std::runtime_error("GIF frame limit exceeded (max " + std::to_string(MAX_GIF_FRAMES) + " frames).");
            }
            frames.push_back({surface, durationMs});
            return std::shared_ptr<MacGif>(this, [](MacGif*){});
        }

        std::shared_ptr<MacGif> addFrame(std::vector<unsigned char> pixels, int width, int height, int durationMs) {
            return addFrame(std::make_shared<RenderSurface>(std::move(pixels), width, height), durationMs);
        }

        // Extension dispatch: .mp4 goes to ffmpeg, everything else stays GIF.
        // All save routes (=> "x", prelude Gif.save, |> save) funnel here, so
        // this one branch covers them without touching any caller.
        bool save(const std::string& path) const {
            if (frames.empty()) return false;

            // Determine output size from first frame
            int w = frames[0].surface->width;
            int h = frames[0].surface->height;

            if (VideoEncoder::isVideoPath(path)) {
                return VideoEncoder::encode([&](auto emit) { walkFrames(w, h, emit); }, w, h, path);
            }

            GifEncoder enc(path, w, h);
            walkFrames(w, h, [&](const unsigned char* pixels, std::size_t, int delayCs) {
                enc.addFrame(pixels, delayCs);
            });
            enc.finish();
            return true;
        }

        int frameCount() const { return static_cast<int>(frames.size()); }

        std::string toString() const {
            return "<gif " + std::to_string(frames.size()) + " frames>";
        }

    private:
        // Shared frame walk: resize to the target size and hand each frame plus
        // its centisecond delay to the encoder of the moment.
        template <typename Emit>
        void walkFrames(int w, int h, Emit emit) const {
            for (auto& frame : frames) {
                const unsigned char* pixels = frame.surface->pixels.data();
                std::size_t byteCount = frame.surface->pixels.size();
                std::vector<unsigned char> resized;
                if (frame.surface->width != w || frame.surface->height != h) {
                    resized = layout::resizePixels(frame.surface->pixels.data(), frame.surface->width,
                                                   frame.surface->height, w, h);
                    pixels = resized.data();
                    byteCount = resized.size();
                }
                int delayCs = frame.durationMs / 10; // ms -> centiseconds
                if (delayCs < 1) delayCs = 1;
                emit(pixels, byteCount, delayCs);
            }
        }
    };

} // namespace meme

#endif // MAC_GIF_H
