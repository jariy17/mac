#ifndef MAC_PLAN_H
#define MAC_PLAN_H

#include <algorithm>            // find, max
#include <filesystem>           // path, exists (asset probing)
#include <memory>               // shared_ptr
#include <string>               // string
#include <vector>               // vector (outputs, warnings)
#include "Expr.h"               // expr::Expr<T>, SaveExpr, GifBlockExpr, MemeLiteralExpr
#include "Stmt.h"               // stmt::Stmt<T>, all statement subclasses (the walk)
#include "GifLimits.h"          // meme::MAX_GIF_FRAMES, MAX_VIDEO_FRAMES, MAX_EDIT_SOURCE_FRAMES
#include "MacMeme.h"            // meme::MacMeme (resolveTemplate, scriptDir)
#include "MacSound.h"           // meme::MacSound (resolveSound, durationMs)
#include "MacTimeline.h"        // meme::MacTimeline (planSteps - the real timing walk)
#include "MacValue.h"           // value::MacValue (MV type alias)
#include "VideoDecoder.h"       // meme::VideoDecoder (clip duration/audio probes, read-only)
#include "VideoEncoder.h"       // meme::VideoEncoder (isVideoPath, VIDEO_FPS, ffmpeg probe)
#include "nlohmann/json.hpp"    // nlohmann::json (plan output)

namespace plan {

    using MV = value::MacValue;
    using json = nlohmann::json;

    // `mac --plan <file>` - what a script would produce, without producing it.
    //
    // A read-only AST walk, deliberately not the interpreter: Interpreter's
    // visitSaveExpr actually renders and writes, which is exactly the cost
    // --plan exists to avoid. That means only statically visible outputs are
    // reported - `expr => "path"` with a literal path. A save behind a variable
    // or a function call is not knowable without evaluating, and is reported as
    // a warning rather than guessed at.
    class Planner {
    public:
        json run(const std::vector<std::shared_ptr<stmt::Stmt<MV>>>& statements) {
            for (auto& s : statements) walkStmt(s.get());
            return {
                {"outputs", outputs},
                {"assets", {{"missing", missing}}},
                {"warnings", warnings},
            };
        }

    private:
        json outputs = json::array();
        json missing = json::array();
        json warnings = json::array();

        void note(json& list, const std::string& text) {
            for (const auto& existing : list) {
                if (existing == text) return;
            }
            list.push_back(text);
        }

        // --- Statement walk: find every SaveExpr, wherever it hides ---

        void walkStmt(stmt::Stmt<MV>* s) {
            if (!s) return;
            if (auto* p = dynamic_cast<stmt::ExpressionStmt<MV>*>(s)) walkExpr(p->expression.get());
            else if (auto* p = dynamic_cast<stmt::PrintStmt<MV>*>(s)) walkExpr(p->expression.get());
            else if (auto* p = dynamic_cast<stmt::VarStmt<MV>*>(s)) walkExpr(p->initializer.get());
            else if (auto* p = dynamic_cast<stmt::BlockStmt<MV>*>(s)) {
                for (auto& st : p->statements) walkStmt(st.get());
                walkExpr(p->tailExpr.get());
            }
            else if (auto* p = dynamic_cast<stmt::IfStmt<MV>*>(s)) {
                walkExpr(p->condition.get());
                walkStmt(p->thenBranch.get());
                walkStmt(p->elseBranch.get());
            }
            else if (auto* p = dynamic_cast<stmt::WhileStmt<MV>*>(s)) {
                walkExpr(p->condition.get());
                walkStmt(p->body.get());
            }
            else if (auto* p = dynamic_cast<stmt::FunctionStmt<MV>*>(s)) {
                for (auto& st : p->body) walkStmt(st.get());
                walkExpr(p->tailExpr.get());
            }
            else if (auto* p = dynamic_cast<stmt::ReturnStmt<MV>*>(s)) walkExpr(p->value.get());
            else if (auto* p = dynamic_cast<stmt::ClassStmt<MV>*>(s)) {
                for (auto& m : p->methods) walkStmt(m.get());
            }
            else if (auto* p = dynamic_cast<stmt::ForInStmt<MV>*>(s)) {
                walkExpr(p->iterable.get());
                walkStmt(p->body.get());
            }
            else if (auto* p = dynamic_cast<stmt::StyleStmt<MV>*>(s)) {
                for (auto& prop : p->properties) walkExpr(prop.second.get());
            }
            else if (auto* p = dynamic_cast<stmt::EffectStmt<MV>*>(s)) walkExpr(p->value.get());
        }

