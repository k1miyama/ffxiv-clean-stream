#include "fcs_localization.hpp"
#include <wchar.h>

namespace fcs::host {
namespace {

struct Translation {
    const wchar_t* english;
    const wchar_t* chinese;
};

constexpr Translation kTranslations[] = {
    {L"compatibility frame copying", L"兼容画面传输"},
    {L"Clean frames are reaching the preview using compatibility frame copying.", L"游戏画面已连接，正在使用兼容传输。"},
    {L"Validate compatibility frame description", L"检查兼容画面格式"},
    {L"Validate staging row pitch", L"检查暂存画面行宽"},
    {L"Validate compatibility frame generation", L"检查兼容画面版本"},
    {L"Validate compatibility frame mapping", L"检查兼容画面数据"},
    {L"\r\n[Graphics runtime details truncated]\r\n", L"\r\n[图形运行环境信息过长，已截断]\r\n"},
    {L" (truncated)", L"（已截断）"},
    {L"%s: %.*s%s\r\n", L"%s：%.*s%s\r\n"},
    {L"%s: unavailable\r\n", L"%s：无法读取\r\n"},
    {L"Product", L"产品"},
    {L"Company", L"公司"},
    {L"Description", L"说明"},
    {L"File version information unavailable (Win32 %lu)\r\n", L"无法读取文件版本信息（Win32 %lu）\r\n"},
    {L"File version information unavailable (out of memory)\r\n", L"无法读取文件版本信息（内存不足）\r\n"},
    {L"File version: %u.%u.%u.%u\r\n", L"文件版本：%u.%u.%u.%u\r\n"},
    {L"File version: unavailable\r\n", L"文件版本：无法读取\r\n"},
    {L"Game process", L"游戏进程"},
    {L"Preview process", L"预览进程"},
    {L"\r\n%s: unavailable (no active capture target)\r\n", L"\r\n%s：无法读取（没有正在捕获的游戏进程）\r\n"},
    {L"\r\n%s (PID %lu)\r\n", L"\r\n%s（PID %lu）\r\n"},
    {L"Module information unavailable (Win32 %lu)\r\n", L"无法读取模块信息（Win32 %lu）\r\n"},
    {L"Module: %s\r\nPath: %s\r\n", L"模块：%s\r\n路径：%s\r\n"},
    {L"Module enumeration incomplete (Win32 %lu)\r\n", L"模块列表不完整（Win32 %lu）\r\n"},
    {L"No listed graphics modules were found.\r\n", L"未找到要检查的图形模块。\r\n"},
    {L"\r\nKnown graphics logs (existence only):\r\n", L"\r\n图形日志（只检查文件是否存在）：\r\n"},
    {L"Game log location unavailable (no active capture target)\r\n", L"无法读取游戏日志位置（没有正在捕获的游戏进程）\r\n"},
    {L"Game log location unavailable (Win32 %lu)\r\n", L"无法读取游戏日志位置（Win32 %lu）\r\n"},
    {L"Game log location unavailable (invalid executable path)\r\n", L"无法读取游戏日志位置（程序路径无效）\r\n"},
    {L"%s: location too long\r\n", L"%s：路径过长\r\n"},
    {L"Present: %s\r\n", L"存在：%s\r\n"},
    {L"Absent: %s\r\n", L"不存在：%s\r\n"},
    {L"%s: not a file\r\n", L"%s：不是文件\r\n"},
    {L"%s: unavailable (Win32 %lu)\r\n", L"%s：无法读取（Win32 %lu）\r\n"},
    {L"\r\nDisplay drivers:\r\n", L"\r\n显卡驱动：\r\n"},
    {L"Display-driver information unavailable (HRESULT 0x%08lX)\r\n", L"无法读取显卡驱动信息（HRESULT 0x%08lX）\r\n"},
    {L"Adapter enumeration incomplete (HRESULT 0x%08lX)\r\n", L"显卡列表不完整（HRESULT 0x%08lX）\r\n"},
    {L"GPU: %s (vendor 0x%04X, device 0x%04X, LUID 0x%016llX)\r\n", L"显卡：%s（厂商 0x%04X，设备 0x%04X，LUID 0x%016llX）\r\n"},
    {L"Adapter description unavailable (HRESULT 0x%08lX)\r\n", L"无法读取显卡说明（HRESULT 0x%08lX）\r\n"},
    {L"Driver version: %u.%u.%u.%u\r\n", L"驱动版本：%u.%u.%u.%u\r\n"},
    {L"Driver version unavailable (HRESULT 0x%08lX)\r\n", L"无法读取驱动版本（HRESULT 0x%08lX）\r\n"},
    {L"\r\n\r\nGraphics runtime details:\r\n", L"\r\n\r\n图形运行环境：\r\n"},
    {kControlTitle, L"FFXIV Clean Stream — 控制面板"},
    {L"The preview process could not be started (0x%08lX).",
     L"无法打开共享画面（0x%08lX）。请关闭本应用后重试。"},
    {kIntroText,
     L"1. 打开 FFXIV，等游戏里的悬浮界面出现。\r\n"
     L"2. 点击“开始 / 继续”。\r\n"
     L"3. 共享或录制“FFXIV Clean Stream”窗口。"},
    {kAutomaticCaptureText,
     L"画质保持和游戏一样，帧率自动跟随游戏。\r\n"
     L"调整窗口大小不会改变游戏画面的原始分辨率。"},
    {kInitialStatus, L"点击“开始 / 继续”，即可打开共享画面。"},
    {L"Start / Resume", L"开始 / 继续"},
    {L"Pause capture", L"暂停画面"},
    {L"End stream", L"结束共享"},
    {L"Window: Match game", L"窗口：跟随游戏"},
    {L"Window: 1920 × 1080", L"窗口：1920 × 1080"},
    {L"Window: 1280 × 720", L"窗口：1280 × 720"},
    {L"Window: Custom", L"窗口：自定义"},
    {L"The preview window could not be resized.", L"无法调整预览窗口大小。"},
    {L"Apps to share", L"共享声音的应用"},
    {L"Refresh apps", L"刷新列表"},
    {L"Mute local preview", L"本地预览静音"},
    {L"Set up stream audio", L"安装声音组件"},
    {L"FFXIV (game)", L"FFXIV（游戏）"},
    {kAudioSelectionHint,
     L"勾选要共享声音的应用。\r\n"
     L"本地预览静音不会让观众听不到声音。"},
    {kAutomaticCaptureCompactText, L"保持游戏画质，帧率自动跟随游戏。"},
    {L"Audio error (0x%08lX). Check the selected apps and click Start / Resume to retry. "
     L"Per-app audio needs Windows build 20348 or newer.",
     L"音频错误（0x%08lX）。请检查勾选的应用，再点击“开始 / 继续”重试。"
     L"共享应用声音需要 Windows 11 或更新版本。"},
    {L"Audio off: no apps selected.", L"未勾选应用，只共享画面。"},
    {L"One-time setup needed: click Set up stream audio, install VB-CABLE, then Refresh apps. "
     L"Keep your headphones as the Windows default.",
     L"先点击“安装声音组件”安装 VB-CABLE，再点击“刷新列表”。"
     L"Windows 默认播放设备请保持为平时使用的耳机或音箱。"},
    {L"Choose your headphones as the Windows default once. "
     L"VB-CABLE is reserved for stream audio.",
     L"请在 Windows 声音设置中，把默认播放设备改回耳机或音箱。VB-CABLE 只用于共享声音。"},
    {L"Audio selection ready. Starts with the clean preview.",
     L"已选好声音来源。点击“开始 / 继续”后开始共享。"},
    {L"Audio ready: %u apps. Mix level: %u%%. %s",
     L"正在共享 %u 个应用的声音。音量：%u%%。%s"},
    {L"Local preview muted; stream audio stays on.",
     L"本地预览已静音，观众仍能听到声音。"},
    {L"Local preview on; stream audio stays on.",
     L"本地预览已开启，你和观众都能听到声音。"},
    {L"Local preview unavailable; stream audio stays on.",
     L"本地预览无法播放，但观众仍能听到声音。"},
    {L"Preparing selected app audio...", L"正在连接勾选应用的声音…"},
    {L"Copy error", L"复制错误"},
    {L"Copied!", L"已复制！"},
    {L"Save report", L"保存报告"},
    {L"Saved!", L"已保存！"},
    {L"Save failed", L"保存失败"},
    {L"Save capture report", L"保存捕获报告"},
    {L"\r\n\r\nReport snapshot UTC: %04u-%02u-%02uT%02u:%02u:%02u.%03uZ\r\n",
     L"\r\n\r\n报告时间（UTC）：%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\r\n"},
    {L"Snapshot QPC: %lld\r\nQPC frequency: %lld\r\n", L"快照 QPC：%lld\r\nQPC 频率：%lld\r\n"},
    {L"Capture target PID: %lu; controller PID: %lu\r\n", L"游戏进程 PID：%lu；控制器 PID：%lu\r\n"},
    {L"Capture state: %ld; stopped: %ld; HRESULT: 0x%08lX\r\n", L"画面状态：%ld；已停止：%ld；HRESULT：0x%08lX\r\n"},
    {L"Sharing mode: %u (%s)\r\nFrame: %ux%u; Format: %u; samples: %u\r\n",
     L"共享方式：%u（%s）\r\n画面：%ux%u；格式：%u；采样数：%u\r\n"},
    {L"Resource request: %lld; generation: %lld\r\n", L"资源请求：%lld；画面版本：%lld\r\n"},
    {L"Capture metadata: unavailable\r\n", L"画面信息：暂时无法读取\r\n"},
    {L"Producer Presents: %lld\r\nCapture submissions: %lld\r\nProducer busy drops: %lld\r\nPublished frame ID: %lld\r\nLast frame QPC: %lld\r\n",
     L"游戏 Present 次数：%lld\r\n画面复制提交数：%lld\r\n游戏忙碌跳帧数：%lld\r\n已发布帧编号：%lld\r\n最后一帧 QPC：%lld\r\n"},
    {L"Preview statistics epoch QPC: %lld\r\nAccepted preview Presents (S_OK): %llu\r\nBusy preview Present retries: %llu\r\n",
     L"共享窗口统计起点 QPC：%lld\r\n共享窗口 Present 成功数（S_OK）：%llu\r\n共享窗口 Present 忙碌重试数：%llu\r\n"},
    {L"Preview swap effect: %u; swap flags: 0x%08X; Present flags: 0x%08X\r\n",
     L"共享窗口交换方式：%u；交换标志：0x%08X；Present 标志：0x%08X\r\n"},
    {L"Preview swap chain: unavailable\r\n", L"共享窗口交换链：暂时无法读取\r\n"},
    {L"\r\nComparison interval: previous report completion to current snapshot\r\nPrevious report completion QPC: %lld\r\nPrevious completion target PID: %lu\r\nPrevious completion state: %ld; stopped: %ld\r\nPrevious completion Producer Presents: %lld\r\nPrevious completion capture submissions: %lld\r\nPrevious completion producer busy drops: %lld\r\nPrevious completion preview epoch QPC: %lld\r\nPrevious completion accepted preview Presents (S_OK): %llu\r\nPrevious completion busy Present retries: %llu\r\n",
     L"\r\n比较区间：上次保存操作完成后，到本次快照时\r\n上次保存完成 QPC：%lld\r\n上次完成时的游戏 PID：%lu\r\n上次完成时的状态：%ld；已停止：%ld\r\n上次完成时的游戏 Present 次数：%lld\r\n上次完成时的复制提交数：%lld\r\n上次完成时的游戏忙碌跳帧数：%lld\r\n上次完成时的共享窗口统计起点 QPC：%lld\r\n上次完成时的共享窗口 Present 成功数（S_OK）：%llu\r\n上次完成时的共享窗口 Present 忙碌重试数：%llu\r\n"},
    {L"This interval excludes the previous report's runtime inventory, Save dialog and file I/O. Use it only when the target, preview epoch and capture state match and capture stayed unchanged.\r\n",
     L"此区间不包含上次收集运行环境、操作保存对话框和写入文件的时间。请仅在游戏进程、共享窗口统计起点和画面状态相同，且期间未暂停或重启捕获时比较。\r\n"},
    {L"Counters are cumulative within their session/resource epoch; compare reports only when the target and epoch match. Accepted Presents are not viewer-delivered frames; busy retries are not dropped-frame counts.\r\n",
     L"计数在当前会话或资源周期内累计，请仅比较游戏进程和统计起点相同的报告。Present 成功数不等于观众实际看到的帧数，忙碌重试数也不等于丢帧数。\r\n"},
    {L"Text files (*.txt)\0*.txt\0\0", L"文本文件 (*.txt)\0*.txt\0\0"},
    {L"Copy failed", L"复制失败"},
    {L"FFXIV Clean Stream could not reserve its controller session.",
     L"FFXIV Clean Stream 无法启动，请关闭后重试。"},
    {L"FFXIV Clean Stream is already running.", L"FFXIV Clean Stream 已在运行。"},
    {L"The clean stream window could not be created.", L"无法打开共享画面，请关闭本应用后重试。"},
    {L"An overlay changed while sharing. "
     L"Restart FFXIV, wait until your overlay is visible, "
     L"then click Start / Resume.",
     L"悬浮界面的显示方式发生变化。请重启 FFXIV，等悬浮界面出现后，再点击“开始 / 继续”。"},
    {L"Resuming clean capture...", L"正在恢复共享画面…"},
    {L"FFXIV (DirectX 11) was not found. Open the game and your overlay first.",
     L"未找到 FFXIV（DirectX 11）。请先打开游戏和需要的悬浮界面。"},
    {L"The private capture session could not be created.", L"无法连接游戏，请关闭本应用后重试。"},
    {L"Connecting to FFXIV... waiting for the game picture.",
     L"正在连接 FFXIV，请稍等…"},
    {L"The stream is ended. Click Start / Resume to open it again.",
     L"共享已结束。点击“开始 / 继续”重新打开画面。"},
    {L"GPU frame copies are paused. Click Start / Resume to resume.",
     L"画面已暂停。点击“开始 / 继续”恢复。"},
    {L"Stream ended. The clean stream window is closed. Click Start / Resume to open it again.",
     L"共享画面已关闭。点击“开始 / 继续”重新打开。"},
    {L"FFXIV exited. Start the new game session, then click Start / Resume.",
     L"FFXIV 已退出。请重新启动游戏，然后点击“开始 / 继续”。"},
    {L"The preview could not open this GPU format after three attempts. "
     L"Click Start / Resume to try again.",
     L"暂时无法显示游戏画面。请点击“开始 / 继续”重试。"},
    {L"Ready. Share or record the window named ‘FFXIV Clean Stream’.\r\n\r\n"
     L"Clean frames: %lld    Busy frames dropped: %lld\r\n"
     L"Worst measured copy-submit CPU time: %.1f microseconds\r\n\r\n%s",
     L"已就绪。请共享或录制“FFXIV Clean Stream”窗口。\r\n\r\n"
     L"已获取画面：%lld 帧    忙碌时跳过：%lld 帧\r\n"
     L"画面处理最长耗时：%.1f 微秒\r\n\r\n%s"},
    {L"Preparing a compatibility GPU frame ring outside FFXIV...\r\n\r\n%s",
     L"正在准备游戏画面，请稍等…\r\n\r\n%s"},
    {L"Sharing stopped because an overlay changed.\r\n\r\n"
     L"Restart FFXIV, wait until your overlay is visible, then click "
     L"Start / Resume.\r\n\r\n%s",
     L"悬浮界面的显示方式发生变化，共享画面已停止。\r\n\r\n"
     L"请重启 FFXIV，等悬浮界面出现后，再点击“开始 / 继续”。\r\n\r\n%s"},
    {L"Capture error (%ld):\r\n%s", L"捕获错误（%ld）：\r\n%s"},
    {L"Waiting...", L"正在等待…"},
    {L"Waiting for a clean FFXIV frame...", L"正在等待 FFXIV 画面…"},
    {L"FfxivCleanStreamHook64.dll is missing beside the app.",
     L"缺少 FfxivCleanStreamHook64.dll。请重新解压完整下载包，把 DLL 和 EXE 放在同一文件夹。"},
    {L"Cannot connect to FFXIV. Right-click this app and choose 'Run as administrator', then try again.",
     L"无法连接 FFXIV。请右键点击本应用，选择“以管理员身份运行”，然后重试。"},
    {L"The capture helper path could not be sent to FFXIV.", L"无法连接游戏。请重启 FFXIV 和本应用后重试。"},
    {L"Windows could not start the standalone capture helper.", L"无法连接游戏。请以管理员身份运行本应用后重试。"},
    {L"FFXIV did not load the standalone capture helper.", L"游戏未能加载画面组件。请重新解压下载包，并重启 FFXIV 后重试。"},
    {L"The preview GPU could not create the compatibility frame ring.", L"无法准备游戏画面，请点击“开始 / 继续”重试。"},
    {L"GPU sharing is ready; waiting for FFXIV to open it...", L"正在等待 FFXIV 连接…"},
    {L"Compatibility GPU sharing is ready; waiting for FFXIV to open it...", L"正在等待 FFXIV 连接…"},
    {L"The preview does not support this game format.", L"预览不支持此游戏画面格式。"},
    {L"The preview could not find the same GPU used by FFXIV.", L"找不到游戏使用的显卡，请重新启动游戏后重试。"},
    {L"The clean preview swap chain could not be created for this game format.", L"无法显示这种游戏画面，请点击“开始 / 继续”重试。"},
    {L"Direct3D 11.1 GPU sharing is unavailable on this system.", L"当前系统无法共享游戏画面，请更新 Windows 和显卡驱动后重试。"},
    {L"The clean preview backbuffer could not be opened.", L"无法读取共享画面，请点击“开始 / 继续”重试。"},
    {L"A shared clean-frame surface could not be opened. Click Start / Resume.", L"无法读取游戏画面，请点击“开始 / 继续”重试。"},
    {L"Waiting for FFXIV to request a new controller-owned frame ring...", L"正在等待游戏重新连接…"},
    {L"The preview GPU completion check failed; reconnecting.", L"游戏画面暂时中断，正在重新连接…"},
    {L"The compatibility frame ring changed; reconnecting.", L"游戏画面发生变化，正在重新连接…"},
    {L"The GPU frame ring lost synchronization; reconnecting.", L"游戏画面暂时中断，正在重新连接…"},
    {L"The GPU frame ring was abandoned; reconnecting.", L"游戏画面暂时中断，正在重新连接…"},
    {L"The preview GPU device was reset; reconnecting.", L"显卡已重新启动，正在恢复画面…"},
    {L"The clean preview could not present a frame; reconnecting.", L"纯净预览无法显示画面，正在重新连接。"},
    // The helper's English IPC messages stay stable for existing diagnostic tools.
    {L"Injected. Waiting for FFXIV's main Direct3D swap chain...", L"正在等待 FFXIV 画面…"},
    {L"Injected with base Present compatibility. Waiting for FFXIV...", L"正在等待 FFXIV 画面…"},
    {L"The Direct3D hook engine could not initialize; retrying.", L"暂时无法连接游戏画面，正在重试…"},
    {L"Could not locate Direct3D 11 Present; retrying.", L"暂时无法读取游戏画面，正在重试…"},
    {L"Present is hooked incompatibly; retrying.", L"游戏画面连接发生冲突，正在重试…"},
    {L"Could not enable the Direct3D Present hook; retrying.", L"暂时无法连接游戏画面，正在重试…"},
    {L"An overlay changed while sharing. "
     L"Sharing stopped to keep overlays out of the preview. "
     L"Restart FFXIV, wait for your overlay, then start this app again.",
     L"悬浮界面的显示方式发生变化，共享画面已停止，以免显示悬浮界面。"
     L"请重启 FFXIV，等悬浮界面出现后，再启动本应用。"},
    {L"The game picture is connected. Check the preview before sharing.", L"画面已连接，请检查共享窗口中是否隐藏了悬浮界面。"},
    {L"Clean frames are reaching the preview using the nonblocking compatibility ring.", L"游戏画面已连接。"},
    {L"The game GPU device cannot create shared textures; preparing them in the preview instead...", L"正在尝试另一种方式连接游戏画面…"},
    {L"The named GPU-sharing path was rejected; preparing the compatibility ring instead...", L"正在尝试另一种方式连接游戏画面…"},
    {L"Clean frames are reaching the preview using controller-owned GPU sharing.", L"游戏画面已连接。"},
    {L"Clean frames are reaching the preview using controller-owned compatibility sharing.", L"游戏画面已连接。"},
    {L"Preparing direct GPU capture for the sharing window...", L"正在连接游戏画面…"},
    {L"Clean frames are reaching the sharing window through direct GPU capture.", L"游戏画面已连接。"},
    {L"Could not get FFXIV's Direct3D 11 device.", L"无法读取游戏画面，请重新启动游戏后重试。"},
    {L"Could not get FFXIV's Direct3D context.", L"无法读取游戏画面，请重新启动游戏后重试。"},
    {L"Could not identify the GPU used by FFXIV.", L"找不到游戏使用的显卡，请重新启动游戏后重试。"},
    {L"Clean frames are reaching the standalone preview.", L"游戏画面已连接。"},
    {L"Clean frames are reaching the standalone preview using compatibility GPU sharing.", L"游戏画面已连接。"},
    {L"The compatibility frame ring changed while a GPU copy was pending; reconnecting.", L"游戏画面发生变化，正在重新连接…"},
    {L"The compatibility frame completion check failed; reconnecting.", L"游戏画面暂时中断，正在重新连接…"},
    {L"The GPU sharing ring was abandoned; recreating it.", L"游戏画面暂时中断，正在恢复…"},
    {L"The GPU sharing ring lost synchronization; recreating it.", L"游戏画面暂时中断，正在恢复…"},
    {L"FFXIV's graphics device was reset; waiting to reconnect.", L"游戏画面已重新启动，正在重新连接…"},
    {L"format selection", L"格式选择"},
    {L"sharing-mode selection", L"共享模式选择"},
    {L"%s\r\n\r\nFailed step: %s", L"%s\r\n\r\n失败步骤：%s"},
    {L"%s\r\n\r\nFailed step: %s\r\nDirectX error: 0x%08lX",
     L"%s\r\n\r\n失败步骤：%s\r\nDirectX 错误：0x%08lX"},
    {L"Preview format selection", L"选择预览画面格式"},
    {L"Find matching GPU adapter", L"查找游戏使用的显卡"},
    {L"Validate shared texture description", L"检查共享画面格式"},
    {L"Validate requested GPU sharing mode", L"检查 GPU 共享方式"},
    {L"none", L"无"},
    {L"unknown", L"未知"},
    {L"producer NT name", L"游戏 NT 名称共享"},
    {L"producer legacy", L"游戏传统共享"},
    {L"preview NT name", L"预览窗口 NT 名称共享"},
    {L"waiting for preview resources", L"等待预览窗口准备画面"},
    {L"preview legacy", L"预览窗口传统共享"},
    {L"producer plain legacy", L"游戏普通传统共享"},
    {L"compatibility frame copying", L"兼容画面传输"},
    {L"DXVK native GPU sharing", L"DXVK GPU 画面传输"},
    {L"\r\nSharing mode: %u (%s)\r\nFrame: %ux%u; Format: %u; samples: %u"
     L"\r\nFailed generation: %lld; request: %lld; requested host mode: %u"
     L"\r\nGPU LUID: 0x%016llX\r\n",
     L"\r\n共享方式：%u（%s）\r\n画面：%ux%u；格式：%u；采样数：%u"
     L"\r\n失败画面版本：%lld；请求：%lld；请求的预览共享方式：%u"
     L"\r\n显卡 LUID：0x%016llX\r\n"},
    {L"GPU: %s (vendor 0x%04X, device 0x%04X)\r\n",
     L"显卡：%s（厂商 0x%04X，设备 0x%04X）\r\n"},
    {L"GPU: unavailable\r\n", L"显卡：无法读取\r\n"},
    {L"Windows: %lu.%lu.%lu\r\n", L"Windows：%lu.%lu.%lu\r\n"},
    {L"Windows: unavailable\r\n", L"Windows：无法读取\r\n"},
    {L"\r\nSharing attempts:\r\n%s; generation %lld; mode %u; requested host mode %u\r\n",
     L"\r\n共享尝试：\r\n%s；画面版本 %lld；共享方式 %u；请求的预览共享方式 %u\r\n"},
    {L"Latest stable snapshot", L"最新的稳定状态"},
    {L"Failed snapshot; latest unavailable", L"失败时的状态；无法读取最新状态"},
    {L"Game NT", L"游戏 NT"},
    {L"Game legacy", L"游戏传统共享"},
    {L"Host NT name", L"预览窗口 NT 名称"},
    {L"Host NT handle", L"预览窗口 NT 句柄"},
    {L"Host legacy", L"预览窗口传统共享"},
    {L"Game plain legacy", L"游戏普通传统共享"},
    {L"%s: stage %u, HRESULT 0x%08lX\r\n", L"%s：步骤 %u，HRESULT 0x%08lX\r\n"},
    {L"\r\nCurrent helper state: %ld; HRESULT: 0x%08lX; commands: 0x%08lX\r\n%s",
     L"\r\n当前画面组件状态：%ld；HRESULT：0x%08lX；指令：0x%08lX\r\n%s"},
};

bool SettingsPath(wchar_t (&path)[MAX_PATH], bool createDirectory) {
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH);
    if (!length || length >= MAX_PATH - _countof(L"\\FfxivCleanStream\\settings.ini") ||
        wcscat_s(path, L"\\FfxivCleanStream") != 0) return false;
    if (createDirectory && !CreateDirectoryW(path, nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS) return false;
    return wcscat_s(path, L"\\settings.ini") == 0;
}

} // namespace

UiLanguage LanguageForWindowsUi(LANGID language) {
    return PRIMARYLANGID(language) == LANG_CHINESE &&
            (SUBLANGID(language) == SUBLANG_CHINESE_SIMPLIFIED ||
             SUBLANGID(language) == SUBLANG_CHINESE_SINGAPORE ||
             SUBLANGID(language) == SUBLANG_NEUTRAL)
        ? UiLanguage::SimplifiedChinese : UiLanguage::English;
}

UiLanguage LoadUiLanguage() {
    wchar_t path[MAX_PATH]{};
    wchar_t value[32]{};
    if (SettingsPath(path, false)) {
        GetPrivateProfileStringW(L"UI", L"Language", L"", value, 32, path);
        if (wcscmp(value, L"zh-CN") == 0) return UiLanguage::SimplifiedChinese;
        if (wcscmp(value, L"en") == 0) return UiLanguage::English;
    }
    return LanguageForWindowsUi(GetUserDefaultUILanguage());
}

bool SaveUiLanguage(UiLanguage language) {
    if (language != UiLanguage::English &&
        language != UiLanguage::SimplifiedChinese) return false;
    wchar_t path[MAX_PATH]{};
    return SettingsPath(path, true) && WritePrivateProfileStringW(
        L"UI", L"Language", language == UiLanguage::SimplifiedChinese
            ? L"zh-CN" : L"en", path);
}

const wchar_t* UiText(UiLanguage language, const wchar_t* english) {
    if (!english) return L"";
    if (language == UiLanguage::SimplifiedChinese) {
        for (const auto& entry : kTranslations) {
            if (wcscmp(english, entry.english) == 0) return entry.chinese;
        }
    }
    return english;
}

void LocalizeDiagnostic(UiLanguage language, const wchar_t* english,
                        wchar_t* output, size_t outputChars) {
    if (!output || !outputChars) return;
    if (!english) english = L"";
    const wchar_t* translated = UiText(language, english);
    if (language == UiLanguage::SimplifiedChinese && translated == english) {
        // These are the only formatted helper diagnostics. Match the entire
        // message before translating; retain unknown/malformed text verbatim.
        unsigned long nt = 0, legacy = 0, name = 0, handle = 0, host = 0, plain = 0;
        int end = 0;
        constexpr wchar_t vulkanFallbackPrefix[] =
            L"Using compatibility capture. Direct GPU capture failed at ";
        if (wcsncmp(english, vulkanFallbackPrefix, _countof(vulkanFallbackPrefix) - 1) == 0) {
            const wchar_t* step = english + _countof(vulkanFallbackPrefix) - 1;
            const wchar_t* code = wcsstr(step, L" (0x");
            unsigned long gpuError = 0;
            long vulkanResult = 0;
            if (code && code > step && code - step < 128 &&
                swscanf(code, L" (0x%lX; Vulkan %ld).%n",
                    &gpuError, &vulkanResult, &end) == 2 && end > 0 && !code[end]) {
                wchar_t failedStep[128]{};
                wcsncpy_s(failedStep, step, static_cast<size_t>(code - step));
                _snwprintf_s(output, outputChars, _TRUNCATE,
                    L"已切换到兼容画面传输。GPU 传输失败：%s（0x%08lX；Vulkan %ld）。",
                    UiText(language, failedStep), gpuError, vulkanResult);
                return;
            }
            end = 0;
        }
        constexpr wchar_t readbackPrefix[] = L"Compatibility capture failed at ";
        if (wcsncmp(english, readbackPrefix, _countof(readbackPrefix) - 1) == 0) {
            const wchar_t* step = english + _countof(readbackPrefix) - 1;
            const wchar_t* code = wcsstr(step, L" (0x");
            unsigned long readbackError = 0;
            if (code && code > step && code - step < 128 &&
                swscanf(code, L" (0x%lX). Click Start / Resume to retry.%n",
                    &readbackError, &end) == 1 && end > 0 && !code[end]) {
                wchar_t failedStep[128]{};
                wcsncpy_s(failedStep, step, static_cast<size_t>(code - step));
                _snwprintf_s(output, outputChars, _TRUNCATE,
                    L"兼容画面传输失败。失败步骤：%s；错误：0x%08lX。请点击“开始 / 继续”重试。",
                    UiText(language, failedStep), readbackError);
                return;
            }
            end = 0;
        }
        if (swscanf(english,
            L"All GPU-sharing paths failed. Game NT 0x%lX; game legacy 0x%lX; "
            L"host NT name 0x%lX; host NT handle 0x%lX; host legacy 0x%lX; "
            L"plain legacy 0x%lX.%n", &nt, &legacy, &name, &handle, &host,
            &plain, &end) == 6 && end > 0 && !english[end]) {
            _snwprintf_s(output, outputChars, _TRUNCATE,
                L"所有 GPU 共享方式均失败。游戏 NT 0x%08lX；游戏传统共享 0x%08lX；"
                L"控制器 NT 名称 0x%08lX；控制器 NT 句柄 0x%08lX；"
                L"控制器传统共享 0x%08lX；普通传统共享 0x%08lX。",
                nt, legacy, name, handle, host, plain);
            return;
        }
        wchar_t stage[64]{};
        unsigned long error = 0;
        unsigned int source = 0, transport = 0, width = 0, height = 0, samples = 0, flags = 0;
        end = 0;
        if (swscanf(english,
            L"Shared capture setup failed at %63l[^()] (0x%lX). "
            L"Source format %u -> transport %u, %ux%u, samples %u, bind flags 0x%X.%n",
            stage, &error, &source, &transport, &width, &height, &samples,
            &flags, &end) == 8 && end > 0 && !english[end]) {
            size_t length = wcslen(stage);
            while (length && stage[length - 1] == L' ') stage[--length] = L'\0';
            _snwprintf_s(output, outputChars, _TRUNCATE,
                L"共享捕获在%s阶段设置失败（0x%08lX）。源格式 %u → 传输格式 %u，"
                L"%u×%u，采样数 %u，绑定标志 0x%X。",
                UiText(language, stage), error, source, transport, width, height, samples, flags);
            return;
        }
    }
    wcsncpy_s(output, outputChars, translated, _TRUNCATE);
}

} // namespace fcs::host
