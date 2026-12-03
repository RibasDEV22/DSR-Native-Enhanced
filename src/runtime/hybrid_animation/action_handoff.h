#pragma once
namespace dsr::player_mimic::hybrid_animation {
// Shared playback policy: the network ledger owns action instances, not clip
// IDs. A distinct accepted action must never adopt the preceding instance.
constexpr bool ReuseNativeRequest(bool loop,bool newAction){return loop||!newAction;}
constexpr bool CanAdoptAction(bool previouslyConsumed,bool sameLayerId){
    return !previouslyConsumed||!sameLayerId;
}
// A clear rewind to the beginning of a one-shot is evidence of a new
// instance even when the native allocation key is recycled. Require a
// discontinuity larger than normal clock jitter. Never apply to loops.
constexpr bool ActionRestart(bool active,bool ended,bool newAllocation,bool leftAction,
                             float previous,float current){
    return active&&current>=0.f&&current<=.20f&&
        ((previous-current>=.05f&&(ended||newAllocation||leftAction))||
         previous-current>=.15f);
}
// A finished upper one-shot must not prevent restoring a confirmed paired
// continuous pose until its old wall-clock deadline.
constexpr bool UpperActionBlocksPair(bool tracked,bool requestMatches,bool pending,
                                     bool resolved,bool finished,bool repeating,bool beforeDeadline){
    return tracked&&requestMatches&&(pending?beforeDeadline:(resolved?(!finished&&(!repeating||beforeDeadline)):beforeDeadline));
}
constexpr bool UpperAvailableForPair(bool independent,bool splitAction,bool sourcePair,
                                     bool continuous,bool upperObsolete){
    return !independent&&!splitAction&&(sourcePair||(continuous&&upperObsolete));
}
// Native blend must never lose the last base pose. A completed lower
// handle is replaced by the normal body writer; a retired upper/auxiliary
// pose may be stopped only when a different base track is actually live.
constexpr bool CanReleasePose(bool boundLower,bool boundUpper,bool upperOwned,
                              bool replacementLive,bool oldPartnerActive){
    return !boundLower&&!(boundUpper&&upperOwned)&&replacementLive&&!oldPartnerActive;
}
}