        // --- Expression walk ---

        void walkExpr(expr::Expr<MV>* e) {
            if (!e) return;
            if (auto* p = dynamic_cast<expr::SaveExpr<MV>*>(e)) {
                planSave(p);
                walkExpr(p->value.get());
                walkExpr(p->path.get());
            }
            else if (auto* p = dynamic_cast<expr::MemeLiteralExpr<MV>*>(e)) {
                checkTemplate(p);
                for (auto& entry : p->entries) walkExpr(entry.value.get());
            }
            else if (auto* p = dynamic_cast<expr::GifBlockExpr<MV>*>(e)) {
                // Cues are checked even for a gif that is never saved: a typo'd
                // bite name is a typo whether or not this block reaches a file.
                for (auto& entry : p->entries) {
                    walkExpr(entry.meme.get());
                    checkClip(entry);
                    checkCue(entry.cue.get());
                    if (entry.transition) checkCue(entry.transition->cue.get());
                }
            }
            else if (auto* p = dynamic_cast<expr::Binary<MV>*>(e)) {
                walkExpr(p->left.get());
                walkExpr(p->right.get());
            }
            else if (auto* p = dynamic_cast<expr::Logical<MV>*>(e)) {
                walkExpr(p->left.get());
                walkExpr(p->right.get());
            }
            else if (auto* p = dynamic_cast<expr::Unary<MV>*>(e)) walkExpr(p->right.get());
            else if (auto* p = dynamic_cast<expr::Grouping<MV>*>(e)) walkExpr(p->expression.get());
            else if (auto* p = dynamic_cast<expr::Assign<MV>*>(e)) walkExpr(p->value.get());
            else if (auto* p = dynamic_cast<expr::Call<MV>*>(e)) {
                walkExpr(p->callee.get());
                for (auto& arg : p->arguments) walkExpr(arg.get());
            }
            else if (auto* p = dynamic_cast<expr::Get<MV>*>(e)) walkExpr(p->object.get());
            else if (auto* p = dynamic_cast<expr::Set<MV>*>(e)) {
                walkExpr(p->object.get());
                walkExpr(p->value.get());
            }
            else if (auto* p = dynamic_cast<expr::ArrayExpr<MV>*>(e)) {
                for (auto& el : p->elements) walkExpr(el.get());
            }
            else if (auto* p = dynamic_cast<expr::MapExpr<MV>*>(e)) {
                for (auto& v : p->values) walkExpr(v.get());
            }
            else if (auto* p = dynamic_cast<expr::IndexGet<MV>*>(e)) {
                walkExpr(p->object.get());
                walkExpr(p->index.get());
            }
            else if (auto* p = dynamic_cast<expr::IndexSet<MV>*>(e)) {
                walkExpr(p->object.get());
                walkExpr(p->index.get());
                walkExpr(p->value.get());
            }
            else if (auto* p = dynamic_cast<expr::LambdaExpr<MV>*>(e)) {
                for (auto& st : p->body) walkStmt(st.get());
                walkExpr(p->tailExpr.get());
            }
            else if (auto* p = dynamic_cast<expr::PipeExpr<MV>*>(e)) {
                walkExpr(p->value.get());
                walkExpr(p->func.get());
            }
            else if (auto* p = dynamic_cast<expr::ComposeExpr<MV>*>(e)) {
                walkExpr(p->left.get());
                walkExpr(p->right.get());
            }
            else if (auto* p = dynamic_cast<expr::MatchExpr<MV>*>(e)) {
                walkExpr(p->subject.get());
                for (auto& arm : p->arms) {
                    walkExpr(arm.pattern.get());
                    walkExpr(arm.result.get());
                }
            }
            else if (auto* p = dynamic_cast<expr::SpreadExpr<MV>*>(e)) walkExpr(p->expr.get());
            else if (auto* p = dynamic_cast<expr::GridBlockExpr<MV>*>(e)) {
                for (auto& entry : p->entries) walkExpr(entry.get());
            }
        }

        // --- Assets ---

