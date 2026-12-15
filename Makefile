# Build on Windows with MSYS2 (MINGW64 shell):
#   pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-SDL2 make
#   make
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS   := $(shell sdl2-config --libs)

ifeq ($(OS),Windows_NT)
  TARGET := ggfrontend.exe
else
  TARGET := ggfrontend
  LDLIBS_EXTRA := -ldl
endif

$(TARGET): frontend.c ggcore.c ggcore.h
	$(CC) $(CFLAGS) $(SDL_CFLAGS) frontend.c ggcore.c -o $@ $(SDL_LIBS) $(LDLIBS_EXTRA)

clean:
	rm -f ggfrontend ggfrontend.exe
.PHONY: clean
