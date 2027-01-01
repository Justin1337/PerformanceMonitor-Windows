# Performance Monitor for Windows

A small native Windows widget for CPU, memory, GPU, disk, network and GPU temperature. Keep it on a second screen, choose the metrics you want and choose which games use Gaming mode.

[Download the latest release](https://github.com/Justin1337/PerformanceMonitor-Windows/releases/latest)

![Horizontal widget with CPU, memory and GPU history in the light Iris palette](docs/images/widget-light.png)

![Vertical widget showing CPU, RAM, GPU, disk, network and GPU temperature in the dark Ocean palette](docs/images/widget-dark.png)

*The examples use sample readings. Actual sensor availability depends on your hardware.*

## Get started

1. Download the `win-x64.exe` asset for 64-bit Windows or `win-x86.exe` for 32-bit Windows. The executable runs without an installer.
2. Save it in its own folder. For a permanent installation, name it `Monitoring.exe` before setting up shortcuts. Run it as your usual Windows user.
3. Right-click anywhere on the widget or its notification area icon and choose **Settings**.

| Tab | Controls |
| --- | --- |
| Metrics | Use **Show** for a reading and **Graph** for its history. Turning on a graph also turns on the reading. Hiding the reading turns off its graph. |
| Themes | Select System, Light or Dark and preview the widget palettes. |
| Appearance | Adjust colors, opacity, corners and fonts for values with or without graphs. |
| Behavior | Choose the layout, automatic sizing, dragging, always-on-top, Gaming button, clock and Windows startup. |

| Metrics | Themes |
| :---: | :---: |
| <img src="docs/images/metrics.png" alt="Metric and graph selection in Settings" width="370"> | <img src="docs/images/themes.png" alt="Light and dark modes, palette previews and Green graphs" width="370"> |

With **Horizontal** layout, each graph sits below its reading. With **Vertical** layout it sits alongside it. Switching off a graph leaves the reading visible. Only the selected graphs are drawn. A single dot marks the first sample, and gaps indicate missing readings.

**Same font with graphs** in **Appearance** keeps the value font, size and weight when you turn on a graph. Clear it to use a separate font. An upgrade keeps a previously customized graph font.

### Clock

![Clock above the vertical widget with a sample date and time](docs/images/widget-clock.png)

Turn on **Show clock** in **Settings → Behavior**. Choose **Above** or **Below** there or right-click either panel and open **Clock**. In the **Horizontal** layout you can also choose **Left** or **Right**. The widget remembers the position for each layout.

The clock follows the widget and uses its colors, opacity, corners and **Value font** family and italic setting. It shows the local time in 24-hour format and the date in your Windows regional format.

- **Left** and **Right** match the height of the metrics panel. **Time size** shows **Auto** and the clock text fits the available space, including when you add or remove graphs.
- **Above** and **Below** use the saved **Time size** slider value from 40% to 120%. It starts at 85%. The clock panel gets shorter or taller as you move the slider. Its width and date stay the same.
- **Time weight** ranges from Light to Black. Changing the weight leaves the panel height unchanged. Neither slider affects the metric text.

When you switch layouts near a screen edge, the two panels keep their outer margin as long as there is room. Choose **Clock → Off** to restore the saved widget position. The clock starts off and remembers your chosen side when hidden. If both panels cannot fit even with a smaller clock, only the metrics panel is shown until space becomes available.

### Themes and colors

**System** follows the Windows app theme. **Light** and **Dark** apply to the widget presets, settings, game picker and updates. Windows High Contrast takes precedence.

- **Ocean**, **Mint**, **Iris** and **Sunset** have matching light and dark colors for the background, readings, charts and buttons.
- **Desktop** uses the wallpaper on the widget's display. The app samples a small copy of a local still image or uses the Windows desktop color. It falls back to the Windows accent for unavailable images, slideshows and unsupported formats. Wallpaper processing stays on your PC. No screen capture is involved.
- **Custom** preserves your widget colors when you switch modes. Existing color settings are loaded here on upgrade. Choosing a preset leaves your custom colors intact. Editing a color under **Appearance** copies the visible palette into Custom and applies the edit. Presets have their own background opacity.

**Green graphs** is on by default. Change it in the right-click menu or under **Themes**. The line is bright green on dark backgrounds and a deeper green on light backgrounds. Turn it off to restore the palette or custom color. Choosing **Appearance → Graph** sets your own color and turns off **Green graphs**.

Under **Appearance → Colors**, choose **Buttons** to set the color of active switches and primary buttons. Choose **Gaming** to give the widget's Gaming button its own background. Text changes between black and white for contrast. **Reset buttons** restores the Windows accent and the original Gaming button background without changing other colors.

Turn on **Settings → Behavior → Drag to move** to move both panels together. Drag the clock or the metrics area to the desired display. The widget remembers its location relative to the monitor and adjusts when the available desktop changes.

Settings opens beside the widget or above or below it when space is limited. The panel stays in place while you change metrics, graphs, layout or colors. Close and reopen it to position it next to the widget again. **Hide widget** keeps the app in the notification area. Choose **Exit** to stop it.

## GPU temperature

Enable **GPU temperature** under **Settings → Metrics**. The widget uses NVML from the Windows system directory on supported NVIDIA devices. A dash indicates an unavailable reading. The widget installs no drivers or services.

## Gaming mode

Click the widget's **Gaming** button the first time you enable Auto. To edit your choices later, right-click the widget and open **Gaming mode → Manage games**.

| Mode | Which games use Auto? |
| --- | --- |
| Selected games | Only the games you check. A new game stays off until you select it. |
| All games | Recognized games, including new installations. Uncheck any game to exclude it. |

The picker reads local Steam, Epic Games, GOG and Ubisoft Connect installation records. Search by game or launcher, then click a row or press Space to toggle it. You can change the suggested executable if a game ships with several versions. **Browse** adds an unlisted game. Selecting games leaves them closed. In **All games**, if an executable override disappears after a game update, the widget uses the current launcher suggestion. An excluded installation stays excluded until you select it again. **Selected games** only uses the files you picked.

**Gaming · On** means Auto is waiting for a game. The widget checks the full executable path and Windows session. In **All games** mode, an unrecognized foreground program can trigger a background library refresh at most once per minute.

### Automatic power plan

To opt in, enable **Settings → Behavior → Start with Windows**, then right-click the widget and check **Gaming mode → Ultimate Performance**. Turn on Auto. The existing startup entry allows recovery at the next sign-in if both the widget and its recovery process stop unexpectedly.

- On AC power, the widget switches to the Windows **Ultimate Performance** plan when a selected game starts. It also detects a game already running when you enable Auto. Switching to another window keeps the plan active.
- Ending the game, turning off Auto, clearing **Ultimate Performance**, exiting the widget or unplugging AC power returns Windows to **Balanced**. A plan you select manually during play takes precedence. Closing one of two running games may briefly restore Balanced while the widget detects the remaining game.
- The widget requires a local console session and the Balanced plan. It reuses Ultimate Performance by its built-in ID, its widget-assigned ID or its name in English, German or the language reported by Windows for the template. An incomplete list or multiple matches prevent both setup and switching.
- If Ultimate Performance is missing, the widget makes **one setup attempt per local Windows profile** when a selected game needs it. It asks Windows to copy the built-in template to a fixed ID, then checks the result before switching. It never deletes a plan. Enabling Auto while idle leaves the current plan in place.
- If Windows blocks setup or you later remove the copy, add Ultimate Performance manually before the next game. Restarting or updating the widget does not repeat setup. Check the Gaming menu for status. **Retry recovery** restores an interrupted change.

### Adaptive game priority

Auto measures the eligible game in the foreground. When you switch games, it restores the previous game's priority and starts a fresh measurement window.

After about 30 seconds of usable samples, Auto can temporarily raise the game from Normal to Above Normal priority. This requires sustained CPU contention on AC power and a confirmed match between the game and its graphics adapter. A second instance, missing readings or a GPU bottleneck can prevent activation. This check runs independently of the power plan option. Results depend on the workload.

Turning Auto off, leaving the game or ending the session restores the previous priority. A recovery helper tracks changes in case the widget closes unexpectedly.

## Updates and local data

Choose **Check for updates** from the right-click menu. The widget contacts this project's public GitHub Releases API. It checks the release manifest signature, executable checksum, product, version and architecture before offering **Install**.

**Check scheduled** means the widget is tracking a running game or waiting for session recovery. Leave the update window open to resume automatically when the game exits and recovery finishes. Choosing **Cancel** or closing the window clears the pending check. The widget downloads an available update for verification and waits for you to choose **Install**. Ending a game does not automatically install an update.

**Install** applies the verified package and restarts the widget. For an installation under Program Files, approve the Windows prompt with the same account. Only the file exchange runs with administrator rights. Canceling the prompt keeps the current widget running. Choose **Install** to try again. A versioned backup remains beside the executable for protected installations.

Older builds that display **Manual installation** require a one-time replacement of the executable. Keep its original name and location. The `.manifest.txt` and `.sig` files are for the updater. The signature covers the release manifest and is separate from Windows Authenticode.

| Location | Contents |
| --- | --- |
| `%APPDATA%\MonitoringWidget` | Widget settings, selected games, exclusions and Auto preference |
| `%LOCALAPPDATA%\MonitoringWidget` | Priority and power plan recovery data and the one-time setup marker |
| `%LOCALAPPDATA%\MonitoringWidget-Update-<architecture>` | Downloaded update files |

Game discovery and sensor sampling run locally. Update requests do not include the list of games or sensor readings.

## Build from source

Use Visual Studio 2022 with Desktop development with C++, the MSVC v143 x64/x86 tools and a Windows SDK. Open `Monitoring.sln` or run the following commands in PowerShell 7 from the repository root.

```powershell
.\scripts\Build.ps1 -Platform x64 -Configuration Release
.\scripts\Build.ps1 -Platform x86 -Configuration Release
```

Each command rebuilds the solution and verifies the output's product information. Outputs are `x64\Release\Monitoring.exe` and `Release\Monitoring.exe`.

### Maintainer packaging

After verifying both Release builds, set `$tag` to the version in `Version.h` prefixed with `v` and run `.\scripts\Package.ps1 -Tag $tag -SigningThumbprint $thumbprint`. The signing certificate must be in the current user's Windows certificate store and match the public key in `UpdateKey.h`. The script packages the existing binaries with a signed manifest for each architecture under `artifacts\<tag>`. Publish all six files together as a stable release.

## License

[GNU Affero General Public License, version 3](LICENSE.txt)
