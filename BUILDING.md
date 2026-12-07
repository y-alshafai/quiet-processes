# Building and testing Quiet Processes

Quiet Processes uses C++20 and the Windows API. Build from the repository root with Docker Desktop in Linux container mode:

~~~powershell
docker buildx build --progress plain --output type=local,dest=release .
~~~

The build runs the model and localization tests and cross-compiles Windows ARM64 and x64 (AMD64) executables. It checks the resulting executable architecture and runtime imports.

The model tests use AddressSanitizer and UndefinedBehaviorSanitizer by default. If AddressSanitizer cannot start in an emulated Linux AMD64 container on an Arm host, select UndefinedBehaviorSanitizer explicitly:

~~~powershell
docker buildx build --platform linux/amd64 --build-arg MODEL_SANITIZERS=undefined --progress plain --output type=local,dest=release .
~~~

## Windows tests

Run these commands from an interactive Windows 11 desktop. For x64, use `release\amd64` in place of `release\arm64`.

~~~powershell
.\release\arm64\WindowsTests.exe
python .\tests\desktop_smoke.py .\release\arm64\QuietProcesses.exe --timings
~~~

Keep `LaunchFixture.exe` next to `WindowsTests.exe`. The Windows tests exercise process inspection and control against test fixtures. The desktop tests cover the main window, tray, and language settings.

For a separate administrator check, use **Run as administrator** in the app. Confirm that administrator access appears in the window, the tray icon reopens the elevated window, and **Run app** opens the selected program through the interactive Windows shell.

Remove account names, local paths, command lines, and other personal data before attaching logs or screenshots to an issue.
