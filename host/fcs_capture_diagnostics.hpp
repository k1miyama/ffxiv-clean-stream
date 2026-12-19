#pragma once

#include "fcs_localization.hpp"

namespace fcs::host {

inline constexpr size_t kCaptureReportChars = 32768;

// S_OK selects a destination, S_FALSE cancels, and failures retain their code.
using CaptureReportPathChooser = HRESULT (*)(HWND owner, UiLanguage language,
                                           wchar_t* path, size_t pathChars);

// Append read-only runtime information when a video error is copied or saved.
// Query failures remain in the report without replacing the capture error.
// The same inventory also accompanies a live capture report.
void AppendCaptureRuntimeDiagnostics(DWORD gamePid, UiLanguage language,
                                     wchar_t* report, size_t reportChars);

// Save the supplied error snapshot as UTF-8 text. S_FALSE means canceled;
// failures retain their HRESULT and leave an existing destination unchanged.
// Live-session snapshots use this same atomic file exporter.
HRESULT SaveCaptureReport(HWND owner, UiLanguage language,
                              const wchar_t* report,
                              CaptureReportPathChooser chooser = nullptr);

} // namespace fcs::host
