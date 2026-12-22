#include "prx/libc/include/general/AsmMacros.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"

#include <stdexcept>
#include <string>

extern "C" [[noreturn]] void APS5_VABI NKWebKitNullDelegate_nid_no_patch(const char* function) {
    throw std::invalid_argument(std::string(function) + " requires an object with a delegate");
}

#if defined(__aarch64__)
#define NKWEBKIT_DELEGATE(name, delegate, slot) \
    __asm__(".text\n.p2align 2\n" APS5_ASM_FUNCTION(name) \
            "cbz x0, 1f\n" \
            "ldr x0, [x0, #" delegate "]\n" \
            "cbz x0, 1f\n" \
            "ldr x16, [x0]\n" \
            "ldr x16, [x16, #" slot "]\n" \
            "br x16\n" \
            "1:\n" \
            "adr x0, 2f\n" \
            APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch") \
            "2:\n" \
            ".asciz \"" name "\"\n" \
            APS5_ASM_FUNCTION_END(name));
#else
#define NKWEBKIT_DELEGATE(name, delegate, slot) \
    __asm__(".text\n" APS5_ASM_FUNCTION(name) \
            "test %rdi, %rdi\n" \
            "jz 1f\n" \
            "mov " delegate "(%rdi), %rdi\n" \
            "test %rdi, %rdi\n" \
            "jz 1f\n" \
            "mov (%rdi), %rax\n" \
            "jmp *" slot "(%rax)\n" \
            "1:\n" \
            "lea 2f(%rip), %rdi\n" \
            APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch") \
            "2:\n" \
            ".asciz \"" name "\"\n" \
            APS5_ASM_FUNCTION_END(name));
#endif

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer10cancelLoadEv", "0x50", "0x20")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer10readyStateEv", "0x50", "0x1b0")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer11naturalSizeEv", "0x50", "0x90")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer11rateChangedEv", "0x18", "0x40")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer11sizeChangedEv", "0x18", "0x60")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer11timeChangedEv", "0x18", "0x30")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer12addTextTrackERNS_22InbandTextTrackPrivateE", "0x18", "0x128")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer12networkStateEv", "0x50", "0x1a8")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer13addAudioTrackERNS_17AudioTrackPrivateE", "0x18", "0x120")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer13addVideoTrackERNS_17VideoTrackPrivateE", "0x18", "0x130")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer13tracksChangedEv", "0x50", "0x2f0")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer15durationChangedEv", "0x18", "0x38")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer15removeTextTrackERNS_22InbandTextTrackPrivateE", "0x18", "0x140")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer16removeAudioTrackERNS_17AudioTrackPrivateE", "0x18", "0x138")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer16removeVideoTrackERNS_17VideoTrackPrivateE", "0x18", "0x148")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer17seekWithToleranceERKN3WTF9MediaTimeES4_S4_", "0x50", "0x118")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer18liveUpdateIntervalEv", "0x50", "0x1f0")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer18mediaEngineUpdatedEv", "0x18", "0x68")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer18setBufferingPolicyENS_16MediaPlayerEnums15BufferingPolicyE", "0x50", "0x58")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer19syncTextTrackBoundsEv", "0x50", "0x2e8")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer20cachedResourceLoaderEv", "0x18", "0xf8")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer20playbackStateChangedEv", "0x18", "0x48")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer20resourceNotSupportedEv", "0x18", "0x50")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer21characteristicChangedEv", "0x18", "0x78")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer22performTaskAtMediaTimeEON3WTF8FunctionIFvvEEERKNS1_9MediaTimeE", "0x50", "0x358")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer24firstVideoFrameAvailableEv", "0x18", "0x70")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer24remoteEngineFailedToLoadEv", "0x18", "0x178")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer24setClosedCaptionsVisibleEb", "0x50", "0x190")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer25bufferedTimeRangesChangedEv", "0x18", "0x1b8")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer25seekableTimeRangesChangedEv", "0x18", "0x1c0")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer25shouldIgnoreIntrinsicSizeEv", "0x50", "0x360")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer26activeSourceBuffersChangedEv", "0x18", "0x98")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer26applicationDidBecomeActiveEv", "0x50", "0x350")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer26setTextTrackRepresentationEPNS_23TextTrackRepresentationE", "0x50", "0x2e0")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer27applicationWillResignActiveEv", "0x50", "0x348")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer28setShouldMaintainAspectRatioEb", "0x50", "0x268")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer29acceleratedCompositingEnabledEv", "0x18", "0x90")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer32acceleratedRenderingStateChangedEv", "0x50", "0x260")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer34seekableTimeRangesLastModifiedTimeEv", "0x50", "0x1e8")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer4playEv", "0x50", "0x48")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer4seekERKN3WTF9MediaTimeE", "0x50", "0x110")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer5paintERNS_15GraphicsContextERKNS_9FloatRectE", "0x50", "0x218")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer5pauseEv", "0x50", "0x50")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer7repaintEv", "0x18", "0x58")

NKWEBKIT_DELEGATE("_ZN7WebCore11MediaPlayer7setRateEd", "0x50", "0x140")

NKWEBKIT_DELEGATE("_ZN7WebCore16HTMLInputElement11selectColorEN3WTF10StringViewE", "0xf8", "0x348")

