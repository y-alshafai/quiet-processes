# Quiet Processes

Quiet Processes is a lightweight Windows 11 process monitor by Yamen Alshafai, the designer of [Quiet Switch](https://github.com/y-alshafai/quiet-switch). See system and user apps, expand process trees, and sort by memory. Hover over the tray icon to manage an app without opening the full window.

## Download Trial 0.5

| Windows 11 PC | Portable ZIP |
| --- | --- |
| ARM64, including Snapdragon | [Download ARM64](https://github.com/y-alshafai/quiet-processes/releases/download/v0.5/Quiet-Processes-Trial-0.5-Portable-ARM64.zip) |
| x64, including Intel and AMD | [Download AMD64](https://github.com/y-alshafai/quiet-processes/releases/download/v0.5/Quiet-Processes-Trial-0.5-Portable-AMD64.zip) |

Extract the ZIP and open **QuietProcesses.exe**. The executable is unsigned. The [release notes and SHA-256 checksums](https://github.com/y-alshafai/quiet-processes/releases/tag/v0.5) include the matching source archive and test coverage.

## Test and give feedback

Try the tray controls, sort by memory, and switch between English, Français, and العربية. Use [GitHub Issues](https://github.com/y-alshafai/quiet-processes/issues/new/choose) to report a bug, share a test result, or suggest an improvement. Include your Windows version, processor architecture, and steps to reproduce. Describe whether you were running with standard or administrator access. Remove sensitive paths and command-line arguments from any report or screenshot.

## Use the portable trial

Extract the ZIP and open **QuietProcesses.exe**. Close the window to keep the app in the notification area. Hover over the tray icon for the quick panel or click the icon to focus the panel. Use **Open window** for the full monitor. Right-click the tray icon and choose **Exit Quiet Processes** to quit. Windows may place the icon under **Show hidden icons**.

- Blue names identify app rows that can expand. Use the arrow or the Right key to expand them. **View** can expand or collapse all apps and show the Scope and Threads columns. Each row represents a real process. App families use executable names and inferred parent links. Creation times help rule out reused parent PIDs where Windows exposes them.
- The **System** and **User apps** tabs are the only process categories. System includes known Windows components, services, session-zero processes, and recognized Windows background executables. The grouping is inferred from the process inventory and available paths. **App** shows a familiar name where available and otherwise uses the filename without `.exe`. **Executable** always shows the actual name reported by Windows. Search by either name or exact PID. The full window also has optional window-state filters.
- Choose **Details** for available identity, architecture, command line, memory, accumulated CPU time, I/O, handles, and executable version information. Command lines can contain private information. Only the executable name is used when you explicitly choose **Search executable name online**.
- Choose **Run app** to pick an executable. **Run this executable** starts a selected executable with its default startup behavior. **Open file location** shows the file in Explorer. **Bring app window forward** focuses an available app window.
- **Close app windows** sends a normal close request. **End process** requires confirmation and targets one process. Save work first. Windows restricts some detail and management actions, including on protected processes.
- The tray panel opens with app families collapsed. Expand any family to see its individual processes, or search for an exact PID. Select a row to activate its window, close it normally, or end it with confirmation. A background user app with an executable path can offer **Run**.
- Use **Top memory** in either view to show the biggest RAM users first. In the full window, **CPU** and **Memory** also sort via their column headings. Collapsed rows show family totals. Expanded rows show individual process values. Memory is the working set, the RAM currently resident for that process. Shared pages can be counted more than once in a family total. A tilde marks a partial total. **PC RAM** shows physical memory used and total capacity for the computer. The activity panel records up to 25 samples for the selected process or collapsed app. [Windows process working set](https://learn.microsoft.com/en-us/windows/win32/procthread/process-working-set)
- **Verify publisher offline** checks the current file using Windows Authenticode and installed catalogs. **Prefer efficiency** applies an EcoQoS preference. **Use Windows default** clears the execution-speed override. **Startup** lists startup folders and Run entries and links to Windows Startup settings, where you can review enabled status and make changes.
- **Appearance** offers the Quiet Switch system, light, and dark palette with sage, blue, violet, and amber accents. The rounded menus, **Help**, and **About** use the active theme. Use **Appearance > Language** to choose English, Français, or العربية. The app remembers the language and theme. Arabic labels and reports use right-to-left reading, and executable names and paths retain their original text.
- Live refresh runs every five seconds while the main window or tray panel is visible. Use **F5** for a manual refresh and **Ctrl+F** to focus search.

## Build and test

Run this from the source directory with Docker Desktop in Linux container mode.

```powershell
docker buildx build --platform linux/arm64 --progress plain --output type=local,dest=release .
docker buildx build --platform linux/amd64 --build-arg MODEL_SANITIZERS=undefined --progress plain --output type=local,dest=release-amd64-container .
```

Docker runs the shared C++ model tests under AddressSanitizer and UndefinedBehaviorSanitizer by default. The second command selects UndefinedBehaviorSanitizer for an emulated AMD64 Linux container on an Arm host, where AddressSanitizer can fail to initialize its allocator. Coverage includes classification, search, CPU deltas, reused PIDs, resource totals, sorting, cyclic parent links, a 10,000-process list, and the translation catalog. Each build cross-compiles Windows ARM64 and AMD64 executables and verifies the PE machine types and runtime imports. Interactive Windows window, tray, and process control checks run on the Windows desktop. [Windows container guidance](https://learn.microsoft.com/en-us/virtualization/windowscontainers/quick-start/lift-shift-to-containers)

Run the Windows tests in an interactive Windows desktop session.

```powershell
.\release\arm64\WindowsTests.exe
python .\tests\desktop_smoke.py .\release\arm64\QuietProcesses.exe --timings
```

Use the `amd64` directory for x64. Keep `LaunchFixture.exe` next to `WindowsTests.exe`. The process tests launch, close, and force-end test fixtures, and check CPU and memory sampling, EcoQoS, signed and unsigned executable files, startup review, process identity, and handle use. The desktop tests cover system and user tabs, scroll controls, searches, process trees, the tray lifecycle, safe fixture management, and pausing while both views are hidden. They also switch between all three languages, check that localized process reports display correctly, verify author attribution and the GitHub destination, and restart to check saved preferences. The desktop tests restore the prior language and theme preferences after the run.

For the administrator acceptance check, start with standard access, choose **Run as administrator**, and approve the Windows prompt. Verify that **Administrator access** appears, the tray icon reopens the elevated window, and **Run app** passes the launch to the interactive Explorer shell.

## Implementation

The app uses a virtual native report control, background process snapshots, and event-driven tray and scroll controls. Detailed inspection, publisher checks, and startup review run in a short-lived invocation of the same executable. The portable ZIP needs only the app executable and its readme and notices.

## License

The source is available under the [MIT License](LICENSE). The release ZIPs include third-party notices for the bundled runtime components.

## Comparative and style audit

The previous demo kept resource use inside an individual process report. The main view now shows sortable CPU and working-set values and gives the selected process a compact activity view. The two tabs reclaim the full width for the list. The header uses less vertical space, related controls share a baseline, and the search and scope controls follow the same palette in light and dark modes. The quick panel uses Quiet Switch's rounded tray surface and slim scroll thumbs.

- Task Manager and Process Explorer informed the choice to put resource use and sorting in the main view. [Windows support tools](https://support.microsoft.com/en-au/accessibility/windows/use-a-screen-reader-to-navigate-windows-support-tools) · [Microsoft Process Explorer walkthrough](https://learn.microsoft.com/en-us/shows/defrag-tools/2-process-explorer)
- System Informer informed the selected-process history and local signature review. [System Informer features](https://github.com/winsiderss/systeminformer) · [System Informer changelog](https://github.com/winsiderss/systeminformer/blob/master/CHANGELOG.txt)
- Windows Startup settings and Autoruns informed the startup review workflow. [Sysinternals Autoruns](https://learn.microsoft.com/en-us/sysinternals/downloads/autoruns)
