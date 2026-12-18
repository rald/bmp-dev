#ifndef MINIAUDIO_IMPLEMENTATION
// Only define if you are NOT already compiling miniaudio.c / linking libminiaudio.a
// #define MINIAUDIO_IMPLEMENTATION
#endif
#include "miniaudio.h"

#include <FL/Fl.H>
#include <FL/Fl_Window.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Light_Button.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Hor_Slider.H>
#include <FL/Fl_Hor_Value_Slider.H>
#include <FL/Fl_Multi_Browser.H>
#include <FL/Fl_File_Chooser.H>

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <random>
#include <string>
#include <vector>

enum LoopMode {
    LOOP_OFF = 0,
    LOOP_ALL = 1,
    LOOP_ONE = 2
};

struct PlaylistItem {
    std::string path;
    std::string title;
};

static std::string trim_cr_lf(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static std::string dir_from_path(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? "" : path.substr(0, pos + 1);
}

static std::string basename_from_path(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

static bool is_abs_win_path(const std::string& p) {
    if (p.size() >= 2 && p[1] == ':') return true;
    if (p.size() >= 2 && ((p[0] == '/' && p[1] == '/') || (p[0] == '\\' && p[1] == '\\'))) return true;
    return false;
}

static std::string normalize_slashes(std::string p) {
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '/') p[i] = '\\';
    }
    return p;
}

static std::string format_time(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    int total = static_cast<int>(seconds);
    int mins = total / 60;
    int secs = total % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
    return std::string(buf);
}

struct AudioPlayer {
    ma_engine engine;
    ma_sound sound;
    bool engine_ready = false;
    bool sound_loaded = false;
    bool is_playing = false;
    bool user_seeking = false;
    bool shuffle_enabled = false;
    LoopMode loop_mode = LOOP_OFF;

    ma_uint64 cached_length_frames = 0;
    double last_slider_ratio = -1.0;
    std::string last_time_label;
    double seek_cooldown_until = 0.0;

    std::vector<PlaylistItem> playlist;
    std::vector<int> shuffle_order;
    int current_index = -1;
    int shuffle_pos = -1;
    std::mt19937 rng;

    Fl_Box* title_box = nullptr;
    Fl_Box* time_box = nullptr;
    Fl_Button* play_btn = nullptr;
    Fl_Light_Button* shuffle_btn = nullptr;
    Fl_Light_Button* loop_btn = nullptr;
    Fl_Hor_Slider* pos_slider = nullptr;
    Fl_Hor_Value_Slider* vol_slider = nullptr;
    Fl_Multi_Browser* list_browser = nullptr;

    AudioPlayer() {
        unsigned seed = static_cast<unsigned>(std::time(nullptr)) ^ static_cast<unsigned>(GetTickCount());
        rng.seed(seed);

        if (ma_engine_init(nullptr, &engine) == MA_SUCCESS) {
            engine_ready = true;
        }
    }

    ~AudioPlayer() {
        unload_sound();
        if (engine_ready) {
            ma_engine_uninit(&engine);
        }
    }

    void sync_loop_ui() {
        if (!loop_btn) return;
        if (loop_mode == LOOP_OFF) {
            loop_btn->value(0);
            loop_btn->label("Loop: Off");
        } else if (loop_mode == LOOP_ALL) {
            loop_btn->value(1);
            loop_btn->label("Loop: All");
        } else {
            loop_btn->value(1);
            loop_btn->label("Loop: One");
        }
    }

    void apply_sound_looping() {
        if (!sound_loaded) return;
        ma_sound_set_looping(&sound, (loop_mode == LOOP_ONE) ? MA_TRUE : MA_FALSE);
    }

    void cycle_loop_mode() {
        if (loop_mode == LOOP_OFF) loop_mode = LOOP_ALL;
        else if (loop_mode == LOOP_ALL) loop_mode = LOOP_ONE;
        else loop_mode = LOOP_OFF;

        sync_loop_ui();
        apply_sound_looping();
    }

    void set_time_label_if_changed(const std::string& label) {
        if (!time_box || label == last_time_label) return;
        last_time_label = label;
        time_box->copy_label(last_time_label.c_str());
    }

