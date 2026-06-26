// Nightingale Audio Player

#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include <vector>

#include "imgui.h"

#include "audio.h"
#include "widgets.h"
#include "embedded_font_ShareTechMono.inc"
#include "embedded_font_fontawesome.inc"

#include "nfd.h"

// IMGUI_DEFINE_MATH_OPERATORS is defined globally by the build (CMakeLists.txt).
#include "imgui_internal.h"

void DrawAudioPanel();
void DrawButtons(ImVec2 button_size);
bool LoadAudio(const char* path);
void BeginLoadAudio(const char* path);
void Play();
void Pause();
void Stop();
void NextTrack();
void PrevTrack();
void Seek(float time);

static int min(int a, int b) {
    if (a < b) return a;
    return b;
}

#include "app.h"

AppState appState;

ImFont *gTechFont = nullptr;
ImFont *gIconFont = nullptr;

// Log a message to the terminal
void Log(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    fprintf(stderr, "LOG: ");
    fprintf(stderr, format, args);
    fprintf(stderr, "\n");
    va_end(args);
}

// Display a message in the GUI (and to the terminal)
void Message(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(appState.message, sizeof(appState.message), format, args);
    va_end(args);
    Log(appState.message);
}

// Files in the application fonts/ folder are supposed to be embedded
// automatically (on iOS/Android/Emscripten), but that's not wired up.
void LoadFonts()
{
    ImGuiIO& io = ImGui::GetIO();

    //  gTechFont = io.Fonts->AddFontDefault();
    //  gIconFont = gTechFont;
    gTechFont = io.Fonts->AddFontFromMemoryCompressedBase85TTF(
                    ShareTechMono_compressed_data_base85,
                    20.0f);
    static const ImWchar icon_fa_ranges[] = { 0xF000, 0xF18B, 0 };
    gIconFont = io.Fonts->AddFontFromMemoryCompressedBase85TTF(
                    fontawesome_compressed_data_base85,
                    16.0f, NULL, icon_fa_ranges);
}

