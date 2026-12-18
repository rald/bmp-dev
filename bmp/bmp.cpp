#ifndef MINIAUDIO_IMPLEMENTATION
// Only define if you are NOT already compiling miniaudio.c / linking libminiaudio.a
// #define MINIAUDIO_IMPLEMENTATION
#endif
#include "miniaudio.h"

#include <FL/Fl.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Hor_Slider.H>
#include <FL/Fl_Hor_Value_Slider.H>
#include <FL/Fl_Multi_Browser.H>
#include <FL/Fl_File_Chooser.H>
#include <FL/Fl_Image.H>

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

class PlayerWindow;

enum LoopMode {
    LOOP_OFF = 0,
    LOOP_ALL = 1,
    LOOP_ONE = 2
};

struct PlaylistItem {
    std::string path;
    std::string title;
};

struct PlayerConfig {
    bool dark_mode = true;
};

static std::string trim_cr_lf(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static std::string to_lower_ascii(std::string s) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] >= 'A' && s[i] <= 'Z') {
            s[i] = static_cast<char>(s[i] - 'A' + 'a');
        }
    }
    return s;
}

static std::string dir_from_path(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? "" : path.substr(0, pos + 1);
}

static std::string basename_from_path(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

static std::string stem_from_path(const std::string& path) {
    std::string base = basename_from_path(path);
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return base;
    return base.substr(0, dot);
}

static std::string get_temp_dir_path() {
    char temp_dir[MAX_PATH];
    DWORD len = GetTempPathA(MAX_PATH, temp_dir);
    if (len > 0 && len < MAX_PATH) {
        std::string p(temp_dir);
        if (!p.empty() && p.back() != '\\' && p.back() != '/') {
            p.push_back('\\');
        }
        return p;
    }
    return "";
}

static std::string get_status_file_path() {
    std::string dir = get_temp_dir_path();
    return dir.empty() ? "bmp.txt" : (dir + "bmp.txt");
}

static std::string get_home_dir_path() {
    char profile[MAX_PATH];
    DWORD len = GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::string p(profile);
        if (!p.empty() && p.back() != '\\' && p.back() != '/') {
            p.push_back('\\');
        }
        return p;
    }
    char drive[MAX_PATH], path[MAX_PATH];
    DWORD dlen = GetEnvironmentVariableA("HOMEDRIVE", drive, MAX_PATH);
    DWORD plen = GetEnvironmentVariableA("HOMEPATH", path, MAX_PATH);
    if (dlen > 0 && plen > 0 && dlen < MAX_PATH && plen < MAX_PATH) {
        std::string p = std::string(drive) + std::string(path);
        if (!p.empty() && p.back() != '\\' && p.back() != '/') {
            p.push_back('\\');
        }
        return p;
    }
    return "";
}

static std::string get_config_file_path() {
    std::string home = get_home_dir_path();
    return home.empty() ? ".bmprc" : (home + ".bmprc");
}