    void unload_sound() {
        if (sound_loaded) {
            ma_sound_stop(&sound);
            ma_sound_uninit(&sound);
            sound_loaded = false;
        }
        is_playing = false;
        user_seeking = false;
        cached_length_frames = 0;
        last_slider_ratio = -1.0;
        seek_cooldown_until = 0.0;
        last_time_label.clear();
        if (play_btn) play_btn->label("Play");
        if (pos_slider) pos_slider->value(0.0);
        set_time_label_if_changed("00:00 / 00:00");
    }

    void rebuild_shuffle_order(int keep_current_idx) {
        shuffle_order.clear();
        int n = static_cast<int>(playlist.size());
        if (n <= 0) {
            shuffle_pos = -1;
            return;
        }

        shuffle_order.reserve(n);
        for (int i = 0; i < n; ++i) {
            shuffle_order.push_back(i);
        }

        for (int i = n - 1; i > 0; --i) {
            std::uniform_int_distribution<int> dist(0, i);
            int j = dist(rng);
            std::swap(shuffle_order[i], shuffle_order[j]);
        }

        if (keep_current_idx >= 0 && keep_current_idx < n) {
            auto it = std::find(shuffle_order.begin(), shuffle_order.end(), keep_current_idx);
            if (it != shuffle_order.end()) {
                std::swap(*shuffle_order.begin(), *it);
            }
            shuffle_pos = 0;
        } else {
            shuffle_pos = 0;
        }
    }

    void refresh_browser() {
        if (!list_browser) return;
        std::vector<int> prev_selected;
        for (int i = 1; i <= list_browser->size(); ++i) {
            if (list_browser->selected(i)) {
                prev_selected.push_back(i - 1);
            }
        }

        list_browser->clear();

        for (size_t i = 0; i < playlist.size(); ++i) {
            char line[512];
            const char* prefix = (static_cast<int>(i) == current_index) ? "@b> " : "";
            std::snprintf(line, sizeof(line), "%s%zu. %s", prefix, i + 1, playlist[i].title.c_str());
            list_browser->add(line);
        }

        if (current_index >= 0 && current_index < static_cast<int>(playlist.size())) {
            list_browser->select(current_index + 1, 1);
        } else {
            for (size_t i = 0; i < prev_selected.size(); ++i) {
                int idx = prev_selected[i];
                if (idx >= 0 && idx < static_cast<int>(playlist.size())) {
                    list_browser->select(idx + 1, 1);
                }
            }
        }
    }

    bool load_index(int idx, bool start_playing) {
        if (!engine_ready || idx < 0 || idx >= static_cast<int>(playlist.size())) return false;

        unload_sound();
        current_index = idx;

        if (shuffle_enabled) {
            if (shuffle_order.size() != playlist.size()) {
                rebuild_shuffle_order(current_index);
            } else {
                for (size_t i = 0; i < shuffle_order.size(); ++i) {
                    if (shuffle_order[i] == current_index) {
                        shuffle_pos = static_cast<int>(i);
                        break;
                    }
                }
            }
        }

        const std::string& path = playlist[current_index].path;
        if (ma_sound_init_from_file(&engine, path.c_str(), MA_SOUND_FLAG_STREAM, nullptr, nullptr, &sound) == MA_SUCCESS) {
            sound_loaded = true;
            float vol = vol_slider ? static_cast<float>(vol_slider->value()) : 0.8f;
            ma_sound_set_volume(&sound, vol);
            apply_sound_looping();

            if (title_box) title_box->copy_label(playlist[current_index].title.c_str());

            if (start_playing) {
                ma_sound_start(&sound);
                is_playing = true;
                if (play_btn) play_btn->label("Pause");
            } else {
                is_playing = false;
                if (play_btn) play_btn->label("Play");
            }

            refresh_browser();
            update_position_ui();
            return true;
        } else {
            if (title_box) title_box->copy_label(("Failed: " + playlist[current_index].title).c_str());
            refresh_browser();
            return false;
        }
    }

    bool play_index(int idx) {
        return load_index(idx, true);
    }

    void add_mp3_batch(const std::vector<std::string>& paths, bool auto_play = false) {
        int first_added = static_cast<int>(playlist.size());
        int added_count = 0;

        for (size_t i = 0; i < paths.size(); ++i) {
            if (paths[i].empty()) continue;
            PlaylistItem item;
            item.path = normalize_slashes(paths[i]);
            item.title = basename_from_path(item.path);
            playlist.push_back(item);
            ++added_count;
        }

        if (added_count == 0) return;

        if (shuffle_enabled) {
            rebuild_shuffle_order(current_index);
        }
        refresh_browser();

        if (current_index == -1) {
            load_index(first_added, auto_play);
        }
    }