NKWEBKIT_DELEGATE("_ZN7WebCore16HTMLInputElement5filesEv", "0xf8", "0x278")

NKWEBKIT_DELEGATE("_ZN7WebCore18RenderLayerBacking30setIsTrackingDisplayListReplayEb", "0x38", "0x2b0")

NKWEBKIT_DELEGATE("_ZN7WebCore22CanvasRenderingContext5derefEv", "0x18", "0x18")

NKWEBKIT_DELEGATE("_ZN7WebCore4Page23clearUndoRedoOperationsEv", "0x78", "0x128")

NKWEBKIT_DELEGATE("_ZN7WebCore6Chrome23enableSuddenTerminationEv", "0x10", "0x388")

NKWEBKIT_DELEGATE("_ZN7WebCore6Chrome24disableSuddenTerminationEv", "0x10", "0x390")

NKWEBKIT_DELEGATE("_ZNK7WebCore11FrameLoader6pageIDEv", "0x8", "0x28")

NKWEBKIT_DELEGATE("_ZNK7WebCore11FrameLoader7frameIDEv", "0x8", "0x30")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer13isVideoPlayerEv", "0x18", "0xd0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer13movieLoadTypeEv", "0x50", "0x288")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer13platformLayerEv", "0x50", "0x38")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer13requestedRateEv", "0x18", "0x180")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer16canSaveMediaDataEv", "0x50", "0x88")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer16supportsScanningEv", "0x50", "0x70")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer17decodedFrameCountEv", "0x50", "0x2a8")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer17doesHaveAttributeERKN3WTF10AtomStringEPS2_", "0x18", "0x108")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer17droppedFrameCountEv", "0x50", "0x2b0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer17hasClosedCaptionsEv", "0x50", "0x188")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer18maxFastForwardRateEv", "0x50", "0x198")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer18minFastReverseRateEv", "0x50", "0x1a0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer18shouldDisableSleepEv", "0x18", "0x1a0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer18supportsFullscreenEv", "0x50", "0x68")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer19mediaCacheDirectoryEv", "0x18", "0x118")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer19playerContentsScaleEv", "0x18", "0xe0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer20playerContentBoxRectEv", "0x18", "0xd8")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer20renderingModeChangedEv", "0x18", "0x88")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer21audioDecodedByteCountEv", "0x50", "0x2b8")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer21videoDecodedByteCountEv", "0x50", "0x2c0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer22didPassCORSAccessCheckEv", "0x50", "0x278")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer22hasAvailableVideoFrameEv", "0x50", "0x250")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer23hasSingleSecurityOriginEv", "0x50", "0x270")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer24shouldUsePersistentCacheEv", "0x18", "0x110")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer24supportsPictureInPictureEv", "0x50", "0x60")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer25renderingCanBeAcceleratedEv", "0x18", "0x80")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer26shouldCheckHardwareSupportEv", "0x18", "0x1b0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer28requiresImmediateCompositingEv", "0x50", "0x80")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer28supportsAcceleratedRenderingEv", "0x50", "0x258")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer31maximumDurationToCacheMediaTimeEv", "0x50", "0x2a0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer31requiresTextTrackRepresentationEv", "0x50", "0x2d8")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer35platformVolumeConfigurationRequiredEv", "0x18", "0xe8")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer41mediaContentTypesRequiringHardwareSupportEv", "0x18", "0x1a8")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer4rateEv", "0x50", "0x148")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer5endedEv", "0x50", "0x320")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer6pausedEv", "0x50", "0x168")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer7seekingEv", "0x50", "0x120")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer8hasAudioEv", "0x50", "0xa0")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer8hasVideoEv", "0x50", "0x98")

NKWEBKIT_DELEGATE("_ZNK7WebCore11MediaPlayer9isLoopingEv", "0x18", "0xf0")

NKWEBKIT_DELEGATE("_ZNK7WebCore16HTMLInputElement11valueAsDateEv", "0xf8", "0x58")

NKWEBKIT_DELEGATE("_ZNK7WebCore16HTMLInputElement13valueAsNumberEv", "0xf8", "0x68")

NKWEBKIT_DELEGATE("_ZNK7WebCore16HTMLInputElement21autoFillButtonElementEv", "0xf8", "0x218")

NKWEBKIT_DELEGATE("_ZNK7WebCore16HTMLInputElement5widthEv", "0xf8", "0x370")

NKWEBKIT_DELEGATE("_ZNK7WebCore16HTMLInputElement6heightEv", "0xf8", "0x368")

NKWEBKIT_DELEGATE("_ZNK7WebCore18RenderLayerBacking12tiledBackingEv", "0x38", "0x2e0")

NKWEBKIT_DELEGATE("_ZNK7WebCore21BackForwardController12forwardCountEv", "0x8", "0x30")

NKWEBKIT_DELEGATE("_ZNK7WebCore21BackForwardController9backCountEv", "0x8", "0x28")

NKWEBKIT_DELEGATE("_ZNK7WebCore6Chrome13setWindowRectERKNS_9FloatRectE", "0x10", "0x8")

NKWEBKIT_DELEGATE("_ZNK7WebCore6Chrome4showEv", "0x10", "0x58")
