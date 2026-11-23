#include "ui.h"

#include "embedded.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define RAYGUI_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-result"
#endif
#include "raygui.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace {

// ---------------------------------------------------------------------------------------------
// Fonts. The reference uses Inter / Space Grotesk / JetBrains Mono, which aren't shipped with it;
// we embed DejaVu Sans / Sans Mono (assets/fonts, Bitstream Vera license) and load each size
// as its own atlas so text is pixel-crisp.
// ---------------------------------------------------------------------------------------------
struct Fonts {
    Font title;    // h1: 700 22px display
    Font body13;   // .ctrl labels, .lede: 13px body
    Font body12;   // buttons: 500 12px body
    Font mono12;   // .ctrl output, .eq, .hud: 12px mono
    Font mono11;   // .label, .keys: 11px mono
    Font mono10;   // <sub> inside mono text
    bool loaded = false;
} F;

Texture2D gDisc = {};

// Anti-aliased white disc sprite. The canvas RenderTexture has no MSAA (and DrawCircle shows
// seams on some drivers), so dots and slider thumbs are drawn as this mipmapped texture.
Texture2D MakeDiscTexture() {
    const int S = 64;
    Image img = GenImageColor(S, S, BLANK);
    Color* px = (Color*)img.data;
    const float c = (S - 1) * 0.5f, rad = S * 0.5f - 1.0f;
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            const float d = std::sqrt((x - c) * (x - c) + (y - c) * (y - c));
            const float a = std::clamp(rad - d + 0.5f, 0.0f, 1.0f);
            px[y * S + x] = {255, 255, 255, (unsigned char)std::lround(a * 255)};
        }
    Texture2D t = LoadTextureFromImage(img);
    UnloadImage(img);
    GenTextureMipmaps(&t);
    SetTextureFilter(t, TEXTURE_FILTER_TRILINEAR);
    return t;
}


const char* kAllText =
    " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz"
    "{|}~ θσΣΔωφ·→←−±≈ẋ×–";

Font LoadUiFont(const char* file, int size) {
    const EmbeddedFile* ef = FindEmbedded(TextFormat("assets/fonts/%s", file));
    if (!ef) {
        TraceLog(LOG_WARNING, "UI: font %s not embedded, using raylib default font", file);
        return GetFontDefault();
    }
    int count = 0;
    int* cps = LoadCodepoints(kAllText, &count);
    Font f = LoadFontFromMemory(".ttf", ef->data, (int)ef->size, size, cps, count);
    UnloadCodepoints(cps);
    SetTextureFilter(f.texture, TEXTURE_FILTER_BILINEAR);
    return f;
}

void UnloadUiFont(Font& f) {
    if (f.texture.id != GetFontDefault().texture.id) UnloadFont(f);
}

// ---------------------------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------------------------
void Text(const Font& f, const char* s, float x, float y, Color c, float spacing = 0) {
    DrawTextEx(f, s, {std::round(x), std::round(y)}, (float)f.baseSize, spacing, c);
}
float TextW(const Font& f, const char* s, float spacing = 0) {
    return MeasureTextEx(f, s, (float)f.baseSize, spacing).x;
}

// A run of text in one style. Combining accents are drawn by hand since raylib doesn't compose them.
struct Piece {
    std::string text;
    const Font* font;
    Color color;
    float dy = 0;
    int mark = 0;  // 0 none, kHat: circumflex over the run (x̂), kDot: dot over it (θ̇)
};
constexpr int kHat = 1, kDot = 2;

float PieceW(const Piece& p) { return TextW(*p.font, p.text.c_str()); }

void DrawPiece(const Piece& p, float x, float y) {
    Text(*p.font, p.text.c_str(), x, y + p.dy, p.color);
    const float cx = std::round(x + PieceW(p) * 0.5f) + 0.5f;
    if (p.mark == kHat) {
        const float top = y - 0.5f;
        DrawLineEx({cx - 2.5f, top + 2.5f}, {cx, top}, 1.0f, p.color);
        DrawLineEx({cx, top}, {cx + 2.5f, top + 2.5f}, 1.0f, p.color);
    } else if (p.mark == kDot) {
        DrawCircleV({cx, y - 0.5f}, 1.1f, p.color);
    }
}

