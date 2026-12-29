#include "retro_audio.h"
#include "guest_machine.h"

#if defined(_WIN32) && (defined(CX_RETRO_DOS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_ATARIST) || defined(CX_NATIVE_ANDROID) || defined(CX_RETRO_UNIVERSAL))
#define COBJMACROS
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>

#include <stdlib.h>
#include <string.h>
#include <xxemul/xxemul_audio.h>

static const GUID device_enumerator_class = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID device_enumerator_interface = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const GUID audio_client_interface = {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const GUID render_client_interface = {0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};

enum {
    WASAPI_BUFFER_MS = 200,
    WASAPI_TARGET_MS = 120,
    WASAPI_REFILL_MS = 10,
    WASAPI_RETRY_MS = 250,
    WASAPI_TRANSFER_FRAMES = 1024,
    QUIET_STEP = 32, /* about -60 dB */
    QUIET_MS = 50
};

struct retro_audio {
    IAudioClient *client;
    IAudioRenderClient *render;
    HANDLE mmcss_task;
    UINT32 buffer_frames;
    UINT32 target_frames;
    ULONGLONG retry_at;
    int16_t pending[WASAPI_TRANSFER_FRAMES];
    UINT32 pending_offset;
    UINT32 pending_frames;
    int16_t last_sample; /* the level the sound has stayed at, before the volume */
    UINT32 quiet_frames; /* for how long */
    int needs_work;
    int com_initialized;
    int started;
    int paused;
    int volume; /* 0..100 host playback level */
    int muted;
};

static void release_device(retro_audio *audio)
{
    if (audio->client && audio->started && !audio->paused) IAudioClient_Stop(audio->client);
    audio->started = 0;
    if (audio->render) IAudioRenderClient_Release(audio->render);
    if (audio->client) IAudioClient_Release(audio->client);
    audio->render = NULL;
    audio->client = NULL;
}

static void lost_device(retro_audio *audio)
{
    release_device(audio);
    audio->pending_frames = 0;
    audio->quiet_frames = 0;
    audio->needs_work = 0;
    audio->retry_at = GetTickCount64() + WASAPI_RETRY_MS;
}

static int open_device(retro_audio *audio)
{
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    HRESULT result = CoCreateInstance(&device_enumerator_class, NULL, CLSCTX_INPROC_SERVER, &device_enumerator_interface, (void **)&enumerator);
    if (SUCCEEDED(result)) result = IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device);
    if (SUCCEEDED(result)) result = IMMDevice_Activate(device, &audio_client_interface, CLSCTX_INPROC_SERVER, NULL, (void **)&audio->client);
    if (device) IMMDevice_Release(device);
    if (enumerator) IMMDeviceEnumerator_Release(enumerator);

    const WORD bytes_per_frame = (WORD)(XXEMUL_AUDIO_CHANNELS * sizeof(int16_t));
    WAVEFORMATEX format = {WAVE_FORMAT_PCM, XXEMUL_AUDIO_CHANNELS, XXEMUL_AUDIO_SAMPLE_RATE,
                           XXEMUL_AUDIO_SAMPLE_RATE * bytes_per_frame, bytes_per_frame, 16, 0};
    if (SUCCEEDED(result))
        result = IAudioClient_Initialize(audio->client, AUDCLNT_SHAREMODE_SHARED,
                                        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                        WASAPI_BUFFER_MS * 10000, 0, &format, NULL);
    if (SUCCEEDED(result)) result = IAudioClient_GetBufferSize(audio->client, &audio->buffer_frames);
    if (SUCCEEDED(result)) result = IAudioClient_GetService(audio->client, &render_client_interface, (void **)&audio->render);
    if (FAILED(result)) {
        lost_device(audio);
        return 0;
    }
    audio->target_frames = XXEMUL_AUDIO_SAMPLE_RATE * WASAPI_TARGET_MS / 1000;
    if (audio->target_frames > audio->buffer_frames) audio->target_frames = audio->buffer_frames;
    audio->needs_work = 1;
    return 1;
}