static PlayerConfig load_config() {
    PlayerConfig cfg;
    std::ifstream in(get_config_file_path().c_str());
    if (!in.is_open()) return cfg;

    std::string line;
    while (std::getline(in, line)) {
        line = trim_cr_lf(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string key = to_lower_ascii(trim_cr_lf(line.substr(0, eq)));
        std::string val = to_lower_ascii(trim_cr_lf(line.substr(eq + 1)));

        if (key == "theme" || key == "mode") {
            if (val == "dark" || val == "1" || val == "true") {
                cfg.dark_mode = true;
            } else if (val == "light" || val == "0" || val == "false") {
                cfg.dark_mode = false;
            }
        }
    }
    return cfg;
}

static void save_config(const PlayerConfig& cfg) {
    std::ofstream out(get_config_file_path().c_str(), std::ios::out | std::ios::trunc);
    if (!out.is_open()) return;
    out << "# BMP MP3 Player configuration\n";
    out << "theme=" << (cfg.dark_mode ? "dark" : "light") << "\n";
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

// --- Pretty 4x-Supersampled In-Memory FLTK Icons (Fl_RGB_Image) ---
struct RGBA8 {
    unsigned char r, g, b, a;
};

struct PrettyCanvas {
    int w, h;
    std::vector<RGBA8> px;

    PrettyCanvas(int width, int height)
        : w(width), h(height), px(static_cast<size_t>(width) * height, RGBA8{0, 0, 0, 0}) {}

    void blend_pixel(int x, int y, RGBA8 src) {
        if (x < 0 || y < 0 || x >= w || y >= h || src.a == 0) return;
        RGBA8& dst = px[static_cast<size_t>(y) * w + x];
        float sa = src.a / 255.0f;
        float da = dst.a / 255.0f;
        float out_a = sa + da * (1.0f - sa);
        if (out_a <= 1e-6f) {
            dst = RGBA8{0, 0, 0, 0};
            return;
        }
        dst.r = static_cast<unsigned char>((src.r * sa + dst.r * da * (1.0f - sa)) / out_a);
        dst.g = static_cast<unsigned char>((src.g * sa + dst.g * da * (1.0f - sa)) / out_a);
        dst.b = static_cast<unsigned char>((src.b * sa + dst.b * da * (1.0f - sa)) / out_a);
        dst.a = static_cast<unsigned char>(std::min(255.0f, out_a * 255.0f));
    }

    template <typename InsideFn>
    void raster_ssaa(float minX, float maxX, float minY, float maxY, RGBA8 color, InsideFn&& inside) {
        const int GRID = 4; // 4x4 = 16 subsamples per pixel
        int x0 = std::max(0, static_cast<int>(std::floor(minX)));
        int x1 = std::min(w - 1, static_cast<int>(std::ceil(maxX)));
        int y0 = std::max(0, static_cast<int>(std::floor(minY)));
        int y1 = std::min(h - 1, static_cast<int>(std::ceil(maxY)));

        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                int hits = 0;
                for (int sy = 0; sy < GRID; ++sy) {
                    float py = y + (sy + 0.5f) / GRID;
                    for (int sx = 0; sx < GRID; ++sx) {
                        float px_ = x + (sx + 0.5f) / GRID;
                        if (inside(px_, py)) ++hits;
                    }
                }
                if (hits > 0) {
                    float alpha = static_cast<float>(hits) / static_cast<float>(GRID * GRID);
                    RGBA8 c = color;
                    c.a = static_cast<unsigned char>(std::round(color.a * alpha));
                    blend_pixel(x, y, c);
                }
            }
        }
    }

    void fill_round_rect(float x, float y, float rw, float rh, float rad, RGBA8 color) {
        float r = std::min(rad, std::min(rw, rh) * 0.5f);
        raster_ssaa(x, x + rw, y, y + rh, color, [=](float px_, float py) {
            float cx = std::max(x + r, std::min(px_, x + rw - r));
            float cy = std::max(y + r, std::min(py, y + rh - r));
            float dx = px_ - cx;
            float dy = py - cy;
            return (dx * dx + dy * dy) <= r * r;
        });
    }

    void fill_circle(float cx, float cy, float r, RGBA8 color) {
        raster_ssaa(cx - r - 1.0f, cx + r + 1.0f, cy - r - 1.0f, cy + r + 1.0f, color, [=](float px_, float py) {
            float dx = px_ - cx;
            float dy = py - cy;
            return (dx * dx + dy * dy) <= r * r;
        });
    }

    void fill_tri(float x0, float y0, float x1, float y1, float x2, float y2, RGBA8 color) {
        float minX = std::min({x0, x1, x2});
        float maxX = std::max({x0, x1, x2});
        float minY = std::min({y0, y1, y2});
        float maxY = std::max({y0, y1, y2});
        auto edge = [](float ax, float ay, float bx, float by, float px_, float py_) {
            return (px_ - ax) * (by - ay) - (py_ - ay) * (bx - ax);
        };
        raster_ssaa(minX, maxX, minY, maxY, color, [=](float px_, float py) {
            float e0 = edge(x1, y1, x2, y2, px_, py);
            float e1 = edge(x2, y2, x0, y0, px_, py);
            float e2 = edge(x0, y0, x1, y1, px_, py);
            return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
        });
    }

    void stroke_capsule(float x0, float y0, float x1, float y1, float width, RGBA8 color) {
        float rad = width * 0.5f;
        float dx = x1 - x0, dy = y1 - y0;
        float len2 = dx * dx + dy * dy;
        float minX = std::min(x0, x1) - rad - 1.0f;
        float maxX = std::max(x0, x1) + rad + 1.0f;
        float minY = std::min(y0, y1) - rad - 1.0f;
        float maxY = std::max(y0, y1) + rad + 1.0f;

        raster_ssaa(minX, maxX, minY, maxY, color, [=](float px_, float py) {
            float t = (len2 > 1e-6f)
                ? std::max(0.0f, std::min(1.0f, ((px_ - x0) * dx + (py - y0) * dy) / len2))
                : 0.0f;
            float projX = x0 + t * dx;
            float projY = y0 + t * dy;
            float ddx = px_ - projX;
            float ddy = py - projY;
            return (ddx * ddx + ddy * ddy) <= rad * rad;
        });
    }

    Fl_RGB_Image* to_fl_rgb_image_composited(RGBA8 bg) const {
        auto* out = new unsigned char[static_cast<size_t>(w) * h * 3];
        for (int i = 0; i < w * h; ++i) {
            const RGBA8& s = px[i];
            float a = s.a / 255.0f;
            out[i * 3 + 0] = static_cast<unsigned char>(s.r * a + bg.r * (1.0f - a));
            out[i * 3 + 1] = static_cast<unsigned char>(s.g * a + bg.g * (1.0f - a));
            out[i * 3 + 2] = static_cast<unsigned char>(s.b * a + bg.b * (1.0f - a));
        }
        auto* img = new Fl_RGB_Image(out, w, h, 3);
        img->alloc_array = 1; // FLTK owns and frees `out`
        return img;
    }
};

