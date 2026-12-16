#pragma once

#include <string>

/* False if the FFmpeg libraries this plugin was built against are not
 * present in this OBS install; trimming and probing are then unavailable. */
bool replay_ffmpeg_available();

/* Length of a media file in seconds, or a negative value if unknown. */
double replay_probe_duration(const std::string &path);

/* Copies the last keep_seconds of `in` into `out` without re-encoding.
 * The cut starts at the video keyframe at or before the requested point, so
 * the result can be slightly longer than asked. Returns false and fills
 * `error` on failure; a partially written `out` is removed. */
bool replay_trim_tail(const std::string &in, const std::string &out, double keep_seconds, std::string &error);
