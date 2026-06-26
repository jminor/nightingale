

#include <stdio.h>
#include <stdlib.h>
#include <math.h>

// #include "imguihelper.h"
// #include "imgui_plot.h"
// #include "imguifilesystem.h"
#include "imgui_internal.h"

// Struct that holds the application's state
struct AppState
{
    char file_path[PATH_MAX];
    char queue_folder[PATH_MAX];
    
    bool playing = false;
    float volume = 1.0f;
    float playhead = 0.0f;
    bool loop = false;
    uint32_t selection_start = 0;
    uint32_t selection_length = 1000;
    uint32_t wav_len = 1024;
    uint32_t fft_len = 256;
    bool freq_heatmap = false;   // false = FFT histogram, true = FRQ heatmap

    char message[1024];

    bool loading = false;        // an async transcode/load is in progress
    float load_progress = 0.0f;  // 0..1 while transcoding, or negative for indeterminate

    bool show_main_window = true;
    bool mini_mode = false;
    bool show_style_editor = false;
    bool show_demo_window = false;
};

extern AppState appState;
extern ImFont *gTechFont;
extern ImFont *gIconFont;

void MainInit(int argc, char** argv);
bool MainGui();
void MainCleanup();


