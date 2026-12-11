# Synthetic capture tests

These tests do not open or control FFXIV, Discord, or any real overlays. The GPU end-to-end tests use a
hidden Direct3D 11 child process, initially 96×64, with this render order:

1. Draw a blue game scene containing a dark shadow region, near-black tonal detail, and a
   one-pixel pattern.
2. Draw a green native-HUD marker.
3. Call `Present`.
4. Draw a red mock-overlay marker through a downstream hook.
5. Let the production capture DLL copy the clean frame before the overlay runs.

A passing capture matches the expected scene and native HUD pixel-for-pixel, including the dark
shadow and one-pixel detail, contains no red overlay pixels, and confirms that the downstream
overlay still ran exactly once. The keyed-sharing scenarios resize the fixture to 128×80 and then
2560×1440 and verify the full captured frame at each native size.

## Test structure

- `audio_route_policy_test.cpp` checks automatic component detection and stereo preference,
  and rejects physical, unrelated, or incorrectly configured stream endpoints.
- `local_monitor_bridge_test.cpp` verifies local mute, unchanged stream PCM, isolated process
  ancestry, restricted inherited handles, and cleanup after launcher/child death. Nonzero samples
  stay in memory; real local playback receives only silence during the test.
- `audio_buffer_test.cpp` checks source isolation, stereo mixing, silence, clipping,
  bounded latency, wraparound, reset, and invalid floating-point samples without an audio device.
- `audio_mixer_lifecycle_test.cpp` exercises the production WASAPI mixer with two silent,
  test-owned processes. It verifies stream progress, stop/restart, source-exit failure, process
  identity checks, and invalid endpoints. It never captures user applications or plays test tones.
  It reports a skip when no render endpoint or supported process-loopback API is available.
- `capture_e2e_support.hpp` exposes the shared fixture API. `capture_process_support.cpp`,
  `capture_ipc_support.cpp`, and `capture_gpu_support.cpp` implement process/injection, IPC, and GPU
  verification responsibilities as separate modules.
- `capture_e2e_test.cpp` owns the scenario for the three keyed-sharing ownership modes.
  Its `--readback-fallback` scenario exhausts GPU sharing and checks the production shared-memory
  fallback, exact pixels at 2560×1361, resize, a saturated ring, viewer recreation, stale ACKs,
  pause/resume, and three paired full-resolution performance samples. It runs in the normal suite.
  `--dxvk-readback` runs the same checks against a real DXVK child without injected sharing faults.
- `capture_plain_legacy_test.cpp` forces every keyed path to fail, then validates the non-keyed
  query/acknowledgement ring with a slow consumer, resize, stale acknowledgements, and hook loss.
- `capture_late_rehook_test.cpp` installs another overlay after capture starts and verifies that
  capture fails closed without duplicating overlay calls.
- `capture_perf_test.cpp` compares a bounded baseline against automatic game-paced capture and
  checks that submitted frames drain from the ring. It verifies that every game presentation is
  attempted without FPS rate skips, including when an older controller writes the retired 15-FPS
  setting. Reported synthetic frame rates describe the test machine and fixture, not FFXIV performance.
- `host_preview_lifecycle_test.cpp` uses only hidden test-owned windows and safe in-process target
  stubs to exercise Start, End, Copy error, and the window-size selector, preview X, native physical
  pixel sizing, arbitrary window sizes, resize/maximize styles, aspect-preserving presentation, retained IPC
  session, no-reinjection resume, and unexpected-window-destruction cleanup. It checks that the FPS
  and capture-resolution selectors are absent and capture automatically uses game-paced settings.
  Display presets (1920×1080 and 1280×720) are exercised through real combo notifications before
  capture and after End; game-resolution changes preserve preset/Custom window dimensions and
  leave native capture metadata unchanged. Manual resizing enters Custom mode, Match game restores
  native sizing, and End/Resume plus language changes retain the selected display size.
  Its injected in-memory clipboard writer verifies the complete copied error without reading or
  changing the user's clipboard. It also checks English/Simplified Chinese switching before
  capture, while streaming or paused, during an error, and after End; translated diagnostics and numeric error details;
  control text layout, compact instructions, and usable status bounds at 480×580 through 1440×900 in both languages;
  Windows language defaults; and saved-language startup. Language preferences
  are redirected to a temporary test directory so the user's settings are untouched.
  Audio discovery, process identities, the stream component, local monitor, and the mixer are
  test-local stubs: the test checks real checkbox notifications for FFXIV only, Spotify only, and
  both, live selection changes, refresh/language preservation, video-only selection, missing/restored
  component setup visibility without an arbitrary output fallback, and audio stop/resume on
  Pause, End, preview X, and unexpected destruction without accessing the user's audio devices.
  It verifies local-preview mute changes neither selected stream processes nor mixer start/stop counts.
  A forced audio-only access error verifies the localized HRESULT, Copy error, and a successful retry.