        // A template that resolveTemplate cannot place is missing. resolveTemplate
        // returns the unresolved name on a total miss rather than reporting one,
        // so the existence check has to happen here.
        void checkTemplate(expr::MemeLiteralExpr<MV>* meme) {
            auto* name = std::get_if<std::string>(&meme->templateName.lexeme);
            if (!name || name->empty()) return;
            // A bare identifier is a built-in template name, validated by the
            // analyzer; only file-backed references can be missing on disk.
            if (meme->templateName.type != token::TokenType::STRING &&
                name->find('.') == std::string::npos) {
                return;
            }
            auto resolved = meme::MacMeme::resolveTemplate(*name);
            if (!std::filesystem::exists(resolved)) note(missing, *name);
        }

        // A clip mac cannot place is a missing asset, same as a template or a
        // bite. Reported even for a block that is never saved, because a typo'd
        // path is a typo either way.
        void checkClip(const typename expr::GifBlockExpr<MV>::Entry& entry) {
            if (entry.clipPath.empty()) return;
            if (!meme::VideoDecoder::isVideoSource(entry.clipPath)) {
                note(warnings, "clip \"" + entry.clipPath +
                    "\" is not a video mac can read (mp4, mov, m4v, webm, mkv, avi).");
                return;
            }
            try {
                meme::VideoDecoder::resolveClip(entry.clipPath);
            } catch (const std::exception&) {
                note(missing, "clip " + entry.clipPath);
            }
        }

        void checkCue(expr::GifBlockExpr<MV>::Cue* cue) {
            if (!cue) return;
            auto* name = std::get_if<std::string>(&cue->ref.lexeme);
            if (!name) return;
            try {
                meme::MacSound::resolveSound(*name,
                    cue->ref.type == token::TokenType::STRING);
            } catch (const std::exception&) {
                note(missing, "sound " + *name);
            }
        }

        // --- Outputs ---

        void planSave(expr::SaveExpr<MV>* save) {
            auto* literal = dynamic_cast<expr::Literal<MV>*>(save->path.get());
            if (!literal || !std::holds_alternative<std::string>(literal->value)) {
                note(warnings, "line " + std::to_string(save->op.line) +
                    ": save path is computed at runtime, so this output is not in the plan.");
                return;
            }
            auto path = std::get<std::string>(literal->value);
            bool isVideo = meme::VideoEncoder::isVideoPath(path);

            json entry = {
                {"path", path},
                {"format", isVideo ? "mp4" : formatOf(path)},
            };

            if (isVideo && !meme::VideoEncoder::ffmpegAvailable()) {
                note(warnings, path + ": " + meme::VideoEncoder::missingFfmpegMessage());
            }

            auto* gif = dynamic_cast<expr::GifBlockExpr<MV>*>(save->value.get());
            if (gif) {
                describeGif(*gif, entry, isVideo);
            } else if (isVideo) {
                note(warnings, path + ": MP4 output needs a gif { } block, not a still.");
            }
            outputs.push_back(entry);
        }

        static std::string formatOf(const std::string& path) {
            auto dot = path.rfind('.');
            if (dot == std::string::npos) return "png";
            auto ext = path.substr(dot + 1);
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (ext == "jpeg") return "jpg";
            return ext.empty() ? "png" : ext;
        }

