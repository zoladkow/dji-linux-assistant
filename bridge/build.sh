#!/bin/sh
# Build the bridge: the Linux daemon (djibridged) and the 32-bit Windows shim DLL
# (libusb0_dji.dll) that DJIService.exe loads inside the Wine prefix, plus a test tool.
#
# Toolchain needed:
#   - gcc + pkg-config + libusb-1.0 development headers   (for djibridged)
#   - i686-w64-mingw32-gcc (MinGW-w64, 32-bit)            (for the DLL + shimtest.exe)
# On Fedora:        sudo dnf install gcc pkgconf-pkg-config libusb1-devel mingw32-gcc
# On Debian/Ubuntu: sudo apt install gcc pkg-config libusb-1.0-0-dev gcc-mingw-w64-i686
# Or build inside a container/distrobox that has them.
set -e; cd "$(dirname "$0")"; mkdir -p out
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-missing-field-initializers -Wno-misleading-indentation \
    ${SAN:+-g -fsanitize=$SAN} -o "out/djibridged${SAN:+-$SAN}" djibridged.c \
    $(pkg-config --cflags --libs libusb-1.0) -lpthread
gcc -std=gnu11 -O2 -Wall -Wextra ${SAN:+-g -fsanitize=$SAN} -o out/dumltest dumltest.c
out/dumltest
i686-w64-mingw32-gcc -std=gnu11 -O2 -Wall -Wextra -Wno-missing-field-initializers \
    -Wno-misleading-indentation -shared -static-libgcc -o out/libusb0_dji.dll shim.c shim.def -lws2_32 -luser32
i686-w64-mingw32-gcc -std=gnu11 -O2 -Wall -static-libgcc -o out/shimtest.exe shimtest.c -luser32
echo "built: out/djibridged, out/libusb0_dji.dll, out/shimtest.exe"
