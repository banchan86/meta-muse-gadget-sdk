/*
 * LOCAL ADDITION (not in the upstream SDK): gibberish speech for Muse's
 * replies. Muse answers a gadget in text, which the firmware shows at reading
 * pace with silence where speech would be. This makes a sound to go with it:
 * one short, soft, pitched blip for each letter, in step with the caption, so
 * the reply is "spoken" in a made-up voice. Spaces and punctuation are pauses,
 * each sentence drifts down in pitch, a question rises at its end.
 *
 * Plain C with no firmware in it, so it builds and is checked on a computer
 * too. It keeps no state: any stretch of a message's sound can be asked for,
 * in any order. The voice (pitch, length and tone of the blips) is at the top
 * of muse_babble.c.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Fills out[0..n) with the sound for frames [pos, pos + n) of a message,
 * counted from where its text starts being shown.
 *   text, len        the message's caption text (UTF-8)
 *   rate             frames a second (16000)
 *   frames_per_char  how long each character is shown for
 *   limit            no blip starts at or after this frame of the message, so
 *                    the voice stops there; 0 makes the whole stretch silent
 */
void muse_babble_fill(const char *text, size_t len, int rate, int frames_per_char, uint32_t limit,
                      uint32_t pos, int16_t *out, size_t n);

#ifdef __cplusplus
}
#endif
