// Which monitor the room belongs on. SDL does not know about KWin's primary monitor,
// and KWin left alone puts a new window wherever the pointer happens to be.
#pragma once

struct wl_display;

namespace cabin {

// Left top corner of the primary monitor, or false if the host does not tell.
bool primaryMonitor(wl_display* host, int* x, int* y);

}  // namespace cabin
