#ifndef __FRAMEBUFFER_H__
#define __FRAMEBUFFER_H__

#include <psptypes.h>

#ifdef __cplusplus
extern "C" {
#endif

extern u32* globalVramBase;
extern u32* globalCachedVramBase;

void* getSlimFrameBufferBase(void);
void freeSlimFrameBufferBase(void);

#ifdef __cplusplus
}
#endif

#endif
