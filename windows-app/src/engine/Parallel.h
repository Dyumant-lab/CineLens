#pragma once

#include <functional>

namespace cl {

// body(begin, end) over [0, count), split into bands that run on a few worker threads that stay alive between calls
// (the viewer makes several small parallel passes per frame; starting threads for each would cost more than the work).
// Each band has at least `minPerBand` items; small jobs run on the calling thread. A call made from inside a band
// runs inline, so passes can be nested safely.
void parallelRange(int count, int minPerBand, const std::function<void(int, int)>& body);

// Rows of an image: bands of at least 16 rows.
inline void parallelRows(int height, const std::function<void(int, int)>& body)
{
    parallelRange(height, 16, body);
}

// Number of threads a pass can use (including the caller).
int parallelThreads();

} // namespace cl
