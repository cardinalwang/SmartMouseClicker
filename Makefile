CXX ?= g++
MINGW_CXX ?= x86_64-w64-mingw32-g++
MINGW_WINDRES ?= x86_64-w64-mingw32-windres

COMMON_FLAGS = -std=c++17 -O2 -Wall -Wextra

WIN_SRCS = \
	src/win32/main.cpp \
	src/win32/TrayApp.cpp \
	src/win32/SettingsDialog.cpp \
	src/win32/OverlayRing.cpp \
	src/win32/UiContextProbe.cpp \
	src/win32/AppStorage.cpp

.PHONY: all test win64 clean

all: test win64

test:
	mkdir -p build
	$(CXX) $(COMMON_FLAGS) -Werror tests/test_core.cpp -o build/test_core
	./build/test_core

win64:
	mkdir -p build
	$(MINGW_WINDRES) -i MouseButtonClicker.rc -o build/MouseButtonClicker.res -O coff
	$(MINGW_CXX) $(COMMON_FLAGS) -municode -mwindows -static-libgcc -static-libstdc++ \
		$(WIN_SRCS) build/MouseButtonClicker.res \
		-o build/SmartMouseClicker.exe \
		-luser32 -lgdi32 -lshell32 -lcomctl32 -lole32 -loleaut32 -luuid -ladvapi32

clean:
	rm -rf build
