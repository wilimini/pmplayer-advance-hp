# Build WiliMini Media Engine H.264 High Profile decoder library & kernel ME bridge
# Override FFMPEG_PREFIX, FFMPEG_SOURCE, and FFMPEG_BUILD on the command line or environment.

PSPSDK := $(shell psp-config --pspsdk-path)
CC := psp-gcc
CXX := psp-g++
AR := psp-ar
RANLIB := psp-ranlib
PRXGEN := psp-prxgen
FIXUP := psp-fixup-imports
BUILD_EXPORTS := psp-build-exports

ME_CORE_ROOT := ../third_party/psp-media-engine-custom-core
OPEN_AVC_ROOT := ../third_party/open-psp-avc
ME_INC_DIR := build/me_inc
BUILD_DIR := build

FFMPEG_PREFIX ?= ../build/ffmpeg-install
FFMPEG_SOURCE ?= ../build/ffmpeg-source
FFMPEG_BUILD ?= ../build/ffmpeg-build

DECODER_DEFS := \
	-D_POSIX_C_SOURCE=200809L \
	-DPSP_BUILD_ID=\"pmplayer-advance-hp\" \
	-DPSP_AUDIO_ADAPTIVE=1 \
	-DPSP_AUDIO_VIDEO_LEAD_US=800000 \
	-DPSP_INTEGER_UNALIGNED_COPY=0 \
	-DPSP_UNROLLED_AVG=0 \
	-DPSP_SKIP_FRAME=0 \
	-DPSP_SKIP_LOOP_FILTER=48 \
	-DPSP_PACKED_CHROMA=1 \
	-DPSP_ME_PIPELINE=1 \
	-DBILI_PPSSPP_SCE_MPEG=0 \
	-DBILI_EXTENDED_FEATURES=1 \
	-D_PSP_FW_VERSION=660

DECODER_INCS := \
	-I. \
	-Iplatform/include \
	-Idecoder/include \
	-Idecoder/src \
	-Idecoder/me \
	-I$(FFMPEG_BUILD) \
	-I$(FFMPEG_SOURCE) \
	-I$(FFMPEG_SOURCE)/libavcodec \
	-I$(FFMPEG_PREFIX)/include \
	-I$(ME_INC_DIR) \
	-I$(ME_CORE_ROOT) \
	-I$(OPEN_AVC_ROOT)/include \
	-I$(OPEN_AVC_ROOT)/src \
	-I$(PSPSDK)/include

COMMON_CFLAGS := -O2 -G0 -Wall $(DECODER_DEFS) $(DECODER_INCS)
COMMON_CXXFLAGS := -O2 -G0 -std=c++17 -fno-exceptions -fno-rtti -Wall $(DECODER_DEFS) $(DECODER_INCS)

# --- Kernel ME bridge PRX (me_bridge_custom_core.prx) ---
ME_BRIDGE_SRCS_C := \
	decoder/me/custom_core_bridge.c \
	decoder/me/custom_core_runtime.c \
	platform/src/wili_sys_kernel.c \
	$(ME_CORE_ROOT)/me-lib.c

ME_BRIDGE_OBJS := \
	$(BUILD_DIR)/me_custom_core_bridge.o \
	$(BUILD_DIR)/me_custom_core_runtime.o \
	$(BUILD_DIR)/me_wili_sys_kernel.o \
	$(BUILD_DIR)/me_lib.o \
	$(BUILD_DIR)/me_syscon_avc_stub.o \
	$(BUILD_DIR)/me_exports.o

ME_BRIDGE_CFLAGS := -O2 -G0 -Wall -ffunction-sections -fdata-sections \
	-D_PSP_FW_VERSION=660 -D__PSP__ \
	-I. -Iplatform/include -Idecoder/me -I$(ME_CORE_ROOT) -I$(ME_INC_DIR) -I$(PSPSDK)/include