void Style_Mono()
{
    ImGuiStyle& style = ImGui::GetStyle();
    style.Alpha = 1.0;
    style.WindowRounding = 3;
    style.GrabRounding = 1;
    style.GrabMinSize = 20;
    style.FrameRounding = 3;
    style.WindowBorderSize = 0;
    style.ChildBorderSize = 0;
    style.FrameBorderSize = 1;

    // Based on this theme by enemymouse:
    // https://github.com/ocornut/imgui/issues/539#issuecomment-204412632
    // https://gist.github.com/enemymouse/c8aa24e247a1d7b9fc33d45091cbb8f0
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text]                   = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_TextDisabled]           = ImVec4(0.00f, 0.40f, 0.41f, 1.00f);
    colors[ImGuiCol_WindowBg]               = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_ChildBg]                = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_PopupBg]                = ImVec4(0.08f, 0.08f, 0.08f, 0.94f);
    colors[ImGuiCol_Border]                 = ImVec4(0.00f, 1.00f, 1.00f, 0.65f);
    colors[ImGuiCol_BorderShadow]           = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg]                = ImVec4(0.44f, 0.80f, 0.80f, 0.18f);
    colors[ImGuiCol_FrameBgHovered]         = ImVec4(0.44f, 0.80f, 0.80f, 0.27f);
    colors[ImGuiCol_FrameBgActive]          = ImVec4(0.44f, 0.81f, 0.86f, 0.66f);
    colors[ImGuiCol_TitleBg]                = ImVec4(0.14f, 0.18f, 0.21f, 0.78f);
    colors[ImGuiCol_TitleBgActive]          = ImVec4(0.00f, 0.54f, 0.55f, 0.78f);
    colors[ImGuiCol_TitleBgCollapsed]       = ImVec4(0.00f, 0.00f, 0.00f, 0.78f);
    colors[ImGuiCol_MenuBarBg]              = ImVec4(0.00f, 0.00f, 0.00f, 0.20f);
    colors[ImGuiCol_ScrollbarBg]            = ImVec4(0.22f, 0.29f, 0.30f, 0.71f);
    colors[ImGuiCol_ScrollbarGrab]          = ImVec4(0.00f, 1.00f, 1.00f, 0.44f);
    colors[ImGuiCol_ScrollbarGrabHovered]   = ImVec4(0.00f, 1.00f, 1.00f, 0.74f);
    colors[ImGuiCol_ScrollbarGrabActive]    = ImVec4(0.80f, 0.99f, 0.99f, 1.00f);
    colors[ImGuiCol_CheckMark]              = ImVec4(0.00f, 1.00f, 1.00f, 0.68f);
    colors[ImGuiCol_SliderGrab]             = ImVec4(0.00f, 1.00f, 1.00f, 0.36f);
    colors[ImGuiCol_SliderGrabActive]       = ImVec4(0.80f, 0.99f, 0.99f, 1.00f);
    colors[ImGuiCol_Button]                 = ImVec4(0.00f, 0.65f, 0.65f, 0.46f);
    colors[ImGuiCol_ButtonHovered]          = ImVec4(0.01f, 1.00f, 1.00f, 0.43f);
    colors[ImGuiCol_ButtonActive]           = ImVec4(0.80f, 0.99f, 0.99f, 1.00f);
    colors[ImGuiCol_Header]                 = ImVec4(0.00f, 1.00f, 1.00f, 0.33f);
    colors[ImGuiCol_HeaderHovered]          = ImVec4(0.00f, 1.00f, 1.00f, 0.42f);
    colors[ImGuiCol_HeaderActive]           = ImVec4(1.00f, 1.00f, 1.00f, 0.54f);
    colors[ImGuiCol_Separator]              = ImVec4(0.43f, 0.43f, 0.50f, 0.50f);
    colors[ImGuiCol_SeparatorHovered]       = ImVec4(0.10f, 0.40f, 0.75f, 0.78f);
    colors[ImGuiCol_SeparatorActive]        = ImVec4(0.10f, 0.40f, 0.75f, 1.00f);
    colors[ImGuiCol_ResizeGrip]             = ImVec4(0.00f, 1.00f, 1.00f, 0.54f);
    colors[ImGuiCol_ResizeGripHovered]      = ImVec4(0.00f, 1.00f, 1.00f, 0.74f);
    colors[ImGuiCol_ResizeGripActive]       = ImVec4(0.80f, 0.99f, 0.99f, 1.00f);
    colors[ImGuiCol_Tab]                    = ImVec4(0.12f, 0.31f, 0.31f, 1.00f);
    colors[ImGuiCol_TabHovered]             = ImVec4(0.80f, 0.99f, 0.99f, 1.00f);
    colors[ImGuiCol_TabActive]              = ImVec4(0.00f, 0.62f, 0.62f, 1.00f);
    colors[ImGuiCol_TabUnfocused]           = ImVec4(0.08f, 0.15f, 0.15f, 1.00f);
    colors[ImGuiCol_TabUnfocusedActive]     = ImVec4(0.14f, 0.43f, 0.43f, 1.00f);
    colors[ImGuiCol_DockingPreview]         = ImVec4(0.80f, 0.99f, 0.99f, 1.00f);
    colors[ImGuiCol_DockingEmptyBg]         = ImVec4(0.20f, 0.20f, 0.20f, 1.00f);
    colors[ImGuiCol_PlotLines]              = ImVec4(0.80f, 0.99f, 0.99f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered]       = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_PlotHistogram]          = ImVec4(0.80f, 0.99f, 0.99f, 0.55f);
    colors[ImGuiCol_PlotHistogramHovered]   = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_TextSelectedBg]         = ImVec4(0.00f, 1.00f, 1.00f, 0.22f);
    colors[ImGuiCol_DragDropTarget]         = ImVec4(1.00f, 1.00f, 0.00f, 0.90f);
    colors[ImGuiCol_NavHighlight]           = ImVec4(0.94f, 0.98f, 0.26f, 1.00f);
    colors[ImGuiCol_NavWindowingHighlight]  = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg]      = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
    colors[ImGuiCol_ModalWindowDimBg]       = ImVec4(0.04f, 0.10f, 0.09f, 0.51f);
}

void QueueFolder(const char* folder)
{
    strncpy(appState.queue_folder, folder, sizeof(appState.queue_folder));
}

void NextTrack()
{
    // ImGuiFs::PathStringVector files;
    // ImGuiFs::DirectoryGetFiles(appState.queue_folder, files);
    // if (files.size() == 0) {
    //   return;
    // }
    // for(int i=0; i<files.size()-1; i++) {
    //   if (!strcmp(files[i], appState.file_path)) {
    //     LoadAudio(files[i+1]);
    //     return;
    //   }
    // }
    // LoadAudio(files.front());
}

