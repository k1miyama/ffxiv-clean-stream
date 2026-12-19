# FFXIV Clean Stream

[简体中文](README.zh-CN.md)

Share or record a separate FFXIV window while keeping overlays visible in your own game window.

![FFXIV Clean Stream controls in English](assets/screenshots/controls-en.png)

## Start sharing

1. Extract the download. Keep `FfxivCleanStream.exe` and `FfxivCleanStreamHook64.dll` together.
2. Start FFXIV in DirectX 11 mode. Wait until your overlays are visible.
3. Open `FfxivCleanStream.exe`. Use **Language / 语言** to choose English or 简体中文.
4. Under **Apps to share**, check the apps whose sound you want to share. Leave all unchecked for video only.
5. Click **Start / Resume** and wait for the preview to appear.
6. In your screen-sharing, streaming, or recording software, select the window named **FFXIV Clean Stream**.

- **Discord:** share the **FFXIV Clean Stream** window.
- **OBS:** add [Window Capture](https://obsproject.com/kb/window-capture-sources) and select **FFXIV Clean Stream**.

Do not select the game, your whole screen, or the controls window. Check that the captured window hides the overlay before sharing or recording.

If the app cannot access FFXIV, close it, right-click `FfxivCleanStream.exe`, and choose **Run as administrator**.

## How it works

<img src="assets/diagrams/capture-en.png" width="670" alt="Clean Stream copies the game frame before supported overlays are drawn. The overlays stay visible in your game window.">

## Window size and controls

- Choose **Match game**, **1920 × 1080**, or **1280 × 720** in the window-size list.
- You can still drag the preview's edges or maximize it; the list then shows **Custom**.
- This changes only the displayed window size. The captured frame keeps the game's resolution and aspect ratio. Choose output quality separately in your streaming or recording software.
- **Pause capture** freezes the preview. **Start / Resume** continues it.
- **End stream** or the preview's **X** closes the preview. To capture it again, click **Start / Resume** and select the new window in your sharing or recording software.

## Share sound

For app audio, use Windows 11 and install [VB-CABLE](https://vb-audio.com/Cable/) once:

1. Click **Set up stream audio** and download the Windows package.
2. Extract it, run its installer as administrator, and restart Windows as instructed.
3. Keep your headphones or speakers as Windows' default output. Reopen Clean Stream and click **Refresh apps**.

Check FFXIV, a music app, or both under **Apps to share**. Start playback and click **Refresh apps** if an app is missing.

Enable audio capture for **FFXIV Clean Stream** in your sharing or recording software:

- **Discord:** turn on application sound.
- **OBS:** enable **Capture Audio** in Window Capture if available, or add [Application Audio Capture](https://obsproject.com/kb/application-audio-capture-guide) and select **FFXIV Clean Stream**.

To capture only the selected apps, avoid also capturing desktop audio.

**Mute local preview** silences only the extra preview sound you hear. Viewers still hear the selected apps, and the apps' normal sound stays unchanged. Leave it checked if you hear sound twice.

## If something goes wrong

- **Overlay still visible:** make sure your sharing or recording software is capturing **FFXIV Clean Stream**. Restart FFXIV, wait for the overlay, then start Clean Stream again.
- **No sound:** check the selected apps, finish VB-CABLE setup, and enable audio capture for Clean Stream in your sharing or recording software.
- **An error appears:** click **Copy error** and paste it into a [bug report](https://github.com/k1miyama/ffxiv-clean-stream/issues/new/choose). You can also click **Save report** and attach the `.txt` file.
- **The sharing window stutters:** save a report, return to FFXIV and play normally for about 10 seconds, then save another. Attach both `.txt` files to your bug report.
- **Support Discord:** [https://discord.gg/X7PM9FzxBc](https://discord.gg/X7PM9FzxBc)

## Update

Close FFXIV and Clean Stream before replacing the EXE and DLL together. Then follow **Start sharing** again.