    void remove_selected() {
        if (!list_browser) return;

        std::vector<int> selected;
        for (int i = 1; i <= list_browser->size(); ++i) {
            if (list_browser->selected(i)) {
                selected.push_back(i - 1);
            }
        }
        if (selected.empty()) return;

        bool removing_current = false;
        bool was_playing = is_playing;
        int first_removed = selected.front();
        for (size_t i = 0; i < selected.size(); ++i) {
            if (selected[i] == current_index) {
                removing_current = true;
                break;
            }
        }

        for (int i = static_cast<int>(selected.size()) - 1; i >= 0; --i) {
            int idx = selected[i];
            if (idx >= 0 && idx < static_cast<int>(playlist.size())) {
                playlist.erase(playlist.begin() + idx);
            }
        }

        if (playlist.empty()) {
            current_index = -1;
            shuffle_order.clear();
            shuffle_pos = -1;
            unload_sound();
            if (title_box) title_box->label("No file loaded");
        } else if (removing_current) {
            int next_idx = first_removed;
            if (next_idx >= static_cast<int>(playlist.size())) {
                next_idx = static_cast<int>(playlist.size()) - 1;
            }
            current_index = -1;
            if (shuffle_enabled) rebuild_shuffle_order(-1);
            load_index(next_idx, was_playing);
        } else {
            int shift = 0;
            for (size_t i = 0; i < selected.size(); ++i) {
                if (selected[i] < current_index) ++shift;
            }
            current_index -= shift;
            if (shuffle_enabled) rebuild_shuffle_order(current_index);
        }

        refresh_browser();
    }

    void move_selected(int delta) {
        if (!list_browser) return;
        int sel = -1;
        for (int i = 1; i <= list_browser->size(); ++i) {
            if (list_browser->selected(i)) {
                sel = i - 1;
                break;
            }
        }
        int target = sel + delta;
        if (sel < 0 || target < 0 || sel >= static_cast<int>(playlist.size()) || target >= static_cast<int>(playlist.size())) {
            return;
        }

        std::swap(playlist[sel], playlist[target]);
        if (current_index == sel) current_index = target;
        else if (current_index == target) current_index = sel;

        refresh_browser();
        list_browser->deselect();
        list_browser->select(target + 1, 1);
    }

    void clear_playlist() {
        playlist.clear();
        shuffle_order.clear();
        shuffle_pos = -1;
        current_index = -1;
        unload_sound();
        if (title_box) title_box->label("No file loaded");
        refresh_browser();
    }

    bool load_m3u(const std::string& m3u_path) {
        std::ifstream in(m3u_path.c_str());
        if (!in.is_open()) return false;

        std::string base_dir = dir_from_path(m3u_path);
        std::vector<PlaylistItem> loaded;
        std::string pending_title;
        std::string line;

        while (std::getline(in, line)) {
            line = trim_cr_lf(line);
            if (line.empty()) continue;

            if (line.compare(0, 7, "#EXTINF") == 0) {
                size_t comma = line.find(',');
                if (comma != std::string::npos) {
                    pending_title = trim_cr_lf(line.substr(comma + 1));
                }
                continue;
            }
            if (line[0] == '#') continue;

            std::string full_path = line;
            if (!is_abs_win_path(full_path)) {
                full_path = base_dir + full_path;
            }
            full_path = normalize_slashes(full_path);

            PlaylistItem item;
            item.path = full_path;
            item.title = pending_title.empty() ? basename_from_path(full_path) : pending_title;
            pending_title.clear();
            loaded.push_back(item);
        }

        playlist.swap(loaded);
        current_index = -1;
        unload_sound();
        if (shuffle_enabled) rebuild_shuffle_order(-1);
        refresh_browser();

        if (!playlist.empty()) {
            load_index(0, false);
        } else if (title_box) {
            title_box->label("Playlist is empty");
        }
        return true;
    }

