# FFXIV Clean Stream

FFXIV Clean Stream creates a separate game preview for Discord, keeping FFXIV and its native HUD
while excluding compatible third-party overlays. Your normal FFXIV window continues showing those
overlays.

The app does not stream or record anything by itself. Discord captures the preview window named
**FFXIV Clean Stream**.

> Share **FFXIV Clean Stream** in Discord. Do not share the FFXIV window or your entire screen,
> because those still contain the overlay.

## Overlay compatibility

This program copies the game frame before forwarding to existing
DirectX 11 presentation hooks, so overlays drawn afterward can stay visible in-game without
appearing in the preview.

Anything drawn before the frame is copied remains visible, including plugin changes already
rendered into the game's native HUD or world. Load your overlays before starting capture and check
the preview before sharing. **Ready** confirms capture is running; it does not verify that every
overlay was excluded.

## Requirements

- 64-bit Windows 10 or newer.
- FFXIV running with the DirectX 11 client (`ffxiv_dx11.exe`).
- Any overlay you want to exclude loaded and visible before capture begins.
- `FfxivCleanStream.exe` and `FfxivCleanStreamHook64.dll` kept together in the same folder.
- FFXIV Clean Stream running at the same permission level as FFXIV. If FFXIV runs as
  administrator, run FFXIV Clean Stream as administrator too.
