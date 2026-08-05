#ifndef GIF_LIMITS_H
#define GIF_LIMITS_H

#include <cstddef>

namespace meme {

    inline constexpr std::size_t MAX_GIF_FRAMES = 500;

    // MAX_GIF_FRAMES bounds source frames, not encoded ones: at 30fps a 500
    // keyframe timeline holding 2s each would expand to 30000 video frames.
    // 9000 is five minutes of output, well past any meme.
    inline constexpr std::size_t MAX_VIDEO_FRAMES = 9000;

} // namespace meme

#endif // GIF_LIMITS_H
