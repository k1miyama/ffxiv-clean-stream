#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wchar.h>

#include "fcs_clipboard.hpp"
#include "fcs_capture_diagnostics.hpp"
#include "fcs_controller.hpp"
#include "fcs_preview_window.hpp"
#include "fcs_target.hpp"

namespace fcs::host {
namespace {

const wchar_t* SharingModeName(FcsSharingMode mode) {
    switch (mode) {
    case FCS_SHARING_NONE: return L"none";
    case FCS_SHARING_NT_NAME: return L"producer NT name";
    case FCS_SHARING_LEGACY_HANDLE: return L"producer legacy";
    case FCS_SHARING_HOST_NT_NAME: return L"preview NT name";
    case FCS_SHARING_HOST_REQUEST: return L"waiting for preview resources";
    case FCS_SHARING_HOST_LEGACY_HANDLE: return L"preview legacy";
    case FCS_SHARING_LEGACY_PLAIN_HANDLE: return L"producer plain legacy";
    case FCS_SHARING_READBACK_MEMORY: return L"compatibility frame copying";
    case FCS_SHARING_HOST_VULKAN_NT: return L"DXVK native GPU sharing";
    }
    return L"unknown";
}

bool ReadWindowsVersion(OSVERSIONINFOW& version) {
    using VersionFunction = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE module = GetModuleHandleW(L"ntdll.dll");
    const auto readVersion = module ? reinterpret_cast<VersionFunction>(
        GetProcAddress(module, "RtlGetVersion")) : nullptr;
    version.dwOSVersionInfoSize = sizeof(version);
    return readVersion && readVersion(&version) == 0;
}

} // namespace

HostController::HostController(HINSTANCE instance)
    : HostController(instance, &CopyUnicodeTextToClipboard) {}

HostController::HostController(HINSTANCE instance,
                               ClipboardWriter clipboardWriter,
                               CaptureReportPathChooser reportPathChooser)
    : instance_(instance ? instance : GetModuleHandleW(nullptr)),
      clipboardWriter_(clipboardWriter ? clipboardWriter
                                       : &CopyUnicodeTextToClipboard),
      reportPathChooser_(reportPathChooser) {}

HostController::~HostController() {
    Shutdown();
}

void HostController::BindPreviewWindow(HWND window) {
    previewWindow_ = window;
    preview_.SetOutputWindow(PreviewSurfaceWindow(window));
}

void HostController::OnPreviewWindowDestroyed(HWND window) {
    if (window != previewWindow_) return;
    const bool expected =
        window == previewDestructionInProgress_ || shuttingDown_;
    preview_.Reset();
    preview_.SetOutputWindow(nullptr);
    previewWindow_ = nullptr;
    if (window == previewDestructionInProgress_) {
        previewDestructionInProgress_ = nullptr;
    }
    if (!expected) {
        session_.RequestStop();
        StopAudio();
        lastStatusUpdate_ = 0;
        SetEndedStatus();
    }
}

bool HostController::HasPreviewWindow() const {
    return previewWindow_ && IsWindow(previewWindow_);
}

bool HostController::SetWindowSize(PreviewWindowSize size) {
    if (shuttingDown_) return false;
    StableMetadata metadata{};
    if (session_.ReadStableMetadata(metadata)) {
        nativeWidth_ = metadata.width;
        nativeHeight_ = metadata.height;
    }
    if (HasPreviewWindow() && nativeWidth_ && nativeHeight_) {
        SetPreviewNativeSize(previewWindow_, nativeWidth_, nativeHeight_);
    }
    const PreviewWindowSize previous = windowSize_;
    windowSize_ = size;
    if (ApplyWindowSize()) return true;
    windowSize_ = previous;
    SetStatus(L"The preview window could not be resized.", StatusSeverity::Error);
    return false;
}

bool HostController::ApplyWindowSize() {
    if (!HasPreviewWindow()) return true;
    UINT width = windowWidth_, height = windowHeight_;
    switch (windowSize_) {
    case PreviewWindowSize::MatchGame:
        if (nativeWidth_ && nativeHeight_) {
            width = nativeWidth_;
            height = nativeHeight_;
        }
        break;
    case PreviewWindowSize::FullHd:
        width = 1920;
        height = 1080;
        break;
    case PreviewWindowSize::Hd:
        width = 1280;
        height = 720;
        break;
    case PreviewWindowSize::Custom:
        break;
    }
    // SetWindowPos/restore sends WM_SIZE synchronously. Only user resizes
    // should switch to Custom; applying a preset must retain its selection.
    applyingWindowSize_ = true;
    const bool resized = ResizePreviewWindowClient(previewWindow_, width, height);
    applyingWindowSize_ = false;
    if (resized) {
        windowWidth_ = width;
        windowHeight_ = height;
    }
    return resized;
}

void HostController::OnPreviewWindowResized(HWND window, UINT width, UINT height) {
    if (window != previewWindow_ || applyingWindowSize_ || !width || !height ||
        (width == windowWidth_ && height == windowHeight_)) return;
    windowWidth_ = width;
    windowHeight_ = height;
    windowSize_ = PreviewWindowSize::Custom;
}

HANDLE HostController::FrameEvent() const {
    const FcsIpcV1* ipc = session_.Data();
    return HasPreviewWindow() && ipc && !ipc->stopRequested
        ? session_.FrameEvent() : nullptr;
}

void HostController::BindControls(HWND statusLabel, HWND copyErrorButton,
                                 HWND saveErrorButton) {
    statusLabel_ = statusLabel;
    copyErrorButton_ = copyErrorButton;
    saveErrorButton_ = saveErrorButton;
    SetStatus(kInitialStatus);
}

void HostController::WriteStatus(void* context, const wchar_t* text,
                                 StatusSeverity severity) {
    static_cast<HostController*>(context)->SetStatus(text, severity);
}

StatusSink HostController::StatusReporter() {
    return StatusSink{this, &HostController::WriteStatus};
}

void HostController::SetStatus(const wchar_t* text,
                               StatusSeverity severity,
                               const wchar_t* chinese) {
    if (!text) text = L"";
    wcsncpy_s(statusEnglish_, text, _TRUNCATE);
    if (chinese) {
        wcsncpy_s(statusChinese_, chinese, _TRUNCATE);
    } else {
        LocalizeDiagnostic(UiLanguage::SimplifiedChinese, text,
                           statusChinese_, _countof(statusChinese_));
    }
    statusSeverity_ = severity;
    RefreshStatusText();
}

void HostController::SetLanguage(UiLanguage language) {
    if (language != UiLanguage::English &&
        language != UiLanguage::SimplifiedChinese) return;
    language_ = language;
    UpdateAudioStatus();
    RefreshStatusText();
    if (HasPreviewWindow() && !HasPreviewDevice()) {
        InvalidateRect(previewWindow_, nullptr, FALSE);
    }
}

void HostController::SetPreviewError(const wchar_t* english, const wchar_t* chinese) {
    const PreviewFailure& failure = preview_.LastFailure();
    if (!failure.step) {
        SetStatus(english, StatusSeverity::Error, chinese);
        return;
    }
    const StableMetadata& failed = failure.metadata;
    StableMetadata latest{};
    const bool hasLatest = session_.ReadStableMetadata(latest);
    const StableMetadata& attempts = hasLatest ? latest : failed;
    OSVERSIONINFOW windowsVersion{};
    const bool hasWindowsVersion = ReadWindowsVersion(windowsVersion);
    const FcsIpcV1* ipc = session_.Data();
    const LONG helperState = ipc ? ipc->state : static_cast<LONG>(FCS_STATE_IDLE);
    const LONG helperError = ipc ? ipc->lastError : S_OK;
    const LONG helperCommands = ipc ? ipc->command : static_cast<LONG>(FCS_COMMAND_NONE);
    wchar_t helperMessage[256]{};
    if (ipc) wcsncpy_s(helperMessage, ipc->message, _TRUNCATE);
    wchar_t text[2][2048]{};
    for (int index = 0; index < 2; ++index) {
        const UiLanguage language = index == 0
            ? UiLanguage::English : UiLanguage::SimplifiedChinese;
        const wchar_t* summary = index == 1 && chinese
            ? chinese : UiText(language, english);
        const wchar_t* format = failure.error == S_OK
            ? L"%s\r\n\r\nFailed step: %s"
            : L"%s\r\n\r\nFailed step: %s\r\nDirectX error: 0x%08lX";
        _snwprintf_s(text[index], _countof(text[index]), _TRUNCATE,
            UiText(language, format), summary, UiText(language, failure.step),
            static_cast<unsigned long>(failure.error));
        auto append = [&](const wchar_t* pattern, auto... values) {
            const size_t used = wcslen(text[index]);
            if (used < _countof(text[index]) - 1) {
                _snwprintf_s(text[index] + used, _countof(text[index]) - used,
                    _TRUNCATE, UiText(language, pattern), values...);
            }
        };
        append(L"\r\nSharing mode: %u (%s)\r\nFrame: %ux%u; Format: %u; samples: %u"
               L"\r\nFailed generation: %lld; request: %lld; requested host mode: %u"
               L"\r\nGPU LUID: 0x%016llX\r\n",
            static_cast<UINT>(failed.sharingMode),
            UiText(language, SharingModeName(failed.sharingMode)), failed.width,
            failed.height, static_cast<UINT>(failed.format), failed.sampleCount,
            failed.generation, failed.resourceRequestId,
            static_cast<UINT>(failed.requestedHostMode),
            static_cast<unsigned long long>(failed.adapterLuid));
        if (failure.gpuDescription[0]) {
            append(L"GPU: %s (vendor 0x%04X, device 0x%04X)\r\n",
                failure.gpuDescription, failure.gpuVendorId, failure.gpuDeviceId);
        } else {
            append(L"GPU: unavailable\r\n");
        }
        if (hasWindowsVersion) {
            append(L"Windows: %lu.%lu.%lu\r\n", windowsVersion.dwMajorVersion,
                windowsVersion.dwMinorVersion, windowsVersion.dwBuildNumber);
        } else {
            append(L"Windows: unavailable\r\n");
        }
        append(L"\r\nSharing attempts:\r\n%s; generation %lld; mode %u; requested host mode %u\r\n",
            UiText(language, hasLatest ? L"Latest stable snapshot" : L"Failed snapshot; latest unavailable"),
            attempts.generation, static_cast<UINT>(attempts.sharingMode),
            static_cast<UINT>(attempts.requestedHostMode));
        const struct { const wchar_t* name; SharedResourceAttempt result; } paths[] = {
            {L"Game NT", attempts.producerNt},
            {L"Game legacy", attempts.producerLegacy},
            {L"Host NT name", attempts.hostNtName},
            {L"Host NT handle", attempts.hostNtHandle},
            {L"Host legacy", attempts.hostLegacy},
            {L"Game plain legacy", attempts.producerPlain},
        };
        for (const auto& path : paths) {
            append(L"%s: stage %u, HRESULT 0x%08lX\r\n", UiText(language, path.name),
                path.result.stage, static_cast<unsigned long>(path.result.error));
        }
        if (ipc) {
            wchar_t diagnostic[512]{};
            LocalizeDiagnostic(language, helperMessage, diagnostic, _countof(diagnostic));
            append(L"\r\nCurrent helper state: %ld; HRESULT: 0x%08lX; commands: 0x%08lX\r\n%s",
                helperState, static_cast<unsigned long>(helperError),
                static_cast<unsigned long>(helperCommands), diagnostic);
        }
    }
    SetStatus(text[0], StatusSeverity::Error, text[1]);
}

void HostController::RefreshStatusText() {
    const wchar_t* text = language_ == UiLanguage::SimplifiedChinese
        ? statusChinese_ : statusEnglish_;
    const bool videoError = statusSeverity_ == StatusSeverity::Error;
    const bool isError = videoError || audioErrorText_[0];
    if (isError) {
        wcsncpy_s(copyableError_,
                  sizeof(copyableError_) / sizeof(copyableError_[0]),
                  videoError ? text : audioErrorText_,
                  _TRUNCATE);
    } else {
        copyableError_[0] = L'\0';
    }
    if (copyErrorButton_) {
        SetWindowTextW(copyErrorButton_, UiText(language_, L"Copy error"));
        EnableWindow(copyErrorButton_, isError && copyableError_[0]);
    }
    if (saveErrorButton_) {
        SetWindowTextW(saveErrorButton_, UiText(language_, L"Save report"));
        EnableWindow(saveErrorButton_, CanSaveCaptureReport());
    }
    if (statusLabel_) SetWindowTextW(statusLabel_, text);
}

void HostController::CopyErrorToClipboard() {
    if (shuttingDown_ || !copyErrorButton_ ||
        !IsWindow(copyErrorButton_) || !copyableError_[0]) {
        return;
    }
    const HWND owner = statusLabel_ ? GetAncestor(statusLabel_, GA_ROOT)
                                    : nullptr;
    bool copied = false;
    if (statusSeverity_ == StatusSeverity::Error) {
        wchar_t report[kCaptureReportChars]{};
        BuildCaptureReport(report, _countof(report));
        copied = clipboardWriter_ && clipboardWriter_(owner, report);
    } else {
        copied = clipboardWriter_ && clipboardWriter_(owner, copyableError_);
    }
    SetWindowTextW(copyErrorButton_,
                   UiText(language_, copied ? L"Copied!" : L"Copy failed"));
}

bool HostController::CanSaveCaptureReport() const {
    return statusSeverity_ == StatusSeverity::Error ||
        (HasPreviewWindow() && session_.Data() && session_.TargetIsAlive());
}

HostController::CaptureReportSample HostController::SampleCaptureReport() const {
    CaptureReportSample sample{};
    sample.targetPid = session_.TargetPid();
    sample.preview = preview_.PresentStats();
    const FcsIpcV1* ipc = session_.Data();
    if (ipc) {
        sample.state = ipc->state;
        sample.stopped = ipc->stopRequested;
        sample.presents = ipc->presentCount;
        sample.submissions = ipc->copiesSubmitted;
        sample.busyDrops = ipc->busyDropped;
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    sample.qpc = now.QuadPart;
    sample.coherent = ipc && HasPreviewWindow() && session_.TargetIsAlive();
    return sample;
}

void HostController::BuildCaptureReport(wchar_t* report, size_t reportChars) {
    const wchar_t* videoStatus = language_ == UiLanguage::SimplifiedChinese
        ? statusChinese_ : statusEnglish_;
    wcsncpy_s(report, reportChars, videoStatus, _TRUNCATE);
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    const CaptureReportSample sample = SampleCaptureReport();
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    const PreviewPresentStats& previewStats = sample.preview;
    StableMetadata metadata{};
    const bool hasMetadata = session_.ReadStableMetadata(metadata);
    const FcsIpcV1* ipc = session_.Data();
    const LONG state = sample.state;
    const LONG stopped = sample.stopped;
    const LONG error = ipc ? ipc->lastError : S_OK;
    const LONG64 presents = sample.presents;
    const LONG64 copies = sample.submissions;
    const LONG64 busy = sample.busyDrops;
    const LONG64 frame = ipc ? ipc->frameId : 0;
    const LONG64 lastFrame = ipc ? ipc->qpcLastFrame : 0;
    const bool targetAlive = session_.TargetIsAlive();
    OSVERSIONINFOW windowsVersion{};
    const bool hasWindowsVersion = ReadWindowsVersion(windowsVersion);
    auto append = [&](const wchar_t* pattern, auto... values) {
        const size_t used = wcslen(report);
        if (used < reportChars - 1) {
            _snwprintf_s(report + used, reportChars - used, _TRUNCATE,
                UiText(language_, pattern), values...);
        }
    };
    append(L"\r\n\r\nReport snapshot UTC: %04u-%02u-%02uT%02u:%02u:%02u.%03uZ\r\n",
        static_cast<UINT>(utc.wYear), static_cast<UINT>(utc.wMonth), static_cast<UINT>(utc.wDay),
        static_cast<UINT>(utc.wHour), static_cast<UINT>(utc.wMinute), static_cast<UINT>(utc.wSecond),
        static_cast<UINT>(utc.wMilliseconds));
    append(L"Snapshot QPC: %lld\r\nQPC frequency: %lld\r\n", sample.qpc, frequency.QuadPart);
    append(L"Capture target PID: %lu; controller PID: %lu\r\n", session_.TargetPid(), GetCurrentProcessId());
    append(L"Capture state: %ld; stopped: %ld; HRESULT: 0x%08lX\r\n", state, stopped,
        static_cast<unsigned long>(error));
    if (hasWindowsVersion) {
        append(L"Windows: %lu.%lu.%lu\r\n", windowsVersion.dwMajorVersion,
            windowsVersion.dwMinorVersion, windowsVersion.dwBuildNumber);
    } else {
        append(L"Windows: unavailable\r\n");
    }
    if (hasMetadata) {
        append(L"Sharing mode: %u (%s)\r\nFrame: %ux%u; Format: %u; samples: %u\r\n",
            static_cast<UINT>(metadata.sharingMode), UiText(language_, SharingModeName(metadata.sharingMode)),
            metadata.width, metadata.height, static_cast<UINT>(metadata.format), metadata.sampleCount);
        append(L"Resource request: %lld; generation: %lld\r\n", metadata.resourceRequestId, metadata.generation);
    } else {
        append(L"Capture metadata: unavailable\r\n");
    }
    append(L"Producer Presents: %lld\r\nCapture submissions: %lld\r\nProducer busy drops: %lld\r\n"
           L"Published frame ID: %lld\r\nLast frame QPC: %lld\r\n", presents, copies, busy, frame, lastFrame);
    append(L"Preview statistics epoch QPC: %lld\r\nAccepted preview Presents (S_OK): %llu\r\n"
           L"Busy preview Present retries: %llu\r\n", previewStats.epochQpc,
        static_cast<unsigned long long>(previewStats.accepted),
        static_cast<unsigned long long>(previewStats.busyRetries));
    if (previewStats.hasSwapDescription) {
        append(L"Preview swap effect: %u; swap flags: 0x%08X; Present flags: 0x%08X\r\n",
            static_cast<UINT>(previewStats.swapEffect), previewStats.swapFlags, previewStats.presentFlags);
    } else {
        append(L"Preview swap chain: unavailable\r\n");
    }
    if (previousReportCompleted_.coherent) {
        const CaptureReportSample& previous = previousReportCompleted_;
        append(L"\r\nComparison interval: previous report completion to current snapshot\r\n"
               L"Previous report completion QPC: %lld\r\nPrevious completion target PID: %lu\r\n"
               L"Previous completion state: %ld; stopped: %ld\r\n"
               L"Previous completion Producer Presents: %lld\r\nPrevious completion capture submissions: %lld\r\n"
               L"Previous completion producer busy drops: %lld\r\nPrevious completion preview epoch QPC: %lld\r\n"
               L"Previous completion accepted preview Presents (S_OK): %llu\r\nPrevious completion busy Present retries: %llu\r\n",
            previous.qpc, previous.targetPid, previous.state, previous.stopped,
            previous.presents, previous.submissions, previous.busyDrops, previous.preview.epochQpc,
            static_cast<unsigned long long>(previous.preview.accepted),
            static_cast<unsigned long long>(previous.preview.busyRetries));
        append(L"This interval excludes the previous report's runtime inventory, Save dialog and file I/O. "
               L"Use it only when the target, preview epoch and capture state match and capture stayed unchanged.\r\n");
    }
    append(L"Counters are cumulative within their session/resource epoch; compare reports only when the target and epoch match. "
           L"Accepted Presents are not viewer-delivered frames; busy retries are not dropped-frame counts.\r\n");
    AppendCaptureRuntimeDiagnostics(
        targetAlive ? session_.TargetPid() : 0,
        language_, report, reportChars);
}

void HostController::SaveReportToFile() {
    if (shuttingDown_ || !saveErrorButton_ || !IsWindow(saveErrorButton_) ||
        !CanSaveCaptureReport()) return;
    const HWND owner = statusLabel_ ? GetAncestor(statusLabel_, GA_ROOT) : nullptr;
    // The Save dialog runs a nested message loop. Capture this report before
    // it opens so a later status update cannot replace the chosen error.
    wchar_t report[kCaptureReportChars]{};
    BuildCaptureReport(report, _countof(report));
    const HRESULT result = SaveCaptureReport(owner, language_, report, reportPathChooser_);
    SetWindowTextW(saveErrorButton_, UiText(language_, result == S_OK ? L"Saved!"
        : result == S_FALSE ? L"Save report" : L"Save failed"));
    previousReportCompleted_ = SampleCaptureReport();
}

void HostController::CloseSession() {
    StopAudio();
    session_.RequestStop();
    preview_.Reset();
    session_.Close();
}

void HostController::ClosePreviewWindow() {
    if (previewDestructionInProgress_) return;
    const HWND window = previewWindow_;
    if (!window || !IsWindow(window)) {
        preview_.Reset();
        preview_.SetOutputWindow(nullptr);
        previewWindow_ = nullptr;
        return;
    }

    previewDestructionInProgress_ = window;
    preview_.Reset();
    preview_.SetOutputWindow(nullptr);
    DestroyWindow(window);
    if (previewWindow_ == window) previewWindow_ = nullptr;
    previewDestructionInProgress_ = nullptr;
}

bool HostController::EnsurePreviewWindow() {
    if (HasPreviewWindow()) return true;
    preview_.Reset();
    preview_.SetOutputWindow(nullptr);
    previewWindow_ = nullptr;
    HWND window =
        CreatePreviewWindow(instance_, *this);
    if (!window) return false;
    BindPreviewWindow(window);
    if (nativeWidth_ && nativeHeight_) {
        SetPreviewNativeSize(window, nativeWidth_, nativeHeight_);
    }
    return ApplyWindowSize();
}

void HostController::StartCapture() {
    if (shuttingDown_) return;
    if (!EnsurePreviewWindow()) {
        SetStatus(L"The clean stream window could not be created.",
                  StatusSeverity::Error);
        return;
    }
    preview_.ResetFailureCount();

    FcsIpcV1* ipc = session_.Data();
    if (ipc && session_.TargetPid()) {
        if (!session_.TargetIsAlive()) {
            CloseSession();
        } else {
            if (ipc->state == FCS_STATE_HOOK_ORDER_LOST) {
                SetStatus(
                    L"An overlay changed while sharing. "
                    L"Restart FFXIV, wait until your overlay is visible, "
                    L"then click Start / Resume.", StatusSeverity::Error);
                return;
            }
            session_.Resume();
            audioRequested_ = true;
            audioStarted_ = false;
            audioConfigError_ = S_OK;
            SetStatus(L"Resuming clean capture...");
            return;
        }
    }

    if (!session_.Data() && session_.TargetPid()) {
        session_.Close();
    }

    TargetInfo target{};
    if (!FindFfxiv(target)) {
        SetStatus(
            L"FFXIV (DirectX 11) was not found. Open the game and your overlay first.",
            StatusSeverity::Error);
        return;
    }
    if (!session_.Create(target.pid, target.window)) {
        SetStatus(L"The private capture session could not be created.",
                  StatusSeverity::Error);
        CloseSession();
        return;
    }
    SetStatus(
        L"Connecting to FFXIV... waiting for the game picture.");
    wchar_t error[256]{};
    if (!InjectHook(target.pid, error, 256)) {
        SetStatus(error, StatusSeverity::Error);
        CloseSession();
    } else {
        audioRequested_ = true;
        audioStarted_ = false;
        audioConfigError_ = S_OK;
    }
    UpdateAudioStatus();
}

void HostController::PauseCapture() {
    if (shuttingDown_) return;
    if (!HasPreviewWindow()) {
        SetStatus(
            L"The stream is ended. Click Start / Resume to open it again.");
        return;
    }
    if (session_.Pause()) {
        StopAudio();
        SetStatus(
            L"GPU frame copies are paused. Click Start / Resume to resume.");
    }
}

void HostController::EndCapture() {
    if (shuttingDown_) return;
    session_.RequestStop();
    StopAudio();
    ClosePreviewWindow();
    lastStatusUpdate_ = 0;
    if (!shuttingDown_) SetEndedStatus();
}

void HostController::SetEndedStatus() {
    SetStatus(
        L"Stream ended. The clean stream window is closed. Click Start / Resume to open it again.");
}

void HostController::UpdateStatus() {
    FcsIpcV1* ipc = session_.Data();
    if (!ipc) return;
    if (!session_.TargetIsAlive()) {
        CloseSession();
        SetStatus(
            L"FFXIV exited. Start the new game session, then click Start / Resume.");
        return;
    }
    if (preview_.FailureCount() >= 3) {
        SetPreviewError(
            L"The preview could not open this GPU format after three attempts. "
            L"Click Start / Resume to try again.");
        return;
    }
    wchar_t text[2][2048]{};
    wchar_t message[_countof(ipc->message)]{};
    wcsncpy_s(message, ipc->message, _countof(message) - 1);
    const LONG state = ipc->state;
    const LONG error = ipc->lastError;
    const LONG64 copies = ipc->copiesSubmitted;
    const LONG64 dropped = ipc->busyDropped;
    const LONG64 frequency = ipc->qpcFrequency;
    const double maxMicros = frequency > 0
        ? static_cast<double>(ipc->hookCpuTicksMax) * 1000000.0 /
              static_cast<double>(frequency)
        : 0.0;
    // Retain both renderings of the same snapshot. Changing language must not
    // restart capture, re-read a stale IPC state, or clear a current error.
    for (int index = 0; index < 2; ++index) {
        const UiLanguage language = index == 0
            ? UiLanguage::English : UiLanguage::SimplifiedChinese;
        wchar_t diagnostic[512]{};
        LocalizeDiagnostic(language, message, diagnostic, _countof(diagnostic));
        if (state == FCS_STATE_STREAMING) {
            swprintf_s(
                text[index], _countof(text[index]), UiText(language,
                L"Ready. Share or record the window named ‘FFXIV Clean Stream’.\r\n\r\n"
                L"Clean frames: %lld    Busy frames dropped: %lld\r\n"
                L"Worst measured copy-submit CPU time: %.1f microseconds\r\n\r\n%s"),
                copies, dropped, maxMicros, diagnostic);
        } else if (state == FCS_STATE_WAITING_HOST_RESOURCES) {
            swprintf_s(
                text[index], _countof(text[index]), UiText(language,
                L"Preparing a compatibility GPU frame ring outside FFXIV...\r\n\r\n%s"),
                diagnostic);
        } else if (state == FCS_STATE_HOOK_ORDER_LOST) {
            swprintf_s(
                text[index], _countof(text[index]), UiText(language,
                L"Sharing stopped because an overlay changed.\r\n\r\n"
                L"Restart FFXIV, wait until your overlay is visible, then click "
                L"Start / Resume.\r\n\r\n%s"),
                diagnostic);
        } else if (state == FCS_STATE_ERROR) {
            swprintf_s(text[index], _countof(text[index]),
                       UiText(language, L"Capture error (%ld):\r\n%s"),
                       error, diagnostic);
        } else {
            swprintf_s(text[index], _countof(text[index]), L"%s",
                       message[0] ? diagnostic : UiText(language, L"Waiting..."));
        }
    }
    if (state == FCS_STATE_ERROR) {
        SetPreviewError(text[0], text[1]);
    } else {
        SetStatus(text[0], state == FCS_STATE_HOOK_ORDER_LOST
                        ? StatusSeverity::Error
                        : StatusSeverity::Info, text[1]);
    }
}

void HostController::Tick() {
    if (shuttingDown_) return;
    const UINT64 now = GetTickCount64();
    FcsIpcV1* ipc = session_.Data();
    if (audioRequested_ && ipc &&
        (ipc->state == FCS_STATE_ERROR || ipc->state == FCS_STATE_HOOK_ORDER_LOST)) {
        StopAudio();
    }
    if (audioRequested_ && !audioStarted_ && ipc &&
        ipc->state == FCS_STATE_STREAMING && !ipc->stopRequested) RestartAudio();
    if (!lastAudioStatusUpdate_ || now - lastAudioStatusUpdate_ >= 500) {
        lastAudioStatusUpdate_ = now;
        UpdateAudioStatus();
    }
    if (!HasPreviewWindow()) return;
    StableMetadata metadata{};
    if (session_.ReadStableMetadata(metadata) &&
        (metadata.width != nativeWidth_ || metadata.height != nativeHeight_)) {
        nativeWidth_ = metadata.width;
        nativeHeight_ = metadata.height;
        SetPreviewNativeSize(previewWindow_, nativeWidth_, nativeHeight_);
        if (windowSize_ == PreviewWindowSize::MatchGame && !ApplyWindowSize()) {
            SetStatus(L"The preview window could not be resized.", StatusSeverity::Error);
        }
    }
    preview_.ServiceHostResourceRequest(session_, StatusReporter());
    preview_.ConsumeFrames(session_, StatusReporter());
    if (!lastStatusUpdate_ || now - lastStatusUpdate_ >= 500) {
        lastStatusUpdate_ = now;
        UpdateStatus();
    }
}

void HostController::Shutdown() {
    if (shuttingDown_) return;
    shuttingDown_ = true;
    CloseSession();
    ClosePreviewWindow();
}

} // namespace fcs::host