        // Build the timeline's timing (no pixels) with the same MacTimeline walk
        // the encoders use, so durationMs and frames are what a real encode
        // produces rather than a second copy of the quantization arithmetic.
        void describeGif(expr::GifBlockExpr<MV>& gif, json& entry, bool isVideo) {
            meme::MacTimeline timeline;
            int cues = 0;
            bool durationKnown = true;
            // Names whichever probe failed, so the warning points at the real
            // cause instead of blaming a sound cue for an unreadable clip.
            std::string unknownWhy = "a sound-driven duration";

            if (gif.isEdit) timeline.maxSourceFrames = meme::MAX_EDIT_SOURCE_FRAMES;

            for (auto& gifEntry : gif.entries) {
                if (!gifEntry.clipPath.empty()) {
                    // A clip is not one keyframe: it is one per sampled frame,
                    // built with the same holds the interpreter uses, so --plan
                    // reports the frame count an encode produces without
                    // decoding a single frame. Only the length needs ffprobe.
                    int frameCount = clipFrameCount(gifEntry);
                    if (frameCount < 0) {
                        durationKnown = false;
                        unknownWhy = "the length of clip \"" + gifEntry.clipPath + "\"";
                        // Still contributes one keyframe so a following
                        // transition attaches to something.
                        timeline.addKeyframe(std::make_shared<meme::RenderSurface>());
                        timeline.addHold(0);
                    } else {
                        for (int i = 0; i < frameCount; i++) {
                            timeline.addKeyframe(std::make_shared<meme::RenderSurface>());
                            timeline.addHold(meme::MacTimeline::clipFrameHoldMs(
                                static_cast<std::size_t>(i), meme::VideoEncoder::VIDEO_FPS));
                        }
                    }
                    // A clip with an audio track registers its own cue at the
                    // clip start, on top of any explicit 'sound'. Probing that
                    // is read-only - the extraction only happens on a render.
                    if (clipHasAudio(gifEntry)) cues++;
                    if (gifEntry.cue) cues++;
                    if (gifEntry.transition) countTransition(timeline, gifEntry, cues, durationKnown);
                    continue;
                }
                // A surface is never rendered - planSteps only reads holds,
                // transitions and loopCount, so an empty keyframe is enough.
                timeline.addKeyframe(std::make_shared<meme::RenderSurface>());
                int holdMs = static_cast<int>(gifEntry.durationMs);
                if (gifEntry.durationCue) {
                    int probed = biteDuration(gifEntry.durationCue.get());
                    if (probed < 0) durationKnown = false;
                    else holdMs = std::min(probed, meme::MacSound::MAX_SOUND_DRIVEN_MS);
                }
                // A standalone caption card that named no duration gets the
                // interpreter's default rather than planSteps' generic 2000ms
                // fallback, so the two cannot drift apart if either changes.
                if (!gifEntry.meme && holdMs <= 0) holdMs = CAPTION_CARD_MS;
                timeline.addHold(holdMs);
                if (gifEntry.cue) cues++;
                if (gifEntry.transition) countTransition(timeline, gifEntry, cues, durationKnown);
            }
            if (gif.loop) timeline.setLoop(0);

            // Output size comes from the first frame. Only an explicit WxH is
            // knowable statically: with it omitted the template's native size
            // wins, and that needs the image decoded.
            if (!gif.entries.empty()) {
                if (auto* first = dynamic_cast<expr::MemeLiteralExpr<MV>*>(gif.entries[0].meme.get())) {
                    if (first->width > 0 && first->height > 0) {
                        entry["dimensions"] = json::array({first->width, first->height});
                    }
                }
            }

            auto steps = timeline.planSteps();
            int durationMs = 0;
            for (const auto& step : steps) durationMs += step.delayCs * 10;

            // A GIF shows one frame per step; MP4 re-times to a constant fps by
            // repeating steps. Counting that with the encoder's own repeatFor
            // rather than durationMs * fps / 1000 matters: the closed form
            // truncates and ignores the one-frame-minimum, so it disagreed with
            // a real encode by a frame (105 planned vs 106 written).
            long long frames = static_cast<long long>(steps.size());
            if (isVideo) {
                double elapsedCs = 0.0;
                frames = 0;
                for (const auto& step : steps)
                    meme::VideoEncoder::repeatFor(step.delayCs, elapsedCs, frames);
            }

            if (durationKnown) {
                entry["durationMs"] = durationMs;
                entry["frames"] = frames;
                entry["estimatedBytes"] = estimateBytes(frames, pixelsOf(entry), isVideo);
            } else {
                // A hold that could not be probed - a sound-driven duration or an
                // unreadable clip - makes the whole total wrong. Omitting the
                // keys beats reporting a number that is confidently off.
                note(warnings, unknownWhy + " could not be probed, so "
                    "durationMs and frames are unknown for this output.");
            }
            entry["cues"] = cues;
            if (cues > 0 && !isVideo) {
                note(warnings, std::string(entry["path"]) +
                    ": GIF cannot carry audio - the sound cues will be dropped. Save as .mp4.");
            }

            // For a GIF, `frames` is the source frame count, so the limit is the
            // same ceiling emitFrames enforces - and an edit block raised that.
            std::size_t limit = isVideo ? meme::MAX_VIDEO_FRAMES : timeline.maxSourceFrames;
            if (frames > static_cast<long long>(limit)) {
                note(warnings, std::string(entry["path"]) + ": " + std::to_string(frames) +
                    " frames exceeds the limit of " + std::to_string(limit) + ".");
            }
        }

