#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "fcs_localization.hpp"
#include "fcs_capture_diagnostics.hpp"
#include "fcs_preview.hpp"
#include "fcs_session.hpp"
#include "fcs_status.hpp"
#include "fcs_audio.hpp"

namespace fcs::host {

using ClipboardWriter = bool (*)(HWND owner, const wchar_t* text);

enum class PreviewWindowSize { MatchGame, FullHd, Hd, Custom };

class HostController final {
public:
    explicit HostController(HINSTANCE instance);
    HostController(HINSTANCE instance, ClipboardWriter clipboardWriter,
                   CaptureReportPathChooser reportPathChooser = nullptr);
    ~HostController();

    HostController(const HostController&) = delete;
    HostController& operator=(const HostController&) = delete;

    void BindPreviewWindow(HWND window);
    void BindControls(HWND statusLabel, HWND copyErrorButton, HWND saveErrorButton);
    void BindAudioControls(HWND audioStatusLabel);
    const AudioAppList& AudioSources() const { return audioSources_; }
    void RefreshAudioSources();
    bool SetAudioSourceSelected(UINT index, bool selected);
    bool LocalPreviewMuted() const;
    void SetLocalPreviewMuted(bool muted);
    bool AudioSetupRequired() const { return audioSetupRequired_; }
    void OpenAudioSetup();
    void OnPreviewWindowDestroyed(HWND window);
    void OnPreviewWindowResized(HWND window, UINT width, UINT height);

    void StartCapture();
    void PauseCapture();
    void EndCapture();
    void CopyErrorToClipboard();
    void SaveReportToFile();
    void SetLanguage(UiLanguage language);
    UiLanguage Language() const { return language_; }
    void Tick();
    bool SetWindowSize(PreviewWindowSize size);
    PreviewWindowSize WindowSize() const { return windowSize_; }
    HANDLE FrameEvent() const;
    bool HasPendingGpuWork() const {
        const FcsIpcV1* ipc = session_.Data();
        return HasPreviewWindow() && ipc && !ipc->stopRequested &&
            ipc->state == FCS_STATE_STREAMING && preview_.HasPendingGpuWork();
    }
    void Shutdown();

    HWND PreviewWindow() const { return previewWindow_; }
    bool HasPreviewWindow() const;
    bool HasPreviewDevice() const { return preview_.HasDevice(); }

private:
    struct CaptureReportSample {
        LONG64 qpc = 0;
        DWORD targetPid = 0;
        LONG state = FCS_STATE_IDLE, stopped = 1;
        LONG64 presents = 0, submissions = 0, busyDrops = 0;
        PreviewPresentStats preview{};
        bool coherent = false;
    };

    static void WriteStatus(void* context, const wchar_t* text,
                            StatusSeverity severity);
    StatusSink StatusReporter();
    void SetStatus(const wchar_t* text,
                   StatusSeverity severity = StatusSeverity::Info,
                   const wchar_t* chinese = nullptr);
    void SetPreviewError(const wchar_t* english, const wchar_t* chinese = nullptr);
    void RefreshStatusText();
    bool CanSaveCaptureReport() const;
    CaptureReportSample SampleCaptureReport() const;
    void BuildCaptureReport(wchar_t* report, size_t reportChars);
    void CloseSession();
    void ClosePreviewWindow();
    bool EnsurePreviewWindow();
    bool ApplyWindowSize();
    void SetEndedStatus();
    void UpdateStatus();
    void RestartAudio();
    void StopAudio();
    void UpdateAudioStatus();

    HINSTANCE instance_ = nullptr;
    ClipboardWriter clipboardWriter_ = nullptr;
    CaptureReportPathChooser reportPathChooser_ = nullptr;
    CaptureSession session_;
    PreviewRenderer preview_;
    AudioMixer audio_;
    AudioAppList audioSources_{};
    wchar_t audioErrorText_[512]{};
    HWND audioStatusLabel_ = nullptr;
    HRESULT audioConfigError_ = S_OK;
    HRESULT audioRouteError_ = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    bool audioRequested_ = false;
    bool audioStarted_ = false;
    bool audioSetupRequired_ = true;
    UINT64 lastAudioStatusUpdate_ = 0;
    HWND previewWindow_ = nullptr;
    HWND statusLabel_ = nullptr;
    HWND copyErrorButton_ = nullptr;
    HWND saveErrorButton_ = nullptr;
    wchar_t copyableError_[2048]{};
    wchar_t statusEnglish_[2048]{};
    wchar_t statusChinese_[2048]{};
    StatusSeverity statusSeverity_ = StatusSeverity::Info;
    UiLanguage language_ = UiLanguage::English;
    UINT64 lastStatusUpdate_ = 0;
    UINT nativeWidth_ = 0;
    UINT nativeHeight_ = 0;
    PreviewWindowSize windowSize_ = PreviewWindowSize::MatchGame;
    UINT windowWidth_ = 1280;
    UINT windowHeight_ = 720;
    bool applyingWindowSize_ = false;
    HWND previewDestructionInProgress_ = nullptr;
    bool shuttingDown_ = false;
    CaptureReportSample previousReportCompleted_{};
};

} // namespace fcs::host