static int ensure_device(retro_audio *audio)
{
    return audio->client || (GetTickCount64() >= audio->retry_at && open_device(audio));
}

retro_audio *retro_audio_create(void)
{
    retro_audio *audio = calloc(1, sizeof(*audio));
    if (!audio) return NULL;
    audio->volume = 100;
    HRESULT result = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    audio->com_initialized = SUCCEEDED(result);
    if ((FAILED(result) && result != RPC_E_CHANGED_MODE) || !open_device(audio)) {
        retro_audio_destroy(audio);
        return NULL;
    }
    DWORD task_index = 0;
    audio->mmcss_task = AvSetMmThreadCharacteristicsW(L"Audio", &task_index);
    return audio;
}

#ifdef CX_RETRO_DOS
uint64_t retro_audio_missing_clocks(retro_audio *audio)
{
    if (!audio || !ensure_device(audio)) return UINT64_MAX;
    UINT32 padding;
    if (FAILED(IAudioClient_GetCurrentPadding(audio->client, &padding))) {
        lost_device(audio);
        return UINT64_MAX;
    }
    const uint64_t queued = (uint64_t)padding + audio->pending_frames;
    if (queued >= audio->target_frames) return 0;
    return ((audio->target_frames - queued) * XXEMUL_DOS_AUDIO_PIT_HZ + XXEMUL_AUDIO_SAMPLE_RATE - 1u) / XXEMUL_AUDIO_SAMPLE_RATE;
}

#endif

int retro_audio_needs_work(const retro_audio *audio)
{
    return audio && audio->client && audio->needs_work;
}

/* True when leaving out the samples just read cannot be heard: the sound has stayed at one level for longer
 * than half a wave of the lowest tone, so this is silence and not the flat top of a square wave. */
static int is_silence(retro_audio *audio)
{
    for (UINT32 i = 0; i < audio->pending_frames; ++i) {
        const int step = (int)audio->pending[i] - audio->last_sample;
        if (step > QUIET_STEP || step < -QUIET_STEP) {
            audio->last_sample = audio->pending[audio->pending_frames - 1u];
            audio->quiet_frames = 0;
            return 0;
        }
    }
    if (audio->quiet_frames >= XXEMUL_AUDIO_SAMPLE_RATE * QUIET_MS / 1000) return 1;
    audio->quiet_frames += audio->pending_frames;
    return 0;
}

