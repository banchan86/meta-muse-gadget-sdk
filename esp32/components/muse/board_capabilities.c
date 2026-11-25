/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/* The devices every board with the full UI can describe (board_capabilities.h). */

#include "board_capabilities.h"

#include <math.h>

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "muse_audio.h"
#include "muse_board.h"
#include "capabilities_registry.h"
#include "muse_state.h"
#include "muse_voice.h"

/* The well-known battery, exactly as components/muse_apps/sdk/api/api.json has it. */
static const capability_field_t s_battery_fields[] = {
    {"percent", "%", 0, 100},
    {"volts", "V", 0, 5},
    {"charging", "", 0, 1},
    {"usb", "", 0, 1},
};

/* The input task reads the power chip every 2 s (10 s at rest) and keeps the
 * result (muse_input.c), so this never touches the bus. */
static int battery_read(const capability_t *dev, float *values)
{
    (void)dev;
    muse_power_t p = muse_state_power();
    if (p.battery_pct < 0) {
        return -1;   /* no battery, or not read yet */
    }
    values[0] = (float)p.battery_pct;
    values[1] = p.battery_mv / 1000.0f;   /* 0 where the board can't measure it */
    values[2] = p.charging ? 1.0f : 0.0f;
    values[3] = p.usb ? 1.0f : 0.0f;
    return 4;
}

static const capability_t s_battery = {
    .name = "battery",
    .desc = "The gadget's battery, as its power chip last measured it (every few seconds).",
    .fields = s_battery_fields,
    .n_fields = 4,
    .rate = 0,
    .read = battery_read,
};

/*
 * LOCAL ADDITION (not in the upstream SDK): the well-known speaker, exactly
 * as components/muse_apps/sdk/api/api.json has it, so an app can beep. Tones
 * are queued and played by a small task of their own: an action must not
 * block. A tone is refused while Muse listens, thinks or speaks or a call is
 * on, and one already playing stops when that starts, so it never talks over
 * the voice path, which owns the speaker then. It goes through
 * muse_audio_write(), so the speaker's mute setting and volume apply.
 */
typedef struct {
    uint16_t hz, ms;
    uint8_t volume;
} tone_t;

static QueueHandle_t s_tones;

static bool speaker_busy(void)
{
    return muse_voice_in_call() || muse_state_mode(NULL) != MUSE_MODE_IDLE;
}

static void tone_task(void *arg)
{
    (void)arg;
    static int16_t buf[MUSE_AUDIO_CHUNK];
    tone_t t;
    for (;;) {
        if (xQueueReceive(s_tones, &t, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        const int total = MUSE_AUDIO_RATE * t.ms / 1000;
        const int ramp = MUSE_AUDIO_RATE / 200;   /* 5 ms in and out: no click */
        const float step = 2.0f * (float)M_PI * t.hz / MUSE_AUDIO_RATE;
        const float amp = 12000.0f * t.volume / 100.0f;
        float phase = 0;
        /* LOCAL ADDITION: the codecs may be closed while nothing uses them
         * (muse_voice.h). Ask for them and give them a moment to open. */
        muse_voice_audio_request();
        for (int waited = 0; !muse_voice_audio_ready() && waited < 800; waited += 20) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        for (int done = 0; done < total && !speaker_busy();) {
            int n = total - done < MUSE_AUDIO_CHUNK ? total - done : MUSE_AUDIO_CHUNK;
            for (int i = 0; i < n; i++) {
                int at = done + i, left = total - 1 - at;
                float env = at < ramp ? (float)at / ramp : left < ramp ? (float)left / ramp : 1.0f;
                buf[i] = (int16_t)(sinf(phase) * amp * env);
                phase += step;
                if (phase > 2.0f * (float)M_PI) {
                    phase -= 2.0f * (float)M_PI;
                }
            }
            if (muse_audio_write(buf, n) != ESP_OK) {
                break;   /* the codecs are resting: nothing to play it on */
            }
            done += n;
        }
    }
}

static int speaker_call(const capability_t *dev, int action, const float *params, int n_params, const char *text)
{
    (void)dev;
    (void)text;
    if (action != 0 || n_params < 2 || !s_tones || speaker_busy()) {
        return -1;
    }
    tone_t t = { .hz = (uint16_t)params[0], .ms = (uint16_t)params[1], .volume = n_params > 2 ? (uint8_t)params[2] : 100 };
    muse_voice_audio_request();   /* LOCAL ADDITION: so they are opening while the tone waits its turn */
    return xQueueSend(s_tones, &t, 0) == pdTRUE ? 0 : -1;
}

static const capability_field_t s_tone_params[] = {
    {"hz", "Hz", 100, 8000},
    {"ms", "ms", 1, 2000},
    {"volume", "%", 0, 100},
};

static const capability_action_t s_speaker_actions[] = {
    { .name = "tone", .desc = "Plays a tone.", .params = s_tone_params, .n_params = 3 },
};

static const capability_t s_speaker = {
    .name = "speaker",
    .desc = "Beeps on the gadget's speaker; ERR_BUSY while Muse listens or speaks.",
    .actions = s_speaker_actions,
    .n_actions = 1,
    .call = speaker_call,
};

void board_capabilities_init(void)
{
    if (muse_board && muse_board->read_power) {
        capabilities_registry_register(&s_battery);
    }
    /* LOCAL ADDITION: the speaker, on boards with one. */
    if (muse_board && muse_board->audio_init && !muse_board->mic_init) {
        s_tones = xQueueCreate(4, sizeof(tone_t));
        if (s_tones && xTaskCreateWithCaps(tone_task, "muse_tone", 4096, NULL, 4, NULL,
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
            capabilities_registry_register(&s_speaker);
        }
    }
}