class ButtonIconBank {
public:
    std::unordered_map<std::string, std::unique_ptr<Fl_RGB_Image>> cache;

    Fl_RGB_Image* get(const std::string& name, bool dark, bool active = false) {
        std::string key = name + (dark ? "_d" : "_l") + (active ? "_a" : "");
        auto it = cache.find(key);
        if (it != cache.end()) return it->second.get();

        RGBA8 bg = dark ? RGBA8{52, 52, 60, 255} : RGBA8{235, 235, 235, 255};
        RGBA8 fg = dark ? RGBA8{238, 240, 246, 255} : RGBA8{28, 30, 36, 255};
        RGBA8 accent = active ? RGBA8{255, 206, 72, 255} : fg;
        RGBA8 loop_hi = RGBA8{86, 188, 255, 255};
        RGBA8 danger = RGBA8{236, 88, 88, 255};

        const int S = 24;
        PrettyCanvas c(S, S);

        if (name == "prev") {
            c.fill_round_rect(4.0f, 5.5f, 3.0f, 13.0f, 1.2f, fg);
            c.fill_tri(19.5f, 5.5f, 19.5f, 18.5f, 8.2f, 12.0f, fg);
        } else if (name == "play") {
            c.fill_tri(7.0f, 4.8f, 7.0f, 19.2f, 19.5f, 12.0f, fg);
        } else if (name == "pause") {
            c.fill_round_rect(5.5f, 5.2f, 4.5f, 13.6f, 1.5f, fg);
            c.fill_round_rect(14.0f, 5.2f, 4.5f, 13.6f, 1.5f, fg);
        } else if (name == "stop") {
            c.fill_round_rect(5.8f, 5.8f, 12.4f, 12.4f, 2.0f, fg);
        } else if (name == "next") {
            c.fill_round_rect(17.0f, 5.5f, 3.0f, 13.0f, 1.2f, fg);
            c.fill_tri(4.5f, 5.5f, 4.5f, 18.5f, 15.8f, 12.0f, fg);
        } else if (name == "shuffle") {
            c.stroke_capsule(4.0f, 7.5f, 8.6f, 7.5f, 2.1f, accent);
            c.stroke_capsule(8.6f, 7.5f, 14.4f, 16.5f, 2.1f, accent);
            c.stroke_capsule(14.4f, 16.5f, 17.8f, 16.5f, 2.1f, accent);
            c.fill_tri(16.6f, 13.6f, 16.6f, 19.4f, 20.6f, 16.5f, accent);

            c.stroke_capsule(4.0f, 16.5f, 8.6f, 16.5f, 2.1f, accent);
            c.stroke_capsule(8.6f, 16.5f, 14.4f, 7.5f, 2.1f, accent);
            c.stroke_capsule(14.4f, 7.5f, 17.8f, 7.5f, 2.1f, accent);
            c.fill_tri(16.6f, 4.6f, 16.6f, 10.4f, 20.6f, 7.5f, accent);
        } else if (name == "loop_off" || name == "loop_all" || name == "loop_one") {
            RGBA8 col = (name == "loop_off") ? fg : loop_hi;
            c.stroke_capsule(5.5f, 7.5f, 16.8f, 7.5f, 2.1f, col);
            c.fill_tri(15.6f, 4.6f, 15.6f, 10.4f, 20.2f, 7.5f, col);
            c.stroke_capsule(18.5f, 16.5f, 7.2f, 16.5f, 2.1f, col);
            c.fill_tri(8.4f, 13.6f, 8.4f, 19.4f, 3.8f, 16.5f, col);
            if (name == "loop_one") {
                c.fill_round_rect(10.8f, 10.2f, 2.4f, 4.2f, 1.0f, col);
            }
        } else if (name == "theme_light") {
            RGBA8 sun{255, 206, 72, 255};
            c.fill_circle(12.0f, 12.0f, 4.4f, sun);
            for (int i = 0; i < 8; ++i) {
                float ang = i * 0.78539816f;
                float x0 = 12.0f + std::cos(ang) * 6.8f;
                float y0 = 12.0f + std::sin(ang) * 6.8f;
                float x1 = 12.0f + std::cos(ang) * 9.5f;
                float y1 = 12.0f + std::sin(ang) * 9.5f;
                c.stroke_capsule(x0, y0, x1, y1, 2.0f, sun);
            }
        } else if (name == "theme_dark") {
            c.fill_circle(11.4f, 12.2f, 6.6f, fg);
            c.fill_circle(15.2f, 9.8f, 5.4f, bg);
        } else if (name == "vol") {
            c.fill_round_rect(4.5f, 9.5f, 4.2f, 5.0f, 1.2f, fg);
            c.fill_tri(8.0f, 9.5f, 14.0f, 5.2f, 14.0f, 18.8f, fg);
            c.stroke_capsule(17.0f, 8.5f, 17.0f, 15.5f, 2.0f, fg);
        } else if (name == "add") {
            c.fill_round_rect(10.6f, 5.0f, 2.8f, 14.0f, 1.3f, fg);
            c.fill_round_rect(5.0f, 10.6f, 14.0f, 2.8f, 1.3f, fg);
        } else if (name == "load_m3u") {
            c.fill_round_rect(3.5f, 6.0f, 7.5f, 3.0f, 1.2f, fg);
            c.fill_round_rect(3.5f, 8.2f, 17.0f, 10.8f, 2.0f, fg);
        } else if (name == "save_m3u") {
            c.fill_round_rect(4.5f, 4.5f, 15.0f, 15.0f, 2.0f, fg);
            c.fill_round_rect(8.0f, 5.5f, 7.0f, 4.8f, 1.0f, bg);
            c.fill_round_rect(7.5f, 13.2f, 9.0f, 5.2f, 1.0f, bg);
        } else if (name == "up") {
            c.fill_tri(12.0f, 4.5f, 6.2f, 11.8f, 17.8f, 11.8f, fg);
            c.fill_round_rect(9.8f, 11.2f, 4.4f, 8.2f, 1.4f, fg);
        } else if (name == "down") {
            c.fill_tri(12.0f, 19.5f, 6.2f, 12.2f, 17.8f, 12.2f, fg);
            c.fill_round_rect(9.8f, 4.6f, 4.4f, 8.2f, 1.4f, fg);
        } else if (name == "del") {
            c.stroke_capsule(6.2f, 6.2f, 17.8f, 17.8f, 2.6f, danger);
            c.stroke_capsule(17.8f, 6.2f, 6.2f, 17.8f, 2.6f, danger);
        } else if (name == "clr") {
            c.stroke_capsule(5.5f, 6.8f, 18.5f, 6.8f, 2.2f, fg);
            c.fill_round_rect(9.6f, 4.2f, 4.8f, 2.4f, 1.0f, fg);
            c.fill_round_rect(7.2f, 8.6f, 9.6f, 10.6f, 1.6f, fg);
        }

        auto img = std::unique_ptr<Fl_RGB_Image>(c.to_fl_rgb_image_composited(bg));
        Fl_RGB_Image* raw = img.get();
        cache[key] = std::move(img);
        return raw;
    }
};

