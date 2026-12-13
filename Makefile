CXX_LINUX ?= g++
CXX_WIN   ?= x86_64-w64-mingw32-g++-posix
WINDRES   ?= x86_64-w64-mingw32-windres
CXXFLAGS  ?= -std=c++23 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -Wno-unknown-pragmas -Ithird_party

.PHONY: all linux windows test clean

all: linux windows

linux:
	$(CXX_LINUX) $(CXXFLAGS) -pthread src/main.cpp -ldl -o tsb_linux

build/app_icon.o: src/app.rc winres/app_icon.ico
	mkdir -p build
	$(WINDRES) src/app.rc -O coff -o build/app_icon.o

windows: build/app_icon.o
	$(CXX_WIN) $(CXXFLAGS) -mwindows -pthread -static -static-libgcc -static-libstdc++ \
		src/main.cpp build/app_icon.o \
		-lws2_32 -liphlpapi -lpsapi -lshell32 -lole32 -luuid -luser32 -lgdi32 -ldwmapi -lcomdlg32 -lbcrypt -lmfplat -lmfreadwrite -lmfuuid -lwindowscodecs \
		-o tsb-cpp-.exe

test:
	$(CXX_LINUX) $(CXXFLAGS) -pthread tests/test_tsb_cpp.cpp -ldl -o test_tsb_cpp
	./test_tsb_cpp

clean:
	rm -f tsb_linux tsb.exe tsb-cpp-.exe test_tsb_cpp build/app_icon.o
