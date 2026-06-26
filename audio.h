#include "miniaudio.h"

// Result of polling an asynchronous load (see load_audio_begin/load_audio_poll).
enum class LoadState {
    Idle,     // no load in progress
    Working,  // transcoding; *progress is 0..1, or negative for indeterminate
    Done,     // loaded and ready to play
    Failed    // load failed; see audio_last_error()
};

bool setup_audio();
bool load_audio_file(const char* path);

// Asynchronous, progress-reporting load used by the UI. load_audio_begin() starts
// a background ffmpeg transcode (or readies a native file immediately).
// load_audio_poll() must be called once per frame on the main thread; it returns
// the current state and, while Working, writes 0..1 progress (or a negative value
// for an indeterminate bar) to *progress.
void load_audio_begin(const char* path);
LoadState load_audio_poll(float* progress);
bool play_audio();
bool stop_audio();
uint32_t sample_rate();
int num_channels();
uint64_t num_samples();
const char *audio_last_error();
const char *audio_format_str();
const char *audio_state_str();
uint64_t current_sample_position();
bool seek_audio(uint64_t targetFrame);
void tear_down_audio();
void set_volume(float vol);
int recent_data_size();
float *get_recent_data();
int fft_size();
float *calc_fft();
bool audio_looping();
void audio_set_looping(bool loop);