    bool save_m3u(const std::string& m3u_path) {
        std::ofstream out(m3u_path.c_str());
        if (!out.is_open()) return false;

        for (size_t i = 0; i < playlist.size(); ++i) {
            out << playlist[i].path << "\n";
        }
        return true;
    }

    void toggle_shuffle(bool enabled) {
        shuffle_enabled = enabled;
        if (shuffle_enabled) {
            rebuild_shuffle_order(current_index);
        }
    }

    void next_track(bool manual) {
        if (playlist.empty()) return;
        int n = static_cast<int>(playlist.size());

        if (shuffle_enabled) {
            if (shuffle_order.size() != playlist.size()) {
                rebuild_shuffle_order(current_index);
            }
            shuffle_pos += 1;
            if (shuffle_pos >= n) {
                if (!manual && loop_mode == LOOP_OFF) {
                    stop();
                    return;
                }
                rebuild_shuffle_order(-1);
                shuffle_pos = 0;
            }
            load_index(shuffle_order[shuffle_pos], is_playing || manual);
        } else {
            int next_idx = current_index + 1;
            if (next_idx >= n) {
                if (!manual && loop_mode == LOOP_OFF) {
                    stop();
                    return;
                }
                next_idx = 0;
            }
            load_index(next_idx, is_playing || manual);
        }
    }

    void prev_track() {
        if (playlist.empty()) return;
        int n = static_cast<int>(playlist.size());

        if (shuffle_enabled) {
            if (shuffle_order.size() != playlist.size()) {
                rebuild_shuffle_order(current_index);
            }
            shuffle_pos = (shuffle_pos - 1 + n) % n;
            load_index(shuffle_order[shuffle_pos], is_playing);
        } else {
            int prev_idx = (current_index <= 0) ? (n - 1) : (current_index - 1);
            load_index(prev_idx, is_playing);
        }
    }

    void toggle_play() {
        if (!sound_loaded) {
            if (!playlist.empty()) {
                int sel = 0;
                if (list_browser) {
                    for (int i = 1; i <= list_browser->size(); ++i) {
                        if (list_browser->selected(i)) {
                            sel = i - 1;
                            break;
                        }
                    }
                }
                load_index(sel, true);
            }
            return;
        }

        if (is_playing) {
            ma_sound_stop(&sound);
            is_playing = false;
            if (play_btn) play_btn->label("Play");
        } else {
            ma_sound_start(&sound);
            is_playing = true;
            if (play_btn) play_btn->label("Pause");
        }
    }

    void stop() {
        if (!sound_loaded) return;
        ma_sound_stop(&sound);
        ma_sound_seek_to_pcm_frame(&sound, 0);
        is_playing = false;
        last_slider_ratio = 0.0;
        seek_cooldown_until = 0.0;
        if (play_btn) play_btn->label("Play");
        if (pos_slider) pos_slider->value(0.0);
        update_position_ui();
    }

    void set_volume(float vol) {
        if (sound_loaded) {
            ma_sound_set_volume(&sound, vol);
        }
    }

    void seek_ratio(double ratio) {
        if (!sound_loaded) return;
        ratio = std::min(1.0, std::max(0.0, ratio));

        ma_uint64 length_frames = 0;
        if (ma_sound_get_length_in_pcm_frames(&sound, &length_frames) == MA_SUCCESS && length_frames > 0) {
            cached_length_frames = length_frames;
        } else {
            length_frames = cached_length_frames;
        }

        if (length_frames > 0) {
            ma_uint64 target = static_cast<ma_uint64>(ratio * static_cast<double>(length_frames));
            if (target >= length_frames) target = length_frames - 1;
            ma_sound_seek_to_pcm_frame(&sound, target);

            last_slider_ratio = ratio;
            if (pos_slider) {
                pos_slider->value(ratio);
            }
            seek_cooldown_until = static_cast<double>(GetTickCount()) / 1000.0 + 0.40;

            ma_uint32 sample_rate = ma_engine_get_sample_rate(&engine);
            if (sample_rate == 0) sample_rate = 48000;
            double seek_sec = static_cast<double>(target) / static_cast<double>(sample_rate);
            double len_sec = static_cast<double>(length_frames) / static_cast<double>(sample_rate);
            set_time_label_if_changed(format_time(seek_sec) + " / " + format_time(len_sec));
        }
    }

