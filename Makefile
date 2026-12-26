# PMPlayer Advance HP - Root Build & Package Makefile
#
# Usage:
#   make FFMPEG_PREFIX=/path/to/ffmpeg-install \
#        FFMPEG_SOURCE=/path/to/ffmpeg-source \
#        FFMPEG_BUILD=/path/to/ffmpeg-build

FFMPEG_PREFIX ?= $(abspath build/ffmpeg-install)
FFMPEG_SOURCE ?= $(abspath build/ffmpeg-source)
FFMPEG_BUILD  ?= $(abspath build/ffmpeg-build)
DIST_DIR      ?= dist/PSP/GAME/PPA_HP

.PHONY: all libs hp_decoder ppa package clean

all: package

libs:
	$(MAKE) -C libmpeg
	$(MAKE) -C pspvideocodec
	$(MAKE) -C cooleyesBridge
	$(MAKE) -C libbufferedio.psp
	$(MAKE) -C libmp4info.psp
	$(MAKE) -C libmkvinfo.psp
	$(MAKE) -C libflv1info.psp
	$(MAKE) -C libflv2mpeg4.psp
	$(MAKE) -C opencore-amr.psp
	$(MAKE) -C ppa/miniconv
	$(MAKE) -C ppa/i18n

hp_decoder:
	$(MAKE) -C hp_decoder \
		FFMPEG_PREFIX="$(FFMPEG_PREFIX)" \
		FFMPEG_SOURCE="$(FFMPEG_SOURCE)" \
		FFMPEG_BUILD="$(FFMPEG_BUILD)"

ppa: libs hp_decoder
	$(MAKE) -C ppa -f Makefile.3xx \
		FFMPEG_PREFIX="$(FFMPEG_PREFIX)"

package: ppa
	rm -rf "$(DIST_DIR)"
	mkdir -p "$(DIST_DIR)/fonts" "$(DIST_DIR)/skins/default" "$(DIST_DIR)/skins/normal-en" "$(DIST_DIR)/skins/MHP"
	cp -f ppa/EBOOT.PBP "$(DIST_DIR)/"
	cp -f cooleyesBridge/cooleyesBridge.prx "$(DIST_DIR)/"
	cp -f hp_decoder/me_bridge_custom_core.prx "$(DIST_DIR)/"
	cp -f ppa/miniconv/miniconv.cjk.prx "$(DIST_DIR)/miniconv.prx"
	cp -f ppa/i18n/i18n.chs.prx "$(DIST_DIR)/i18n.prx"
	cp -f ppa/extra/*.prx "$(DIST_DIR)/"
	cp -f ppa/extra/config.xml "$(DIST_DIR)/config.xml"
	cp -f ppa/extra/fonts/*.* "$(DIST_DIR)/fonts/"
	cp -f ppa/extra/skins/default/*.* "$(DIST_DIR)/skins/default/"
	cp -f ppa/extra/skins/normal-en/*.* "$(DIST_DIR)/skins/normal-en/"
	cp -f ppa/extra/skins/MHP/*.* "$(DIST_DIR)/skins/MHP/"

clean:
	$(MAKE) -C hp_decoder clean
	$(MAKE) -C ppa -f Makefile.3xx clean
	rm -rf dist
