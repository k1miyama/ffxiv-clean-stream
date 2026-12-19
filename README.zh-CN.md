# FFXIV Clean Stream

[English](README.md)

共享或录制一个单独的 FFXIV 窗口，同时保留你自己游戏里的悬浮界面。

![FFXIV Clean Stream 简体中文控制面板](assets/screenshots/controls-zh-CN.png)

## 开始共享

1. 解压下载的文件。把 `FfxivCleanStream.exe` 和 `FfxivCleanStreamHook64.dll` 放在同一个文件夹里。
2. 启动 FFXIV 的 DirectX 11 客户端，等需要隐藏的悬浮界面显示出来。
3. 打开 `FfxivCleanStream.exe`，在 **Language / 语言** 中选择 **简体中文**。
4. 在 **共享声音的应用** 中勾选想分享声音的应用。不需要声音时，全部取消勾选。
5. 点击 **开始 / 继续**，等预览窗口出现。
6. 在屏幕共享、直播或录屏软件中，选择名为 **FFXIV Clean Stream** 的窗口。

- **Discord：** 共享 **FFXIV Clean Stream** 窗口。
- **OBS：** 添加[窗口采集（Window Capture）](https://obsproject.com/kb/window-capture-sources)，选择 **FFXIV Clean Stream**。

不要选择游戏、整个屏幕或控制面板。开始共享或录制前，先确认捕获的窗口里没有悬浮界面。

如果提示无法访问 FFXIV，先关闭本工具，再右键点击 `FfxivCleanStream.exe`，选择 **以管理员身份运行**。

## 工作原理

<img src="assets/diagrams/capture-zh-CN.png" width="670" alt="Clean Stream 在支持的悬浮界面绘制前复制游戏画面。你仍然可以在自己的游戏窗口中看到这些悬浮界面。">

## 窗口大小和操作

- 在窗口大小列表中选择 **跟随游戏**、**1920 × 1080** 或 **1280 × 720**。
- 仍然可以拖动预览窗口的边缘或将它最大化，此时列表会显示 **自定义**。
- 这里只改变窗口的显示大小，捕获的画面仍保留游戏的分辨率和比例。输出画质在直播或录屏软件中另行选择。
- **暂停画面** 会停在当前画面；点击 **开始 / 继续** 即可恢复。
- 点击 **结束共享** 或预览窗口的 **X** 可关闭预览。再次捕获时，点击 **开始 / 继续**，然后在共享或录屏软件中重新选择新出现的窗口。

## 共享声音

需要共享应用声音时，请使用 Windows 11，并先安装一次 [VB-CABLE](https://vb-audio.com/Cable/)：

1. 点击 **安装声音组件**，下载 Windows 安装包。
2. 解压后，以管理员身份运行安装程序，并按提示重启电脑。
3. 将耳机或音箱保留为 Windows 的默认输出设备。重新打开本工具，点击 **刷新列表**。

在 **共享声音的应用** 中勾选 FFXIV、音乐播放器，或同时勾选多个应用。找不到应用时，先让它播放声音，再点击 **刷新列表**。

在共享或录屏软件中，打开 **FFXIV Clean Stream** 的音频采集：

- **Discord：** 打开应用声音选项。
- **OBS：** 在窗口采集中启用 **Capture Audio（捕获音频）**（如有），或添加[应用程序音频采集（Application Audio Capture）](https://obsproject.com/kb/application-audio-capture-guide)，选择 **FFXIV Clean Stream**。

如果只想捕获勾选的应用，请避免同时采集桌面音频。

**本地预览静音** 只关闭你自己听到的额外预览声音，不影响观众听到的声音，也不改变游戏或播放器本来的声音。如果听到两份声音，保持勾选即可。

## 遇到问题

- **仍然看到悬浮界面：** 确认共享或录屏软件捕获的是 **FFXIV Clean Stream**。重启 FFXIV，等悬浮界面显示后，再启动本工具。
- **没有声音：** 检查勾选的应用，完成 VB-CABLE 安装，并在共享或录屏软件中打开 Clean Stream 的音频采集。
- **出现错误：** 点击 **复制错误**，把内容粘贴到 [问题反馈](https://github.com/k1miyama/ffxiv-clean-stream/issues/new/choose) 中。也可以点击 **保存报告**，将 `.txt` 文件作为附件发送。
- **共享画面卡顿：** 保存一份报告，切回 FFXIV 正常游玩约 10 秒，再保存第二份报告。在问题反馈中附上这两个 `.txt` 文件。
- **Discord 协助：** [https://discord.gg/X7PM9FzxBc](https://discord.gg/X7PM9FzxBc)

## 更新

先关闭 FFXIV 和本工具，再一起替换 EXE 和 DLL 文件。之后按 **开始共享** 的步骤重新启动。