void PrevTrack()
{
    // ImGuiFs::PathStringVector files;
    // ImGuiFs::DirectoryGetFiles(appState.queue_folder, files);
    // if (files.size() == 0) {
    //   return;
    // }
    // for(int i=1; i<files.size(); i++) {
    //   if (!strcmp(files[i], appState.file_path)) {
    //     LoadAudio(files[i-1]);
    //     return;
    //   }
    // }
    // LoadAudio(files.back());
}

bool LoadAudio(const char* path)
{
    Stop();

    strncpy(appState.file_path, path, sizeof(appState.file_path));

    bool success = load_audio_file(appState.file_path);

    if (!success) {
        const char* err = audio_last_error();
        if (err && err[0]) {
            Message("Failed to load %s: %s", path, err);
        } else {
            Message("Failed to load: %s", path);
        }
        return false;
    }else{
        Message("Loaded: %s", path);
        return true;
    }
}

// Kick off an asynchronous load: the ffmpeg transcode (if any) runs on a
// background thread so the UI stays responsive and can show a progress bar.
// MainGui() polls load_audio_poll() each frame to finish the load and start
// playback. Used by the Load button; the command-line path uses LoadAudio().
void BeginLoadAudio(const char* path)
{
    Stop();
    strncpy(appState.file_path, path, sizeof(appState.file_path));
    appState.file_path[sizeof(appState.file_path) - 1] = '\0';
    appState.loading = true;
    appState.load_progress = 0.0f;
    load_audio_begin(appState.file_path);
}

void MainInit(int argc, char** argv)
{
    Style_Mono();

    LoadFonts();

    setup_audio();

    if (argc > 1) {
        if (LoadAudio(argv[1])) {
            Play();
        }
    }
}

void MainCleanup()
{
    Stop();
    tear_down_audio();
}

// Get the raw audio sample buffer (see also DataLen())
float* GetData()
{
    // TODO: num channels?
    return get_recent_data();
}

// Get the length, in samples, of the raw audio buffer (see also GetData())
unsigned int DataLen()
{
    // TODO: num channels?
    return recent_data_size();
}

// How many channels are in the raw audio buffer?
int GetChannels()
{
  return num_channels();
}

// How long, in seconds, is the current audio source?
// Note that Modplug length estimate may be wrong due
// to looping, halting problem, etc.
float LengthInSeconds()
{
    if (num_samples() == 0) return 0;
    return (double)num_samples() / (double)sample_rate();
}

void Play()
{
    play_audio();
    appState.playing = true;
}

void Pause()
{
    if (appState.playing) stop_audio();
    appState.playing = false;
}

void Stop()
{
    if (appState.playing) stop_audio();
    appState.playing = false;
}

void Seek(float time)
{
    int targetFrame = time * sample_rate();
    seek_audio(targetFrame);
    appState.playhead = time;
}

bool IconButton(const char* label, const ImVec2 size=ImVec2(0,0))
{
    ImGui::PushFont(gIconFont);
    bool result = ImGui::Button(label, size);
    ImGui::PopFont();
    return result;
}

ImU32 ImLerpColors(ImU32 col_a, ImU32 col_b, float t)
{
    int r = ImLerp((int)(col_a >> IM_COL32_R_SHIFT) & 0xFF, (int)(col_b >> IM_COL32_R_SHIFT) & 0xFF, t);
    int g = ImLerp((int)(col_a >> IM_COL32_G_SHIFT) & 0xFF, (int)(col_b >> IM_COL32_G_SHIFT) & 0xFF, t);
    int b = ImLerp((int)(col_a >> IM_COL32_B_SHIFT) & 0xFF, (int)(col_b >> IM_COL32_B_SHIFT) & 0xFF, t);
    int a = ImLerp((int)(col_a >> IM_COL32_A_SHIFT) & 0xFF, (int)(col_b >> IM_COL32_A_SHIFT) & 0xFF, t);
    return IM_COL32(r, g, b, a);
}

// The volume meter looks low most of the time, so boost it up a bit
float boost(float v) {
  return 1.0f - (1.0f - v) * (1.0f - v);
}

