/*
 * LOCAL ADDITION (not in the upstream SDK): gibberish speech for Muse's
 * replies. See muse_babble.h.
 */
#include "muse_babble.h"

#include <math.h>
#include <stdbool.h>

/* ---- The voice: edit here, then rebuild and flash ---- */

#define BASE_HZ 880.0f          /* the voice's middle pitch; lower is a deeper voice */
#define VOWEL_MS 75             /* a vowel's blip... */
#define CONSONANT_MS 55         /* ...and any other letter's */
#define CONSONANT_LEVEL 0.75f   /* consonants are a little quieter than vowels */
#define ATTACK_S 0.003f         /* a soft start, so a blip doesn't click */
#define DECAY_S 0.022f          /* how quickly a blip fades */
#define HARMONIC_2 0.30f        /* a little of the octave and the fifth above it: */
#define HARMONIC_3 0.10f        /* rounder than a pure beep */
#define LEVEL 12000.0f          /* loudness, of 32767; the speaker's volume setting applies on top */

/* How the pitch moves, in semitones. */
#define SENTENCE_START 2.0f     /* a sentence starts this far above the middle pitch... */
#define SENTENCE_FALL 5.0f      /* ...and falls this far by its end */
#define WORD_START 1.5f         /* a word's first letter is a little higher */
#define WOBBLE 0.8f             /* each letter wanders this much either way */
#define QUESTION_RISE 7.0f      /* a question's last word climbs this far */
#define EXCLAIM 2.5f            /* an exclamation sits this much higher */
/* Each letter also has a note of its own from a five-note scale, in which any
 * two notes sound well one after the other. */
static const int8_t SCALE[5] = { 0, 2, 4, 7, 9 };
#define SCALE_SHIFT (-4)

/* A digit sounds like the first letter of its name: zero, one, two... */
static const char DIGIT_AS[] = "ozttffssen";

#define TWO_PI 6.2831853f

/* The letter a byte of the text sounds as, or 0 for a pause. A character
 * outside ASCII sounds once, on its first byte. */
static char letter_of(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
    if (c >= 'a' && c <= 'z') return (char)c;
    if (c >= '0' && c <= '9') return DIGIT_AS[c - '0'];
    if (c >= 0xC0) return (char)('a' + c % 26);
    return 0;
}

static bool is_vowel(char c)
{
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 'y';
}

static bool ends_sentence(char c)
{
    return c == '.' || c == '!' || c == '?';
}

/* The same small "random" number for the same place every time: -1 to 1. */
static float wobble(uint32_t i)
{
    uint32_t h = i * 2654435761u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return (float)(h & 0xFFFF) / 32767.5f - 1.0f;
}

/* Semitones from the middle pitch for the character at i: where it is in its
 * sentence and its word decides. */
static float melody(const char *text, size_t len, size_t i)
{
    size_t start = i, end = i;
    while (start > 0 && !ends_sentence(text[start - 1])) start--;
    while (end < len && !ends_sentence(text[end])) end++;
    char mark = end < len ? text[end] : '.';
    size_t n = end > start ? end - start : 1;
    float st = SENTENCE_START - SENTENCE_FALL * (float)(i - start) / (float)n;
    if (i == start || text[i - 1] == ' ') {
        st += WORD_START;
    }
    st += WOBBLE * wobble((uint32_t)i);
    if (mark == '?') {
        size_t word = end;                       /* the sentence's last word */
        while (word > start && text[word - 1] != ' ') word--;
        if (i >= word) {
            st += QUESTION_RISE * (float)(i - word + 1) / (float)(end > word ? end - word : 1);
        }
    } else if (mark == '!') {
        st += EXCLAIM;
    }
    return st;
}

typedef struct {
    float hz, level;
    int frames;          /* how long it sounds; 0: nothing */
} blip_t;

static blip_t blip_at(const char *text, size_t len, int rate, int frames_per_char, uint32_t limit, int64_t i)
{
    blip_t b = { 0, 0, 0 };
    if (i < 0 || (size_t)i >= len || (uint64_t)i * (uint32_t)frames_per_char >= limit) {
        return b;
    }
    char c = letter_of((unsigned char)text[i]);
    if (!c) {
        return b;
    }
    float st = melody(text, len, (size_t)i) + SCALE[(c - 'a') % 5] + SCALE_SHIFT;
    b.hz = BASE_HZ * powf(2.0f, st / 12.0f);
    b.level = is_vowel(c) ? 1.0f : CONSONANT_LEVEL;
    b.frames = rate * (is_vowel(c) ? VOWEL_MS : CONSONANT_MS) / 1000;
    return b;
}

/* One blip's value `at` frames after it began. */
static float blip_value(const blip_t *b, int at, int rate)
{
    if (at < 0 || at >= b->frames) {
        return 0;
    }
    float t = (float)at / (float)rate;
    float env = (t < ATTACK_S ? t / ATTACK_S : 1.0f) * expf(-t / DECAY_S);
    float ph = TWO_PI * b->hz * t;
    float s = sinf(ph), c = cosf(ph);
    /* sin 2x = 2 sin x cos x, sin 3x = 3 sin x - 4 sin^3 x */
    return b->level * env * (s + HARMONIC_2 * 2.0f * s * c + HARMONIC_3 * (3.0f * s - 4.0f * s * s * s));
}

void muse_babble_fill(const char *text, size_t len, int rate, int frames_per_char, uint32_t limit,
                      uint32_t pos, int16_t *out, size_t n)
{
    if (!text || rate <= 0 || frames_per_char <= 0) {
        for (size_t k = 0; k < n; k++) out[k] = 0;
        return;
    }
    /* A blip is a little longer than a character's time, so the one before
     * may still be sounding: at most these two at once. */
    int64_t slot = -2;
    blip_t now = { 0, 0, 0 }, before = { 0, 0, 0 };
    for (size_t k = 0; k < n; k++) {
        uint32_t q = pos + (uint32_t)k;
        int64_t s = q / (uint32_t)frames_per_char;
        int at = (int)(q % (uint32_t)frames_per_char);
        if (s != slot) {
            before = s == slot + 1 ? now : blip_at(text, len, rate, frames_per_char, limit, s - 1);
            now = blip_at(text, len, rate, frames_per_char, limit, s);
            slot = s;
        }
        float v = blip_value(&now, at, rate) + blip_value(&before, at + frames_per_char, rate);
        v *= LEVEL;
        out[k] = (int16_t)(v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v);
    }
}