// Draw pieces in sequence (no wrapping), returns end x.
float DrawRun(const std::vector<Piece>& ps, float x, float y) {
    for (const auto& p : ps) { DrawPiece(p, x, y); x += PieceW(p); }
    return x;
}

// Word-wrap pieces like HTML inline text: words break at spaces, a word may span pieces.
// Returns the number of lines used. Draws only if `draw`.
int DrawWrapped(const std::vector<Piece>& ps, float x0, float y0, float maxW, float lineH, bool draw) {
    std::vector<std::vector<Piece>> words(1);
    for (const auto& p : ps) {
        size_t start = 0;
        while (start <= p.text.size()) {
            size_t sp = p.text.find(' ', start);
            std::string frag = p.text.substr(start, sp == std::string::npos ? std::string::npos : sp - start);
            if (!frag.empty()) { Piece q = p; q.text = frag; words.back().push_back(q); }
            if (sp == std::string::npos) break;
            if (!words.back().empty()) words.emplace_back();
            start = sp + 1;
        }
    }
    const float spaceW = ps.empty() ? 0 : TextW(*ps[0].font, " ");
    float x = 0;
    int line = 0;
    for (const auto& w : words) {
        if (w.empty()) continue;
        float ww = 0;
        for (const auto& p : w) ww += PieceW(p);
        if (x > 0 && x + ww > maxW) { line++; x = 0; }
        if (draw) DrawRun(w, x0 + x, y0 + line * lineH);
        x += ww + spaceW;
    }
    return line + 1;
}

int ColorInt(Color c) { return ColorToInt(c); }

// ---------------------------------------------------------------------------------------------
// Style
// ---------------------------------------------------------------------------------------------
constexpr Color kPressedBase = {0x1a, 0x1f, 0x2b, 255};

void ApplyStyle() {
    GuiSetFont(F.body12);
    GuiSetStyle(DEFAULT, TEXT_SIZE, F.body12.baseSize);
    GuiSetStyle(DEFAULT, TEXT_SPACING, 0);
    GuiSetStyle(DEFAULT, BACKGROUND_COLOR, ColorInt(pal::panel));
    GuiSetStyle(DEFAULT, LINE_COLOR, ColorInt(pal::line));

    GuiSetStyle(BUTTON, BORDER_WIDTH, 1);
    GuiSetStyle(BUTTON, TEXT_PADDING, 8);
    GuiSetStyle(BUTTON, BORDER_COLOR_NORMAL, ColorInt(pal::line));
    GuiSetStyle(BUTTON, BASE_COLOR_NORMAL, ColorInt(pal::panel));
    GuiSetStyle(BUTTON, TEXT_COLOR_NORMAL, ColorInt(pal::fg));
    GuiSetStyle(BUTTON, BORDER_COLOR_FOCUSED, ColorInt(pal::accent));  // button:hover
    GuiSetStyle(BUTTON, BASE_COLOR_FOCUSED, ColorInt(pal::panel));
    GuiSetStyle(BUTTON, TEXT_COLOR_FOCUSED, ColorInt(pal::fg));
    GuiSetStyle(BUTTON, BORDER_COLOR_PRESSED, ColorInt(pal::accent));
    GuiSetStyle(BUTTON, BASE_COLOR_PRESSED, ColorInt(kPressedBase));
    GuiSetStyle(BUTTON, TEXT_COLOR_PRESSED, ColorInt(pal::accent));

    // Sliders: raygui handles the interaction, we draw the track/thumb ourselves.
    const int clear = ColorInt(BLANK);
    GuiSetStyle(SLIDER, BORDER_WIDTH, 0);
    GuiSetStyle(SLIDER, SLIDER_PADDING, 0);
    for (int prop : {BORDER_COLOR_NORMAL, BASE_COLOR_NORMAL, TEXT_COLOR_NORMAL,
                     BORDER_COLOR_FOCUSED, BASE_COLOR_FOCUSED, TEXT_COLOR_FOCUSED,
                     BORDER_COLOR_PRESSED, BASE_COLOR_PRESSED, TEXT_COLOR_PRESSED})
        GuiSetStyle(SLIDER, prop, clear);
}

