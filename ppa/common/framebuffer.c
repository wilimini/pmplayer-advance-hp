#include <pspkernel.h>
#include "framebuffer.h"
#include "graphics.h"

Color* globalVramBase = (Color*) (0x40000000 | 0x04000000);
Color* globalCachedVramBase = (Color*) (0x04000000);

/* 9 slots of 768x512x4 (1,572,864 bytes each = 13.5 MiB) for Slim UI + legacy decoders. */
#define SLIM_FB_POOL_BYTES (9u * 1572864u)

static SceUID g_slim_fb_uid = -1;
static void* g_slim_fb_base = NULL;

void* getSlimFrameBufferBase(void) {
	if (g_slim_fb_base)
		return g_slim_fb_base;
	g_slim_fb_uid = sceKernelAllocPartitionMemory(2, "ppa_slim_fb", PSP_SMEM_High, SLIM_FB_POOL_BYTES, NULL);
	if (g_slim_fb_uid >= 0) {
		g_slim_fb_base = sceKernelGetBlockHeadAddr(g_slim_fb_uid);
	}
	return g_slim_fb_base;
}

void freeSlimFrameBufferBase(void) {
	if (g_slim_fb_uid >= 0) {
		sceKernelFreePartitionMemory(g_slim_fb_uid);
		g_slim_fb_uid = -1;
	}
	g_slim_fb_base = NULL;
}