    void update_position_ui() {
        if (!sound_loaded) return;

        ma_uint64 cursor_frames = 0;
        ma_uint64 length_frames = 0;
        ma_uint32 sample_rate = ma_engine_get_sample_rate(&engine);
        if (sample_rate == 0) sample_rate = 48000;

        ma_sound_get_cursor_in_pcm_frames(&sound, &cursor_frames);
        if (ma_sound_get_length_in_pcm_frames(&sound, &length_frames) == MA_SUCCESS && length_frames > 0) {
            cached_length_frames = length_frames;
        } else {
            length_frames = cached_length_frames;
        }

        double cur_sec = static_cast<double>(cursor_frames) / static_cast<double>(sample_rate);
        double len_sec = (length_frames > 0)
            ? static_cast<double>(length_frames) / static_cast<double>(sample_rate)
            : 0.0;

        double now_sec = static_cast<double>(GetTickCount()) / 1000.0;
        bool in_cooldown = (now_sec < seek_cooldown_until);

        if (!user_seeking && !in_cooldown && pos_slider && length_frames > 0) {
            double ratio = static_cast<double>(cursor_frames) / static_cast<double>(length_frames);
            ratio = std::min(1.0, std::max(0.0, ratio));
            if (last_slider_ratio < 0.0 || std::fabs(ratio - last_slider_ratio) >= 0.004) {
                last_slider_ratio = ratio;
                pos_slider->value(ratio);
            }
        }

        if (!in_cooldown) {
            set_time_label_if_changed(format_time(cur_sec) + " / " + format_time(len_sec));
        }

        if (is_playing && loop_mode != LOOP_ONE && ma_sound_at_end(&sound)) {
            next_track(false);
        }
    }
};

class PlayerWindow : public Fl_Window {
public:
    Fl_Box* title_box = nullptr;
    Fl_Hor_Slider* pos_slider = nullptr;
    Fl_Box* time_box = nullptr;

    Fl_Button* prev_btn = nullptr;
    Fl_Button* play_btn = nullptr;
    Fl_Button* stop_btn = nullptr;
    Fl_Button* next_btn = nullptr;
    Fl_Light_Button* shuffle_btn = nullptr;
    Fl_Light_Button* loop_btn = nullptr;

    Fl_Box* vol_label = nullptr;
    Fl_Hor_Value_Slider* vol_slider = nullptr;
    Fl_Multi_Browser* list_browser = nullptr;

    Fl_Button* add_btn = nullptr;
    Fl_Button* load_m3u_btn = nullptr;
    Fl_Button* save_m3u_btn = nullptr;
    Fl_Button* up_btn = nullptr;
    Fl_Button* down_btn = nullptr;
    Fl_Button* rem_btn = nullptr;
    Fl_Button* clr_btn = nullptr;

    PlayerWindow(int w, int h, const char* title) : Fl_Window(w, h, title) {}

    void layout_controls(int W, int H) {
        const int pad = 15;
        const int gap = 5;
        const int inner_w = std::max(200, W - pad * 2);

        if (title_box) title_box->resize(pad, 12, inner_w, 28);

        const int time_w = 96;
        const int slider_w = std::max(80, inner_w - time_w - 6);
        if (pos_slider) pos_slider->resize(pad, 46, slider_w, 20);
        if (time_box) time_box->resize(pad + slider_w + 6, 46, time_w, 20);

        const int transport_y = 76;
        const int transport_h = 30;
        const int fixed_transport = 54 + 62 + 54 + 54 + 92 + 88 + gap * 5;
        double scale = static_cast<double>(inner_w) / static_cast<double>(std::max(1, fixed_transport));
        int x = pad;
        auto place_t = [&](Fl_Widget* w, int base_w) {
            if (!w) return;
            int bw = std::max(36, static_cast<int>(std::round(base_w * scale)));
            w->resize(x, transport_y, bw, transport_h);
            x += bw + gap;
        };
        place_t(prev_btn, 54);
        place_t(play_btn, 62);
        place_t(stop_btn, 54);
        place_t(next_btn, 54);
        place_t(shuffle_btn, 92);
        if (loop_btn) {
            int rem_w = std::max(56, (pad + inner_w) - x);
            loop_btn->resize(x, transport_y, rem_w, transport_h);
        }

        const int vol_label_w = 58;
        if (vol_label) vol_label->resize(pad, 115, vol_label_w, 22);
        if (vol_slider) vol_slider->resize(pad + vol_label_w, 115, std::max(80, inner_w - vol_label_w), 22);

        const int btn_h = 30;
        const int bottom_y = std::max(185, H - pad - btn_h);
        const int fixed_bottom = 72 + 76 + 76 + 42 + 48 + 45 + 41 + gap * 6;
        double bscale = static_cast<double>(inner_w) / static_cast<double>(std::max(1, fixed_bottom));
        x = pad;
        auto place_b = [&](Fl_Widget* w, int base_w) {
            if (!w) return;
            int bw = std::max(32, static_cast<int>(std::round(base_w * bscale)));
            w->resize(x, bottom_y, bw, btn_h);
            x += bw + gap;
        };
        place_b(add_btn, 72);
        place_b(load_m3u_btn, 76);
        place_b(save_m3u_btn, 76);
        place_b(up_btn, 42);
        place_b(down_btn, 48);
        place_b(rem_btn, 45);
        if (clr_btn) {
            int rem_w = std::max(34, (pad + inner_w) - x);
            clr_btn->resize(x, bottom_y, rem_w, btn_h);
        }

        const int list_top = 148;
        const int list_h = std::max(60, bottom_y - 10 - list_top);
        if (list_browser) list_browser->resize(pad, list_top, inner_w, list_h);
    }

