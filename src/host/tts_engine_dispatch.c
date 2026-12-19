/*
 * TTS engine - routes the tts_* API to Flite, the only speech engine.
 *
 * eSpeak NG is not built: it is GPL-3.0-or-later, and linking it made the
 * shim (loaded into MoveOriginal and every native module) a GPL-3.0 combined
 * work. Flite is BSD-style. A tts.json written by an older build may still
 * say "engine": "espeak"; it is ignored, and the next save writes "flite".
 * A build without the screen reader links tts_engine_stub.c instead.
 */

#include "tts_engine.h"

#if ENABLE_SCREEN_READER
extern bool flite_tts_init(int sample_rate);
extern void flite_tts_cleanup(void);
extern bool flite_tts_speak(const char *text);
extern bool flite_tts_is_speaking(void);
extern int  flite_tts_get_audio(int16_t *out_buffer, int max_frames);
extern void flite_tts_set_volume(int volume);
extern void flite_tts_set_speed(float speed);
extern void flite_tts_set_pitch(float pitch_hz);
extern void flite_tts_set_enabled(bool enabled);
extern bool flite_tts_get_enabled(void);
extern int  flite_tts_get_volume(void);
extern float flite_tts_get_speed(void);
extern float flite_tts_get_pitch(void);

bool tts_init(int sample_rate)                 { return flite_tts_init(sample_rate); }
void tts_cleanup(void)                         { flite_tts_cleanup(); }
bool tts_speak(const char *text)               { return flite_tts_speak(text); }
bool tts_is_speaking(void)                     { return flite_tts_is_speaking(); }
int  tts_get_audio(int16_t *out, int frames)   { return flite_tts_get_audio(out, frames); }
void tts_set_volume(int volume)                { flite_tts_set_volume(volume); }
void tts_set_speed(float speed)                { flite_tts_set_speed(speed); }
void tts_set_pitch(float pitch_hz)             { flite_tts_set_pitch(pitch_hz); }
void tts_set_enabled(bool enabled)             { flite_tts_set_enabled(enabled); }
bool tts_get_enabled(void)                     { return flite_tts_get_enabled(); }
int  tts_get_volume(void)                      { return flite_tts_get_volume(); }
float tts_get_speed(void)                      { return flite_tts_get_speed(); }
float tts_get_pitch(void)                      { return flite_tts_get_pitch(); }
#endif
