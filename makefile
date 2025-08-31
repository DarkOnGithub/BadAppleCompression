# Makefile for Bad Apple Video Player (Ultra-Optimized)
# Uses CE C/C++ Toolchain for TI-83 Premium CE / TI-84 Plus CE

NAME = BADAPPLE
DESCRIPTION = "Bad Apple Video Player"
COMPRESSED = NO
ARCHIVED = YES

# Minimal compiler flags for TI-83 CE - disable LTO to prevent register allocation issues
CFLAGS = -Wall -Wextra -O1 -fomit-frame-pointer \
         -Wno-unused-parameter -Wno-unused-variable \
         -fno-lto
CXXFLAGS = -Wall -Wextra -O1 -fomit-frame-pointer \
          -Wno-unused-parameter -Wno-unused-variable \
          -fno-lto

# Source files
SOURCES = src/bad_apple_player.c
# Explicitly exclude the other source file
EXCLUDE_SOURCES = src/ti83ce_video_player.c

# Libraries to link (these will be loaded at runtime)
LIBRARIES = graphx fileioc keypadc libload

# Include the CE toolchain
include $(shell cedev-config --makefile)