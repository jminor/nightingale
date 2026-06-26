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
#include <atomic>
#include <thread>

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

// Query a media file's duration in seconds via ffprobe, or -1 if unknown. Used
// to turn ffmpeg's running progress into a 0..1 fraction. POSIX only; on Windows
// we report -1 and the UI falls back to an indeterminate bar.
#if !defined(_WIN32)
static double probe_duration_seconds(const char* input)
{
    int fds[2];
    if (pipe(fds) != 0) return -1.0;

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    posix_spawn_file_actions_addclose(&fa, fds[1]);

    const char* argv[] = {
        "ffprobe", "-v", "error",
        "-show_entries", "format=duration",
        "-of", "default=nokey=1:noprint_wrappers=1",
        input, NULL
    };

    pid_t pid;
    int rc = posix_spawnp(&pid, "ffprobe", &fa, NULL, (char* const*)argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    if (rc != 0) { close(fds[0]); return -1.0; }

    std::string out;
    char buf[64];
    ssize_t n;
    while ((n = read(fds[0], buf, sizeof(buf))) > 0) out.append(buf, (size_t)n);
    close(fds[0]);

    int status;
    waitpid(pid, &status, 0);
    if (out.empty()) return -1.0;
    double d = atof(out.c_str());
    return (d > 0.0) ? d : -1.0;
}
#else
static double probe_duration_seconds(const char* /*input*/) { return -1.0; }
#endif

// Transcode an arbitrary media file to a temporary 48kHz/stereo/16-bit WAV using
// the ffmpeg CLI. The video stream (if any) is dropped via -vn so only audio is
// kept. On success out_temp_path holds the temp file path; on failure err holds
// a short human-readable reason. Requires ffmpeg to be installed on PATH.
//
// If progress is non-null and total_seconds > 0 (POSIX only), ffmpeg's machine
// readable progress is parsed and *progress is updated from 0.0 to 1.0 as it
// runs. progress may also be set to a negative value by the caller to request an
// indeterminate bar; this function then just leaves it negative until completion.
static bool transcode_to_temp_wav(const char* input, std::string& out_temp_path, std::string& err,
                                  std::atomic<float>* progress, double total_seconds)
{
#if defined(_WIN32)
    char tmpdir[MAX_PATH];
    if (GetTempPathA((DWORD)sizeof(tmpdir), tmpdir) == 0) { err = "could not locate temp directory"; return false; }
    char tmpfile[MAX_PATH];
    if (GetTempFileNameA(tmpdir, "ngl", 0, tmpfile) == 0) { err = "could not create temp file"; return false; }
    out_temp_path = tmpfile;  // ffmpeg's "-f wav" writes a WAV regardless of the suffix

    // No incremental progress on Windows (the caller shows an indeterminate bar).
    const char* argv[] = {
        "ffmpeg", "-y", "-nostdin", "-loglevel", "error",
        "-i", input,
        "-vn", "-ac", "2", "-ar", "48000",
        "-f", "wav", "-c:a", "pcm_s16le",
        out_temp_path.c_str(),
        NULL
    };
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

    // Only set up the progress pipe when we have a duration to measure against.
    bool want_progress = (progress != NULL && total_seconds > 0.0);
    int fds[2];
    bool have_pipe = (want_progress && pipe(fds) == 0);

    std::vector<const char*> argv;
    argv.push_back("ffmpeg"); argv.push_back("-y"); argv.push_back("-nostdin");
    argv.push_back("-loglevel"); argv.push_back("error");
    argv.push_back("-i"); argv.push_back(input);
    argv.push_back("-vn"); argv.push_back("-ac"); argv.push_back("2");
    argv.push_back("-ar"); argv.push_back("48000");
    argv.push_back("-f"); argv.push_back("wav");
    argv.push_back("-c:a"); argv.push_back("pcm_s16le");
    if (have_pipe) { argv.push_back("-progress"); argv.push_back("pipe:1"); argv.push_back("-nostats"); }
    argv.push_back(out_temp_path.c_str());
    argv.push_back(NULL);

    posix_spawn_file_actions_t fa;
    bool have_fa = false;
    if (have_pipe) {
        posix_spawn_file_actions_init(&fa);
        have_fa = true;
        posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
        posix_spawn_file_actions_addclose(&fa, fds[0]);
        posix_spawn_file_actions_addclose(&fa, fds[1]);
    }

    pid_t pid;
    int spawn_rc = posix_spawnp(&pid, "ffmpeg", have_fa ? &fa : NULL, NULL, (char* const*)argv.data(), environ);
    if (have_fa) posix_spawn_file_actions_destroy(&fa);
    if (have_pipe) close(fds[1]);
    if (spawn_rc != 0) {
        if (have_pipe) close(fds[0]);
        err = (spawn_rc == ENOENT) ? "ffmpeg not found - install ffmpeg to play this format"
                                   : "could not launch ffmpeg";
        unlink(out_temp_path.c_str());
        return false;
    }

    if (have_pipe) {
        // ffmpeg writes newline-delimited "key=value" progress to stdout. We
        // pull "out_time=HH:MM:SS.us" and turn it into a fraction of the total.
        std::string acc;
        char rbuf[256];
        ssize_t n;
        while ((n = read(fds[0], rbuf, sizeof(rbuf))) > 0) {
            acc.append(rbuf, (size_t)n);
            size_t nl;
            while ((nl = acc.find('\n')) != std::string::npos) {
                std::string line = acc.substr(0, nl);
                acc.erase(0, nl + 1);
                if (line.compare(0, 9, "out_time=") == 0) {
                    int h = 0, m = 0;
                    double s = 0.0;
                    if (sscanf(line.c_str() + 9, "%d:%d:%lf", &h, &m, &s) == 3) {
                        double cur = h * 3600.0 + m * 60.0 + s;
                        float frac = (float)(cur / total_seconds);
                        if (frac < 0.0f) frac = 0.0f;
                        if (frac > 1.0f) frac = 1.0f;
                        progress->store(frac);
                    }
                }
            }
        }
        close(fds[0]);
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
    if (progress) progress->store(1.0f);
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

// Tear down the current decoder/node and clear per-track state so a new file can
// be loaded. Also removes any deferred temp file (Windows).
static void reset_decoder_state()
{
    ma_decoder_uninit(&decoder);
    __num_samples = 0;

    // Remove any temp file left over from a previous load (on Windows deletion
    // is deferred to here; on POSIX the file was already unlinked after opening).
    if (__temp_audio_path[0]) {
        remove(__temp_audio_path);
        __temp_audio_path[0] = '\0';
    }
    __last_error[0] = '\0';

    ma_node_detach_full(&dataSourceNode);
    ma_data_source_uninit(&dataSourceNode);
}

// Initialize the decoder and node graph from an already-decodable file (a native
// wav/mp3/flac, or a transcoded temp WAV). If used_temp is set, the temp file is
// unlinked immediately after opening (POSIX) so it never lingers on disk; the
// decoder keeps its own handle open for the duration of playback. Must run on the
// main thread since it touches the miniaudio device's node graph.
static bool init_decoder_from(const std::string& decode_path, bool used_temp, const std::string& temp_path)
{
    ma_decoder_config decoderConfig = ma_decoder_config_init(deviceConfig.playback.format,
                                                      deviceConfig.playback.channels,
                                                      deviceConfig.sampleRate);
    ma_result result = ma_decoder_init_file(decode_path.c_str(), &decoderConfig, &decoder);
    if (result != MA_SUCCESS) {
        if (used_temp) remove(temp_path.c_str());
        snprintf(__last_error, sizeof(__last_error), "could not decode audio data");
        printf("Could not load file: %s\n", decode_path.c_str());
        return false;
    }

    // Open-then-unlink so the temp WAV doesn't persist.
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
        snprintf(__last_error, sizeof(__last_error), "could not read audio format");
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
        snprintf(__last_error, sizeof(__last_error), "could not read audio length");
        return false;
    }

    ma_data_source_node_config nodeConfig = ma_data_source_node_config_init(&decoder);

    result = ma_data_source_node_init(&nodeGraph, &nodeConfig, NULL, &dataSourceNode);
    if (result != MA_SUCCESS) {
        printf("Failed to create data source node.\n");
        ma_decoder_uninit(&decoder);
        snprintf(__last_error, sizeof(__last_error), "could not create audio node");
        return false;
    }


    result = ma_node_attach_output_bus(&dataSourceNode, 0, ma_node_graph_get_endpoint(&nodeGraph), 0);
    if (result != MA_SUCCESS) {
        printf("Failed to attach node.\n");
        ma_decoder_uninit(&decoder);
        snprintf(__last_error, sizeof(__last_error), "could not attach audio node");
        return false;
    }

    return true;
}

// Synchronous load (used at startup for a command-line file). Formats miniaudio
// can't decode natively are transcoded to a temp WAV with ffmpeg first, blocking
// until it finishes. The UI uses the async load_audio_begin/poll pair below.
bool load_audio_file(const char* path)
{
    reset_decoder_state();

    std::string decode_path = path;
    std::string temp_path;
    bool used_temp = false;
    if (needs_transcode(file_extension_lower(path))) {
        std::string err;
        if (!transcode_to_temp_wav(path, temp_path, err, NULL, -1.0)) {
            snprintf(__last_error, sizeof(__last_error), "%s", err.c_str());
            printf("Transcode failed for %s: %s\n", path, err.c_str());
            return false;
        }
        decode_path = temp_path;
        used_temp = true;
    }

    return init_decoder_from(decode_path, used_temp, temp_path);
}

// ---- Asynchronous, progress-reporting load (used by the UI) ----------------
//
// load_audio_begin() tears down the current track and kicks off the ffmpeg
// transcode on a background thread (or marks the file ready immediately if it's
// a native format). load_audio_poll() is called once per frame on the main
// thread: it reports progress while transcoding and, once the transcode is done,
// performs the decoder init (which must stay on the main thread) and reports the
// final result.
struct LoadJob {
    std::thread thread;
    std::atomic<int> phase;       // 0 idle, 1 transcoding, 2 transcode ok, 3 transcode failed
    std::atomic<float> progress;  // 0..1, or negative for an indeterminate bar
    std::string input_path;
    std::string temp_path;
    std::string err;
    bool used_temp;
    bool active;
    bool native;

    LoadJob() : phase(0), progress(0.0f), used_temp(false), active(false), native(false) {}
};

static LoadJob __job;

void load_audio_begin(const char* path)
{
    // Don't leave a previous worker thread dangling (e.g. rapid re-loads).
    if (__job.thread.joinable()) __job.thread.join();

    reset_decoder_state();

    __job.input_path = path;
    __job.temp_path.clear();
    __job.err.clear();
    __job.used_temp = false;
    __job.active = true;

    if (!needs_transcode(file_extension_lower(path))) {
        // Native format: nothing to transcode, ready to init immediately.
        __job.native = true;
        __job.progress.store(1.0f);
        __job.phase.store(2);
        return;
    }

    __job.native = false;
    __job.progress.store(0.0f);
    __job.phase.store(1);
    __job.thread = std::thread([]() {
        double dur = probe_duration_seconds(__job.input_path.c_str());
        if (dur <= 0.0) __job.progress.store(-1.0f);  // unknown -> indeterminate
        std::string err;
        bool ok = transcode_to_temp_wav(__job.input_path.c_str(), __job.temp_path, err,
                                        &__job.progress, dur);
        if (ok) {
            __job.used_temp = true;
            __job.phase.store(2);
        } else {
            __job.err = err;
            __job.phase.store(3);
        }
    });
}

LoadState load_audio_poll(float* progress)
{
    if (!__job.active) return LoadState::Idle;

    int phase = __job.phase.load();
    if (phase == 1) {
        if (progress) *progress = __job.progress.load();
        return LoadState::Working;
    }

    // Transcode finished (ok/fail) or a native file is ready. Reap the worker.
    if (__job.thread.joinable()) __job.thread.join();
    __job.active = false;

    if (phase == 3) {
        snprintf(__last_error, sizeof(__last_error), "%s", __job.err.c_str());
        return LoadState::Failed;
    }

    // phase == 2: do the decoder init here, on the main thread.
    const std::string& decode_path = __job.native ? __job.input_path : __job.temp_path;
    bool ok = init_decoder_from(decode_path, __job.used_temp, __job.temp_path);
    return ok ? LoadState::Done : LoadState::Failed;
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