// ---------------------------------------------------------------------------------------------
// Layout (CSS px from the reference stylesheet)
// ---------------------------------------------------------------------------------------------
constexpr float kPad = 20;          // aside padding
constexpr float kSectionGap = 18;   // aside gap
constexpr float kGroupGap = 12;     // .group gap
constexpr float kBtnH = 31;         // 12px text + 7px padding ×2 + 1px border ×2 (+ line-height)
constexpr float kBtnGap = 6;        // .presets / .row gap
constexpr float kCtrlLabelH = 17;   // 13px label row
constexpr float kCtrlGap = 4;       // .ctrl row gap
constexpr float kSliderH = 16;      // range input
constexpr float kThumbR = 7;
constexpr float kTrackH = 4;
constexpr float kStepBtnW = 20;     // J/K − / + buttons
constexpr float kStepBtnGap = 3;
constexpr float kStepGap = 8;       // between the + button and the value text
constexpr double kRepeatDelay = 0.4;     // s before a held − / + starts repeating
constexpr double kRepeatInterval = 0.06; // s between repeats while held

float gScroll = 0;         // panel scroll offset (aside { overflow-y: auto })
float gContentH = 0;       // measured content height from last frame

double Quantize(double v, double mn, double step) {
    const double q = mn + std::round((v - mn) / step) * step;
    return std::fabs(q) < step * 1e-6 ? 0.0 : q;  // no "-0.00" from rounding residue
}

// .ctrl: label + value on one row, slider underneath. Returns true when the value changed.
// A small button that fires once on press and then repeats while held (for stepping values).
bool RepeatButton(Rectangle r, const char* text) {
    static Rectangle held = {0, 0, 0, 0};  // the button being held, by its bounds
    static double nextFire = 0;
    const int pad = GuiGetStyle(BUTTON, TEXT_PADDING);
    GuiSetStyle(BUTTON, TEXT_PADDING, 0);
    GuiSetStyle(BUTTON, TEXT_ALIGNMENT, TEXT_ALIGN_CENTER);
    GuiButton(r, text);  // draws with hover/pressed styles; firing is handled below
    GuiSetStyle(BUTTON, TEXT_PADDING, pad);

    const bool over = CheckCollisionPointRec(GetMousePosition(), r);
    const bool isHeld = held.x == r.x && held.y == r.y && held.width == r.width && held.height == r.height;
    const double now = GetTime();
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        held = r;
        nextFire = now + kRepeatDelay;
        return true;
    }
    if (isHeld) {
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) { held = {0, 0, 0, 0}; return false; }
        if (over && now >= nextFire) { nextFire = now + kRepeatInterval; return true; }
    }
    return false;
}

// "50,000"
const char* WithCommas(int v) {
    char raw[16];
    std::snprintf(raw, sizeof raw, "%d", v);
    std::string out;
    const int len = (int)std::strlen(raw);
    for (int k = 0; k < len; k++) {
        if (k > 0 && (len - k) % 3 == 0) out += ',';
        out += raw[k];
    }
    return TextFormat("%s", out.c_str());
}

// N on a log scale from kNMin to nMax: below 1000 it snaps to the reference's step of 10,
// above to 2 significant digits (1,100 · 1,200 … 10,000 · 11,000 … 50,000).
int NiceN(double n, int nMax) {
    int v;
    if (n < 1000) {
        v = (int)std::lround(n / model::kNStepSmall) * model::kNStepSmall;
    } else {
        const double mag = std::pow(10.0, std::floor(std::log10(n)) - 1);
        v = (int)(std::lround(n / mag) * mag);
    }
    return std::clamp(v, model::kNMin, nMax);
}

