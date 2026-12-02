# CalcChat for the TI-84 Plus CE
# Build: make            (requires the CE C/C++ toolchain, CEdev, on PATH)

NAME = CALCHAT
ICON = icon.png
DESCRIPTION = "CalcChat"
COMPRESSED = YES
ARCHIVED = YES

EXTRA_CSOURCES = ../shared/frame.c ../shared/payload.c

CFLAGS = -Wall -Wextra -Oz -I../shared
CXXFLAGS = -Wall -Wextra -Oz -I../shared

include $(shell cedev-config --makefile)
