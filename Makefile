CC         ?= gcc
DECOMP_DIR ?= ../vampiromania-decomp-public
GAME_DIR   ?= ./game

CFLAGS_COMMON := -m64 -std=c11 -O2 -fwrapv -g -Wall -Wextra -Werror \
                 -D_DEFAULT_SOURCE \
                 -DVOG_DEFAULT_GAME_DIR='"$(GAME_DIR)"' \
                 -Iinclude \
                 -I$(DECOMP_DIR)/src/bb \
                 -I$(DECOMP_DIR)/src/blitzsys \
                 -I$(DECOMP_DIR)/src/game \
                 $(shell pkg-config --cflags sdl2 SDL2_mixer)

LDFLAGS := $(shell pkg-config --libs sdl2 SDL2_mixer) -lGL -lz -lm

BUILD_DIR := build

PORT_SRCS := \
	src/main.c \
	src/rt_core.c \
	src/rt_str_math.c \
	src/rt_file.c \
	src/rt_input.c \
	src/rt_audio.c \
	src/img_decode.c \
	src/ttf_font.c \
	src/rt_gfx_gl.c \
	src/rt_movie.c \
	src/rt_scene.c \
	src/b3d_3ds_loader.c \
	src/rt_collision.c \
	src/rt_cheats.c \
	src/rt_arrow.c \
	src/rt_savestate.c \
	src/rt_debug.c

DECOMP_SRCS := \
	$(DECOMP_DIR)/src/blitzsys/blitzsys.c \
	$(DECOMP_DIR)/src/bb/bb_data.c \
	$(DECOMP_DIR)/src/game/vog_globals.c \
	$(sort $(wildcard $(DECOMP_DIR)/src/game/[0-9][0-9]_*.c))

PORT_OBJS   := $(patsubst src/%.c,$(BUILD_DIR)/port/%.o,$(PORT_SRCS))
DECOMP_OBJS := $(patsubst $(DECOMP_DIR)/src/%.c,$(BUILD_DIR)/decomp/%.o,$(DECOMP_SRCS))

TARGET := vog

.PHONY: all clean selftest smoke hd-apply hd-verify hd-status

all: $(TARGET)

$(TARGET): $(PORT_OBJS) $(DECOMP_OBJS)
	$(CC) -m64 $(PORT_OBJS) $(DECOMP_OBJS) -o $@ $(LDFLAGS)

$(BUILD_DIR)/port/%.o: src/%.c include/vog_port.h include/vog_scene_int.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_COMMON) -c $< -o $@

$(BUILD_DIR)/decomp/%.o: $(DECOMP_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_COMMON) -c $< -o $@

selftest: $(TARGET)
	./$(TARGET) --selftest --game-dir $(GAME_DIR)

smoke: $(TARGET)
	./$(TARGET) --smoke 120 --game-dir $(GAME_DIR) --verbose

hd-apply:
	python3 tools/hd_patch.py apply --game-dir $(GAME_DIR) --patches-dir hd_patches --out-dir hd_gfx

hd-verify:
	python3 tools/hd_patch.py verify --game-dir $(GAME_DIR) --patches-dir hd_patches

hd-status:
	python3 tools/hd_patch.py status --game-dir $(GAME_DIR) --patches-dir hd_patches --hd-dir hd_gfx

clean:
	rm -rf $(BUILD_DIR) $(TARGET)