bool LogNSlider(float x, float& y, float w, double& N, int nMax) {
    Text(F.body13, "Swarmalators N", x, y + 1, pal::fg);
    const char* out = WithCommas((int)N);
    Text(F.mono12, out, x + w - TextW(F.mono12, out), y + 2, pal::accent);
    y += kCtrlLabelH + kCtrlGap;

    const double span = std::log((double)nMax / model::kNMin);
    const double t = std::log(N / model::kNMin) / span;
    const Rectangle r = {x, y, w, kSliderH};
    float ft = (float)t;
    GuiSliderPro(r, nullptr, nullptr, &ft, 0.f, 1.f, (int)(2 * kThumbR));
    bool changed = false;
    if (ft != (float)t) {
        const int nv = NiceN(model::kNMin * std::exp(ft * span), nMax);
        changed = nv != (int)N;
        if (changed) N = nv;
    }
    const float f = (float)(std::log(N / model::kNMin) / span);
    const float tx0 = x + kThumbR, tx1 = x + w - kThumbR, cy = y + kSliderH / 2;
    const float tx = tx0 + std::clamp(f, 0.f, 1.f) * (tx1 - tx0);
    const bool hover = CheckCollisionPointRec(GetMousePosition(), r);
    DrawRectangleRounded({x, cy - kTrackH / 2, w, kTrackH}, 1.0f, 6, pal::line);
    DrawRectangleRounded({x, cy - kTrackH / 2, tx - x, kTrackH}, 1.0f, 6, pal::accent);
    const float tr = kThumbR + (hover ? 1.0f : 0.0f);
    DrawTexturePro(gDisc, {0, 0, (float)gDisc.width, (float)gDisc.height}, {tx - tr, cy - tr, 2 * tr, 2 * tr},
                   {0, 0}, 0, pal::accent);
    y += kSliderH;
    return changed;
}

// Slider ranges/steps from the reference <input type=range>, shared by the sliders, their − / +
// buttons and the keyboard shortcuts.
struct Range { double mn, mx, step; };
constexpr Range kRangeJ = {-1, 1, 0.01};
constexpr Range kRangeK = {-1.5, 1.5, 0.01};
constexpr Range kRangeS = {0, 2, 0.01};

// History scrub slider: left = oldest snapshot, right = live. Sets act.scrubTo / act.scrubbing.
void HistorySlider(float x, float& y, float w, const UiState& s, UiActions& act) {
    static bool held = false;  // press started on this slider
    Text(F.body13, "History", x, y + 1, pal::fg);
    const char* out = s.histPos == 0 ? "live" : TextFormat("−%.1f t", s.histBack);
    Text(F.mono12, out, x + w - TextW(F.mono12, out), y + 2, s.histPos == 0 ? pal::muted : pal::accent);
    y += kCtrlLabelH + kCtrlGap;

    const Rectangle r = {x, y, w, kSliderH};
    const int span = std::max(1, s.histCount - 1);
    const float t = 1.f - (float)s.histPos / span;
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(GetMousePosition(), r)) held = true;
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) held = false;
    float ft = t;
    if (s.histCount > 1) {
        GuiSliderPro(r, nullptr, nullptr, &ft, 0.f, 1.f, (int)(2 * kThumbR));
        if (ft != t) act.scrubTo = (int)std::lround((1.f - ft) * span);
        act.scrubbing = held;
    }
    const float tx0 = x + kThumbR, tx1 = x + w - kThumbR, cy = y + kSliderH / 2;
    const float tx = tx0 + t * (tx1 - tx0);
    const bool hover = s.histCount > 1 && CheckCollisionPointRec(GetMousePosition(), r);
    DrawRectangleRounded({x, cy - kTrackH / 2, w, kTrackH}, 1.0f, 6, pal::line);
    DrawRectangleRounded({x, cy - kTrackH / 2, tx - x, kTrackH}, 1.0f, 6, s.histCount > 1 ? pal::accent : pal::line);
    const float tr = kThumbR + (hover ? 1.0f : 0.0f);
    DrawTexturePro(gDisc, {0, 0, (float)gDisc.width, (float)gDisc.height}, {tx - tr, cy - tr, 2 * tr, 2 * tr},
                   {0, 0}, 0, s.histCount > 1 ? pal::accent : pal::muted);
    y += kSliderH;
}