struct FileChooserThemeGuard {
    uchar prev_r, prev_g, prev_b;
    uchar prev2_r, prev2_g, prev2_b;
    uchar prev_fg_r, prev_fg_g, prev_fg_b;
    uchar prev_sel_r, prev_sel_g, prev_sel_b;
    bool active = false;

    explicit FileChooserThemeGuard(bool dark) {
        Fl::get_color(FL_BACKGROUND_COLOR, prev_r, prev_g, prev_b);
        Fl::get_color(FL_BACKGROUND2_COLOR, prev2_r, prev2_g, prev2_b);
        Fl::get_color(FL_FOREGROUND_COLOR, prev_fg_r, prev_fg_g, prev_fg_b);
        Fl::get_color(FL_SELECTION_COLOR, prev_sel_r, prev_sel_g, prev_sel_b);

        if (dark) {
            Fl::background(30, 30, 34);
            Fl::background2(22, 22, 26);
            Fl::foreground(235, 235, 240);
            Fl::set_color(FL_SELECTION_COLOR, fl_rgb_color(70, 130, 210));
        } else {
            Fl::background(235, 235, 235);
            Fl::background2(255, 255, 255);
            Fl::foreground(0, 0, 0);
            Fl::set_color(FL_SELECTION_COLOR, fl_rgb_color(prev_sel_r, prev_sel_g, prev_sel_b));
        }
        active = true;
    }