    void resize(int X, int Y, int W, int H) override {
        Fl_Window::resize(X, Y, W, H);
        layout_controls(W, H);
        redraw();
    }
};

// --- FLTK Callbacks ---
static void tick_cb(void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    player->update_position_ui();
    Fl::repeat_timeout(0.25, tick_cb, userdata);
}

static void add_mp3_cb(Fl_Widget*, void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);

    Fl_File_Chooser chooser(".", "*.mp3", Fl_File_Chooser::MULTI, "Add MP3 Files");
    chooser.show();

    while (chooser.shown()) {
        Fl::wait();
    }

    if (chooser.count() <= 0) return;

    std::vector<std::string> files;
    files.reserve(chooser.count());
    for (int i = 1; i <= chooser.count(); ++i) {
        const char* p = chooser.value(i);
        if (p && p[0] != '\0') {
            files.push_back(p);
        }
    }

    if (!files.empty()) {
        player->add_mp3_batch(files, false);
    }
}

static void load_m3u_cb(Fl_Widget*, void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    const char* file = fl_file_chooser("Open M3U Playlist", "M3U Playlists (*.{m3u,m3u8})", nullptr);
    if (file) {
        player->load_m3u(file);
    }
}

static void save_m3u_cb(Fl_Widget*, void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    const char* file = fl_file_chooser("Save M3U Playlist", "M3U Playlists (*.{m3u,m3u8})", "playlist.m3u");
    if (file) {
        std::string path(file);
        if (path.find('.') == std::string::npos) path += ".m3u";
        player->save_m3u(path);
    }
}

static void play_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->toggle_play();
}

static void stop_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->stop();
}

static void prev_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->prev_track();
}

static void next_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->next_track(true);
}

static void shuffle_cb(Fl_Widget* w, void* userdata) {
    auto* btn = static_cast<Fl_Light_Button*>(w);
    static_cast<AudioPlayer*>(userdata)->toggle_shuffle(btn->value() != 0);
}

static void loop_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->cycle_loop_mode();
}

static void vol_cb(Fl_Widget* w, void* userdata) {
    auto* slider = static_cast<Fl_Hor_Value_Slider*>(w);
    static_cast<AudioPlayer*>(userdata)->set_volume(static_cast<float>(slider->value()));
}

static void pos_cb(Fl_Widget* w, void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    auto* slider = static_cast<Fl_Hor_Slider*>(w);

    int ev = Fl::event();
    if (ev == FL_PUSH || ev == FL_DRAG) {
        player->user_seeking = true;
        return;
    }

    player->seek_ratio(slider->value());
    player->user_seeking = false;
}

static void browser_cb(Fl_Widget* w, void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    auto* browser = static_cast<Fl_Multi_Browser*>(w);
    int idx = browser->value() - 1;
    if (idx >= 0 && Fl::event_clicks() > 0) {
        player->play_index(idx);
    }
}

static void remove_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->remove_selected();
}

static void up_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->move_selected(-1);
}

