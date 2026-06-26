#define MINIAUDIO_IMPLEMENTATION

// On macOS, link the Core Audio frameworks directly instead of dlopen()'ing
// them at runtime. The default runtime-linking path (dlopen of
// "CoreAudio.framework/CoreAudio" with a relative path) can fail to resolve,
// causing miniaudio to silently fall back to the Null backend (no sound).
// Frameworks are linked in CMakeLists.txt.
#define MA_NO_RUNTIME_LINKING

#include "audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <string>
#include <vector>

#if defined(_WIN32)
  #include <process.h>
  #include <io.h>
#else
  #include <unistd.h>
  #include <spawn.h>
  #include <sys/wait.h>
  extern char **environ;
#endif

#ifndef MIN
#define MIN(a,b) ((a)<(b)?(a):(b))
#endif

// Holds the most recent human-readable load error (surfaced in the UI), and the
// path of a transcoded temp file whose deletion has been deferred (Windows).
static char __last_error[256] = {0};
static char __temp_audio_path[1024] = {0};

// Lowercased file extension (without the dot), or "" if there isn't one.
static std::string file_extension_lower(const char* path)
{
    const char* dot = strrchr(path, '.');
    if (!dot || !dot[1]) return std::string();
    std::string ext(dot + 1);
    for (size_t i = 0; i < ext.size(); ++i) ext[i] = (char)tolower((unsigned char)ext[i]);
    return ext;
}

// miniaudio decodes wav/mp3/flac natively; everything else goes through ffmpeg.
static bool needs_transcode(const std::string& ext)
{
    return !(ext == "wav" || ext == "mp3" || ext == "flac");
}

// Transcode an arbitrary media file to a temporary 48kHz/stereo/16-bit WAV using
// the ffmpeg CLI. The video stream (if any) is dropped via -vn so only audio is
// kept. On success out_temp_path holds the temp file path; on failure err holds
// a short human-readable reason. Requires ffmpeg to be installed on PATH.
static bool transcode_to_temp_wav(const char* input, std::string& out_temp_path, std::string& err)
{
#if defined(_WIN32)
    char tmpdir[MAX_PATH];
    if (GetTempPathA((DWORD)sizeof(tmpdir), tmpdir) == 0) { err = "could not locate temp directory"; return false; }
    char tmpfile[MAX_PATH];
    if (GetTempFileNameA(tmpdir, "ngl", 0, tmpfile) == 0) { err = "could not create temp file"; return false; }
    out_temp_path = tmpfile;  // ffmpeg's "-f wav" writes a WAV regardless of the suffix
#else
    const char* tmpdir = getenv("TMPDIR");
    if (!tmpdir || !tmpdir[0]) tmpdir = "/tmp";
    std::string templ(tmpdir);
    if (templ.empty() || templ[templ.size() - 1] != '/') templ += '/';
    templ += "nightingale_XXXXXX.wav";
    std::vector<char> buf(templ.begin(), templ.end());
    buf.push_back('\0');
    int fd = mkstemps(buf.data(), 4);  // 4 = length of ".wav"
    if (fd < 0) { err = "could not create temp file"; return false; }
    close(fd);
    out_temp_path = buf.data();
#endif

    const char* argv[] = {
        "ffmpeg", "-y", "-nostdin", "-loglevel", "error",
        "-i", input,
        "-vn", "-ac", "2", "-ar", "48000",
        "-f", "wav", "-c:a", "pcm_s16le",
        out_temp_path.c_str(),
        NULL
    };

#if defined(_WIN32)
    intptr_t rc = _spawnvp(_P_WAIT, "ffmpeg", (const char* const*)argv);
    if (rc == -1) {
        err = (errno == ENOENT) ? "ffmpeg not found - install ffmpeg to play this format"
                                : "could not launch ffmpeg";
        remove(out_temp_path.c_str());
        return false;
    }
    if (rc != 0) {
        err = "ffmpeg could not decode this file";
        remove(out_temp_path.c_str());
        return false;
    }
#else
    pid_t pid;
    int spawn_rc = posix_spawnp(&pid, "ffmpeg", NULL, NULL, (char* const*)argv, environ);
    if (spawn_rc != 0) {
        err = (spawn_rc == ENOENT) ? "ffmpeg not found - install ffmpeg to play this format"
                                   : "could not launch ffmpeg";
        unlink(out_temp_path.c_str());
        return false;
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status)) {
        err = "ffmpeg was interrupted";
        unlink(out_temp_path.c_str());
        return false;
    }
    int code = WEXITSTATUS(status);
    if (code == 127) {  // exec convention: command not found
        err = "ffmpeg not found - install ffmpeg to play this format";
        unlink(out_temp_path.c_str());
        return false;
    }
    if (code != 0) {
        err = "ffmpeg could not decode this file";
        unlink(out_temp_path.c_str());
        return false;
    }
