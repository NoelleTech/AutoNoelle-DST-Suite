#pragma once

namespace dst::fps {

struct FpsUnlockStatus {
    int limit;           // -1 = VSync, 0 = unlimited, >=30 = target FPS cap
    bool active;         // true when runtime frame limiter hook/control is attached
    const char* reason;  // "ok", "waiting_game", "sig_not_found", "unsupported_platform"
};

void Init();
void OnEndOfFrame();

// Returns desired eglSwapInterval override:
//   1  -> force VSync on (when FPS limit is set to VSync / -1)
//   0  -> force VSync off (when FPS limit is unlimited / > 60)
//  -1  -> no override (use game/default swap interval)
int GetDesiredSwapInterval();

FpsUnlockStatus GetStatus();

} // namespace dst::fps