void DrawVolumeMeter(const char *label, ImVec2 size, float volume, float peak)
{
    // ImGuiIO& io = ImGui::GetIO();
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImVec2 pos = window->DC.CursorPos; // in screen space

    ImGui::InvisibleButton(label, size);

    ImDrawList *dl = window->DrawList;
    dl->AddRect(pos,
                pos + size,
                ImGui::GetColorU32(ImGuiCol_Border),
                style.FrameRounding);

    ImU32 base_color = ImGui::GetColorU32(ImGuiCol_FrameBg);
    ImU32 volume_color = ImLerpColors(
                                      base_color,
                                      ImGui::GetColorU32(ImGuiCol_SliderGrab),
                                      boost(volume)
                                      );
    ImU32 peak_color = ImLerpColors(
                                    base_color,
                                    ImGui::GetColorU32(ImGuiCol_SliderGrab),
                                    //IM_COL32(0xff, 0, 0, 0x88),
                                    boost(peak)
                                    );
    ImU32 highlight_color = ImGui::GetColorU32(ImGuiCol_Border);

    volume = ImSaturate(volume);
    peak = ImSaturate(peak);
    float volume_y = pos.y + size.y * (1.0 - volume);
    float peak_y = pos.y + size.y * (1.0 - peak);

    ImVec2 start = ImVec2(pos.x,
                          pos.y + size.y * (1.0 - peak));
    dl->AddRectFilledMultiColor(start,
                                pos + size,
                                peak_color,
                                peak_color,
                                base_color,
                                base_color);

    dl->AddLine(start, ImVec2(start.x + size.x, start.y), highlight_color);

    start = ImVec2(pos.x,
                   pos.y + size.y * (1.0 - volume));
    dl->AddRectFilledMultiColor(start,
                                pos + size,
                                volume_color,
                                volume_color,
                                base_color,
                                base_color);

    dl->AddLine(start, ImVec2(start.x + size.x, start.y), highlight_color);
}

// Map a normalized magnitude t in [0,1] to a heatmap color, using the app
// theme (same colors as the volume meter) so quiet bins stay dim and loud bins
// glow with the accent color.
ImU32 HeatColor(float t)
{
    t = ImSaturate(t);
    return ImLerpColors(ImGui::GetColorU32(ImGuiCol_FrameBg),
                        ImGui::GetColorU32(ImGuiCol_SliderGrab),
                        boost(t));
}

// Vertically scrolling frequency heatmap (waterfall spectrogram). Each call
// appends one line from the current FFT buffer at the top; older lines flow
// downward. Colors map magnitude through HeatColor().
void DrawFftHeatmap(const char *id, ImVec2 size, const float *fft, int n_bins,
                    float scale_min, float scale_max)
{
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImVec2 pos = window->DC.CursorPos; // in screen space

    int n_rows = (int)size.y;
    if (n_rows < 1) n_rows = 1;
    int row_stride = fft_size();

    // Ring buffer of rows; each row holds a full FFT frame. Reallocated if the
    // display height or FFT size changes.
    static std::vector<float> heat;
    static int heat_rows = 0;
    static int heat_stride = 0;
    static int heat_head = 0;   // index of the row holding the newest line
    static int heat_count = 0;  // number of valid rows
    if (heat_rows != n_rows || heat_stride != row_stride) {
        heat.assign((size_t)n_rows * row_stride, scale_min);
        heat_rows = n_rows;
        heat_stride = row_stride;
        heat_head = 0;
        heat_count = 0;
    }

    // Append the current FFT frame as the new newest line, but only every Nth
    // render so the waterfall scrolls at a readable pace.
    static const int kScrollDivider = 10;
    static int scroll_tick = 0;
    if (++scroll_tick >= kScrollDivider) {
        scroll_tick = 0;
        heat_head = (heat_head + n_rows - 1) % n_rows; // step "up" one slot
        memcpy(&heat[(size_t)heat_head * row_stride], fft, row_stride * sizeof(float));
        if (heat_count < n_rows) heat_count++;
    }

    ImGui::InvisibleButton(id, size);

    ImDrawList *dl = window->DrawList;

    // Number of columns to draw: cap at the pixel width so a large bin count
    // doesn't blow up the rect count.
    int cols = n_bins;
    int max_cols = (int)size.x;
    if (max_cols < 1) max_cols = 1;
    if (cols > max_cols) cols = max_cols;
    if (cols < 1) cols = 1;

    float inv_span = (scale_max > scale_min) ? 1.0f / (scale_max - scale_min) : 0.0f;
    float col_w = size.x / cols;

    for (int r = 0; r < heat_count; r++) {
        int slot = (heat_head + r) % n_rows;       // r==0 is newest -> top
        const float *row = &heat[(size_t)slot * row_stride];
        float y0 = pos.y + r;
        float y1 = y0 + 1.0f;

        for (int c = 0; c < cols; c++) {
            // When there are more bins than columns, take the max over the
            // bins that fall under this column.
            int b0 = (int)((int64_t)c * n_bins / cols);
            int b1 = (int)((int64_t)(c + 1) * n_bins / cols);
            if (b1 <= b0) b1 = b0 + 1;
            float v = scale_min;
            for (int b = b0; b < b1 && b < row_stride; b++) {
                if (row[b] > v) v = row[b];
            }
            float t = (v - scale_min) * inv_span;
            float x0 = pos.x + c * col_w;
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + col_w + 1.0f, y1), HeatColor(t));
        }
    }

    dl->AddRect(pos, pos + size,
                ImGui::GetColorU32(ImGuiCol_Border),
                style.FrameRounding);
}