    ~FileChooserThemeGuard() {
        if (!active) return;
        Fl::background(prev_r, prev_g, prev_b);
        Fl::background2(prev2_r, prev2_g, prev2_b);
        Fl::foreground(prev_fg_r, prev_fg_g, prev_fg_b);
        Fl::set_color(FL_SELECTION_COLOR, fl_rgb_color(prev_sel_r, prev_sel_g, prev_sel_b));
    }
};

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

    std::string status_file_path;
    std::string last_written_status;

    std::vector<PlaylistItem> playlist;
    std::vector<int> shuffle_order;
    int current_index = -1;
    int shuffle_pos = -1;
    std::mt19937 rng;

    ButtonIconBank icons;
    PlayerWindow* window = nullptr;
    Fl_Box* title_box = nullptr;
    Fl_Box* time_box = nullptr;
    Fl_Button* play_btn = nullptr;
    Fl_Button* shuffle_btn = nullptr;
    Fl_Button* loop_btn = nullptr;
    Fl_Hor_Slider* pos_slider = nullptr;
    Fl_Hor_Value_Slider* vol_slider = nullptr;
    Fl_Multi_Browser* list_browser = nullptr;

    AudioPlayer() {
        status_file_path = get_status_file_path();
        write_status_value("Nothing", true);

        unsigned seed = static_cast<unsigned>(std::time(nullptr)) ^ static_cast<unsigned>(GetTickCount());
        rng.seed(seed);

        if (ma_engine_init(nullptr, &engine) == MA_SUCCESS) {
            engine_ready = true;
        }
    }

    ~AudioPlayer() {
        unload_sound();
        write_status_value("Nothing", true);
        if (engine_ready) {
            ma_engine_uninit(&engine);
        }
    }

    void write_status_value(const std::string& value, bool force = false) {
        if (!force && value == last_written_status) return;
        std::ofstream out(status_file_path.c_str(), std::ios::out | std::ios::trunc);
        if (out.is_open()) {
            out << value;
            out.flush();
            last_written_status = value;
        }
    }

    void sync_now_playing_file(bool force = false) {
        if (sound_loaded && is_playing &&
            current_index >= 0 && current_index < static_cast<int>(playlist.size())) {
            write_status_value(stem_from_path(playlist[current_index].path), force);
        } else {
            write_status_value("Nothing", force);
        }
    }

    void set_play_button_icon(bool playing);
    void sync_shuffle_ui(bool do_redraw = true);
    void sync_loop_ui(bool do_redraw = true);

    void apply_sound_looping() {
        if (!sound_loaded) return;
        ma_sound_set_looping(&sound, (loop_mode == LOOP_ONE) ? MA_TRUE : MA_FALSE);
    }

    void cycle_loop_mode() {
        if (loop_mode == LOOP_OFF) loop_mode = LOOP_ALL;
        else if (loop_mode == LOOP_ALL) loop_mode = LOOP_ONE;
        else loop_mode = LOOP_OFF;

        sync_loop_ui(true);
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
        set_play_button_icon(false);
        if (pos_slider) pos_slider->value(0.0);
        set_time_label_if_changed("00:00 / 00:00");
        sync_now_playing_file();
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
                set_play_button_icon(true);
            } else {
                is_playing = false;
                set_play_button_icon(false);
            }

            sync_now_playing_file();
            refresh_browser();
            update_position_ui();
            return true;
        } else {
            if (title_box) title_box->copy_label(("Failed: " + playlist[current_index].title).c_str());
            sync_now_playing_file();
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
        sync_shuffle_ui(true);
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
            set_play_button_icon(false);
        } else {
            ma_sound_start(&sound);
            is_playing = true;
            set_play_button_icon(true);
        }
        sync_now_playing_file();
    }

    void stop() {
        if (!sound_loaded) return;
        ma_sound_stop(&sound);
        ma_sound_seek_to_pcm_frame(&sound, 0);
        is_playing = false;
        last_slider_ratio = 0.0;
        seek_cooldown_until = 0.0;
        set_play_button_icon(false);
        if (pos_slider) pos_slider->value(0.0);
        sync_now_playing_file();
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
        if (!sound_loaded) {
            sync_now_playing_file();
            return;
        }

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
            return;
        }

        sync_now_playing_file();
    }
};

class PlayerWindow : public Fl_Double_Window {
public:
    bool dark_mode = true;
    AudioPlayer* player = nullptr;

    Fl_Box* title_box = nullptr;
    Fl_Button* theme_btn = nullptr;
    Fl_Hor_Slider* pos_slider = nullptr;
    Fl_Box* time_box = nullptr;

    Fl_Button* prev_btn = nullptr;
    Fl_Button* play_btn = nullptr;
    Fl_Button* stop_btn = nullptr;
    Fl_Button* next_btn = nullptr;
    Fl_Button* shuffle_btn = nullptr;
    Fl_Button* loop_btn = nullptr;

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

    PlayerWindow(int w, int h, const char* title) : Fl_Double_Window(w, h, title) {}

    void apply_fltk_icons(bool dark) {
        if (!player) return;
        ButtonIconBank& bank = player->icons;

        auto bind_icon = [&](Fl_Button* b, const char* name, const char* tip, bool active = false) {
            if (!b) return;
            Fl_RGB_Image* img = bank.get(name, dark, active);
            b->label("");
            b->image(img);
            b->deimage(img);
            b->align(FL_ALIGN_IMAGE_BACKDROP);
            b->tooltip(tip);
        };

        bind_icon(theme_btn, dark ? "theme_light" : "theme_dark",
                  dark ? "Switch to Light Theme" : "Switch to Dark Theme");
        bind_icon(prev_btn, "prev", "Previous Track");
        bind_icon(play_btn, player->is_playing ? "pause" : "play",
                  player->is_playing ? "Pause" : "Play");
        bind_icon(stop_btn, "stop", "Stop");
        bind_icon(next_btn, "next", "Next Track");
        bind_icon(add_btn, "add", "Add MP3 Files");
        bind_icon(load_m3u_btn, "load_m3u", "Load M3U Playlist");
        bind_icon(save_m3u_btn, "save_m3u", "Save M3U Playlist");
        bind_icon(up_btn, "up", "Move Up");
        bind_icon(down_btn, "down", "Move Down");
        bind_icon(rem_btn, "del", "Remove Selected");
        bind_icon(clr_btn, "clr", "Clear Playlist");

        if (vol_label) {
            vol_label->label("");
            vol_label->image(bank.get("vol", dark, false));
            vol_label->align(FL_ALIGN_IMAGE_BACKDROP);
            vol_label->tooltip("Volume");
        }

        player->sync_shuffle_ui(false);
        player->sync_loop_ui(false);
    }