# --- User-mode High Profile decoder library (libhpdecoder.a) ---
LIB_OBJS := \
	$(BUILD_DIR)/vfpu_dsp.o \
	$(BUILD_DIR)/audio_vfpu.o \
	$(BUILD_DIR)/me_lab.o \
	$(BUILD_DIR)/me_entry.o \
	$(BUILD_DIR)/me-core-mapping.o \
	$(BUILD_DIR)/me_frame_pipeline.o \
	$(BUILD_DIR)/mefp_recon.o \
	$(BUILD_DIR)/me_avc_mc.o \
	$(BUILD_DIR)/player.o \
	$(BUILD_DIR)/psp_device.o \
	$(BUILD_DIR)/wili_log.o \
	$(BUILD_DIR)/wili_log_sink.o \
	$(BUILD_DIR)/wili_sys.o \
	$(BUILD_DIR)/ge_yuv_renderer.o \
	$(BUILD_DIR)/open_avc_edram.o \
	$(BUILD_DIR)/open_avc_bs.o \
	$(BUILD_DIR)/open_avc_headers.o \
	$(BUILD_DIR)/open_avc_dpb.o \
	$(BUILD_DIR)/open_avc_slice_hw.o \
	$(BUILD_DIR)/open_avc_core.o \
	$(BUILD_DIR)/open_avc_worker.o \
	$(BUILD_DIR)/open_avc_bridge.o

.PHONY: all clean dirs

all: dirs me_bridge_custom_core.prx libhpdecoder.a

dirs:
	@mkdir -p $(BUILD_DIR) $(ME_INC_DIR)
	@ln -sfn "$(abspath $(ME_CORE_ROOT))" "$(ME_INC_DIR)/me-core-mapper"

# Kernel ME bridge exports & stubs
$(BUILD_DIR)/me_exports.c: decoder/me/exports.exp | dirs
	$(BUILD_EXPORTS) -b $< > $@

$(BUILD_DIR)/me_exports.o: $(BUILD_DIR)/me_exports.c
	$(CC) $(ME_BRIDGE_CFLAGS) -c $< -o $@

$(BUILD_DIR)/me_custom_core_bridge.o: decoder/me/custom_core_bridge.c | dirs
	$(CC) $(ME_BRIDGE_CFLAGS) -c $< -o $@

$(BUILD_DIR)/me_custom_core_runtime.o: decoder/me/custom_core_runtime.c | dirs
	$(CC) $(ME_BRIDGE_CFLAGS) -DDISABLE_AVC_CONFIG -fno-tree-loop-distribute-patterns -fno-builtin -c $< -o $@

$(BUILD_DIR)/me_wili_sys_kernel.o: platform/src/wili_sys_kernel.c | dirs
	$(CC) $(ME_BRIDGE_CFLAGS) -c $< -o $@

$(BUILD_DIR)/me_lib.o: $(ME_CORE_ROOT)/me-lib.c | dirs
	$(CC) $(ME_BRIDGE_CFLAGS) -c $< -o $@.raw
	psp-objcopy --strip-unneeded -R '.pdr' -R '.text.meLibLoadPrx*' -R '.text.writePrx*' -R '.text.meLibAllocUncached32*' $@.raw $@
	rm -f $@.raw

$(BUILD_DIR)/me_syscon_avc_stub.o: decoder/me/syscon_avc_stub.S | dirs
	$(CC) $(ME_BRIDGE_CFLAGS) -c $< -o $@

me_bridge_custom_core.prx: $(ME_BRIDGE_OBJS)
	$(CC) -G0 -nostdlib -Wl,-q,-T$(PSPSDK)/lib/linkfile.prx -Wl,-zmax-page-size=128 \
		-Wl,--gc-sections -Wl,-u,__library_exports \
		$(ME_BRIDGE_OBJS) -L$(PSPSDK)/lib -lpsppower -lpspkernel -lpspsdk -lpspmodinfo -lgcc \
		-o $(BUILD_DIR)/me_bridge_custom_core.elf
	$(FIXUP) $(BUILD_DIR)/me_bridge_custom_core.elf
	$(PRXGEN) $(BUILD_DIR)/me_bridge_custom_core.elf $@

