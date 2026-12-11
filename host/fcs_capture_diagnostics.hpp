#pragma once

#include "fcs_localization.hpp"

namespace fcs::host {

inline constexpr size_t kCaptureErrorReportChars = 32768;

// S_OK selects a destination, S_FALSE cancels, and failures retain their code.
using ErrorReportPathChooser = HRESULT (*)(HWND owner, UiLanguage language,
                                           wchar_t* path, size_t pathChars);

// Append read-only runtime information when a video error is copied or saved.
// Query failures remain in the report without replacing the capture error.
void AppendCaptureRuntimeDiagnostics(DWORD gamePid, UiLanguage language,
                                     wchar_t* report, size_t reportChars);

// Save the supplied error snapshot as UTF-8 text. S_FALSE means canceled;
// failures retain their HRESULT and leave an existing destination unchanged.
HRESULT SaveCaptureErrorReport(HWND owner, UiLanguage language,
                              const wchar_t* report,
                              ErrorReportPathChooser chooser = nullptr);

} // namespace fcs::host