    void apply_theme(bool dark, bool persist = true) {
        dark_mode = dark;
        if (persist) {
            PlayerConfig cfg;
            cfg.dark_mode = dark_mode;
            save_config(cfg);
        }

        Fl_Color bg       = dark ? fl_rgb_color(30, 30, 34)    : FL_BACKGROUND_COLOR;
        Fl_Color panel_bg = dark ? fl_rgb_color(44, 44, 50)    : fl_rgb_color(235, 235, 235);
        Fl_Color btn_bg   = dark ? fl_rgb_color(52, 52, 60)    : FL_BACKGROUND_COLOR;
        Fl_Color list_bg  = dark ? fl_rgb_color(22, 22, 26)    : FL_BACKGROUND2_COLOR;
        Fl_Color fg       = dark ? fl_rgb_color(235, 235, 240) : FL_FOREGROUND_COLOR;
        Fl_Color accent   = dark ? fl_rgb_color(70, 130, 210)  : FL_SELECTION_COLOR;

        color(bg);

        if (title_box) {
            title_box->color(panel_bg);
            title_box->labelcolor(fg);
        }
        if (time_box) {
            time_box->color(bg);
            time_box->labelcolor(fg);
        }
        if (vol_label) {
            vol_label->color(bg);
            vol_label->labelcolor(fg);
        }

        if (pos_slider) {
            pos_slider->color(panel_bg);
            pos_slider->selection_color(accent);
            pos_slider->labelcolor(fg);
        }
        if (vol_slider) {
            vol_slider->color(panel_bg);
            vol_slider->selection_color(accent);
            vol_slider->labelcolor(fg);
            vol_slider->textcolor(fg);
        }

        if (list_browser) {
            list_browser->color(list_bg);
            list_browser->textcolor(fg);
            list_browser->selection_color(accent);
            list_browser->labelcolor(fg);
        }

        Fl_Button* buttons[] = {
            theme_btn, prev_btn, play_btn, stop_btn, next_btn, shuffle_btn, loop_btn,
            add_btn, load_m3u_btn, save_m3u_btn, up_btn, down_btn, rem_btn, clr_btn
        };
        for (Fl_Button* b : buttons) {
            if (!b) continue;
            b->color(btn_bg);
            b->labelcolor(fg);
            b->selection_color(accent);
        }

        apply_fltk_icons(dark);
        redraw();
    }

    void layout_controls(int W, int H) {
        const int pad = 15;
        const int gap = 5;
        const int inner_w = std::max(200, W - pad * 2);

        const int theme_w = 54;
        if (title_box) title_box->resize(pad, 12, std::max(120, inner_w - theme_w - gap), 28);
        if (theme_btn) theme_btn->resize(pad + inner_w - theme_w, 12, theme_w, 28);

        const int time_w = 96;
        const int slider_w = std::max(80, inner_w - time_w - 6);
        if (pos_slider) pos_slider->resize(pad, 46, slider_w, 20);
        if (time_box) time_box->resize(pad + slider_w + 6, 46, time_w, 20);

        const int transport_y = 76;
        const int transport_h = 32;
        const int fixed_transport = 56 + 62 + 56 + 56 + 64 + 88 + gap * 5;
        double scale = static_cast<double>(inner_w) / static_cast<double>(std::max(1, fixed_transport));
        int x = pad;
        auto place_t = [&](Fl_Widget* w, int base_w) {
            if (!w) return;
            int bw = std::max(40, static_cast<int>(std::round(base_w * scale)));
            w->resize(x, transport_y, bw, transport_h);
            x += bw + gap;
        };
        place_t(prev_btn, 56);
        place_t(play_btn, 62);
        place_t(stop_btn, 56);
        place_t(next_btn, 56);
        place_t(shuffle_btn, 64);
        if (loop_btn) {
            int rem_w = std::max(60, (pad + inner_w) - x);
            loop_btn->resize(x, transport_y, rem_w, transport_h);
        }

        const int vol_label_w = 58;
        if (vol_label) vol_label->resize(pad, 117, vol_label_w, 22);
        if (vol_slider) vol_slider->resize(pad + vol_label_w, 117, std::max(80, inner_w - vol_label_w), 22);

        const int btn_h = 32;
        const int bottom_y = std::max(185, H - pad - btn_h);
        const int fixed_bottom = 56 + 56 + 56 + 50 + 50 + 50 + 50 + gap * 6;
        double bscale = static_cast<double>(inner_w) / static_cast<double>(std::max(1, fixed_bottom));
        x = pad;
        auto place_b = [&](Fl_Widget* w, int base_w) {
            if (!w) return;
            int bw = std::max(38, static_cast<int>(std::round(base_w * bscale)));
            w->resize(x, bottom_y, bw, btn_h);
            x += bw + gap;
        };
        place_b(add_btn, 56);
        place_b(load_m3u_btn, 56);
        place_b(save_m3u_btn, 56);
        place_b(up_btn, 50);
        place_b(down_btn, 50);
        place_b(rem_btn, 50);
        if (clr_btn) {
            int rem_w = std::max(42, (pad + inner_w) - x);
            clr_btn->resize(x, bottom_y, rem_w, btn_h);
        }

        const int list_top = 150;
        const int list_h = std::max(60, bottom_y - 10 - list_top);
        if (list_browser) list_browser->resize(pad, list_top, inner_w, list_h);
    }