        // The interpreter's default hold for a caption card that named no
        // duration. Mirrored here so plan and encode report the same length.
        static constexpr int CAPTION_CARD_MS = 2000;

        // Records a transition on the timeline and counts its cue. Shared by the
        // clip and non-clip arms so there is one copy of the sound-driven
        // transition-length rule.
        void countTransition(meme::MacTimeline& timeline,
                             const typename expr::GifBlockExpr<MV>::Entry& gifEntry,
                             int& cues, bool& durationKnown) {
            int transMs = static_cast<int>(gifEntry.transition->durationMs);
            if (gifEntry.transition->durationCue) {
                int probed = biteDuration(gifEntry.transition->durationCue.get());
                if (probed < 0) durationKnown = false;
                else transMs = std::min(probed, meme::MacSound::MAX_SOUND_DRIVEN_MS);
            }
            timeline.setTransition(transMs, gifEntry.transition->type,
                gifEntry.transition->easing.empty() ? "linear" : gifEntry.transition->easing);
            if (gifEntry.transition->cue) cues++;
        }

        // Frames a clip entry will sample, or -1 when the clip cannot be probed
        // or its trim cannot be sampled. The count is not derived here:
        // VideoDecoder::frameCount owns that arithmetic and the encode calls the
        // same function, so a planned count cannot disagree with a rendered one.
        // An unsamplable trim is a render-time error, not a plan-time one -
        // --plan reports what it knows, it does not refuse.
        int clipFrameCount(const typename expr::GifBlockExpr<MV>::Entry& gifEntry) {
            if (!meme::VideoDecoder::isVideoSource(gifEntry.clipPath)) return -1;
            try {
                return static_cast<int>(meme::VideoDecoder::frameCount(
                    meme::VideoDecoder::resolveClip(gifEntry.clipPath),
                    gifEntry.trimStartMs, gifEntry.trimEndMs,
                    meme::VideoEncoder::VIDEO_FPS));
            } catch (const std::exception&) {
                return -1;
            }
        }

        bool clipHasAudio(const typename expr::GifBlockExpr<MV>::Entry& gifEntry) {
            if (!meme::VideoDecoder::isVideoSource(gifEntry.clipPath)) return false;
            try {
                return meme::VideoDecoder::hasAudio(
                    meme::VideoDecoder::resolveClip(gifEntry.clipPath));
            } catch (const std::exception&) {
                return false;
            }
        }

        // -1 when the bite cannot be probed (missing, or no ffprobe). The cue
        // itself is already reported as missing by checkCue.
        int biteDuration(expr::GifBlockExpr<MV>::Cue* cue) {
            auto* name = std::get_if<std::string>(&cue->ref.lexeme);
            if (!name) return -1;
            try {
                return meme::MacSound::durationMs(meme::MacSound::resolveSound(
                    *name, cue->ref.type == token::TokenType::STRING));
            } catch (const std::exception&) {
                return -1;
            }
        }

        // Dimensions are only known when the script gave an explicit WxH; with
        // it omitted the template's native size wins and that needs the image
        // decoded. Fall back to the 480x480 most gif blocks land on.
        static long long pixelsOf(const json& entry) {
            if (entry.contains("dimensions")) {
                long long w = entry["dimensions"][0];
                long long h = entry["dimensions"][1];
                if (w > 0 && h > 0) return w * h;
            }
            return 480 * 480;
        }

        // Bytes per frame per pixel, measured against real encodes at 480x480
        // rather than derived: photographic content gave 71 KB of H.264 over 45
        // frames and 432 KB of GIF over 6, flat canvas 29 KB of GIF over 6.
        // The GIF constant is the midpoint of those two, which is the honest
        // shape of the guess - content dominates, so this is order-of-magnitude
        // only. That is what "estimated" is doing in the key name; the only way
        // to a real byte count is to encode.
        // ponytail: two measured constants, not a model. If an agent starts
        // making decisions on this, return a range instead of a point estimate.
        static long long estimateBytes(long long frames, long long pixels, bool isVideo) {
            if (frames <= 0) return 0;
            double bytesPerFramePixel = isVideo ? 0.0069 : 0.17;
            return static_cast<long long>(
                static_cast<double>(frames) * static_cast<double>(pixels) * bytesPerFramePixel);
        }
    };

} // namespace plan

#endif // MAC_PLAN_H
