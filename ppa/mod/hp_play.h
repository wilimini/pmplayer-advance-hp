/*
 * PMPlayer Advance HP - WiliMini Media Engine H.264 High Profile playback backend
 */
#ifndef __PPA_HP_PLAY_H__
#define __PPA_HP_PLAY_H__

#include "movie_file.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Call after loading me_bridge_custom_core.prx at startup. */
void hp_set_bridge_loaded(int loaded);

/* Returns non-zero if the Media Engine High Profile bridge is loaded and ready. */
int hp_decoder_available(void);
int hp_me_taken_over(void);

/* Fast probe: returns non-zero if the file's primary video stream uses H.264
 * High Profile (profile_idc >= 100) or otherwise requires the ME HP decoder. */
int hp_file_needs_high_profile(const char* path);

/* Fast probe: returns non-zero if the file's primary video stream is H.264
 * (Baseline/Main -> open-psp-avc full HW, High Profile -> WiliMini HW-MC). */
int hp_file_is_h264(const char* path);

/* Plays a local media file using WiliMini's Media Engine HW-MC High Profile
 * decoder (libpspvideo + GeYuvRenderer). Returns NULL on normal exit/cancel,
 * or a static error message string on failure. */
char* hp_play(struct movie_file_struct* movie,
              int usePos,
              int pspType,
              int tvAspectRatio,
              int left,
              int top,
              int right,
              int bottom,
              int videoMode);

#ifdef __cplusplus
}
#endif

#endif /* __PPA_HP_PLAY_H__ */
