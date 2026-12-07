# Quiet Processes

Quiet Processes is a portable Windows 11 process monitor. See what is running, find the biggest memory users, and manage apps from the tray.

## Download

Trial 0.5.1 is a prerelease. Find your architecture under **Settings > System > About > System type**, then choose a ZIP.

| Windows 11 architecture | Portable ZIP |
| --- | --- |
| ARM64 for Windows on Arm | [Download ARM64](https://github.com/y-alshafai/quiet-processes/releases/download/v0.5.1/Quiet-Processes-Trial-0.5.1-Portable-ARM64.zip) |
| x64 for 64-bit Intel and AMD PCs | [Download x64](https://github.com/y-alshafai/quiet-processes/releases/download/v0.5.1/Quiet-Processes-Trial-0.5.1-Portable-AMD64.zip) |

Extract the ZIP and open `QuietProcesses.exe`. The executable is unsigned. See the [release notes and SHA-256 checksums](https://github.com/y-alshafai/quiet-processes/releases/tag/v0.5.1).

## Use Quiet Processes

- Switch between **System** and **User apps**, expand app families, or search by name or PID.
- Select **Top memory** to sort by RAM use. In the full window, use the **CPU** and **Memory** columns to sort.
- Open **Details** to inspect a process. Select **Verify publisher offline** to check its signature using Windows.
- Click or hover over the tray icon for the quick panel. You can bring an app forward, ask it to close, or end a specific process after confirmation.
- Use **Appearance > Language** to choose English, French, or Arabic. To quit, right-click the tray icon and select **Exit Quiet Processes**.

Process details can contain private paths and command-line arguments. **Search executable name online** uses only the executable filename when you choose that action.

## Build and contribute

See [build and test instructions](BUILDING.md). To [report a bug or share trial feedback](https://github.com/y-alshafai/quiet-processes/issues/new/choose), include your app version, Windows version, architecture, and steps to reproduce. Remove personal paths, account names, and command lines from attachments.

Source licensed under the [MIT License](LICENSE).

Built by [Yamen Alshafai](https://github.com/y-alshafai).
