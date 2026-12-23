# SPDX-License-Identifier: BSD-2-Clause-Patent
# Dual-target build for the OPD2515 installer LVGL UI.
#   make host-native      — clang/gcc on the build host, memory display (--headless)
#   make aarch64-static   — cross + fbdev/evdev; SKIP (exit 0) if no toolchain
#
# Third-party trees are downloaded into installer/ui/third_party/ with sha256
# pins. Override with LVGL_SRC_DIR / CJSON_SRC_DIR if you already have sources.

UI_ROOT   := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BUILD     := $(UI_ROOT)/build
TP        := $(UI_ROOT)/third_party

LVGL_VERSION  := 9.2.2
LVGL_URL      := https://github.com/lvgl/lvgl/archive/refs/tags/v$(LVGL_VERSION).tar.gz
LVGL_SHA256   := 129b4e00e06639fa79d7e8a6cab3c1ecce2445b1a246652ccd34f22e7b17ad6f

CJSON_VERSION := 1.7.18
CJSON_URL     := https://github.com/DaveGamble/cJSON/archive/refs/tags/v$(CJSON_VERSION).tar.gz
CJSON_SHA256  := 3aa806844a03442c00769b83e99970be70fbef03735ff898f4811dd03b9f5ee5

LVGL_SRC_DIR  ?= $(TP)/lvgl-$(LVGL_VERSION)
CJSON_SRC_DIR ?= $(TP)/cJSON-$(CJSON_VERSION)

HOST_CC ?= $(CC)
ifeq ($(strip $(HOST_CC)),)
HOST_CC := clang
endif
CROSS_CC ?= aarch64-linux-gnu-gcc

UNAME_S := $(shell uname -s)

COMMON_CFLAGS := -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-D_GNU_SOURCE -DLV_CONF_INCLUDE_SIMPLE \
	-I$(UI_ROOT) -I$(UI_ROOT)/src \
	-I$(LVGL_SRC_DIR) -I$(CJSON_SRC_DIR)
COMMON_LDFLAGS := -pthread
ifeq ($(UNAME_S),Linux)
COMMON_LDFLAGS += -lm
endif

APP_SRCS := \
	$(UI_ROOT)/src/main.c \
	$(UI_ROOT)/src/app.c \
	$(UI_ROOT)/src/proto.c \
	$(UI_ROOT)/src/backend_io.c \
	$(UI_ROOT)/src/headless.c \
	$(UI_ROOT)/src/screens/scr_router.c \
	$(UI_ROOT)/src/screens/scr_welcome.c \
	$(UI_ROOT)/src/screens/scr_capacity.c \
	$(UI_ROOT)/src/screens/scr_wifi.c \
	$(UI_ROOT)/src/screens/scr_payload_source.c \
	$(UI_ROOT)/src/screens/scr_progress.c \
	$(UI_ROOT)/src/screens/scr_error.c \
	$(UI_ROOT)/src/screens/scr_done.c

define find_lvgl_core
find "$(1)/src" -name '*.c' \
	! -path '*/drivers/*' \
	! -path '*/libs/thorvg/*' \
	! -path '*/libs/ffmpeg/*' \
	! -path '*/libs/freetype/*' \
	! -path '*/libs/tiny_ttf/*' \
	! -path '*/libs/lodepng/*' \
	! -path '*/libs/libpng/*' \
	! -path '*/libs/gif/*' \
	! -path '*/libs/qrcode/*' \
	! -path '*/libs/barcode/*' \
	! -path '*/libs/tjpgd/*' \
	! -path '*/libs/lz4/*' \
	! -path '*/libs/rle/*' \
	! -path '*/libs/lz4/*' \
	! -path '*/draw/nema_gfx/*' \
	! -path '*/draw/nxp/*' \
	! -path '*/draw/renesas/*' \
	! -path '*/draw/vg_lite/*' \
	! -path '*/draw/dave2d/*' \
	! -path '*/osal/lv_os_pthread.c' \
	! -path '*/osal/lv_freertos.c' \
	! -path '*/osal/lv_windows.c' \
	! -path '*/osal/lv_os_custom.c' \
	! -path '*/osal/lv_cmsis_rtos2.c' \
	! -path '*/osal/lv_rtthread.c' \
	! -path '*/osal/lv_mqx.c'
