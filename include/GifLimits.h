#ifndef GIF_LIMITS_H
#define GIF_LIMITS_H

#include <cstddef>

namespace meme {

    inline constexpr std::size_t MAX_GIF_FRAMES = 500;

    // MAX_GIF_FRAMES bounds source frames, not encoded ones: at 30fps a 500
    // keyframe timeline holding 2s each would expand to 30000 video frames.
    // 9000 is five minutes of output, well past any meme.
    inline constexpr std::size_t MAX_VIDEO_FRAMES = 9000;

    // An edit block samples footage at the full 30fps, so its source frames are
    // its output frames: 500 would cap a clip at 16 seconds. Five minutes of
    // footage is the same ceiling MAX_VIDEO_FRAMES sets on the encode.
    inline constexpr std::size_t MAX_EDIT_SOURCE_FRAMES = 9000;

    // The frame COUNT cap does not bound memory: every sampled clip frame is
    // held resident as an RGBA buffer (transitions and per-frame captioning need
    // random access), so 9000 frames at a large resolution still OOMs. 9000
    // 1080p frames alone are ~75GB. This caps the resident pixel bytes an edit
    // block may hold so a script cannot crash the host within the frame cap; the
    // block errors clearly and asks for a shorter / smaller clip rather than
    // being killed by the OOM reaper. 4 GiB is far above any real meme edit
    // (an 8s 720p clip is ~700MB) yet safely below a modest host's RAM.
    inline constexpr std::size_t MAX_EDIT_RESIDENT_BYTES =
        static_cast<std::size_t>(4) * 1024 * 1024 * 1024;

} // namespace meme

#endif // GIF_LIMITS_H
