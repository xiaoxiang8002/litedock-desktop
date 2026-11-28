#pragma once

#include <string>
#include <vector>

namespace litedock {

// Asks the memory manager to start reading these files into the standby list immediately. Returns
// after the requests are queued, so it costs microseconds on the caller's thread instead of the
// per-file fault latency that follows.
void PrefetchFiles(const std::vector<std::wstring>& paths);

// Config, wallpaper luminance and the most recently used icon cache entries: everything start-up
// reads before the first frame.
void PrefetchStartupData();

}  // namespace litedock