- Per-application audio requires Windows 11 or Windows build 20348 or newer, plus the basic
  [VB-CABLE component](https://vb-audio.com/Cable/) installed once. Video capture remains available
  without that component and on supported older Windows versions.

Only one copy of FFXIV Clean Stream can run at a time.

When updating to a new release, fully exit FFXIV and close FFXIV Clean Stream before replacing
the EXE and DLL together. Restart FFXIV and your overlays before starting the updated app. The
capture helper stays loaded in the game until FFXIV exits, so ending capture alone does not load
the updated DLL.

## Quick start

1. Extract the complete release into one folder.
2. Start FFXIV in DirectX 11 mode.
3. Load your overlay and wait until its UI is visible in the game (see **Overlay compatibility** above).
4. Run `FfxivCleanStream.exe` at the same permission level as FFXIV.
5. Under **Apps to share**, check FFXIV, Spotify, or any combination of listed apps. FFXIV is
   checked initially. If **Set up stream audio** appears, complete the one-time setup below.
   Uncheck every app for video only.
6. Click **Start / Resume**. Capture automatically follows the game's frame rate and resolution.
7. Wait for the status to say **Ready** and for the separate preview window to appear.
8. In Discord, share the application window named **FFXIV Clean Stream** and enable sound for that
   application. Do not select FFXIV or
   the controls window named **FFXIV Clean Stream — Standalone Controls**.

If the app reports an error, click **Copy error** and paste the complete message into the
[GitHub bug-report form](https://github.com/k1miyama/ffxiv-clean-stream/issues/new/choose). The
button stays disabled when the current status is not an error.

Keep the preview window open while it is being shared. Check that the overlay remains visible in
your normal game window but is absent from the Discord preview.

When you finish streaming, click **End stream** or close the preview with its **X** button. To stream
again, click **Start / Resume**. Discord may keep
the old, closed preview selected, so choose the newly created **FFXIV Clean Stream** window before
going live again.

## UI language

Choose **English** or **简体中文** in the **Language / 语言** selector at the top of the
controls window. The interface switches immediately, including instructions, controls, status
messages, and errors. Capture continues with the same resolution and frame rate.

On first launch, Simplified Chinese Windows installations use Simplified Chinese; other Windows
UI languages use English. Your selection is saved per Windows user in
`%LOCALAPPDATA%\FfxivCleanStream\settings.ini`. The Discord preview window is always named
**FFXIV Clean Stream** in both languages.

简体中文用户：在控制面板顶部的 **Language / 语言** 中选择 **简体中文**。
点击 **开始 / 继续** 启动捕获，状态显示 **已就绪** 后，在 Discord 中共享
**FFXIV Clean Stream** 窗口。出现错误时，可点击 **复制错误** 复制完整错误信息。

## Controls, window size, and capture quality

- **Start / Resume** starts capture, resumes after a pause, or creates a new preview after an end.
- The **Window size** selector offers **Match game**, **1920 × 1080**, **1280 × 720**, and
  **Custom**. A preset sets the preview's client area in physical pixels. **Match game** makes it
  follow the game's frame dimensions; use it for a native-size preview.
- **Pause capture** stops new GPU frame copies. Click **Start / Resume** to continue.
- **End stream** stops capture, releases the controller's preview resources, and closes the
  shareable preview window. Closing the preview with its **X** button does the same thing.
- **Copy error** copies the complete current error message to the Windows clipboard. It becomes
  available only while an error is displayed and changes to **Copied!** on success.
- Closing the controls window exits the controller. The small capture helper stays loaded until
  FFXIV exits, even when capture is paused or the stream is ended.

Both the controls and preview windows can be resized and maximized. The preview starts in
**Match game** mode. Choose **1920 × 1080** or **1280 × 720** for a fixed display size, or drag
or maximize the preview to switch to **Custom**. Its GPU capture and presentation buffers retain
the game's native resolution in every mode; resizing changes only the display size and preserves
the game's aspect ratio. A 2560 × 1440 game frame remains a 2560 × 1440 capture frame even in a
1920 × 1080 window.

If the game's resolution changes, the preview updates its aspect ratio while keeping your preset
or custom window size. Choose **Match game** to follow the native dimensions again. Your window
size choice is kept across **End stream** and **Start / Resume** while the app stays open; a fresh
app launch starts in **Match game** mode.

The window-size selector does not change capture resolution. There is no FPS selector. Every game
presentation is eligible for capture, and the preview wakes when new frames arrive instead of
polling at a fixed frame rate. If the GPU ring or preview is busy, the app skips work instead of
blocking FFXIV. The delivered frame rate can still be limited by available GPU capacity, Windows
composition, or your streaming software.

Discord window capture sees the displayed window area. If you make the preview smaller, Discord
may capture that smaller display even though the app retains the full-resolution GPU frame. Choose
**Match game** in the window-size selector to restore a native-size window before sharing. Discord
separately controls the encoded stream resolution and frame rate; choose the corresponding quality
settings there.

While capture is ready, the controls show the number of clean frames, frames dropped because the
preview was busy, and the worst measured CPU submission time. An occasional busy-frame drop is
normal: the app drops work instead of making the game wait.

## Application audio

The **Apps to share** checklist controls sound independently of the game video. Check only
**FFXIV (game)** for game audio, only Spotify for music, or both to mix them. Multiple checkboxes
can stay selected. The app captures the selected applications' output; it does not capture a
microphone or record the entire desktop's sound.

Start playback in an app, then click **Refresh apps** if it is missing. Refreshing keeps the
existing selections for apps that are still available. The audio status below the list reports
whether audio is stopped, starting, active, or unavailable. Selections can be changed while capture
is running. Uncheck every app for video only.

Audio needs the basic VB-CABLE component installed once. Click **Set up stream audio** to open
the [official VB-Audio download page](https://vb-audio.com/Cable/). Download the Windows package,
extract it, run its setup program as administrator, and restart Windows as the vendor instructs.
Then reopen this app and click **Refresh apps**. Keep your normal headphones or speakers as the
Windows default playback device. If the installer changes that default, restore your listening
device once. The app detects the component automatically; there is no output-device selector.
The component is downloaded and installed by you, and is not bundled with this app.

**Mute local preview** starts checked. It mutes the extra captured-audio copy in your headphones
while the stream continues receiving the selected apps. Uncheck it to hear that local preview.
This control does not change the original game or music apps' normal playback or volume. If you
hear a second copy while previewing locally, check **Mute local preview** again.

In Discord, share **FFXIV Clean Stream** with application sound enabled. Choose the clean preview
for both video and application audio; avoid adding the original apps' audio again to the same
stream. Pausing or ending capture also stops the audio relay.

## Troubleshooting

| Message or problem | What to do |
| --- | --- |
| Discord still shows the overlay | Confirm Discord is sharing **FFXIV Clean Stream**, not FFXIV or the entire screen. |
| `FFXIV (DirectX 11) was not found` | Start the DirectX 11 game client, load your overlay, wait for its UI, then click **Start / Resume**. |
| `Windows denied access to FFXIV` | Run FFXIV Clean Stream at the same permission level as FFXIV, usually as administrator. |
| The helper DLL is missing or could not load | Keep the EXE and DLL together. Check whether security software quarantined `FfxivCleanStreamHook64.dll`. |
| MMOMinion changed its graphics hook | This message can also apply to other overlays. Fully exit and restart FFXIV. Wait for your overlay's UI to appear, then run FFXIV Clean Stream and start capture again. |
| The overlay is present from the first preview frame | Restart FFXIV and repeat the startup order exactly. If it persists, that overlay may draw before capture and cannot be excluded in that configuration. |
| The preview is black, frozen, or reports a GPU error | Click **Copy error**, then click **End stream** and **Start / Resume**. If it still fails, run `GpuShareSelfTest.exe` and include the copied message in a bug report. |
| Discord stays black after restarting the stream | Stop sharing the old preview in Discord and select the newly created **FFXIV Clean Stream** window. |
| Game performance drops | Check the busy-frame count, close other capture programs, and leave GPU headroom in FFXIV's graphics settings. Capture follows the game automatically and never waits for a busy preview. |
| Discord's image is smaller or softer after resizing | Choose **Match game** in the window-size selector and select your intended stream resolution in Discord. Resizing the preview does not reduce the native GPU frame, but window capture uses the displayed area. |
| FFXIV Clean Stream says it is already running | Find and use the existing controls window, or close it before starting another copy. |
| Discord has no selected-app audio | Check the desired apps and inspect the audio status. Complete **Set up stream audio** if prompted, then enable application sound when sharing **FFXIV Clean Stream** in Discord. Start playback and click **Refresh apps** if an app is missing. |
| Audio plays twice locally | Check **Mute local preview** to silence the extra preview copy. The original applications still play their own audio normally. |
| The app asks to restore the Windows default output | Set your normal headphones or speakers as the Windows default playback device. The detected VB-CABLE component is reserved for the stream. |

## How it keeps the game responsive

Frames stay on the GPU from capture to preview. The helper uses a three-frame sharing ring at
FFXIV's native render resolution, does not read frames back through the CPU, and never waits for
Discord or the preview to catch up. If a shared frame is still busy, that frame is skipped instead
of stalling FFXIV. The preview is notified when frames arrive and keeps native-size presentation
buffers independently of its window size. Discord may rescale its window-capture source for the
encoded stream.

Several GPU-sharing methods are tried automatically for compatibility. No setting or manual choice
is required.

## Safety and limitations

- The app loads a native capture helper into FFXIV. Security software may warn about or block this
  behavior, and any injected graphics helper carries some crash risk.
- Overlay removal depends on render order. Only overlays drawn after the frame is copied can be
  excluded. An overlay already baked into the game frame cannot be removed generically; see
  **Overlay compatibility** above.
- App audio needs a compatible Windows version and one-time installation of the basic VB-CABLE
  component. Video-only capture is available without either audio requirement.
- Pausing, ending the stream, or closing the controller stops capture but does not remotely unload
  the helper. Fully exiting FFXIV unloads it.
- The project contains no stealth or anti-cheat bypass behavior.

## Optional GPU self-test

`GpuShareSelfTest.exe` checks the GPU-sharing methods without opening or modifying FFXIV,
any overlay, or Discord. A successful result verifies the frame transport on the current GPU and
driver; the real overlay order is tested only when running with FFXIV.

## Project layout

- `common/` contains the shared IPC protocol and pixel-format rules.
- `host/` contains the controller entry point, Win32 UI, FFXIV discovery, IPC session, and preview
  renderer. GPU resource setup and per-frame presentation are separate modules.
- `hook/` contains the DLL entry point, process-lifetime state, capture control, GPU transport,
  resource negotiation and lifetime, frame capture, swap-chain hooks, and worker lifecycle.
- `tests/` contains the GPU self-test and hidden synthetic end-to-end fixtures. Shared fixture code
  is divided into process, IPC, and GPU support modules.
- `.github/ISSUE_TEMPLATE/` contains guided forms for bug reports and feature requests.
- First-party implementations use `.cpp`; first-party headers use `.h` or `.hpp`.
- `scripts/source_manifest.ps1` assigns every production and test `.cpp` file to a build target. The
  build fails if a source is missing, unclassified, or uses an unsupported implementation suffix.

## Building from source

The release build uses Zig 0.16.0 and does not require a Visual Studio project. Put Zig at
`.tools\zig-0.16.0\zig.exe`, add `zig` to `PATH`, or pass its full path to any build or packaging script with
`-Zig`.

The checked-in clangd fallback uses the portable `.tools\zig-0.16.0` layout for Windows headers.
When Zig is installed elsewhere, use a compilation database generated for that toolchain or update
the Zig system-include paths in `compile_flags.txt`; this does not affect command-line builds.

Build the app and run the GPU self-test:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -RunSelfTest
```

Build and run the complete synthetic test suite:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tests\build_tests.ps1 -Run
```

Create a verified release after a fresh build and complete test run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\package_release.ps1
```

Compiled files are written to `build`; the packaged user-facing files are written to `release`.
Use `-OutputDirectory <path>` to create a side-by-side package when an existing release is running.

## License

The app-specific source is available under the [MIT License](LICENSE.txt). MinHook is included
under the BSD 2-Clause License; its license is `third_party/minhook/LICENSE.txt` in the source tree
and `MinHook-LICENSE.txt` in the release. See
[THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt) for attribution.
