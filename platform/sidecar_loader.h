#pragma once

namespace dst::sidecar {

struct AnimInterpStatus {
    bool requested;
    bool loaded;
    bool failed;
    const char* reason;
};

void Init();
void OnEndOfFrame();
bool IsAnimInterpLoaded();
AnimInterpStatus GetAnimInterpStatus();

} // namespace dst::sidecar