// .ctrl: label + value on one row, slider underneath. With `stepper`, − / + buttons next to the
// value nudge it by one `step`. Returns true when the value changed.
bool SliderCtrl(float x, float& y, float w, const char* label, double& v, double mn, double mx,
                double step, int decimals, bool stepper = false) {
    Text(F.body13, label, x, y + 1, pal::fg);
    const char* out = TextFormat("%.*f", decimals, v);
    Text(F.mono12, out, x + w - TextW(F.mono12, out), y + 2, pal::accent);
    bool stepped = false;
    if (stepper) {
        // Fixed slot for the value text so the buttons don't shift as its width changes
        const float valW = TextW(F.mono12, TextFormat("-%.*f", decimals, 0.0));
        const Rectangle plus = {x + w - valW - kStepGap - kStepBtnW, y, kStepBtnW, kCtrlLabelH};
        const Rectangle minus = {plus.x - kStepBtnGap - kStepBtnW, y, kStepBtnW, kCtrlLabelH};
        int dir = 0;
        if (RepeatButton(minus, "−")) dir = -1;
        if (RepeatButton(plus, "+")) dir = +1;
        if (dir != 0) {
            const double nv = std::clamp(Quantize(v + dir * step, mn, step), mn, mx);
            stepped = std::fabs(nv - v) > step * 0.5;
            if (stepped) v = nv;
        }
    }
    y += kCtrlLabelH + kCtrlGap;

    const Rectangle r = {x, y, w, kSliderH};
    float fv = (float)v;
    GuiSliderPro(r, nullptr, nullptr, &fv, (float)mn, (float)mx, (int)(2 * kThumbR));
    double nv = Quantize(fv, mn, step);
    if (nv < mn) nv = mn;
    if (nv > mx) nv = mx;
    // Only accept a change when raygui actually moved the value (avoids float round-trip noise).
    bool changed = (fv != (float)v) && std::fabs(nv - v) > step * 0.5;
    if (changed) v = nv;
    if (stepped) changed = true;

    // Draw like a range input with accent-color: track, filled part, round thumb.
    const float f = (float)((v - mn) / (mx - mn));
    const float tx0 = x + kThumbR, tx1 = x + w - kThumbR, cy = y + kSliderH / 2;
    const float tx = tx0 + f * (tx1 - tx0);
    const bool hover = CheckCollisionPointRec(GetMousePosition(), r);
    DrawRectangleRounded({x, cy - kTrackH / 2, w, kTrackH}, 1.0f, 6, pal::line);
    DrawRectangleRounded({x, cy - kTrackH / 2, tx - x, kTrackH}, 1.0f, 6, pal::accent);
    const float tr = kThumbR + (hover ? 1.0f : 0.0f);
    DrawTexturePro(gDisc, {0, 0, (float)gDisc.width, (float)gDisc.height}, {tx - tr, cy - tr, 2 * tr, 2 * tr},
                   {0, 0}, 0, pal::accent);
    y += kSliderH;
    return changed;
}

bool Button(Rectangle r, const char* text, bool on, int align) {
    GuiSetStyle(BUTTON, TEXT_ALIGNMENT, align);
    if (on) {  // button.on { border-color: accent; color: accent }
        GuiSetStyle(BUTTON, BORDER_COLOR_NORMAL, ColorInt(pal::accent));
        GuiSetStyle(BUTTON, TEXT_COLOR_NORMAL, ColorInt(pal::accent));
        GuiSetStyle(BUTTON, TEXT_COLOR_FOCUSED, ColorInt(pal::accent));
    }
    const bool clicked = GuiButton(r, text) != 0;
    if (on) {
        GuiSetStyle(BUTTON, BORDER_COLOR_NORMAL, ColorInt(pal::line));
        GuiSetStyle(BUTTON, TEXT_COLOR_NORMAL, ColorInt(pal::fg));
        GuiSetStyle(BUTTON, TEXT_COLOR_FOCUSED, ColorInt(pal::fg));
    }
    return clicked;
}