// Two-line toggle button: "FFT" over "FRQ". The active mode's line is drawn in
// the normal text color, the other dimmed. Clicking flips *heatmap. Returns
// true when toggled.
bool FftModeToggle(const char *id, bool *heatmap)
{
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImVec2 pos = window->DC.CursorPos; // in screen space

    float line_h = ImGui::GetTextLineHeight();
    ImVec2 fft_sz = ImGui::CalcTextSize("FFT");
    ImVec2 frq_sz = ImGui::CalcTextSize("FRQ");
    float text_w = fmax(fft_sz.x, frq_sz.x);
    // No horizontal frame padding: the toggle stands in for the old "FFT" plot
    // label, so it should be exactly as wide as the text to keep the FFT zoom
    // knob aligned with the PCM zoom knob above it.
    ImVec2 size(text_w,
                line_h * 2.0f + style.FramePadding.y * 2.0f);

    bool clicked = ImGui::InvisibleButton(id, size);
    if (clicked) *heatmap = !*heatmap;

    ImU32 on_color = ImGui::GetColorU32(ImGuiCol_Text);
    ImU32 off_color = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    if (ImGui::IsItemHovered()) {
        // Brighten the inactive line a touch to signal interactivity.
        off_color = ImGui::GetColorU32(ImGuiCol_Text, 0.6f);
    }

    ImDrawList *dl = window->DrawList;
    float tx = pos.x;
    float ty = pos.y + style.FramePadding.y;
    dl->AddText(ImVec2(tx + (text_w - fft_sz.x) * 0.5f, ty),
                *heatmap ? off_color : on_color, "FFT");
    dl->AddText(ImVec2(tx + (text_w - frq_sz.x) * 0.5f, ty + line_h),
                *heatmap ? on_color : off_color, "FRQ");

    return clicked;
}

float limit(float t, float small, float big)
{
    return fmin(fmax(t, small), big);
}

void AppUpdate()
{
    appState.playhead = (double)current_sample_position() / (double)sample_rate();
}

static char buffer[256];
const char* timecode_from(float t) {

  // float fraction = t - floor(t);
  t = floor(t);
  int seconds = fmodf(t, 60.0);
  int minutes = fmodf(t/60.0, 60.0);
  int hours = floor(t/3600.0);

  snprintf(
    buffer, sizeof(buffer),
    "%d:%02d:%02d",
    hours, minutes, seconds); //, (int)(fraction*100.0));

  return buffer;
}