endef

.PHONY: all host-native aarch64-static fetch-deps fetch-font clean

all: host-native

host-native: fetch-deps $(BUILD)/opd-installer-ui

aarch64-static:
	@if ! command -v $(CROSS_CC) >/dev/null 2>&1; then \
		echo "SKIP: aarch64-static (no $(CROSS_CC) on PATH)"; \
	else \
		$(MAKE) fetch-deps && $(MAKE) $(BUILD)/opd-installer-ui-aarch64; \
	fi

fetch-deps:
	@mkdir -p "$(TP)" "$(BUILD)"
	$(call fetch_one,$(LVGL_URL),$(LVGL_SHA256),$(LVGL_SRC_DIR),lvgl-$(LVGL_VERSION),$(LVGL_VERSION))
	$(call fetch_one,$(CJSON_URL),$(CJSON_SHA256),$(CJSON_SRC_DIR),cJSON-$(CJSON_VERSION),$(CJSON_VERSION))

# Noto Sans CJK is not vendored (multi-megabyte). Optional download hook:
#   make fetch-font NOTO_CJK_URL='https://...'
NOTO_CJK_URL ?=
fetch-font:
ifeq ($(NOTO_CJK_URL),)
	@echo "SKIP: Noto CJK not vendored. Pass NOTO_CJK_URL=... to download into third_party/fonts/"
else
	mkdir -p "$(TP)/fonts"
	curl -fsSL -o "$(TP)/fonts/NotoSansSC-Regular.otf" "$(NOTO_CJK_URL)"
	@echo "downloaded $(TP)/fonts/NotoSansSC-Regular.otf"
endif

define sha256_of
$(shell if command -v sha256sum >/dev/null 2>&1; then sha256sum "$(1)" | awk '{print $$1}'; else shasum -a 256 "$(1)" | awk '{print $$1}'; fi)
endef

define fetch_one
	@src_dir="$(3)"; \
	if [ -d "$$src_dir/src" ] || [ -f "$$src_dir/cJSON.c" ]; then \
		echo "deps: using $$src_dir"; \
	else \
		tgz="$(TP)/$(4).tar.gz"; \
		echo "deps: fetching $(5) -> $$tgz"; \
		curl -fsSL -o "$$tgz" "$(1)"; \
		if command -v sha256sum >/dev/null 2>&1; then \
			actual=$$(sha256sum "$$tgz" | awk '{print $$1}'); \
		else \
			actual=$$(shasum -a 256 "$$tgz" | awk '{print $$1}'); \
		fi; \
		if [ "$$actual" != "$(2)" ]; then \
			echo "SHA256 mismatch for $(4): got $$actual want $(2)" >&2; \
			exit 1; \
		fi; \
		tar -xzf "$$tgz" -C "$(TP)"; \
		echo "deps: extracted $(4)"; \
	fi
endef

$(BUILD)/opd-installer-ui: fetch-deps $(APP_SRCS) $(UI_ROOT)/lv_conf.h
	@mkdir -p "$(BUILD)"
	$(HOST_CC) $(COMMON_CFLAGS) -DOPD_UI_HEADLESS_BUILD=1 \
		$(APP_SRCS) $(CJSON_SRC_DIR)/cJSON.c \
		$$($(call find_lvgl_core,$(LVGL_SRC_DIR))) \
		$(COMMON_LDFLAGS) -o $@
	@echo "built $@"

$(BUILD)/opd-installer-ui-aarch64: fetch-deps $(APP_SRCS) $(UI_ROOT)/lv_conf.h
	@mkdir -p "$(BUILD)"
	$(CROSS_CC) $(COMMON_CFLAGS) -static -DOPD_UI_FBDEV=1 \
		$(APP_SRCS) $(CJSON_SRC_DIR)/cJSON.c \
		$$($(call find_lvgl_core,$(LVGL_SRC_DIR))) \
		$(LVGL_SRC_DIR)/src/drivers/display/fb/lv_linux_fbdev.c \
		$(LVGL_SRC_DIR)/src/drivers/evdev/lv_evdev.c \
		-static -pthread -lm -o $@
	@echo "built $@"

clean:
	rm -rf "$(BUILD)"