#endif
    return true;
}

ma_context context;
ma_device_config deviceConfig;
ma_device device;
ma_decoder decoder;
ma_data_source_node dataSourceNode;
ma_node_graph_config nodeGraphConfig;
ma_node_graph nodeGraph;

// a Pretty Fast Fast Fourier Transform library
#include "libs/pffft/pffft.c"

#define RECENT_DATA_SIZE    1024

static int recent_data_index = 0;
static float *recent_data = NULL;

int recent_data_size() {
    return RECENT_DATA_SIZE;
}

float *get_recent_data() {
    return recent_data;
}

#define FFT_SIZE    RECENT_DATA_SIZE

static float *fft_data = NULL;
static PFFFT_Setup *fft_setup;

int fft_size() {
    return FFT_SIZE;
}

float *calc_fft()
{
    pffft_transform_ordered(fft_setup, recent_data, fft_data, NULL, PFFFT_FORWARD);

    // make the data easier to read
    // via log(abs(x))
    float *p = fft_data;
    for (int i=0; i<FFT_SIZE; i++, p++) {
        *p = log(abs(*p));
    }

    return fft_data;
}

void init_recent_data_and_fft()
{
    recent_data = (float*)pffft_aligned_malloc(RECENT_DATA_SIZE * sizeof(float));
    fft_data = (float*)pffft_aligned_malloc(FFT_SIZE * sizeof(float));
    fft_setup = pffft_new_setup(FFT_SIZE, PFFFT_REAL);
}

static uint64_t __num_samples = 0;

void data_callback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount);

bool setup_audio()
{
    init_recent_data_and_fft();

    if (ma_context_init(NULL, 0, NULL, &context) != MA_SUCCESS) {
        printf("Failed to initialize audio context.\n");
        return false;
    }

    ma_device_info* pPlaybackInfos;
    ma_uint32 playbackCount;
    ma_device_info* pCaptureInfos;
    ma_uint32 captureCount;
    if (ma_context_get_devices(&context, &pPlaybackInfos, &playbackCount, &pCaptureInfos, &captureCount) != MA_SUCCESS) {
        printf("Failed to get audio device list.\n");
        return false;
    }

    // Loop over each device info and do something with it. Here we just print the name with their index.
    printf("Available Audio Devices:\n");
    for (ma_uint32 iDevice = 0; iDevice < playbackCount; iDevice += 1) {
        printf("  #%d: %s\n", iDevice, pPlaybackInfos[iDevice].name);
    }

    deviceConfig = ma_device_config_init(ma_device_type_playback);
    deviceConfig.playback.format   = ma_format_f32;
    deviceConfig.playback.channels = 2;
    deviceConfig.sampleRate        = 48000;
    deviceConfig.dataCallback      = data_callback;

    nodeGraphConfig = ma_node_graph_config_init(deviceConfig.playback.channels);
    ma_result result = ma_node_graph_init(&nodeGraphConfig, NULL, &nodeGraph);
    if (result != MA_SUCCESS) {
        printf("Failed to initialize audio node graph.\n");
        return false;
    }
    deviceConfig.pUserData         = &nodeGraph;

    if (ma_device_init(NULL, &deviceConfig, &device) != MA_SUCCESS) {
        printf("Failed to open playback device.\n");
        return false;
    }

    char name[MA_MAX_DEVICE_NAME_LENGTH+1];
    if (ma_device_get_name(&device, ma_device_type_playback, name, sizeof(name), NULL) != MA_SUCCESS) {
        printf("Failed to get playback device name.\n");
        return false;
    }
    printf("Selected Audio Device: %s\n", name);

    return true;
}

void tear_down_audio()
{
    ma_device_stop(&device);
    ma_decoder_uninit(&decoder);
    if (__temp_audio_path[0]) {
        remove(__temp_audio_path);
        __temp_audio_path[0] = '\0';
    }
    ma_device_uninit(&device);
    ma_context_uninit(&context);
}

