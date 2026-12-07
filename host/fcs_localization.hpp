#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stddef.h>

namespace fcs::host {

enum class UiLanguage { English, SimplifiedChinese };

UiLanguage LanguageForWindowsUi(LANGID language);
UiLanguage LoadUiLanguage();
bool SaveUiLanguage(UiLanguage language);

// English source strings are the catalog keys. Unknown diagnostics are kept
// verbatim so a newer helper never loses information in an older controller.
const wchar_t* UiText(UiLanguage language, const wchar_t* english);
void LocalizeDiagnostic(UiLanguage language, const wchar_t* english,
                        wchar_t* output, size_t outputChars);

inline constexpr wchar_t kControlTitle[] =
    L"FFXIV Clean Stream — Standalone Controls";
inline constexpr wchar_t kIntroText[] =
    L"1. Start FFXIV and wait for the MMOMinion GUI.\r\n"
    L"2. Click Start / Resume to begin automatic capture.\r\n"
    L"3. In Discord, share ‘FFXIV Clean Stream’ — not FFXIV.";
inline constexpr wchar_t kAutomaticCaptureText[] =
    L"Native resolution; frame rate follows the game.\r\n"
    L"For native-size window sharing, click Match game size.";
inline constexpr wchar_t kAudioSelectionHint[] =
    L"Selected apps reach the stream.\r\n"
    L"Local preview mute does not mute the stream.";
inline constexpr wchar_t kAutomaticCaptureCompactText[] =
    L"Native resolution; automatic frame rate.";
inline constexpr wchar_t kInitialStatus[] =
    L"Nothing is attached. This app will not touch FFXIV until you click Start / Resume.";

} // namespace fcs::host