    void resize(int X, int Y, int W, int H) override {
        Fl_Double_Window::resize(X, Y, W, H);
        layout_controls(W, H);
        redraw();
    }
};

void AudioPlayer::set_play_button_icon(bool playing) {
    if (!play_btn) return;
    bool dark = window ? window->dark_mode : true;
    Fl_RGB_Image* img = icons.get(playing ? "pause" : "play", dark, false);
    const char* tip = playing ? "Pause" : "Play";
    bool changed = (play_btn->image() != img) || (!play_btn->tooltip() || std::strcmp(play_btn->tooltip(), tip) != 0);
    if (play_btn->image() != img) {
        play_btn->label("");
        play_btn->image(img);
        play_btn->deimage(img);
        play_btn->align(FL_ALIGN_IMAGE_BACKDROP);
    }
    if (!play_btn->tooltip() || std::strcmp(play_btn->tooltip(), tip) != 0) {
        play_btn->tooltip(tip);
    }
    if (changed) {
        play_btn->redraw();
    }
}

void AudioPlayer::sync_shuffle_ui(bool do_redraw) {
    if (!shuffle_btn) return;
    bool dark = window ? window->dark_mode : true;
    Fl_RGB_Image* img = icons.get("shuffle", dark, shuffle_enabled);
    const char* tip = shuffle_enabled ? "Shuffle: On" : "Shuffle: Off";

    bool changed = (shuffle_btn->image() != img) || (!shuffle_btn->tooltip() || std::strcmp(shuffle_btn->tooltip(), tip) != 0);
    if (shuffle_btn->image() != img) {
        shuffle_btn->label("");
        shuffle_btn->image(img);
        shuffle_btn->deimage(img);
        shuffle_btn->align(FL_ALIGN_IMAGE_BACKDROP);
    }
    if (!shuffle_btn->tooltip() || std::strcmp(shuffle_btn->tooltip(), tip) != 0) {
        shuffle_btn->tooltip(tip);
    }
    if (do_redraw && changed) {
        shuffle_btn->redraw();
    }
}

void AudioPlayer::sync_loop_ui(bool do_redraw) {
    if (!loop_btn) return;
    bool dark = window ? window->dark_mode : true;
    const char* icon_name = "loop_off";
    const char* tip = "Loop: Off";
    bool active = false;

    if (loop_mode == LOOP_ALL) {
        icon_name = "loop_all";
        tip = "Loop: All";
        active = true;
    } else if (loop_mode == LOOP_ONE) {
        icon_name = "loop_one";
        tip = "Loop: One";
        active = true;
    }

    Fl_RGB_Image* img = icons.get(icon_name, dark, active);
    bool changed = (loop_btn->image() != img) || (!loop_btn->tooltip() || std::strcmp(loop_btn->tooltip(), tip) != 0);
    if (loop_btn->image() != img) {
        loop_btn->label("");
        loop_btn->image(img);
        loop_btn->deimage(img);
        loop_btn->align(FL_ALIGN_IMAGE_BACKDROP);
    }
    if (!loop_btn->tooltip() || std::strcmp(loop_btn->tooltip(), tip) != 0) {
        loop_btn->tooltip(tip);
    }
    if (do_redraw && changed) {
        loop_btn->redraw();
    }
}

// --- FLTK Callbacks ---
static void tick_cb(void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    player->update_position_ui();
    Fl::repeat_timeout(0.25, tick_cb, userdata);
}

static void theme_cb(Fl_Widget*, void* userdata) {
    auto* win = static_cast<PlayerWindow*>(userdata);
    win->apply_theme(!win->dark_mode, true);
}