void data_callback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount)
{
    ma_uint64 framesRead;
    ma_result result = ma_node_graph_read_pcm_frames(&nodeGraph, pOutput, frameCount, &framesRead);
    if (result != MA_SUCCESS) {
        return;
    }

    const int channels = 2;
    float* src = (float*)pOutput;
    ma_uint64 frames_to_copy = framesRead;
    while (frames_to_copy > channels-1) {
        float val = 0;
        for (int c=0; c<channels; c++) {
            val += *src++;
            frames_to_copy--;
        }
        val /= channels;
        recent_data[recent_data_index++] = val;
        if (recent_data_index >= RECENT_DATA_SIZE) recent_data_index = 0;
    }

//    float* source = (float*)pOutput;
//    int frame_size = sizeof(float);
//    ma_uint64 frames_to_copy = framesRead;
//    ma_uint64 frames_copied = 0;
//    ma_uint64 max_frames = RECENT_DATA_SIZE;
//
//    while (frames_to_copy > 0) {
//        ma_uint64 frames_free = max_frames - recent_data_index;
//        ma_uint64 chunk_size = MIN(frames_free, frames_to_copy);
//        memcpy(&recent_data[recent_data_index], &source[frames_copied], chunk_size * frame_size);
//        frames_to_copy -= chunk_size;
//        recent_data_index += chunk_size;
//        frames_copied += chunk_size;
//        if (recent_data_index >= max_frames) recent_data_index = 0;
//    }

    (void)pInput;
}

bool load_audio_file(const char* path)
{
    ma_result result = ma_decoder_uninit(&decoder);
    if (result != MA_SUCCESS) {
        printf("Warning: Un-init decoder failed?\n");
    }

    __num_samples = 0;

    // Remove any temp file left over from a previous load (on Windows deletion
    // is deferred to here; on POSIX the file was already unlinked after opening).
    if (__temp_audio_path[0]) {
        remove(__temp_audio_path);
        __temp_audio_path[0] = '\0';
    }
    __last_error[0] = '\0';

    ma_node_detach_full(&dataSourceNode);
    if (result != MA_SUCCESS) {
        printf("Warning: Detatch failed?\n");
    }
    ma_data_source_uninit(&dataSourceNode);
    if (result != MA_SUCCESS) {
        printf("Warning: Un-init data source failed?\n");
    }

    // Formats miniaudio can't decode natively (m4a, mp4, webm, ...) are first
    // transcoded to a temporary WAV with ffmpeg. We then open that WAV and
    // immediately unlink it: the decoder keeps the file handle open, so it can
    // still seek/read for the duration of playback, but the file never lingers
    // on disk and is reclaimed automatically once the decoder is closed (or if
    // the app crashes).
    std::string decode_path = path;
    std::string temp_path;
    bool used_temp = false;
    if (needs_transcode(file_extension_lower(path))) {
        std::string err;
        if (!transcode_to_temp_wav(path, temp_path, err)) {
            snprintf(__last_error, sizeof(__last_error), "%s", err.c_str());
            printf("Transcode failed for %s: %s\n", path, err.c_str());
            return false;
        }
        decode_path = temp_path;
        used_temp = true;
    }

    ma_decoder_config decoderConfig = ma_decoder_config_init(deviceConfig.playback.format,
                                                      deviceConfig.playback.channels,
                                                      deviceConfig.sampleRate);
//    ma_decoder_config decoderConfig = ma_decoder_config_init_default();
    result = ma_decoder_init_file(decode_path.c_str(), &decoderConfig, &decoder);
    if (result != MA_SUCCESS) {
        if (used_temp) remove(temp_path.c_str());
        snprintf(__last_error, sizeof(__last_error), "could not decode audio data");
        printf("Could not load file: %s\n", decode_path.c_str());
        return false;
    }

    // Open-then-unlink so the temp WAV doesn't persist (see comment above).
    if (used_temp) {
#if defined(_WIN32)
        // Windows can't delete a file that's still open; defer to the next
        // load / teardown via __temp_audio_path.
        strncpy(__temp_audio_path, temp_path.c_str(), sizeof(__temp_audio_path) - 1);
        __temp_audio_path[sizeof(__temp_audio_path) - 1] = '\0';
#else
        unlink(temp_path.c_str());
#endif
    }

    ma_format format;
    ma_uint32 num_channels;
    ma_uint32 sample_rate;
    if (ma_decoder_get_data_format(&decoder, &format, &num_channels, &sample_rate, NULL, 0) != MA_SUCCESS) {
        printf("Failed to determine audio file format.\n");
        ma_decoder_uninit(&decoder);
        return false;
    }

    if (format != deviceConfig.playback.format) {
        printf("Audio file format mismatch %d != %d.\n", format, deviceConfig.playback.format);
    }
    if (num_channels != deviceConfig.playback.channels) {
        printf("Audio file channels mismatch %d != %d.\n", num_channels, deviceConfig.playback.channels);
    }
    if (sample_rate != deviceConfig.sampleRate) {
        printf("Audio file sample rate mismatch %d != %d.\n", sample_rate, deviceConfig.sampleRate);
    }

    if (ma_decoder_get_length_in_pcm_frames(&decoder, &__num_samples) != MA_SUCCESS) {
        printf("Failed to determine audio file duration.\n");
        ma_decoder_uninit(&decoder);
        return false;
    }

    ma_data_source_node_config nodeConfig = ma_data_source_node_config_init(&decoder);

    result = ma_data_source_node_init(&nodeGraph, &nodeConfig, NULL, &dataSourceNode);
    if (result != MA_SUCCESS) {
        printf("Failed to create data source node.\n");
        ma_decoder_uninit(&decoder);
        return false;
    }


    result = ma_node_attach_output_bus(&dataSourceNode, 0, ma_node_graph_get_endpoint(&nodeGraph), 0);
    if (result != MA_SUCCESS) {
        printf("Failed to attach node.\n");
        ma_decoder_uninit(&decoder);
        return false;
    }

    return true;
}

