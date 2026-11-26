#pragma once

#include "Model.h"

#include <string>
#include <vector>

namespace cl {

struct CaptionCue {
    double start = 0, end = 0; // seconds
    std::string text;          // UTF-8, lines joined with '\n', simple tags removed
};

// Reads SubRip (.srt) text: UTF-8 with or without a byte-order mark, CRLF or LF line ends, "," or
// "." before the milliseconds. Cues that cannot be read are skipped. Returned in time order.
std::vector<CaptionCue> parseSrt(const std::string& text);

namespace edit {

// Places each cue as a title clip on a new video track at the top of the timeline (the track is
// added by this call). Returns how many captions were placed. A cue that would overlap the next
// one is shortened. `offsetFrames` moves all captions later.
int placeCaptions(Sequence& seq, const std::vector<CaptionCue>& cues, int64_t offsetFrames = 0);

} // namespace edit
} // namespace cl