void retro_audio_pump(retro_audio *audio, guest_machine *guest, int guest_finished)
{
    if (!audio || !guest) return;
    if (!ensure_device(audio)) {
        guest_audio_discard(guest);
        return;
    }
    UINT32 padding;
    if (FAILED(IAudioClient_GetCurrentPadding(audio->client, &padding))) {
        lost_device(audio);
        return;
    }
    /* Once the device runs dry, rebuild the reserve before resuming. */
    if (audio->started && !padding && !guest_finished) {
        if (FAILED(IAudioClient_Stop(audio->client))) {
            lost_device(audio);
            return;
        }
        audio->started = 0;
    }
    UINT32 available = padding < audio->buffer_frames ? audio->buffer_frames - padding : 0;
    while (available) {
        if (!audio->pending_frames) {
            UINT32 request = available < WASAPI_TRANSFER_FRAMES ? available : WASAPI_TRANSFER_FRAMES;
            audio->pending_frames = (UINT32)guest_audio_read(guest, audio->pending, request);
            audio->pending_offset = 0;
            if (!audio->pending_frames) break;
            {
                int level = audio->muted ? 0 : audio->volume;
                const int silence = is_silence(audio);
                /* A guest on the host's clock makes sound before the device starts to play, and would stay that far
                 * ahead: late, and with no room left to catch up after a delay. Silence beyond the reserve is dropped. */
                if (padding >= audio->target_frames && (silence || !level)) {
                    audio->pending_frames = 0;
                    continue;
                }
                if (level != 100) {
                    UINT32 i, count = audio->pending_frames;
                    for (i = 0; i < count; ++i) audio->pending[i] = (int16_t)((int)audio->pending[i] * level / 100);
                }
            }
        }
        UINT32 frames = audio->pending_frames < available ? audio->pending_frames : available;
        BYTE *buffer;
        HRESULT result = IAudioRenderClient_GetBuffer(audio->render, frames, &buffer);
        if (result == AUDCLNT_E_BUFFER_ERROR || result == AUDCLNT_E_BUFFER_TOO_LARGE) break;
        if (FAILED(result)) {
            lost_device(audio);
            return;
        }
        memcpy(buffer, audio->pending + audio->pending_offset, frames * sizeof(audio->pending[0]));
        if (FAILED(IAudioRenderClient_ReleaseBuffer(audio->render, frames, 0))) {
            lost_device(audio);
            return;
        }
        audio->pending_offset += frames;
        audio->pending_frames -= frames;
        available -= frames;
        padding += frames;
    }
    /* A short program may finish before the initial queue reaches the target. */
    if (!audio->started && padding && (padding >= audio->target_frames || guest_finished)) {
        if (FAILED(IAudioClient_Start(audio->client))) {
            lost_device(audio);
            return;
        }
        audio->started = 1;
    }
    audio->needs_work = padding < audio->target_frames &&
        (!audio->started || audio->target_frames - padding >= XXEMUL_AUDIO_SAMPLE_RATE * WASAPI_REFILL_MS / 1000);
}

void retro_audio_pause(retro_audio *audio, int paused)
{
    if (!audio || audio->paused == paused) return;
    if (audio->client && audio->started) {
        HRESULT result = paused ? IAudioClient_Stop(audio->client) : IAudioClient_Start(audio->client);
        if (FAILED(result)) lost_device(audio);
    }
    audio->paused = paused;
}

void retro_audio_drop(retro_audio *audio)
{
    if (!audio) return;
    if (audio->client && audio->started && !audio->paused && FAILED(IAudioClient_Stop(audio->client)))
        lost_device(audio);
    audio->started = 0;
    audio->paused = 0;
    audio->pending_frames = 0;
    audio->quiet_frames = 0;
    if (audio->client && FAILED(IAudioClient_Reset(audio->client))) {
        lost_device(audio);
        return;
    }
    audio->needs_work = audio->client != NULL;
}

void retro_audio_destroy(retro_audio *audio)
{
    if (!audio) return;
    release_device(audio);
    if (audio->mmcss_task) AvRevertMmThreadCharacteristics(audio->mmcss_task);
    if (audio->com_initialized) CoUninitialize();
    free(audio);
}

void retro_audio_set_volume(retro_audio *audio, int volume, int muted)
{
    if (!audio) return;
    audio->volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    audio->muted = muted ? 1 : 0;
}
#else
retro_audio *retro_audio_create(void)
{
    return NULL;
}

uint64_t retro_audio_missing_clocks(retro_audio *audio)
{
    (void)audio;
    return UINT64_MAX;
}

int retro_audio_needs_work(const retro_audio *audio)
{
    (void)audio;
    return 0;
}

void retro_audio_pump(retro_audio *audio, guest_machine *guest, int guest_finished)
{
    (void)audio;
    (void)guest;
    (void)guest_finished;
}

void retro_audio_pause(retro_audio *audio, int paused)
{
    (void)audio;
    (void)paused;
}

void retro_audio_drop(retro_audio *audio)
{
    (void)audio;
}

void retro_audio_destroy(retro_audio *audio)
{
    (void)audio;
}

void retro_audio_set_volume(retro_audio *audio, int volume, int muted)
{
    (void)audio;
    (void)volume;
    (void)muted;
}
#endif
