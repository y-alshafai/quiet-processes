#!/bin/sh
set -eu

flags="-std=c++20 -Wall -Wextra -Wpedantic -Werror"
model_sanitizers=${MODEL_SANITIZERS:-address,undefined}
printf 'Model sanitizers: %s\n' "$model_sanitizers"
g++ $flags -g -O1 -fsanitize="$model_sanitizers" -fno-sanitize-recover=all -fno-omit-frame-pointer \
    src/process_model.cpp src/language.cpp tests/model_tests.cpp -o /tmp/quiet-processes-tests
/tmp/quiet-processes-tests

export PATH="/opt/llvm-mingw/bin:$PATH"
mkdir -p /release
cp /opt/llvm-mingw/LICENSE.TXT /release/ThirdPartyNotices.txt
windows="-DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNOMINMAX"
for pair in aarch64:arm64 x86_64:amd64; do
    arch=${pair%:*}
    label=${pair#*:}
    prefix="$arch-w64-mingw32"
    mkdir -p "/release/$label"
    "$prefix-windres" -i assets/QuietProcesses.rc -O coff -o "/tmp/$label-res.o"
    "$prefix-clang++" $flags $windows -Oz -flto -static -municode -mwindows -s -Wl,--no-insert-timestamp \
        src/main.cpp src/process_model.cpp src/win_processes.cpp src/win_details.cpp src/win_shell.cpp \
        src/scroll_rail.cpp src/details_worker.cpp src/win_diagnostics.cpp src/tray_panel.cpp \
        src/material.cpp src/material_menu.cpp src/language.cpp "/tmp/$label-res.o" \
        -lcomctl32 -ldwmapi -luxtheme -lshell32 -lgdi32 -lmsimg32 -ladvapi32 -lcomdlg32 -lole32 -loleaut32 -luuid -lwbemuuid -lversion -lwintrust -lcrypt32 \
        -o "/release/$label/QuietProcesses.exe"
    "$prefix-clang++" $flags $windows -O2 -static -municode -s \
        src/process_model.cpp src/win_processes.cpp src/win_details.cpp src/win_shell.cpp src/win_diagnostics.cpp src/language.cpp tests/windows_tests.cpp \
        -ldwmapi -ladvapi32 -lshell32 -lcomdlg32 -lole32 -loleaut32 -luuid -lwbemuuid -lversion -lwintrust -lcrypt32 \
        -o "/release/$label/WindowsTests.exe"
    "$prefix-clang++" $flags $windows -Oz -static -municode -mwindows -s \
        tests/launch_fixture.cpp -o "/release/$label/LaunchFixture.exe"
    llvm-readobj --file-headers --coff-imports "/release/$label/QuietProcesses.exe" > "/release/$label/pe.txt"
    if [ "$arch" = aarch64 ]; then
        machine=IMAGE_FILE_MACHINE_ARM64
    else
        machine=IMAGE_FILE_MACHINE_AMD64
    fi
    grep -q "Machine: $machine " "/release/$label/pe.txt"
    grep -q 'Subsystem: IMAGE_SUBSYSTEM_WINDOWS_GUI ' "/release/$label/pe.txt"
    if grep -Eq 'Name: (libc\+\+|libunwind|libwinpthread).*\.dll' "/release/$label/pe.txt"; then
        echo "Unexpected runtime dependency on $label"
        exit 1
    fi
    printf 'Verified %s Windows executable (%s bytes)\n' "$label" "$(wc -c < "/release/$label/QuietProcesses.exe")"
done