void GroupLabel(const char* s, float x, float& y) {
    // .label: 500 11px mono, uppercase, letter-spacing 0.08em
    Text(F.mono11, s, x, y, pal::muted, 11 * 0.08f);
    y += 13 + kGroupGap;
}

}  // namespace

// ---------------------------------------------------------------------------------------------

void UiInit() {
    F.title = LoadUiFont("DejaVuSans-Bold.ttf", 22);
    F.body13 = LoadUiFont("DejaVuSans.ttf", 13);
    F.body12 = LoadUiFont("DejaVuSans.ttf", 12);
    F.mono12 = LoadUiFont("DejaVuSansMono.ttf", 12);
    F.mono11 = LoadUiFont("DejaVuSansMono.ttf", 11);
    F.mono10 = LoadUiFont("DejaVuSansMono.ttf", 10);
    F.loaded = true;
    gDisc = MakeDiscTexture();
    ApplyStyle();
}

void UiUnload() {
    if (!F.loaded) return;
    for (Font* f : {&F.title, &F.body13, &F.body12, &F.mono12, &F.mono11, &F.mono10}) UnloadUiFont(*f);
    F.loaded = false;
    UnloadTexture(gDisc);
    gDisc = {};
}

Texture2D UiDiscTexture() { return gDisc; }

bool UiStepParam(model::Params& P, char which, int dir) {
    double* v = which == 'J' ? &P.J : which == 'K' ? &P.K : which == 'S' ? &P.S : nullptr;
    const Range r = which == 'J' ? kRangeJ : which == 'K' ? kRangeK : kRangeS;
    if (!v || dir == 0) return false;
    const double nv = std::clamp(Quantize(*v + dir * r.step, r.mn, r.step), r.mn, r.mx);
    if (std::fabs(nv - *v) <= r.step * 0.5) return false;
    *v = nv;
    return true;
}

bool UiPresetActive(const model::Params& P, int i) {
    return std::fabs(model::kPresets[i].J - P.J) < model::kPresetMatchTol &&
           std::fabs(model::kPresets[i].K - P.K) < model::kPresetMatchTol &&
           std::fabs(model::kPresetSigma - P.S) < model::kPresetMatchTol;
}

