#pragma once

// Streamline DLSS-G input into DLSS-G output with FGAllowedFrameAhead 1: some games send depth and motion vectors with
// slSetTag and no frame id, right after this frame's constants. When the dispatch is already two frames behind, the
// usual "slot that will be dispatched next" choice would keep both the tag and the dispatch one frame behind, so the
// tag goes to the current slot instead. Only depth and motion follow this rule; other untimed tags (hudless, UI) keep
// the old slot choice, nobody has tested them with it. Pure rule, host-tested in tests/untimed_tag_rule_smoke.cpp.
namespace UntimedTagRule
{
struct Inputs
{
    bool quirkOn = false;         // GameQuirk::UntimedDepthMvToCurrentFrame
    bool inputIsDlssg = false;    // FGInput::DLSSG
    bool outputIsDlssg = false;   // FGOutput::DLSSG
    bool d3d12FgPresent = false;  // a D3D12 FG present exists (State::currentFG)
    bool validNow = false;        // tag lifecycle eOnlyValidNow
    bool depthOrVelocity = false; // resource type is depth or motion vectors
    int allowedFrameAhead = 0;    // FGAllowedFrameAhead
    long long dispatchGap = 0;    // FrameCount() - LastDispatchedFrame()
    bool hasFrameId = false;      // the game gave an explicit frame id
};

constexpr bool UseCurrentSlot(const Inputs& in)
{
    return in.quirkOn && in.inputIsDlssg && in.outputIsDlssg && in.d3d12FgPresent && in.validNow &&
           in.depthOrVelocity && in.allowedFrameAhead == 1 && in.dispatchGap == 2 && !in.hasFrameId;
}
} // namespace UntimedTagRule