static void down_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->move_selected(1);
}

static void clear_cb(Fl_Widget*, void* userdata) {
    static_cast<AudioPlayer*>(userdata)->clear_playlist();
}

int main(int argc, char** argv) {
    Fl::scheme("gtk+");

    PlayerWindow* win = new PlayerWindow(460, 370, "BMP MP3 Player");
    AudioPlayer player;

    win->title_box = new Fl_Box(15, 12, 430, 28, "No file loaded");
    win->title_box->box(FL_FLAT_BOX);
    win->title_box->color(fl_rgb_color(235, 235, 235));
    win->title_box->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_CLIP);
    player.title_box = win->title_box;

    win->pos_slider = new Fl_Hor_Slider(15, 46, 330, 20);
    win->pos_slider->bounds(0.0, 1.0);
    win->pos_slider->value(0.0);
    win->pos_slider->clear_visible_focus();
    win->pos_slider->callback(pos_cb, &player);
    win->pos_slider->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
    player.pos_slider = win->pos_slider;

    win->time_box = new Fl_Box(352, 46, 93, 20, "00:00 / 00:00");
    win->time_box->box(FL_FLAT_BOX);
    win->time_box->color(win->color());
    win->time_box->align(FL_ALIGN_INSIDE | FL_ALIGN_RIGHT | FL_ALIGN_CLIP);
    player.time_box = win->time_box;

    win->prev_btn = new Fl_Button(15, 76, 54, 30, "Prev");
    win->prev_btn->callback(prev_cb, &player);

    win->play_btn = new Fl_Button(74, 76, 62, 30, "Play");
    win->play_btn->callback(play_cb, &player);
    player.play_btn = win->play_btn;

    win->stop_btn = new Fl_Button(141, 76, 54, 30, "Stop");
    win->stop_btn->callback(stop_cb, &player);

    win->next_btn = new Fl_Button(200, 76, 54, 30, "Next");
    win->next_btn->callback(next_cb, &player);

    win->shuffle_btn = new Fl_Light_Button(260, 76, 92, 30, "Shuffle");
    win->shuffle_btn->callback(shuffle_cb, &player);
    player.shuffle_btn = win->shuffle_btn;

    win->loop_btn = new Fl_Light_Button(357, 76, 88, 30, "Loop: Off");
    win->loop_btn->callback(loop_cb, &player);
    player.loop_btn = win->loop_btn;

    win->vol_label = new Fl_Box(15, 115, 58, 22, "Volume");
    win->vol_label->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_CLIP);

    win->vol_slider = new Fl_Hor_Value_Slider(73, 115, 372, 22);
    win->vol_slider->bounds(0.0, 1.0);
    win->vol_slider->value(0.8);
    win->vol_slider->callback(vol_cb, &player);
    player.vol_slider = win->vol_slider;

    win->list_browser = new Fl_Multi_Browser(15, 148, 430, 165);
    win->list_browser->callback(browser_cb, &player);
    player.list_browser = win->list_browser;

    win->add_btn = new Fl_Button(15, 323, 72, 30, "+ MP3");
    win->add_btn->callback(add_mp3_cb, &player);

    win->load_m3u_btn = new Fl_Button(92, 323, 76, 30, "Load M3U");
    win->load_m3u_btn->callback(load_m3u_cb, &player);

    win->save_m3u_btn = new Fl_Button(173, 323, 76, 30, "Save M3U");
    win->save_m3u_btn->callback(save_m3u_cb, &player);

    win->up_btn = new Fl_Button(254, 323, 42, 30, "Up");
    win->up_btn->callback(up_cb, &player);

    win->down_btn = new Fl_Button(301, 323, 48, 30, "Down");
    win->down_btn->callback(down_cb, &player);

    win->rem_btn = new Fl_Button(354, 323, 45, 30, "Del");
    win->rem_btn->callback(remove_cb, &player);

    win->clr_btn = new Fl_Button(404, 323, 41, 30, "Clr");
    win->clr_btn->callback(clear_cb, &player);

    win->layout_controls(win->w(), win->h());
    win->end();
    win->size_range(420, 260);
    win->show(argc, argv);

    Fl::add_timeout(0.25, tick_cb, &player);

    int rc = Fl::run();
    Fl::remove_timeout(tick_cb, &player);
    return rc;
}