UiActions UiPanel(Rectangle area, UiState& s) {
    UiActions act;
    model::Params& P = s.P;

    DrawRectangleRec(area, pal::panel);
    DrawLineEx({area.x + 0.5f, area.y}, {area.x + 0.5f, area.y + area.height}, 1, pal::line);

    // Scrolling (only when not mid-drag, so raygui's slider-drag identity stays valid)
    const Vector2 mp = GetMousePosition();
    const float maxScroll = std::fmax(0.f, gContentH - area.height);
    if (CheckCollisionPointRec(mp, area) && !IsMouseButtonDown(MOUSE_BUTTON_LEFT))
        gScroll -= GetMouseWheelMove() * 40.f;
    gScroll = std::fmin(std::fmax(gScroll, 0.f), maxScroll);

    BeginScissorMode((int)area.x + 1, (int)area.y, (int)area.width - 1, (int)area.height);

    const float x = area.x + 1 + kPad;
    const float w = area.width - 1 - 2 * kPad;
    const float yStart = area.y + kPad - gScroll;
    float y = yStart;

    // --- header ---
    Text(F.title, "Swarmalator Field", x, y, pal::fg);
    y += 24 + 6;
    {
        std::vector<Piece> lede = {{"Each dot swarms in space and oscillates in phase (its color). "
                                    "Move your cursor through the swarm to push every dot away.",
                                    &F.body13, pal::muted}};
        const float lh = 19.5f;
        y += DrawWrapped(lede, x, y, w, lh, true) * lh;
    }
    y += kSectionGap;

    // --- States ---
    GroupLabel("STATES", x, y);
    {
        const float bw = (w - kBtnGap) / 2;
        for (int i = 0; i < model::kNumPresets; i++) {
            const Rectangle r = {x + (i % 2) * (bw + kBtnGap), y + (i / 2) * (kBtnH + kBtnGap), bw, kBtnH};
            if (Button(r, model::kPresets[i].name, UiPresetActive(P, i), TEXT_ALIGN_LEFT)) {
                P.J = model::kPresets[i].J;
                P.K = model::kPresets[i].K;
                P.S = model::kPresetSigma;  // the named states assume identical oscillators
                act.reinit = true;          // re-init also re-draws ω with the new σ
            }
        }
        const int rows = (model::kNumPresets + 1) / 2;
        y += rows * kBtnH + (rows - 1) * kBtnGap;
    }
    y += kSectionGap;

    // --- Coupling --- (ranges/steps from the reference <input type=range>)
    GroupLabel("COUPLING", x, y);
    SliderCtrl(x, y, w, "J · phase → space", P.J, kRangeJ.mn, kRangeJ.mx, kRangeJ.step, 2, true);
    y += kGroupGap;
    SliderCtrl(x, y, w, "K · phase sync", P.K, kRangeK.mn, kRangeK.mx, kRangeK.step, 2, true);
    y += kGroupGap;
    if (SliderCtrl(x, y, w, "Frequency spread σ", P.S, kRangeS.mn, kRangeS.mx, kRangeS.step, 2, true))
        act.refreq = true;
    y += kSectionGap;

    // --- Cursor ---
    GroupLabel("CURSOR", x, y);
    SliderCtrl(x, y, w, "Repulsion strength", P.F, 0, 3, 0.05, 2);
    y += kGroupGap;
    SliderCtrl(x, y, w, "Radius", P.R, 0.1, 1.2, 0.01, 2);
    y += kSectionGap;

    // --- Simulation ---
    GroupLabel("SIMULATION", x, y);
    if (LogNSlider(x, y, w, P.N, s.nMax)) act.reinit = true;
    y += kGroupGap;
    SliderCtrl(x, y, w, "Speed", P.V, 0.2, 3, 0.1, 1);
    y += kGroupGap;
    HistorySlider(x, y, w, s, act);
    y += kGroupGap;
    {
        const float bw = (w - 2 * kBtnGap) / 3;
        if (Button({x, y, bw, kBtnH}, s.paused ? "Play" : "Pause", s.paused, TEXT_ALIGN_CENTER))
            act.togglePause = true;
        if (Button({x + bw + kBtnGap, y, bw, kBtnH}, "Reset", false, TEXT_ALIGN_CENTER)) act.reset = true;
        if (Button({x + 2 * (bw + kBtnGap), y, bw, kBtnH}, "Trails", s.trails, TEXT_ALIGN_CENTER))
            act.toggleTrails = true;
        y += kBtnH + kGroupGap;
    }
    {
        std::vector<Piece> keys = {{"Space pause · Backspace reset · G trails · F11 fullscreen · Wheel or +/− zoom · 0 reset zoom · "
                                   "Hold ← rewind, → forward (Shift ×4) · Q/W J+/− · E/R K+/− · T/Y σ+/− · P screenshot",
                                   &F.mono11, pal::muted}};
        const float lh = 17.6f;  // 11px × 1.6
        y += DrawWrapped(keys, x, y, w, lh, true) * lh;
    }
    y += kSectionGap;

    // --- equation / citation footer (.eq) ---
    DrawLineEx({x, y + 0.5f}, {x + w, y + 0.5f}, 1, pal::line);
    y += 14;
    {
        const Font* m = &F.mono12;
        const Font* sb = &F.mono10;
        const Color mu = pal::muted, hi = pal::fg;
        const float sub = 4;  // <sub> baseline drop
        const float lh = 20.4f;  // 12px × 1.7
        const std::vector<std::vector<Piece>> lines = {
            {{"ẋ", m, mu}, {"i", sb, mu, sub}, {" = ", m, mu}, {"1/N Σ", m, hi}, {" ", m, mu},
             {"x", m, mu, 0, kHat}, {"ij", sb, mu, sub}, {"(1 + ", m, mu}, {"J", m, hi},
             {" cos Δθ) − ", m, mu}, {"x", m, mu, 0, kHat}, {"ij", sb, mu, sub}, {"/|x", m, mu},
             {"ij", sb, mu, sub}, {"| + cursor", m, mu}},
            {{"θ", m, mu, 0, kDot}, {"i", sb, mu, sub}, {" = ω", m, mu}, {"i", sb, mu, sub}, {" + ", m, mu},
             {"K/N Σ", m, hi}, {" sin Δθ / |x", m, mu}, {"ij", sb, mu, sub}, {"|", m, mu}},
            {{"O'Keeffe, Ermentrout & Strogatz, 2017", m, mu}},
        };
        for (const auto& l : lines) y += DrawWrapped(l, x, y, w, lh, true) * lh;
    }
    y += kPad;

    EndScissorMode();
    gContentH = y - yStart;
    return act;
}

