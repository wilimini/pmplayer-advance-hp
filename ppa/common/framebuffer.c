#include <pspkernel.h>
#include <malloc.h>
#include <stdlib.h>
#include "framebuffer.h"
#include "graphics.h"

Color* globalVramBase = (Color*) (0x40000000 | 0x04000000);
Color* globalCachedVramBase = (Color*) (0x04000000);

/* 9 slots of 768x512x4 (1,572,864 bytes each = 13.5 MiB) for Slim UI + legacy decoders. */
#define SLIM_FB_POOL_BYTES (9u * 1572864u)

static void* g_slim_fb_base = NULL;
static int g_large_mem_checked = 0;
static int g_has_large_mem = 0;

static int has_large_memory(void) {
	if (!g_large_mem_checked) {
		g_large_mem_checked = 1;
		void* probe = malloc(24u * 1024u * 1024u);
		if (probe) {
			free(probe);
			g_has_large_mem = 1;
		}
	}
	return g_has_large_mem;
}

void* getSlimFrameBufferBase(void) {
	if (g_slim_fb_base)
		return g_slim_fb_base;
	if (!has_large_memory())
		return NULL;
	g_slim_fb_base = memalign(64, SLIM_FB_POOL_BYTES);
	return g_slim_fb_base;
}

void freeSlimFrameBufferBase(void) {
	if (g_slim_fb_base) {
		free(g_slim_fb_base);
		g_slim_fb_base = NULL;
	}
}