bool MainGui()
{
    AppUpdate();

    // ImGuiStyle& style = ImGui::GetStyle();

    ImGuiIO& io = ImGui::GetIO();
    ImVec2 displaySize = io.DisplaySize;
    if (io.ConfigFlags & ImGuiConfigFlags_DockingEnable) {
        ImGui::SetNextWindowSize(displaySize, ImGuiCond_FirstUseEver);
    }else{
        ImGui::SetNextWindowPos(ImVec2(0,0));
        ImGui::SetNextWindowSize(displaySize);
    }

    const char *app_name = "Nightingale";
    const char *window_id = "###MainWindow";
    char window_title[1024];
    char filename[PATH_MAX] = {""};
    // ImGuiFs::PathGetFileName(appState.file_path, filename);
    if (strlen(filename)) {
        snprintf(window_title, sizeof(window_title), "%s - %s%s", app_name, filename, window_id);
    }else{
        snprintf(window_title, sizeof(window_title), "%s%s", app_name, window_id);
    }

    ImGui::Begin(window_title,
                 &appState.show_main_window,
                 // ImGuiWindowFlags_NoResize |
                 // ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoTitleBar |
                 // ImGuiWindowFlags_NoBringToFrontOnFocus |
                 // ImGuiWindowFlags_NoDocking |
                 ImGuiWindowFlags_AlwaysAutoResize |
                 0);

    if (!appState.show_main_window) {
        return false;
    }

    ImVec2 button_size = ImVec2(ImGui::GetTextLineHeightWithSpacing(),
                                ImGui::GetTextLineHeightWithSpacing());

    if (IconButton("\uF00D", button_size)) {
        return false;
    }
    ImGui::SameLine();
    if (IconButton(appState.mini_mode ? "\uF077" : "\uF078", button_size)) {
        appState.mini_mode = !appState.mini_mode;
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(strlen(filename) ? filename : app_name);

    if (LengthInSeconds() > 0) {
        ImGui::SameLine();
        ImGui::Text("/ %s", timecode_from(appState.playhead));

        ImGui::SameLine();
        ImGui::Text("/ %s", timecode_from(LengthInSeconds()));
    }

    ImGui::SameLine();
    DrawButtons(button_size);

    // Drive the asynchronous transcode/load started by BeginLoadAudio(). This
    // runs every frame so the progress bar animates while ffmpeg works on a
    // background thread, and playback starts as soon as the decoder is ready.
    {
        float prog = 0.0f;
        switch (load_audio_poll(&prog)) {
            case LoadState::Working:
                appState.loading = true;
                appState.load_progress = prog;
                break;
            case LoadState::Done:
                appState.loading = false;
                Play();
                Message("Playing: %s", appState.file_path);
                break;
            case LoadState::Failed: {
                appState.loading = false;
                const char* err = audio_last_error();
                if (err && err[0]) Message("Failed to load %s: %s", appState.file_path, err);
                else               Message("Failed to load: %s", appState.file_path);
                break;
            }
            case LoadState::Idle:
                appState.loading = false;
                break;
        }
    }

    // ImGui::SameLine(ImGui::GetContentRegionAvailWidth() - button_size.x + style.ItemSpacing.x);

    ImVec2 contentSize = ImGui::GetContentRegionAvail();
    if (contentSize.y < 500) contentSize.y = 500;

    if (appState.mini_mode) {

    }else{
        // float splitter_size = 2.0f;
        // float w = contentSize.x - splitter_size - style.WindowPadding.x * 2;
        // float h = contentSize.y - style.WindowPadding.y * 2;
        // static float sz1 = 0;
        // static float sz2 = 0;
        // if (sz1 + sz2 != w) {
        //   float delta = (sz1 + sz2) - w;
        //   sz1 -= delta / 2;
        //   sz2 -= delta / 2;
        // }
        // Splitter(true, splitter_size, &sz1, &sz2, 8, 8, h, 8);
        // ImGui::BeginChild("1", ImVec2(sz1, h), true);

        // DrawAudioPanel();

        // ImGui::EndChild();
        // ImGui::SameLine();
        // ImGui::BeginChild("2", ImVec2(sz2, h), true);

        if (ImGui::BeginTabBar("MyTabBar", ImGuiTabBarFlags_None))
        {
            if (ImGui::BeginTabItem("Audio"))
            {
                DrawAudioPanel();

                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Theme"))
            {
                ImGui::ShowStyleEditor();

                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }

        // ImGui::EndChild();
    }
    ImGui::End();

    if (appState.show_demo_window) {
        ImGui::ShowDemoWindow();
    }

    return true;
}

char* OpenFileDialog(const char* file_types) {
    nfdchar_t *outPath = NULL;
    nfdresult_t result = NFD_OpenDialog(file_types, NULL, &outPath);
    if (result == NFD_OKAY) {
        return outPath;
    } else if (result == NFD_CANCEL) {
        return strdup("");
    } else {
        Message("Error: %s\n", NFD_GetError());
    }
    return strdup("");
}

char* SaveFileDialog(const char* file_types) {
    nfdchar_t *outPath = NULL;
    nfdresult_t result = NFD_SaveDialog(file_types, NULL, &outPath);
    if (result == NFD_OKAY) {
        return outPath;
    } else if (result == NFD_CANCEL) {
        return strdup("");
    } else {
        Message("Error: %s\n", NFD_GetError());
    }
    return strdup("");
}

void DrawButtons(ImVec2 button_size)
{
    ImGuiStyle& style = ImGui::GetStyle();

//    if (IconButton("\uF048##Prev", button_size)) {
//        PrevTrack();
//    }

    ImGui::SameLine();
    // toggle
    if (!appState.playing) {
        if (IconButton("\uF04B##Play", button_size)) {
            Play();
        }
    }else{
        if (IconButton("\uF04C##Pause", button_size)) {
            Pause();
        }
    }

    ImGui::SameLine();
    if (IconButton("\uF04D##Stop", button_size)) {
        Stop();
    }

//    ImGui::SameLine();
//    if (IconButton("\uF051##Next", button_size)) {
//        NextTrack();
//    }

  ImGui::SameLine();
  ImGui::PushStyleVar(
    ImGuiStyleVar_FrameBorderSize,
    appState.loop ? 2 : 1
    );
  ImGui::PushStyleColor(
    ImGuiCol_Border,
    style.Colors[appState.loop ? ImGuiCol_PlotLines : ImGuiCol_Border]
    );
  if (IconButton("\uF021##Loop", button_size)) {
    appState.loop = !appState.loop;
      audio_set_looping(appState.loop);
  }
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();

    ImGui::SameLine();

    if (IconButton("\uF07C##Load", button_size)) {
        Stop();
        char* chosenPath = OpenFileDialog("wav,mp3,flac,m4a,mp4,webm,aac,ogg,opus,aiff");
        if (strlen(chosenPath) > 0) {
            BeginLoadAudio(chosenPath);
//            QueueFolder(dlg.getLastDirectory());
        }
        free(chosenPath);
    }
    ImGui::SameLine();

    // if (IconButton("\uF074##NodeGraph", button_size)) {
    //   appState.show_node_graph = !appState.show_node_graph;
    // }
    // ImGui::SameLine();

    // if (IconButton("\uF0AE##Style", button_size)) {
    //   appState.show_style_editor = !appState.show_style_editor;
    // }
    // ImGui::SameLine();

    if (IconButton("\uF013##Demo", button_size)) {
        appState.show_demo_window = !appState.show_demo_window;
    }
}

void ComputeAndDrawVolumeMeter(ImVec2 size)
{
  static float peak = 0;
  static float volume = 0;
  float max_sample = 0;
  float* data = GetData();
  for (int i=0; i<DataLen(); i++) {
    if (data[i] > max_sample) max_sample = data[i];
  }

  volume = volume * 0.9f + max_sample * 0.1f;
  peak = fmax(volume, peak - 0.001f);

  DrawVolumeMeter(
    "Audio Meter",
    size,
    volume,
    peak
  );

  // float dB = 20.0f * log10(volume);
  // ImGui::Text("%f dB", dB);

}

void DrawAudioPanel()
{
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiIO& io = ImGui::GetIO();

    float duration = LengthInSeconds();

    ImGui::BeginGroup();
    {
        ImGui::BeginGroup();
        {
            if (ImGui::SliderFloat("POS", &appState.playhead, 0.0f, duration, timecode_from(appState.playhead))) {
                Seek(appState.playhead);
            }

            ImGui::BeginGroup();
            {
                ImGui::Text("RATE: %d", sample_rate());
                ImGui::Text("CHAN: %d", num_channels());
                ImGui::Text("SAMP: %llu", num_samples());
            }
            ImGui::EndGroup();

            ImGui::SameLine();

            ImGui::BeginGroup();
            {
                ImGui::Text("/ BYTES: -");
                ImGui::Text("/ TYPE: %s", audio_format_str());
                ImGui::Text("/ DUR: %.3fs", LengthInSeconds());
            }
            ImGui::EndGroup();
        }
        ImGui::EndGroup();

        float width = ImGui::CalcItemWidth();

        ImGui::SameLine();

        if (KnobFloat("VOL", &appState.volume, 0.005f, 0.0f, 1.0f, "%.2f")) {
            set_volume(appState.volume);
        }

        // this shows the mixed output waveform
        ImGui::PlotLines(
                         "PCM",
                         GetData(), //appState.audio.getWave(),
                         //                         DataLen() / GetChannels(),
                         min(appState.wav_len, DataLen()) / GetChannels(),  // values_count
                         0,    // values_offset
                         nullptr, // overlay_text
                         -1.0f, // scale_min
                         1.0f, // scale_max
                         ImVec2(width,100), // graph_size
                         sizeof(float) * GetChannels()
                         );

        ImGui::SameLine();

        float wav_len = appState.wav_len;
        if (KnobFloat("##PCM Zoom", &wav_len, 10.0f, 128, DataLen(), "%.0f")) {
            appState.wav_len = wav_len;
        }

        int n_bins = min(fft_size(), appState.fft_len);
        float *fft = calc_fft();
        if (!appState.freq_heatmap) {
            ImGui::PlotHistogram("##FFT",
                                 fft,
                                 n_bins,  // values_count
                                 0,    // values_offset
                                 nullptr, // overlay_text
                                 0, // scale_min
                                 5, // scale_max
                                 ImVec2(width,100) // graph_size
                                 );
        } else {
            DrawFftHeatmap("##FFTHeat", ImVec2(width,100), fft, n_bins, 0, 5);
        }

        // Tuck the toggle right against the graph using the same inner spacing
        // the old built-in "FFT" plot label used.
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);

        // The FFT label doubles as a 2-line toggle between the histogram (FFT)
        // and the scrolling heatmap (FRQ).
        FftModeToggle("##FFTMode", &appState.freq_heatmap);

        ImGui::SameLine();

        float fft_len = appState.fft_len;
        if (KnobFloat("##FFT Zoom", &fft_len, 10.0f, 16, DataLen(), "%.0f")) {
            appState.fft_len = fft_len;
        }
    }
    ImGui::EndGroup();

    ImVec2 size = ImGui::GetItemRectSize();
    ImVec2 corner = ImGui::GetItemRectMax();
    if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        corner -= ImGui::GetWindowPos();
    }

    static float peak = 0;
    static float volume = 0;
    float max_sample = 0;
    float* data = GetData(); //appState.audio.getWave();
    for (int i=0; i<DataLen(); i++) {
        if (data[i] > max_sample) max_sample = data[i];
    }

    volume = volume * 0.9f + max_sample * 0.1f;
    peak = fmax(volume, peak - 0.001f);

    size.x = 60;

    ImGui::SameLine();
    DrawVolumeMeter("Audio Meter",
                    size,
                    volume,
                    peak);

    // float dB = 20.0f * log10(volume);
    // ImGui::Text("%f dB", dB);

    ImGui::Spacing();

    if (appState.loading) {
        // While transcoding, the status line shows a progress bar in place of
        // the message ticker.
        char overlay[64];
        float bar_fraction;
        if (appState.load_progress >= 0.0f) {
            snprintf(overlay, sizeof(overlay), "Transcoding %.0f%%", appState.load_progress * 100.0f);
            bar_fraction = appState.load_progress;
        } else {
            // Duration unknown (or Windows): sweep an indeterminate bar.
            snprintf(overlay, sizeof(overlay), "Transcoding...");
            float t = (float)ImGui::GetTime();
            bar_fraction = t - (float)floor(t);
        }

        // Draw the bar without its built-in overlay (which tracks the fill edge
        // and so drifts right as it fills), then render the label ourselves
        // anchored to the left edge so it stays put.
        ImGui::ProgressBar(bar_fraction, ImVec2(-1.0f, 0.0f), "");
        ImVec2 bar_min = ImGui::GetItemRectMin();
        ImVec2 bar_max = ImGui::GetItemRectMax();
        ImVec2 text_size = ImGui::CalcTextSize(overlay);
        ImGuiStyle& bar_style = ImGui::GetStyle();
        ImVec2 text_pos(bar_min.x + bar_style.ItemInnerSpacing.x,
                        bar_min.y + (bar_max.y - bar_min.y - text_size.y) * 0.5f);
        ImGui::GetWindowDrawList()->AddText(text_pos, ImGui::GetColorU32(ImGuiCol_Text), overlay);
    } else if (StatusTicker(appState.message)) {
        appState.message[0] = '\0';
    }
}