static void add_mp3_cb(Fl_Widget*, void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    bool dark = (player->window) ? player->window->dark_mode : true;

    FileChooserThemeGuard guard(dark);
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
    bool dark = (player->window) ? player->window->dark_mode : true;

    FileChooserThemeGuard guard(dark);
    Fl_File_Chooser chooser(".", "*.{m3u,m3u8}", Fl_File_Chooser::SINGLE, "Open M3U Playlist");
    chooser.show();

    while (chooser.shown()) {
        Fl::wait();
    }

    if (chooser.count() > 0 && chooser.value(1)) {
        player->load_m3u(chooser.value(1));
    }
}

static void save_m3u_cb(Fl_Widget*, void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    bool dark = (player->window) ? player->window->dark_mode : true;

    FileChooserThemeGuard guard(dark);
    Fl_File_Chooser chooser("playlist.m3u", "*.{m3u,m3u8}", Fl_File_Chooser::CREATE, "Save M3U Playlist");
    chooser.show();

    while (chooser.shown()) {
        Fl::wait();
    }

    if (chooser.count() > 0 && chooser.value(1)) {
        std::string path(chooser.value(1));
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

static void shuffle_cb(Fl_Widget*, void* userdata) {
    auto* player = static_cast<AudioPlayer*>(userdata);
    player->toggle_shuffle(!player->shuffle_enabled);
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

    PlayerConfig cfg = load_config();

    PlayerWindow* win = new PlayerWindow(460, 370, "BMP MP3 Player");
    AudioPlayer player;
    player.window = win;
    win->player = &player;

    win->title_box = new Fl_Box(15, 12, 371, 28, "No file loaded");
    win->title_box->box(FL_FLAT_BOX);
    win->title_box->color(fl_rgb_color(235, 235, 235));
    win->title_box->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_CLIP);
    player.title_box = win->title_box;

    win->theme_btn = new Fl_Button(391, 12, 54, 28);
    win->theme_btn->clear_visible_focus();
    win->theme_btn->callback(theme_cb, win);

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

    win->prev_btn = new Fl_Button(15, 76, 56, 32);
    win->prev_btn->callback(prev_cb, &player);

    win->play_btn = new Fl_Button(76, 76, 62, 32);
    win->play_btn->callback(play_cb, &player);
    player.play_btn = win->play_btn;

    win->stop_btn = new Fl_Button(143, 76, 56, 32);
    win->stop_btn->callback(stop_cb, &player);

    win->next_btn = new Fl_Button(204, 76, 56, 32);
    win->next_btn->callback(next_cb, &player);

    win->shuffle_btn = new Fl_Button(265, 76, 64, 32);
    win->shuffle_btn->box(FL_FLAT_BOX);
    win->shuffle_btn->down_box(FL_FLAT_BOX);
    win->shuffle_btn->clear_visible_focus();
    win->shuffle_btn->callback(shuffle_cb, &player);
    player.shuffle_btn = win->shuffle_btn;

    win->loop_btn = new Fl_Button(334, 76, 111, 32);
    win->loop_btn->box(FL_FLAT_BOX);
    win->loop_btn->down_box(FL_FLAT_BOX);
    win->loop_btn->clear_visible_focus();
    win->loop_btn->callback(loop_cb, &player);
    player.loop_btn = win->loop_btn;

    win->vol_label = new Fl_Box(15, 117, 58, 22);
    win->vol_label->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_CLIP);

    win->vol_slider = new Fl_Hor_Value_Slider(73, 117, 372, 22);
    win->vol_slider->bounds(0.0, 1.0);
    win->vol_slider->value(0.8);
    win->vol_slider->callback(vol_cb, &player);
    player.vol_slider = win->vol_slider;

    win->list_browser = new Fl_Multi_Browser(15, 150, 430, 165);
    win->list_browser->callback(browser_cb, &player);
    player.list_browser = win->list_browser;

    win->add_btn = new Fl_Button(15, 323, 56, 32);
    win->add_btn->callback(add_mp3_cb, &player);

    win->load_m3u_btn = new Fl_Button(76, 323, 56, 32);
    win->load_m3u_btn->callback(load_m3u_cb, &player);

    win->save_m3u_btn = new Fl_Button(137, 323, 56, 32);
    win->save_m3u_btn->callback(save_m3u_cb, &player);

    win->up_btn = new Fl_Button(198, 323, 50, 32);
    win->up_btn->callback(up_cb, &player);

    win->down_btn = new Fl_Button(253, 323, 50, 32);
    win->down_btn->callback(down_cb, &player);

    win->rem_btn = new Fl_Button(308, 323, 50, 32);
    win->rem_btn->callback(remove_cb, &player);

    win->clr_btn = new Fl_Button(363, 323, 82, 32);
    win->clr_btn->callback(clear_cb, &player);

    win->layout_controls(win->w(), win->h());
    win->apply_theme(cfg.dark_mode, false);
    win->end();
    win->size_range(420, 260);
    win->show(argc, argv);

    Fl::add_timeout(0.25, tick_cb, &player);

    int rc = Fl::run();
    Fl::remove_timeout(tick_cb, &player);
    player.write_status_value("Nothing", true);
    return rc;
}