void UiToast(Rectangle canvas, const char* msg) {
    const Font& m = F.mono12;
    const float pad = 8, x = canvas.x + 16, y = canvas.y + 14;
    const float tw = std::fmin(TextW(m, msg), canvas.width - 32 - 2 * pad);
    const Rectangle box = {x, y, tw + 2 * pad, m.baseSize + 2 * pad};
    DrawRectangleRec(box, pal::panel);
    DrawRectangleLinesEx(box, 1, pal::line);
    BeginScissorMode((int)(x + pad), (int)y, (int)tw, (int)box.height);  // long paths are clipped
    Text(m, msg, x + pad, y + pad, pal::fg);
    EndScissorMode();
}

void UiHud(Rectangle canvas, const HudValues& h) {
    if (!h.valid) return;
    // .hud: left 16px, bottom 14px, 12px/1.5 mono, muted labels, fg values
    const Font* m = &F.mono12;
    const Font* sb = &F.mono10;
    const float sub = 4;
    char a[16], b[16], c[16];
    std::snprintf(a, sizeof a, "%.2f", h.Splus);
    std::snprintf(b, sizeof b, "%.2f", h.Sminus);
    std::snprintf(c, sizeof c, "%.2f", h.R);
    const std::vector<Piece> run = {
        {"S", m, pal::muted}, {"+", sb, pal::muted, sub}, {" ", m, pal::muted}, {a, m, pal::fg},
        {"  S", m, pal::muted}, {"−", sb, pal::muted, sub}, {" ", m, pal::muted}, {b, m, pal::fg},
        {"  sync R ", m, pal::muted}, {c, m, pal::fg},
    };
    std::vector<Piece> full = run;
    if (std::fabs(h.zoom - 1.0) > 1e-9) {
        full.push_back({"  zoom ", m, pal::muted});
        full.push_back({TextFormat("%.2f×", h.zoom), m, pal::fg});
    }
    const float lineH = 18;  // 12px × 1.5
    const float y0 = canvas.y + canvas.height - 14 - lineH + 3;
    DrawRun(full, canvas.x + 16, y0);
    // Phase 4 performance line, above the order parameters
    const std::vector<Piece> perf = {
        {TextFormat("%.0f", h.fps), m, pal::fg}, {" fps  ", m, pal::muted},
        {TextFormat(h.stepsPerFrame < 10 ? "%.2f" : "%.1f", h.stepsPerFrame), m, pal::fg},
        {" steps/frame  ", m, pal::muted},
        {h.stepMs > 0 ? TextFormat("%.2f ms", h.stepMs) : "–", m, pal::fg},
        {h.gpu ? "/step (GPU)" : "/step (CPU)", m, pal::muted},
    };
    DrawRun(perf, canvas.x + 16, y0 - lineH);
}