# User-mode decoder objects
$(BUILD_DIR)/vfpu_dsp.o: decoder/src/vfpu_dsp.c | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/audio_vfpu.o: decoder/src/audio_vfpu.c | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/me_lab.o: decoder/me/me_lab.S | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/me_entry.o: decoder/me/me_entry.S | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/me-core-mapping.o: $(ME_CORE_ROOT)/me-core-mapping.c | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/me_frame_pipeline.o: decoder/src/me_frame_pipeline.c | dirs
	$(CC) $(COMMON_CFLAGS) -O3 -c $< -o $@

$(BUILD_DIR)/mefp_recon.o: decoder/src/mefp_recon.c | dirs
	$(CC) $(COMMON_CFLAGS) -O3 -c $< -o $@

$(BUILD_DIR)/me_avc_mc.o: decoder/src/me_avc_mc.c | dirs
	$(CC) $(COMMON_CFLAGS) -O3 -fno-tree-loop-distribute-patterns -fno-builtin -c $< -o $@

$(BUILD_DIR)/player.o: decoder/src/player.c | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/psp_device.o: platform/src/psp_device.c | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/wili_log.o: platform/src/wili_log.c | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/wili_log_sink.o: platform/src/wili_log_sink.c | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/wili_sys.o: platform/src/wili_sys.S | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD_DIR)/ge_yuv_renderer.o: ge_yuv_renderer.cpp | dirs
	$(CXX) $(COMMON_CXXFLAGS) -c $< -o $@

OPEN_AVC_CFLAGS := -O2 -G0 -Wall -Wextra -Wno-unused-parameter -std=gnu99 \
	-ffunction-sections -fdata-sections -fno-tree-loop-distribute-patterns -fno-builtin \
	-I$(OPEN_AVC_ROOT)/include -I$(OPEN_AVC_ROOT)/src

$(BUILD_DIR)/open_avc_edram.o: $(OPEN_AVC_ROOT)/src/avc_edram.c | dirs
	$(CC) $(OPEN_AVC_CFLAGS) -c $< -o $@

$(BUILD_DIR)/open_avc_bs.o: $(OPEN_AVC_ROOT)/src/avc_bs.c | dirs
	$(CC) $(OPEN_AVC_CFLAGS) -c $< -o $@

$(BUILD_DIR)/open_avc_headers.o: $(OPEN_AVC_ROOT)/src/avc_headers.c | dirs
	$(CC) $(OPEN_AVC_CFLAGS) -c $< -o $@

$(BUILD_DIR)/open_avc_dpb.o: $(OPEN_AVC_ROOT)/src/avc_dpb.c | dirs
	$(CC) $(OPEN_AVC_CFLAGS) -c $< -o $@

$(BUILD_DIR)/open_avc_slice_hw.o: $(OPEN_AVC_ROOT)/src/avc_slice_hw.c | dirs
	$(CC) $(OPEN_AVC_CFLAGS) -c $< -o $@

$(BUILD_DIR)/open_avc_core.o: $(OPEN_AVC_ROOT)/src/open_avc.c | dirs
	$(CC) $(OPEN_AVC_CFLAGS) -c $< -o $@

$(BUILD_DIR)/open_avc_worker.o: decoder/src/open_avc_worker.c | dirs
	$(CC) $(OPEN_AVC_CFLAGS) -Idecoder/me -c $< -o $@

$(BUILD_DIR)/open_avc_bridge.o: decoder/src/open_avc_bridge.c | dirs
	$(CC) $(COMMON_CFLAGS) -c $< -o $@

libhpdecoder.a: $(LIB_OBJS)
	$(AR) rcs $@ $(LIB_OBJS)
	$(RANLIB) $@

clean:
	rm -rf $(BUILD_DIR) me_bridge_custom_core.prx libhpdecoder.a