bool play_audio()
{
    ma_result result = ma_device_start(&device);
    if (result != MA_SUCCESS) {
        printf("Failed to start playback device.\n");
        tear_down_audio();
        return false;
    }

    return true;
}

bool stop_audio()
{
    if (ma_device_stop(&device) != MA_SUCCESS) {
        printf("Failed to start playback device.\n");
        tear_down_audio();
        return false;
    }

    return true;
}

uint32_t sample_rate()
{
    return deviceConfig.sampleRate;
}

int num_channels()
{
    return decoder.outputChannels;
}

uint64_t num_samples()
{
    return __num_samples;
}

const char *audio_last_error()
{
    return __last_error;
}

const char *audio_format_str()
{
    switch (deviceConfig.playback.format) {
        case ma_format_f32:
            return "f32";
        case ma_format_u8:
            return "u8";
        case ma_format_s16:
            return "s16";
        case ma_format_s24:
            return "s24";
        case ma_format_s32:
            return "s32";
        default:
            return "?";
    }
}

const char *audio_state_str()
{
    switch (ma_device_get_state(&device)) {
        case ma_device_state_starting:
            return "starting";
        case ma_device_state_started:
            return "started";
        case ma_device_state_stopping:
            return "stopping";
        case ma_device_state_stopped:
            return "stopped";
        case ma_device_state_uninitialized:
            return "uninitialized";
        default:
            return "?";
    }
}

bool audio_looping()
{
    return ma_data_source_node_is_looping(&dataSourceNode);
}

void audio_set_looping(bool loop)
{
    ma_result result = ma_data_source_node_set_looping(&dataSourceNode, loop);
    if (result != MA_SUCCESS) {
        printf("Unable to set looping mode.\n");
    }
}

uint64_t current_sample_position()
{
    ma_uint64 cursor;

    ma_result result = ma_decoder_get_cursor_in_pcm_frames(&decoder, &cursor);
    if (result != MA_SUCCESS) {
        return 0;
    }

    return cursor;
}

bool seek_audio(uint64_t targetFrame)
{
    if (targetFrame >= __num_samples) targetFrame = __num_samples-1;
    printf("seek %lld\n", targetFrame);
    ma_result result = ma_decoder_seek_to_pcm_frame(&decoder, targetFrame);
    if (result != MA_SUCCESS) {
        return false;
    }

    return true;
}

void set_volume(float vol)
{
//    ma_node_set_output_bus_volume(&dataSourceNode, 0, vol);
    ma_node_set_output_bus_volume(ma_node_graph_get_endpoint(&nodeGraph), 0, vol);
}
