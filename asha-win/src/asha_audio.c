#include <stdint.h>
#include <stdatomic.h>
#include <string.h>


#include <g722/g722_enc_dec.h>

#include "asha_audio.h"

struct AshaAudioEncBuffer {
    uint8_t l[ASHA_SDU_SIZE_BYTES_ALIGNED];
    uint8_t r[ASHA_SDU_SIZE_BYTES_ALIGNED];
};

static atomic_bool pcm_streaming;
static atomic_bool encode_audio;
static atomic_bool encode_mono;
static atomic_bool requested_encode_mono;
static atomic_bool stream_reset_pending;

static atomic_uint_fast32_t write_index;

static atomic_int_least16_t vol_m;
static atomic_int_least16_t vol_l;
static atomic_int_least16_t vol_r;
static atomic_uint_fast32_t gain_l = ASHA_DIGITAL_GAIN_UNITY;
static atomic_uint_fast32_t gain_r = ASHA_DIGITAL_GAIN_UNITY;

static inline int16_t apply_gain(int16_t s, uint32_t g)
{
    if (g >= ASHA_DIGITAL_GAIN_UNITY) return s;
    return (int16_t)(((int32_t)s * (int32_t)g) >> 15);
}

g722_encode_state_t enc_state_l;
g722_encode_state_t enc_state_r;

static struct AshaAudioEncBuffer enc_ring_buff[ASHA_G722_RING_SIZE];
static unsigned int g_offset;
static uint8_t seq_num;

static int16_t pcm_buff_l[ASHA_PCM_PACKET_SIZE];
static int16_t pcm_buff_r[ASHA_PCM_PACKET_SIZE];

static inline uint32_t ring_buff_index(const uint32_t index)
{
    return index & ASHA_G722_RING_SIZE_MASK;
}

static void reset_encoders()
{
    g722_encode_init(&enc_state_l, 64000, G722_PACKED);
    g722_encode_init(&enc_state_r, 64000, G722_PACKED);
}

static void reset_stream_encoder()
{
    reset_encoders();
    g_offset = 1;
    seq_num = 0;
    encode_mono = requested_encode_mono;
}

void asha_audio_init()
{
    memset(enc_ring_buff, 0, sizeof(enc_ring_buff));
    pcm_streaming = false;
    encode_audio = false;
    encode_mono = false;
    requested_encode_mono = false;
    stream_reset_pending = false;
    write_index = 0u;
    vol_l = ASHA_USB_VOL_MIN;
    vol_r = ASHA_USB_VOL_MIN;
    reset_stream_encoder();

}

uint32_t asha_audio_get_write_index()
{
    uint32_t wi = write_index;
    return wi;
}