- `host_preview_gpu_test.cpp` drives the production renderer with test-owned 2560×1440 textures
  through both keyed and plain compatibility rings. It checks the actual GPU backbuffer's native
  dimensions and every pixel, including dark tonal detail, after arbitrary parent/surface resizing.
  It also verifies parent/child visibility, nonblocking presentation, recovery from a forced busy
  presentation without a newer frame, eventual plain-ring acknowledgements, and no duplicate presents.
- `plain_legacy_ring_protocol_test.cpp` deterministically exercises protocol states that should not
  depend on GPU timing.
- `gpu_share_self_test.cpp` checks every supported cross-device texture-sharing mode.
- `synthetic_d3d11_game.cpp` is the hidden test target.
- `fcs_status_dump.cpp` prints the current IPC state for diagnostics.

First-party implementations use `.cpp`, and first-party headers use `.h` or `.hpp`. Every `.cpp`
file is compiled as its own translation unit. Shared implementation files are linked; they are never
included from another implementation file.

## Build and run

From the repository root, build production and test binaries with strict warnings for first-party
C++ code. Bundled MinHook C sources use separate upstream-compatible compiler flags:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tests\build_tests.ps1
```

Build and run the complete suite:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tests\build_tests.ps1 -Run
```

Pass `-Zig <path-to-zig.exe>` when Zig 0.16.0 is not in `.tools/zig-0.16.0` or on `PATH`.

For the optional real-DXVK scenario, copy the built `SyntheticD3D11Game.exe` into a separate test
directory beside the official DXVK 2.4.1 x64 `d3d11.dll` and `dxgi.dll`. Set `FCS_TEST_GAME_PATH` to
that child EXE's absolute path, then run `out/tests/CaptureE2ETest.exe --dxvk-readback`. Keep the
parent executable and production hook in `out/tests` so its preview uses native Windows DirectX.
The test override accepts only an existing absolute path named `SyntheticD3D11Game.exe`.
Clear the environment override afterward. The fixture creates only its own windows/processes.
Record driver/OS details and actual DLL paths when interpreting results; a different client GPU
or runtime is not verified by this run. Performance output labels submitted readbacks and does
not measure displayed stream FPS; the synthetic scene uses `Sleep(2)` pacing.

The normal `build.ps1` command produces only `build/FfxivCleanStream.exe` and
`build/FfxivCleanStreamHook64.dll`. Compiler intermediates, symbols, the import library, and the
build checksum manifest live in `out/production`. Tests and their verified copies of the runtime
pair live in `out/tests`. `GpuShareSelfTest.exe` is a developer test built only by this test script;
it is not included in the normal build or release package. Previous generated files in `build`
are moved into a recoverable `out/legacy-build-*` directory when the normal build runs.

The script rebuilds the production DLL first so black-box tests cannot use a stale binary. It also:

- verifies that every first-party `.cpp` belongs to the tracked source manifest and rejects
  unsupported first-party implementation suffixes;
- rejects textual includes of `.c`, `.cc`, `.cpp`, or `.cxx` implementation files;
- compiles every first-party `.h` and `.hpp` header independently as C++;
- treats first-party C++ warnings as errors; and
- rejects an explicit Direct3D `Flush` call anywhere in shared, host, or hook sources.

Success exits with code 0 and prints a `PASS` result for every executed test.