static void encode_pcm(struct PCMStereoSample *samples, uint16_t count, bool scale)
{
    if (atomic_exchange(&stream_reset_pending, false)) {
        // The hearing aid resets its decoder after an ACP stop/start. Reset on
        // this producer core so no partial SDU or stale predictor state leaks
        // into the next stream.
        reset_stream_encoder();
    }

    bool enc_audio = encode_audio;
    uint32_t w_index = write_index;
    if (!enc_audio) return;
    // The USB host only sends 16 kHz audio: 16 samples per ms
    if (count > ASHA_PCM_PACKET_SIZE) count = ASHA_PCM_PACKET_SIZE;
    int buff_index = 0;
    struct AshaAudioEncBuffer* buff = &enc_ring_buff[ring_buff_index(w_index)];

    // A mode change must not split an SDU. When enabling the independent right
    // channel, its G.722 state must start clean for the newly starting aid.
    if (g_offset == 1) {
        bool requested_mono = requested_encode_mono;
        if (encode_mono != requested_mono) {
            encode_mono = requested_mono;
            if (!requested_mono) {
                g722_encode_init(&enc_state_r, 64000, G722_PACKED);
            }
        }
    }

    uint32_t const g_l = scale ? gain_l : ASHA_DIGITAL_GAIN_UNITY;
    uint32_t const g_r = scale ? gain_r : ASHA_DIGITAL_GAIN_UNITY;

    // Separate interleaved stereo samples to separate channels
    bool mono = encode_mono;
    if (mono) {
        int16_t val;
        for (unsigned int i = 0; i < count; ++i) {
            val = (int16_t)(((int32_t)apply_gain(samples[i].left, g_l) + (int32_t)apply_gain(samples[i].right, g_r)) / 2);
            pcm_buff_l[buff_index] = val;
            pcm_buff_r[buff_index] = val;
            ++buff_index;
        }       
    } else {
        for (unsigned int i = 0; i < count; ++i) {
            pcm_buff_l[buff_index] = apply_gain(samples[i].left, g_l);
            pcm_buff_r[buff_index] = apply_gain(samples[i].right, g_r);
            ++buff_index;
        }
    }
    g722_encode(&enc_state_l, buff->l + g_offset, pcm_buff_l, ASHA_PCM_PACKET_SIZE);
    if (mono) {
        memcpy(buff->r + g_offset, buff->l + g_offset, ASHA_G722_1MS_SIZE_BYTES);
    } else {
        g722_encode(&enc_state_r, buff->r + g_offset, pcm_buff_r, ASHA_PCM_PACKET_SIZE);
    }
    
    g_offset += ASHA_G722_1MS_SIZE_BYTES;
    if (g_offset >= ASHA_SDU_SIZE_BYTES) {
        buff->l[0] = seq_num;
        buff->r[0] = seq_num;
        ++seq_num;
        g_offset = 1;
        write_index += 1;
    }
}

uint8_t* asha_audio_get_encoded_at_index(enum AshaAudioSide side, uint32_t index)
{
    struct AshaAudioEncBuffer* buff = &enc_ring_buff[ring_buff_index(index)];
    return side == AudioLeft ? buff->l : buff->r;
}

void asha_audio_encode_1ms_pcm(struct PCMStereoSample *samples, uint16_t count)
{
    encode_pcm(samples, count, true);
}


void asha_audio_set_curr_usb_vol(int16_t main_vol, int16_t left_vol, int16_t right_vol)
{
    vol_m = main_vol;
    vol_l = left_vol;
    vol_r = right_vol;
}

void asha_audio_set_digital_gain(uint32_t left_q15, uint32_t right_q15)
{
    gain_l = left_q15;
    gain_r = right_q15;
}

int16_t asha_audio_get_curr_usb_vol(enum AshaAudioSide side)
{
    int16_t vol;
    if (vol_l != vol_r) {
        // Volume levels are different for each side, user likely wants this
        vol = side == AudioLeft ? vol_l : vol_r;
    } else {
        // Choose the lowest volume. Some OS drivers seem to prefer setting the "main"
        // channel (observed on MacOS with UAC1). Some set all the same (Windows UAC1) 
        // and some set the left/right pair (Windows UAC2). Channels that are not changed 
        // are often set to the loudest level - we don't want that!
        vol = (vol_m < vol_l) ? vol_m : vol_l;
    }
    return vol;
}

void asha_audio_set_encoding_enabled(bool enabled)
{
    encode_audio = enabled;
}

void asha_audio_request_stream_reset()
{
    stream_reset_pending = true;
}

bool asha_audio_get_encoding_enabled()
{
    bool enabled = encode_audio;
    return enabled;
}

void asha_audio_set_encode_mono(bool mono)
{
    requested_encode_mono = mono;
}

bool asha_audio_get_encode_mono()
{
    bool mono = encode_mono;
    return mono;
}

void asha_audio_set_pcm_streaming_enabled(bool enabled)
{
    pcm_streaming = enabled;
}

static atomic_uint silence_ms;

void asha_audio_set_silence_ms(uint32_t ms)
{
    silence_ms = ms;
}

uint32_t asha_audio_get_silence_ms()
{
    uint32_t ms = silence_ms;
    return ms;
}


bool asha_audio_get_pcm_streaming_enabled()
{
    bool pcm = pcm_streaming;
    return pcm;
}
