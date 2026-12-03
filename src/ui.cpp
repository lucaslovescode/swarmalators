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

// UI scale: CSS px from the reference × the monitor's DPI scale (as a browser would apply it).
float gS = 1.0f;
inline float Px(float cssPx) { return cssPx * gS; }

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
    "{|}~ θσΣΔωφπητΩ▴▾·→←−±≈ẋ×–…“”";

Font LoadUiFont(const char* file, int size) {
    const EmbeddedFile* ef = FindEmbedded(TextFormat("assets/fonts/%s", file));
    if (!ef) {
        TraceLog(LOG_WARNING, "UI: font %s not embedded, using raylib default font", file);
        return GetFontDefault();
    }
    int count = 0;
    int* cps = LoadCodepoints(kAllText, &count);
    Font f = LoadFontFromMemory(".ttf", ef->data, (int)ef->size, (int)std::lround(Px((float)size)), cps, count);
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
        const float top = y - Px(0.5f);
        DrawLineEx({cx - Px(2.5f), top + Px(2.5f)}, {cx, top}, Px(1.0f), p.color);
        DrawLineEx({cx, top}, {cx + Px(2.5f), top + Px(2.5f)}, Px(1.0f), p.color);
    } else if (p.mark == kDot) {
        DrawCircleV({cx, y - Px(0.5f)}, Px(1.1f), p.color);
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
    GuiSetStyle(BUTTON, TEXT_PADDING, (int)std::lround(Px(8)));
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

    // Text box (saved-parameter name), styled like the buttons; editing shows the accent border.
    GuiSetStyle(TEXTBOX, BORDER_WIDTH, 1);
    GuiSetStyle(TEXTBOX, TEXT_PADDING, (int)std::lround(Px(8)));
    GuiSetStyle(TEXTBOX, TEXT_ALIGNMENT, TEXT_ALIGN_LEFT);
    for (int st = 0; st < 3; st++) {  // NORMAL, FOCUSED, PRESSED (= editing)
        GuiSetStyle(TEXTBOX, BORDER_COLOR_NORMAL + st * 3, ColorInt(st == 0 ? pal::line : pal::accent));
        GuiSetStyle(TEXTBOX, BASE_COLOR_NORMAL + st * 3, ColorInt(pal::bg));
        GuiSetStyle(TEXTBOX, TEXT_COLOR_NORMAL + st * 3, ColorInt(pal::fg));
    }
}

// ---------------------------------------------------------------------------------------------
// Layout (CSS px from the reference stylesheet; always used through Px() to apply the UI scale)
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

// Saved parameters: name being typed, and a delete that waits for a second click on ×.
char gName[kSavedNameMax + 1] = "";
bool gNameEdit = false;
int gArmedDelete = -1;
Rectangle gArmedRect = {0, 0, 0, 0};

// Shorten to fit maxW px, ending in "…" (cuts on UTF-8 boundaries).
std::string Elide(const Font& f, const std::string& s, float maxW) {
    if (TextW(f, s.c_str()) <= maxW) return s;
    std::string t = s;
    while (!t.empty()) {
        while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80) t.pop_back();
        if (!t.empty()) t.pop_back();
        const std::string c = t + "…";
        if (TextW(f, c.c_str()) <= maxW) return c;
    }
    return "…";
}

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
    Text(F.body13, "Swarmalators N", x, y + Px(1), pal::fg);
    const char* out = WithCommas((int)N);
    Text(F.mono12, out, x + w - TextW(F.mono12, out), y + Px(2), pal::accent);
    y += Px(kCtrlLabelH) + Px(kCtrlGap);

    const double span = std::log((double)nMax / model::kNMin);
    const double t = std::log(N / model::kNMin) / span;
    const Rectangle r = {x, y, w, Px(kSliderH)};
    float ft = (float)t;
    GuiSliderPro(r, nullptr, nullptr, &ft, 0.f, 1.f, (int)(2 * Px(kThumbR)));
    bool changed = false;
    if (ft != (float)t) {
        const int nv = NiceN(model::kNMin * std::exp(ft * span), nMax);
        changed = nv != (int)N;
        if (changed) N = nv;
    }
    const float f = (float)(std::log(N / model::kNMin) / span);
    const float tx0 = x + Px(kThumbR), tx1 = x + w - Px(kThumbR), cy = y + Px(kSliderH) / 2;
    const float tx = tx0 + std::clamp(f, 0.f, 1.f) * (tx1 - tx0);
    const bool hover = CheckCollisionPointRec(GetMousePosition(), r);
    DrawRectangleRounded({x, cy - Px(kTrackH) / 2, w, Px(kTrackH)}, 1.0f, 6, pal::line);
    DrawRectangleRounded({x, cy - Px(kTrackH) / 2, tx - x, Px(kTrackH)}, 1.0f, 6, pal::accent);
    const float tr = Px(kThumbR) + (hover ? 1.0f : 0.0f);
    DrawTexturePro(gDisc, {0, 0, (float)gDisc.width, (float)gDisc.height}, {tx - tr, cy - tr, 2 * tr, 2 * tr},
                   {0, 0}, 0, pal::accent);
    y += Px(kSliderH);
    return changed;
}

// Slider ranges/steps from the reference <input type=range>, shared by the sliders, their − / +
// buttons and the keyboard shortcuts.
struct Range { double mn, mx, step; };
constexpr Range kRefRangeJ = {-1, 1, 0.01};
constexpr Range kRefRangeK = {-1.5, 1.5, 0.01};
// J / K slider bounds: the reference's by default, editable under "Ranges" (addition, user request)
Range gRangeJ = kRefRangeJ;
Range gRangeK = kRefRangeK;
bool gCustomRanges = false;  // off: the reference's bounds apply (gRangeJ / gRangeK keep the custom ones)
struct BoundBox { char buf[16] = ""; bool edit = false; };
BoundBox gBound[4];  // J min, J max, K min, K max
// Widen the J / K bounds to include the current values (after loading a preset or saved set).
Range RangeJ() { return gCustomRanges ? gRangeJ : kRefRangeJ; }
Range RangeK() { return gCustomRanges ? gRangeK : kRefRangeK; }
void IncludeInRanges(const model::Params& P) {
    const Range j = RangeJ(), k = RangeK();
    if (P.J >= j.mn && P.J <= j.mx && P.K >= k.mn && P.K <= k.mx) return;
    gCustomRanges = true;  // outside the bounds in use: switch to custom ones, widened to include it
    gRangeJ.mn = std::min(gRangeJ.mn, P.J); gRangeJ.mx = std::max(gRangeJ.mx, P.J);
    gRangeK.mn = std::min(gRangeK.mn, P.K); gRangeK.mx = std::max(gRangeK.mx, P.K);
}
constexpr Range kRangeS = {0, 2, 0.01};
constexpr Range kRangeEta = {0, model::kEtaMax, model::kEtaStep};  // addition: phase noise
constexpr Range kRangeV0 = {-model::kV0Max, model::kV0Max, model::kV0Step};  // addition: self-propulsion
constexpr Range kRangeOmega0 = {-model::kOmega0Max, model::kOmega0Max, model::kOmega0Step};  // addition: mean ω
constexpr Range kRangeDt = {model::kDtMin, model::kDtMax, model::kDtStep};  // addition: time step
constexpr Range kRangeTorque = {-model::kTorqueMax, model::kTorqueMax, model::kTorqueStep};  // addition: torque

// History scrub slider: left = oldest snapshot, right = live. Sets act.scrubTo / act.scrubbing.
void HistorySlider(float x, float& y, float w, const UiState& s, UiActions& act) {
    static bool held = false;  // press started on this slider
    Text(F.body13, "History", x, y + Px(1), pal::fg);
    const char* out = s.histPos == 0 ? "live" : TextFormat("−%.1f t", s.histBack);
    Text(F.mono12, out, x + w - TextW(F.mono12, out), y + Px(2), s.histPos == 0 ? pal::muted : pal::accent);
    y += Px(kCtrlLabelH) + Px(kCtrlGap);

    const Rectangle r = {x, y, w, Px(kSliderH)};
    const int span = std::max(1, s.histCount - 1);
    const float t = 1.f - (float)s.histPos / span;
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(GetMousePosition(), r)) held = true;
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) held = false;
    float ft = t;
    if (s.histCount > 1) {
        GuiSliderPro(r, nullptr, nullptr, &ft, 0.f, 1.f, (int)(2 * Px(kThumbR)));
        if (ft != t) act.scrubTo = (int)std::lround((1.f - ft) * span);
        act.scrubbing = held;
    }
    const float tx0 = x + Px(kThumbR), tx1 = x + w - Px(kThumbR), cy = y + Px(kSliderH) / 2;
    const float tx = tx0 + t * (tx1 - tx0);
    const bool hover = s.histCount > 1 && CheckCollisionPointRec(GetMousePosition(), r);
    DrawRectangleRounded({x, cy - Px(kTrackH) / 2, w, Px(kTrackH)}, 1.0f, 6, pal::line);
    DrawRectangleRounded({x, cy - Px(kTrackH) / 2, tx - x, Px(kTrackH)}, 1.0f, 6, s.histCount > 1 ? pal::accent : pal::line);
    const float tr = Px(kThumbR) + (hover ? 1.0f : 0.0f);
    DrawTexturePro(gDisc, {0, 0, (float)gDisc.width, (float)gDisc.height}, {tx - tr, cy - tr, 2 * tr, 2 * tr},
                   {0, 0}, 0, s.histCount > 1 ? pal::accent : pal::muted);
    y += Px(kSliderH);
}

// .ctrl: label + value on one row, slider underneath. With `stepper`, − / + buttons next to the
// value nudge it by one `step`. With `enabled`, a checkbox before the label switches the control
// on / off (off: drawn muted; moving the slider turns it on). Returns true when the value changed.
bool SliderCtrl(float x, float& y, float w, const char* label, double& v, double mn, double mx,
                double step, int decimals, bool stepper = false, bool* enabled = nullptr) {
    float lx = x;
    if (enabled) {
        const float bs = Px(12);
        const Rectangle box = {x, y + (Px(kCtrlLabelH) - bs) / 2, bs, bs};
        const Rectangle hit = {x, y, bs + Px(6) + TextW(F.body13, label), Px(kCtrlLabelH)};
        const bool hover = CheckCollisionPointRec(GetMousePosition(), hit);
        if (hover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) *enabled = !*enabled;
        DrawRectangleRoundedLinesEx(box, 0.25f, 4, 1, *enabled || hover ? pal::accent : pal::muted);
        if (*enabled) {
            const float in = Px(3);
            DrawRectangleRounded({box.x + in, box.y + in, bs - 2 * in, bs - 2 * in}, 0.25f, 4, pal::accent);
        }
        lx = x + bs + Px(6);
    }
    const bool nowOn = !enabled || *enabled;
    Text(F.body13, label, lx, y + Px(1), nowOn ? pal::fg : pal::muted);
    const char* out = TextFormat("%.*f", decimals, v);
    Text(F.mono12, out, x + w - TextW(F.mono12, out), y + Px(2), nowOn ? pal::accent : pal::muted);
    bool stepped = false;
    if (stepper) {
        // Fixed slot for the value text so the buttons don't shift as its width changes
        const float valW = TextW(F.mono12, TextFormat("-%.*f", decimals, 0.0));
        const Rectangle plus = {x + w - valW - Px(kStepGap) - Px(kStepBtnW), y, Px(kStepBtnW), Px(kCtrlLabelH)};
        const Rectangle minus = {plus.x - Px(kStepBtnGap) - Px(kStepBtnW), y, Px(kStepBtnW), Px(kCtrlLabelH)};
        int dir = 0;
        if (RepeatButton(minus, "−")) dir = -1;
        if (RepeatButton(plus, "+")) dir = +1;
        if (dir != 0) {
            const double nv = std::clamp(Quantize(v + dir * step, mn, step), mn, mx);
            stepped = std::fabs(nv - v) > step * 0.5;
            if (stepped) v = nv;
        }
    }
    y += Px(kCtrlLabelH) + Px(kCtrlGap);

    const Rectangle r = {x, y, w, Px(kSliderH)};
    float fv = (float)v;
    GuiSliderPro(r, nullptr, nullptr, &fv, (float)mn, (float)mx, (int)(2 * Px(kThumbR)));
    double nv = Quantize(fv, mn, step);
    if (nv < mn) nv = mn;
    if (nv > mx) nv = mx;
    // Only accept a change when raygui actually moved the value (avoids float round-trip noise).
    bool changed = (fv != (float)v) && std::fabs(nv - v) > step * 0.5;
    if (changed) v = nv;
    if (stepped) changed = true;
    if (changed && enabled) *enabled = true;
    const Color ac = (!enabled || *enabled) ? pal::accent : pal::muted;

    // Draw like a range input with accent-color: track, filled part, round thumb.
    const float f = std::clamp((float)((v - mn) / (mx - mn)), 0.f, 1.f);
    const float tx0 = x + Px(kThumbR), tx1 = x + w - Px(kThumbR), cy = y + Px(kSliderH) / 2;
    const float tx = tx0 + f * (tx1 - tx0);
    const bool hover = CheckCollisionPointRec(GetMousePosition(), r);
    DrawRectangleRounded({x, cy - Px(kTrackH) / 2, w, Px(kTrackH)}, 1.0f, 6, pal::line);
    DrawRectangleRounded({x, cy - Px(kTrackH) / 2, tx - x, Px(kTrackH)}, 1.0f, 6, ac);
    const float tr = Px(kThumbR) + (hover ? 1.0f : 0.0f);
    DrawTexturePro(gDisc, {0, 0, (float)gDisc.width, (float)gDisc.height}, {tx - tr, cy - tr, 2 * tr, 2 * tr},
                   {0, 0}, 0, ac);
    y += Px(kSliderH);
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

// SAVED group: name box + Save, then one row per saved set (click to load, × twice to delete).
void SavedGroup(float x, float& y, float w, UiState& s, UiActions& act) {
    model::Params& P = s.P;
    const float saveW = Px(64);
    const Rectangle box = {x, y, w - saveW - Px(kBtnGap), Px(kBtnH)};
    const bool wasEditing = gNameEdit;
    if (GuiTextBox(box, gName, kSavedNameMax + 1, gNameEdit)) gNameEdit = !gNameEdit;
    if (gNameEdit && IsKeyPressed(KEY_ESCAPE)) gNameEdit = false;  // Esc leaves the box
    const bool enter = wasEditing && !gNameEdit && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER));
    if (!gNameEdit && gName[0] == 0)
        Text(F.body12, "Name (optional)", box.x + Px(8) + 1, box.y + (box.height - F.body12.baseSize) / 2, pal::muted);
    if (Button({x + w - saveW, y, saveW, Px(kBtnH)}, "Save", false, TEXT_ALIGN_CENTER) || enter) {
        std::string name = gName;
        for (char& c : name) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        name.erase(0, name.find_first_not_of(' '));
        name.erase(name.find_last_not_of(' ') + 1);
        if (name.empty())
        {
            name = TextFormat("J %.2f  K %.2f  σ %.2f", P.J, P.K, P.S);
            if ((int)P.N != 400) name += TextFormat("  N %d", (int)P.N);
            if (P.EtaEff() > 0) name += TextFormat("  η %.3f", P.EtaEff());
            if (P.TorqueEff() != 0) name += TextFormat("  τ %+.2f", P.TorqueEff());
            if (P.DtEff() != model::kDt) name += TextFormat("  dt %.3f", P.DtEff());
            if (P.V0Eff() != 0) name += TextFormat("  v0 %.2f", P.V0Eff());
            if (P.Omega0Eff() != 0) name += TextFormat("  ω0 %+.2f", P.Omega0Eff());
        }
        bool replaced = false;
        for (auto& e : s.saved)
            if (e.name == name) { e.P = P; replaced = true; }
        if (!replaced) s.saved.push_back({name, P});
        act.savedChanged = true;
        act.savedMsg = std::string(replaced ? "Updated “" : "Saved “") + name + "”";
        gName[0] = 0;
        gNameEdit = false;
    }
    y += Px(kBtnH);

    if (gArmedDelete >= 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
        !CheckCollisionPointRec(GetMousePosition(), gArmedRect))
        gArmedDelete = -1;  // clicked anywhere else: cancel the delete
    int erase = -1;
    for (int i = 0; i < (int)s.saved.size(); i++) {
        const SavedParams& e = s.saved[i];
        y += Px(kBtnGap);
        const bool armed = gArmedDelete == i;
        const Rectangle del = {x + w - Px(kBtnH), y, Px(kBtnH), Px(kBtnH)};
        const Rectangle r = {x, y, w - del.width - Px(kBtnGap), Px(kBtnH)};
        const float textW = r.width - 2 * Px(8) - 2;
        const std::string label = armed ? Elide(F.body12, "Click × again to delete", textW) : Elide(F.body12, e.name, textW);
        if (Button(r, label.c_str(), !armed && UiSavedActive(P, e), TEXT_ALIGN_LEFT) && !armed) {
            P = e.P;
            P.N = std::clamp(std::round(P.N), (double)model::kNMin, (double)s.nMax);  // --cpu caps N at 1000
            IncludeInRanges(P);
            act.reinit = true;  // like a preset: fresh positions/phases with these parameters
        }
        if (Button(del, "×", armed, TEXT_ALIGN_CENTER)) {
            if (armed) erase = i;
            else { gArmedDelete = i; gArmedRect = del; }
        }
        y += Px(kBtnH);
    }
    if (erase >= 0) {
        act.savedMsg = "Deleted “" + s.saved[erase].name + "”";
        s.saved.erase(s.saved.begin() + erase);
        act.savedChanged = true;
        gArmedDelete = -1;
    }
}

void GroupLabel(const char* s, float x, float& y) {
    // .label: 500 11px mono, uppercase, letter-spacing 0.08em
    Text(F.mono11, s, x, y, pal::muted, F.mono11.baseSize * 0.08f);
    y += Px(13) + Px(kGroupGap);
}

// J / K bounds editor (addition, user request): "J [min] to [max]", "K [min] to [max]".
// A box applies on Enter or a click elsewhere; Esc or an invalid entry reverts it.
void RangesEditor(float x, float& y, float w, model::Params& P) {
    double* vals[4] = {&gRangeJ.mn, &gRangeJ.mx, &gRangeK.mn, &gRangeK.mx};
    const float rowH = Px(kBtnH), labW = Px(18), toW = Px(28);
    const float boxW = (w - labW - toW) / 2;
    for (int row = 0; row < 2; row++) {
        Text(F.body13, row == 0 ? "J" : "K", x, y + (rowH - F.body13.baseSize) / 2, pal::fg);
        Text(F.body12, "to", x + labW + boxW + (toW - TextW(F.body12, "to")) / 2,
             y + (rowH - F.body12.baseSize) / 2, pal::muted);
        for (int c = 0; c < 2; c++) {
            const int k = 2 * row + c;
            BoundBox& b = gBound[k];
            if (!b.edit) std::snprintf(b.buf, sizeof b.buf, "%.2f", *vals[k]);
            const Rectangle r = {x + labW + c * (boxW + toW), y, boxW, rowH};
            if (b.edit && IsKeyPressed(KEY_ESCAPE)) b.edit = false;  // revert: the text resyncs next frame
            if (GuiTextBox(r, b.buf, sizeof b.buf, b.edit)) {
                if (!b.edit) {
                    for (BoundBox& o : gBound) o.edit = false;  // one box at a time
                    b.edit = true;
                } else {  // leaving the box (Enter or a click elsewhere): apply if valid
                    b.edit = false;
                    char* end = nullptr;
                    double v = std::strtod(b.buf, &end);
                    if (end != b.buf) {
                        Range& rg = row == 0 ? gRangeJ : gRangeK;
                        v = Quantize(std::clamp(v, -model::kCouplingBoundMax, model::kCouplingBoundMax), 0, rg.step);
                        const double minSpan = 10 * rg.step;
                        if (c == 0 ? v <= rg.mx - minSpan : v >= rg.mn + minSpan) *vals[k] = v;
                        double& pv = row == 0 ? P.J : P.K;
                        pv = std::clamp(pv, rg.mn, rg.mx);  // narrowed past the current value: move it in
                    }
                }
            }
        }
        y += rowH + Px(kBtnGap);
    }
    y -= Px(kBtnGap);
}

// Number entry box: shows `v`, edits on click, applies on Enter / click elsewhere (clamped to [lo, hi]),
// Esc or an invalid entry reverts.
void NumberBox(Rectangle r, BoundBox& b, double& v, double lo, double hi, int decimals) {
    if (!b.edit) std::snprintf(b.buf, sizeof b.buf, "%.*f", decimals, v);
    if (b.edit && IsKeyPressed(KEY_ESCAPE)) b.edit = false;
    if (GuiTextBox(r, b.buf, sizeof b.buf, b.edit)) {
        if (!b.edit) {
            b.edit = true;
        } else {
            b.edit = false;
            char* end = nullptr;
            const double x = std::strtod(b.buf, &end);
            if (end != b.buf) v = std::clamp(x, lo, hi);
        }
    }
}
BoundBox gRampBox[3];  // ramp from, to, rate
BoundBox gSpBox[8];    // two species: J_AA, J_AB, J_BA, J_BB, K_AA, ...

// 2×2 coupling matrix editor: rows = receiver (on A, on B), columns = source (from A, from B).
void MatrixEditor(float x, float& y, float w, const char* name, double* m, BoundBox* boxes) {
    const float rowH = Px(28), labW = Px(44), gap = Px(kBtnGap);
    const float boxW = (w - labW - gap) / 2;
    Text(F.body13, name, x, y + Px(2), pal::fg);
    Text(F.mono11, "from A", x + labW, y + Px(3), pal::muted);
    Text(F.mono11, "from B", x + labW + boxW + gap, y + Px(3), pal::muted);
    y += Px(kCtrlLabelH) + Px(kCtrlGap);
    for (int row = 0; row < 2; row++) {
        Text(F.mono11, row == 0 ? "on A" : "on B", x, y + (rowH - F.mono11.baseSize) / 2, pal::muted);
        for (int c = 0; c < 2; c++)
            NumberBox({x + labW + c * (boxW + gap), y, boxW, rowH}, boxes[2 * row + c], m[2 * row + c],
                      -model::kCouplingBoundMax, model::kCouplingBoundMax, 2);
        y += rowH + Px(4);
    }
}

}  // namespace

const char* RampParamName(int param) { return param == 0 ? "K" : param == 1 ? "J" : "τ"; }

void UiIncludeInRanges(const model::Params& P) { IncludeInRanges(P); }

// ---------------------------------------------------------------------------------------------

namespace {
void LoadFonts() {
    F.title = LoadUiFont("DejaVuSans-Bold.ttf", 22);
    F.body13 = LoadUiFont("DejaVuSans.ttf", 13);
    F.body12 = LoadUiFont("DejaVuSans.ttf", 12);
    F.mono12 = LoadUiFont("DejaVuSansMono.ttf", 12);
    F.mono11 = LoadUiFont("DejaVuSansMono.ttf", 11);
    F.mono10 = LoadUiFont("DejaVuSansMono.ttf", 10);
    F.loaded = true;
}

void UnloadFonts() {
    if (!F.loaded) return;
    for (Font* f : {&F.title, &F.body13, &F.body12, &F.mono12, &F.mono11, &F.mono10}) UnloadUiFont(*f);
    F.loaded = false;
}
}  // namespace

void UiInit(float scale) {
    gS = scale;
    LoadFonts();
    gDisc = MakeDiscTexture();
    ApplyStyle();
}

void UiSetScale(float scale) {
    if (std::fabs(scale - gS) < 1e-3f) return;
    gS = scale;
    UnloadFonts();
    LoadFonts();  // re-rasterized at the new pixel size, so text stays crisp
    ApplyStyle();
}

float UiScale() { return gS; }

int UiPanelWidth() { return (int)std::lround(Px((float)model::kPanelWidth)); }

void UiUnload() {
    UnloadFonts();
    UnloadTexture(gDisc);
    gDisc = {};
}

Texture2D UiDiscTexture() { return gDisc; }

bool UiStepParam(model::Params& P, char which, int dir) {
    double* v = which == 'J' ? &P.J : which == 'K' ? &P.K : which == 'S' ? &P.S : nullptr;
    const Range r = which == 'J' ? RangeJ() : which == 'K' ? RangeK() : kRangeS;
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

bool UiSavedActive(const model::Params& P, const SavedParams& e) {
    const double tol = model::kPresetMatchTol;
    return std::fabs(e.P.J - P.J) < tol && std::fabs(e.P.K - P.K) < tol && std::fabs(e.P.S - P.S) < tol &&
           std::fabs(e.P.N - P.N) < 0.5;
}

bool UiTextEditing() {
    bool any = gNameEdit;
    for (const BoundBox& b : gBound) any = any || b.edit;
    for (const BoundBox& b : gRampBox) any = any || b.edit;
    for (const BoundBox& b : gSpBox) any = any || b.edit;
    return any;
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
        gScroll -= GetMouseWheelMove() * Px(40.f);
    gScroll = std::fmin(std::fmax(gScroll, 0.f), maxScroll);

    BeginScissorMode((int)area.x + 1, (int)area.y, (int)area.width - 1, (int)area.height);

    const float x = area.x + 1 + Px(kPad);
    const float w = area.width - 1 - 2 * Px(kPad);
    const float yStart = area.y + Px(kPad) - gScroll;
    float y = yStart;

    // --- header ---
    Text(F.title, "Swarmalator Field", x, y, pal::fg);
    y += Px(24 + 6);
    {
        std::vector<Piece> lede = {{"Each dot swarms in space and oscillates in phase (its color). "
                                    "Move your cursor through the swarm to push every dot away.",
                                    &F.body13, pal::muted}};
        const float lh = Px(19.5f);
        y += DrawWrapped(lede, x, y, w, lh, true) * lh;
    }
    y += Px(kSectionGap);

    // --- States ---
    GroupLabel("STATES", x, y);
    {
        const float bw = (w - Px(kBtnGap)) / 2;
        for (int i = 0; i < model::kNumPresets; i++) {
            const Rectangle r = {x + (i % 2) * (bw + Px(kBtnGap)), y + (i / 2) * (kBtnH + Px(kBtnGap)), bw, Px(kBtnH)};
            if (Button(r, model::kPresets[i].name, UiPresetActive(P, i), TEXT_ALIGN_LEFT)) {
                P.J = model::kPresets[i].J;
                P.K = model::kPresets[i].K;
                P.S = model::kPresetSigma;  // the named states assume identical oscillators
                IncludeInRanges(P);
                act.reinit = true;          // re-init also re-draws ω with the new σ
            }
        }
        const int rows = (model::kNumPresets + 1) / 2;
        y += rows * Px(kBtnH) + (rows - 1) * Px(kBtnGap);
    }
    y += Px(kSectionGap);

    // --- Saved parameter sets (addition, user request) ---
    GroupLabel("SAVED", x, y);
    SavedGroup(x, y, w, s, act);
    y += Px(kSectionGap);

    // --- Coupling --- (ranges/steps from the reference <input type=range>)
    GroupLabel("COUPLING", x, y);
    const Range rj = RangeJ(), rk = RangeK();
    SliderCtrl(x, y, w, "J · phase → space", P.J, rj.mn, rj.mx, rj.step, 2, true);
    y += Px(kGroupGap);
    SliderCtrl(x, y, w, "K · phase sync", P.K, rk.mn, rk.mx, rk.step, 2, true);
    y += Px(kGroupGap);
    if (SliderCtrl(x, y, w, "Frequency spread σ", P.S, kRangeS.mn, kRangeS.mx, kRangeS.step, 2, true))
        act.refreq = true;
    y += Px(kSectionGap);

    // --- Cursor ---
    GroupLabel("CURSOR", x, y);
    SliderCtrl(x, y, w, "Repulsion strength", P.F, 0, 3, 0.05, 2);
    y += Px(kGroupGap);
    SliderCtrl(x, y, w, "Radius", P.R, 0.1, 1.2, 0.01, 2);
    y += Px(kSectionGap);

    // --- Simulation ---
    GroupLabel("SIMULATION", x, y);
    if (LogNSlider(x, y, w, P.N, s.nMax)) act.reinit = true;
    y += Px(kGroupGap);
    SliderCtrl(x, y, w, "Speed", P.V, 0.2, 3, 0.1, 1);
    y += Px(kGroupGap);
    HistorySlider(x, y, w, s, act);
    y += Px(kGroupGap);
    {
        const float bw = (w - Px(kBtnGap)) / 2;
        const float x2 = x + bw + Px(kBtnGap);
        if (Button({x, y, bw, Px(kBtnH)}, s.paused ? "Play" : "Pause", s.paused, TEXT_ALIGN_CENTER))
            act.togglePause = true;
        if (Button({x2, y, bw, Px(kBtnH)}, "Reset", false, TEXT_ALIGN_CENTER)) act.reset = true;
        y += Px(kBtnH) + Px(kBtnGap);
        if (Button({x, y, bw, Px(kBtnH)}, "Trails", s.trails, TEXT_ALIGN_CENTER)) act.toggleTrails = true;
        if (Button({x2, y, bw, Px(kBtnH)}, "Phase plot", s.phasePlot, TEXT_ALIGN_CENTER)) act.togglePhasePlot = true;
        y += Px(kBtnH) + Px(kGroupGap);
    }
    {
        std::vector<Piece> keys = {{"Space pause · Backspace reset · G trails · V phase plot · C chart · F11 fullscreen · Wheel or +/− zoom · 0 reset zoom · "
                                   "Hold ← rewind, → forward (Shift ×4) · Q/W J+/− · E/R K+/− · T/Y σ+/− · P screenshot",
                                   &F.mono11, pal::muted}};
        const float lh = Px(17.6f);  // 11px × 1.6
        y += DrawWrapped(keys, x, y, w, lh, true) * lh;
    }
    y += Px(kSectionGap);

    // --- equation / citation footer (.eq) ---
    DrawLineEx({x, y + 0.5f}, {x + w, y + 0.5f}, 1, pal::line);
    y += 14;
    {
        const Font* m = &F.mono12;
        const Font* sb = &F.mono10;
        const Color mu = pal::muted, hi = pal::fg;
        const float sub = Px(4);  // <sub> baseline drop
        const float lh = Px(20.4f);  // 12px × 1.7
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
    y += Px(kPad);

    EndScissorMode();
    gContentH = y - yStart;
    return act;
}

void UiToast(Rectangle canvas, const char* msg) {
    const Font& m = F.mono12;
    // below the Menu button (top-left of the canvas)
    const float pad = Px(8), x = canvas.x + Px(16), y = canvas.y + Px(16) + Px(kBtnH) + Px(10);
    const float tw = std::fmin(TextW(m, msg), canvas.width - Px(32) - 2 * pad);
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
    const float sub = Px(4);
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
    if (h.frameOn) {
        full.push_back({"  frame Ω ", m, pal::muted});
        full.push_back({TextFormat("%+.3f", h.frameOmega), m, pal::fg});
    }
    if (h.sigma > 0) {
        full.push_back({"  locked ", m, pal::muted});
        full.push_back({TextFormat("%.2f", h.locked), m, pal::fg});
    }
    if (h.species) {
        full.push_back({"  A/B R ", m, pal::muted});
        full.push_back({TextFormat("%.2f/%.2f", h.RA, h.RB), m, pal::fg});
        full.push_back({"  seg ", m, pal::muted});
        full.push_back({TextFormat("%.2f", h.seg), m, pal::fg});
        if (h.nonReciprocal) full.push_back({"  non-recip.", m, pal::accent});
    }
    if (h.v0 != 0) {
        full.push_back({"  v0 ", m, pal::muted});
        full.push_back({TextFormat("%.2f", h.v0), m, pal::fg});
    }
    if (h.omega0 != 0) {
        full.push_back({"  ω0 ", m, pal::muted});
        full.push_back({TextFormat("%+.2f", h.omega0), m, pal::fg});
    }
    if (h.dt != model::kDt) {
        full.push_back({"  dt ", m, pal::muted});
        full.push_back({TextFormat("%.3f", h.dt), m, pal::fg});
    }
    if (h.eta > 0) {
        full.push_back({"  η ", m, pal::muted});
        full.push_back({TextFormat("%.3f", h.eta), m, pal::fg});
    }
    if (std::fabs(h.zoom - 1.0) > 1e-9) {
        full.push_back({"  zoom ", m, pal::muted});
        full.push_back({TextFormat("%.2f×", h.zoom), m, pal::fg});
    }
    const float lineH = Px(18);  // 12px × 1.5
    const float y0 = canvas.y + canvas.height - Px(14) - lineH + Px(3);
    DrawRun(full, canvas.x + Px(16), y0);
    // Angular momentum line (addition, user request): circulation L_abs and the net L relative to it,
    // which is 0 up to float rounding unless the cursor pushes (see RotationStats in sim_cpu.h).
    // With the torque drive on, L is set by τ (≈ τ, model.h), so show L itself and τ instead of the ratio.
    const char* labs = h.rotValid ? TextFormat("%.2e", h.Labs) : "–";
    std::vector<Piece> rot = {
        {"L", m, pal::muted}, {"abs", sb, pal::muted, sub}, {" ", m, pal::muted}, {labs, m, pal::fg},
    };
    if (h.torque != 0) {
        rot.push_back({"  L ", m, pal::muted});
        rot.push_back({h.rotValid ? TextFormat("%+.3f", h.Lnet) : "–", m, pal::fg});
        rot.push_back({"  τ ", m, pal::muted});
        rot.push_back({TextFormat("%+.2f", h.torque), m, pal::fg});
    } else {
        rot.push_back({"  L/L", m, pal::muted});
        rot.push_back({"abs", sb, pal::muted, sub});
        rot.push_back({" ", m, pal::muted});
        rot.push_back({h.rotValid && h.Labs > 0 ? TextFormat("%+.0e", h.Lnet / h.Labs) : "–", m, pal::fg});
    }
    DrawRun(rot, canvas.x + Px(16), y0 - lineH);
    float extra = 0;  // lines stacked above the angular-momentum line
    if (h.colorMode != 0) {
        // Color scale for the frequency color modes: blue (low) – gray (mean) – red (high)
        const float ly = y0 - 2 * lineH;
        float lx = canvas.x + Px(16);
        lx = DrawRun({{h.colorMode == 1 ? "color ω " : "color dθ/dt ", m, pal::muted},
                       {TextFormat("%+.2g ", h.freqCenter - h.freqScale), m, pal::fg}}, lx, ly);
        const float bw = Px(90), bh = Px(6), by = ly + m->baseSize / 2.f - bh / 2;
        const Color mid = {0x8a, 0x90, 0xa6, 255}, blue = {0x33, 0x8c, 0xed, 255}, red = {0xeb, 0x62, 0x63, 255};
        DrawRectangleGradientH((int)lx, (int)by, (int)(bw / 2), (int)bh, blue, mid);
        DrawRectangleGradientH((int)(lx + bw / 2), (int)by, (int)(bw / 2), (int)bh, mid, red);
        DrawRun({{TextFormat(" %+.2g", h.freqCenter + h.freqScale), m, pal::fg}}, lx + bw, ly);
        extra = lineH;
    }
    // Phase 4 performance line, above the order parameters
    const std::vector<Piece> perf = {
        {TextFormat("%.0f", h.fps), m, pal::fg}, {" fps  ", m, pal::muted},
        {TextFormat(h.stepsPerFrame < 10 ? "%.2f" : "%.1f", h.stepsPerFrame), m, pal::fg},
        {" steps/frame  ", m, pal::muted},
        {h.stepMs > 0 ? TextFormat("%.2f ms", h.stepMs) : "–", m, pal::fg},
        {h.gpu ? "/step (GPU)" : "/step (CPU)", m, pal::muted},
    };
    DrawRun(perf, canvas.x + Px(16), y0 - 2 * lineH - extra);
}

float UiPx(float cssPx) { return Px(cssPx); }

// --- "Menu" dropdown over the canvas (addition, user request): the opt-in additions, off the sidebar ---
namespace {
constexpr float kMenuMargin = 16;   // CSS px from the canvas's top-left corner
constexpr float kMenuW = 280;       // dropdown width
constexpr float kMenuPad = 12;
constexpr float kMenuItemGap = 12;
bool gMenuOpen = false;
int gMenuTab = 0;                   // 0 Model, 1 View, 2 Experiment
float gMenuH = 0;                   // dropdown height measured last frame
Rectangle gMenuBlock = {0, 0, 0, 0};  // button + open dropdown: the canvas pointer ignores it (last frame)

// Checkbox + label row; clicking either toggles `on`. Returns true when toggled.
bool CheckRow(float x, float& y, const char* label, bool& on) {
    const float bs = Px(12);
    const Rectangle box = {x, y + (Px(kCtrlLabelH) - bs) / 2, bs, bs};
    const Rectangle hit = {x, y, bs + Px(6) + TextW(F.body13, label), Px(kCtrlLabelH)};
    const bool hover = CheckCollisionPointRec(GetMousePosition(), hit);
    const bool toggled = hover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    if (toggled) on = !on;
    DrawRectangleRoundedLinesEx(box, 0.25f, 4, 1, on || hover ? pal::accent : pal::muted);
    if (on) {
        const float in = Px(3);
        DrawRectangleRounded({box.x + in, box.y + in, bs - 2 * in, bs - 2 * in}, 0.25f, 4, pal::accent);
    }
    Text(F.body13, label, x + bs + Px(6), y + Px(1), on ? pal::fg : pal::muted);
    y += Px(kCtrlLabelH);
    return toggled;
}
}  // namespace

Rectangle UiMenuRect() { return gMenuBlock; }

bool UiMenuActive(const UiState& s) {
    return s.ramp.running || s.P.sp.on || s.P.v0On || s.P.omega0On || s.P.etaOn || s.P.torqueOn || s.P.dtOn || s.frameOn || gCustomRanges;
}

void UiMenu(Rectangle canvas, UiState& s, double frameOmega, bool frameOmegaValid) {
    model::Params& P = s.P;
    const char* t = gMenuOpen ? "Menu ▴" : "Menu ▾";
    const float bw = TextW(F.body12, t) + Px(24), bh = Px(kBtnH);
    const Rectangle btn = {canvas.x + Px(kMenuMargin), canvas.y + Px(kMenuMargin), bw, bh};
    DrawRectangleRec(btn, pal::panel);  // opaque under raygui's transparent button
    if (Button(btn, t, gMenuOpen || UiMenuActive(s), TEXT_ALIGN_CENTER)) {
        gMenuOpen = !gMenuOpen;
        for (BoundBox& b : gBound) b.edit = false;
    }
    bool editing = false;
    for (const BoundBox& b : gBound) editing = editing || b.edit;
    if (gMenuOpen && !editing && IsKeyPressed(KEY_ESCAPE)) gMenuOpen = false;
    gMenuBlock = btn;
    if (!gMenuOpen) return;

    // Dropdown: stays open while the canvas is used (closes with the button or Esc)
    const float pad = Px(kMenuPad), w = Px(kMenuW) - 2 * pad;
    const Rectangle drop = {btn.x, btn.y + bh + Px(4), Px(kMenuW), std::fmax(gMenuH, Px(40))};
    DrawRectangleRec(drop, pal::panel);
    DrawRectangleLinesEx(drop, 1, pal::line);
    const float x = drop.x + pad;
    float y = drop.y + pad;

    // Tabs: Model (changes the dynamics) · View · Experiment
    {
        const char* names[3] = {"Model", "View", "Experiment"};
        const float tw = (w - 2 * Px(kBtnGap)) / 3, th = Px(26);
        for (int k = 0; k < 3; k++)
            if (Button({x + k * (tw + Px(kBtnGap)), y, tw, th}, names[k], gMenuTab == k, TEXT_ALIGN_CENTER)) {
                gMenuTab = k;
                for (BoundBox& b : gBound) b.edit = false;
            }
        y += th + Px(kMenuItemGap);
    }
    if (gMenuTab == 0) {
        // Each checked item is on and shows its slider; unchecking turns it off (0 / the reference) and hides it.
        if (P.etaOn) SliderCtrl(x, y, w, "Phase noise η", P.eta, kRangeEta.mn, kRangeEta.mx, kRangeEta.step, 3, true, &P.etaOn);
        else CheckRow(x, y, "Phase noise η", P.etaOn);
        y += Px(kMenuItemGap);
        if (P.torqueOn)
            SliderCtrl(x, y, w, "Torque τ", P.torque, kRangeTorque.mn, kRangeTorque.mx, kRangeTorque.step, 2, true,
                       &P.torqueOn);
        else CheckRow(x, y, "Torque τ", P.torqueOn);
        y += Px(kMenuItemGap);
        if (P.dtOn) SliderCtrl(x, y, w, "Time step dt", P.dt, kRangeDt.mn, kRangeDt.mx, kRangeDt.step, 3, true, &P.dtOn);
        else CheckRow(x, y, "Time step dt (0.05)", P.dtOn);
        y += Px(kMenuItemGap);
        // Chiral particles: swim along the phase direction; circle radius v0/|ω|, handedness sign(ω)
        if (P.v0On) SliderCtrl(x, y, w, "Self-propulsion v0", P.v0, kRangeV0.mn, kRangeV0.mx, kRangeV0.step, 2, true, &P.v0On);
        else CheckRow(x, y, "Self-propulsion v0 (chiral)", P.v0On);
        y += Px(kMenuItemGap);
        if (P.omega0On)
            SliderCtrl(x, y, w, "Mean frequency ω0", P.omega0, kRangeOmega0.mn, kRangeOmega0.mx, kRangeOmega0.step, 2, true,
                       &P.omega0On);
        else CheckRow(x, y, "Mean frequency ω0", P.omega0On);
        y += Px(kMenuItemGap);
        // Two species: fraction of B and per-pair couplings (the J, K sliders are not used while on)
        if (CheckRow(x, y, "Two species (B = rings)", P.sp.on) && P.sp.on) {
            for (int k = 0; k < 4; k++) { P.sp.J[k] = P.J; P.sp.K[k] = P.K; }  // start from the current J, K
        }
        if (P.sp.on) {
            y += Px(kCtrlGap) * 2;
            SliderCtrl(x, y, w, "Fraction of B", P.fracB, 0.0, 1.0, 0.01, 2, true);
            y += Px(kGroupGap);
            MatrixEditor(x, y, w, "J", P.sp.J, gSpBox);
            y += Px(kCtrlGap);
            MatrixEditor(x, y, w, "K", P.sp.K, gSpBox + 4);
            y += Px(kCtrlGap);
            const float bw = Px(150);
            if (Button({x, y, bw, Px(26)}, "Set all to J, K sliders", false, TEXT_ALIGN_CENTER))
                for (int k = 0; k < 4; k++) { P.sp.J[k] = P.J; P.sp.K[k] = P.K; }
            Text(F.mono11, P.sp.NonReciprocal() ? "non-reciprocal" : "reciprocal", x + bw + Px(10),
                 y + (Px(26) - F.mono11.baseSize) / 2, P.sp.NonReciprocal() ? pal::accent : pal::muted);
            y += Px(26);
        }
    } else if (gMenuTab == 1) {
        auto choice = [&](const char* label, const char* const* names, int n, int& v) {
            Text(F.body13, label, x, y + Px(1), pal::fg);
            y += Px(kCtrlLabelH) + Px(kCtrlGap);
            const float bw = (w - (n - 1) * Px(kBtnGap)) / n, bh = Px(26);
            bool changed = false;
            for (int k = 0; k < n; k++)
                if (Button({x + k * (bw + Px(kBtnGap)), y, bw, bh}, names[k], v == k, TEXT_ALIGN_CENTER)) { v = k; changed = true; }
            y += bh + Px(kMenuItemGap);
            return changed;
        };
        const char* colorNames[3] = {"Phase θ", "Frequency ω", "Rate dθ/dt"};
        choice("Color particles by", colorNames, 3, s.colorMode);
        const char* plotNames[3] = {"θ vs φ", "dθ/dt vs ω", "r vs ω"};
        if (choice("Inset plot (V)", plotNames, 3, s.plotType)) s.phasePlot = true;
        CheckRow(x, y, "Order-parameter chart (C)", s.strip);
        y += Px(kMenuItemGap);
        // Co-rotating frame (view only): turns with the swarm's mean angular velocity Ω = L / I
        CheckRow(x, y, "Co-rotating frame", s.frameOn);
        if (s.frameOn) {
            y += Px(kCtrlGap);
            const char* o = frameOmegaValid ? TextFormat("Ω = L / I = %+.4f", frameOmega) : "Ω = L / I = –";
            Text(F.mono12, o, x + Px(18), y, pal::muted);
            y += F.mono12.baseSize;
        }
    } else {
        // Parameter ramp
        RampState& r = s.ramp;
        Text(F.mono11, "PARAMETER RAMP", x, y, pal::muted, F.mono11.baseSize * 0.08f);
        y += Px(13) + Px(kCtrlGap) * 2;
        {
            const float bw = (w - 2 * Px(kBtnGap)) / 3, bh = Px(26);
            for (int k = 0; k < 3; k++)
                if (Button({x + k * (bw + Px(kBtnGap)), y, bw, bh}, RampParamName(k), r.param == k, TEXT_ALIGN_CENTER) &&
                    !r.running) {
                    if (k != r.param) { r.from = k == 2 ? 0.0 : r.from; r.to = k == 2 ? 0.5 : r.to; }
                    r.param = k;
                }
            y += bh + Px(kBtnGap);
        }
        {
            const double lim = r.param == 2 ? model::kTorqueMax : model::kCouplingBoundMax;
            const float rowH = Px(kBtnH), labW = Px(40), toW = Px(28);
            const float boxW = (w - labW - toW) / 2;
            Text(F.body13, "from", x, y + (rowH - F.body13.baseSize) / 2, pal::fg);
            Text(F.body12, "to", x + labW + boxW + (toW - TextW(F.body12, "to")) / 2, y + (rowH - F.body12.baseSize) / 2,
                 pal::muted);
            NumberBox({x + labW, y, boxW, rowH}, gRampBox[0], r.from, -lim, lim, 2);
            NumberBox({x + labW + boxW + toW, y, boxW, rowH}, gRampBox[1], r.to, -lim, lim, 2);
            y += rowH + Px(kGroupGap);
        }
        {  // rate: typed, since useful values span 1e-4 (near-adiabatic) to 5e-2
            const float rowH = Px(kBtnH), labW = Px(40);
            Text(F.body13, "rate", x, y + (rowH - F.body13.baseSize) / 2, pal::fg);
            const float boxW = (w - labW) / 2;
            NumberBox({x + labW, y, boxW, rowH}, gRampBox[2], r.rate, model::kRampRateMin, model::kRampRateMax, 4);
            Text(F.body12, "per unit t", x + labW + boxW + Px(8), y + (rowH - F.body12.baseSize) / 2, pal::muted);
            y += rowH + Px(kGroupGap);
        }
        {
            const float bw = (w - 2 * Px(kBtnGap)) / 3, bh = Px(kBtnH);
            if (Button({x, y, bw, bh}, r.running ? "Stop" : "Run", r.running, TEXT_ALIGN_CENTER)) {
                if (r.running) r.stopReq = true; else r.startReq = true;
            }
            if (Button({x + bw + Px(kBtnGap), y, bw, bh}, "Save CSV", false, TEXT_ALIGN_CENTER)) r.saveReq = true;
            if (Button({x + 2 * (bw + Px(kBtnGap)), y, bw, bh}, "Clear", false, TEXT_ALIGN_CENTER)) r.clearReq = true;
            y += bh + Px(kCtrlGap) * 2;
        }
        {
            const char* st = r.running ? TextFormat("%s %s = %+.3f", r.leg == 0 ? "out" : "back", RampParamName(r.param), r.value)
                                       : TextFormat("%s: %+.2f → %+.2f → %+.2f, %.0f t", RampParamName(r.param), r.from, r.to,
                                                    r.from, 2 * std::fabs(r.to - r.from) / r.rate);
            Text(F.mono11, st, x, y, pal::muted);
            y += F.mono11.baseSize + Px(kCtrlGap) * 2;
        }
        CheckRow(x, y, "Show ramp plot", r.show);
        y += Px(kMenuItemGap) * 1.5f;
        DrawLineEx({x, y}, {x + w, y}, 1, pal::line);
        y += Px(kMenuItemGap);
        // Custom J / K slider bounds; off = the reference's
        if (CheckRow(x, y, "Custom J, K ranges", gCustomRanges)) {
            for (BoundBox& b : gBound) b.edit = false;
            if (!gCustomRanges) {  // back to the reference bounds: bring J, K inside them
                P.J = std::clamp(P.J, kRefRangeJ.mn, kRefRangeJ.mx);
                P.K = std::clamp(P.K, kRefRangeK.mn, kRefRangeK.mx);
            }
        }
        if (gCustomRanges) {
            y += Px(kCtrlGap) * 2;
            RangesEditor(x, y, w, P);
        }
    }
    y += pad;
    gMenuH = y - drop.y;
    gMenuBlock = {btn.x, btn.y, drop.width, drop.y + drop.height - btn.y};
}

// --- strip chart (addition, user request) ---
namespace {
// Categorical slots 1–3 of the dataviz reference palette, dark steps (validated all-pairs on dark)
constexpr Color kSeriesSp = {0x33, 0x8c, 0xed, 255};  // blue
constexpr Color kSeriesSm = {0xe7, 0x66, 0x24, 255};  // orange
constexpr Color kSeriesR = {0x00, 0xa8, 0x88, 255};   // aqua

// Polyline of one series over [t0, t1] into rect r, value range [lo, hi]. Skips samples after t1.
template <class Get>
void StripLine(const std::vector<StripSample>& v, double t0, double t1, double lo, double hi, Rectangle r,
               Color c, Get get) {
    Vector2 prev = {0, 0};
    bool have = false;
    for (const StripSample& s : v) {
        if (s.t < t0) continue;
        if (s.t > t1) break;
        const float px = r.x + (float)((s.t - t0) / (t1 - t0)) * r.width;
        const double f = std::clamp((get(s) - lo) / (hi - lo), 0.0, 1.0);
        const Vector2 p = {px, r.y + (float)(1 - f) * r.height};
        if (have) DrawLineEx(prev, p, Px(1.6f), c);
        prev = p;
        have = true;
    }
}
}  // namespace

void UiStripChart(Rectangle canvas, const std::vector<StripSample>& v, double tNow, float bottomOffset) {
    const Font& m = F.mono11;
    const float W = Px(model::kStripW), H = Px(model::kStripH), margin = Px(16);
    const Rectangle box = {canvas.x + canvas.width - margin - W, canvas.y + canvas.height - margin - H - bottomOffset, W, H};
    DrawRectangleRec(box, Fade(pal::panel, 0.92f));
    DrawRectangleLinesEx(box, 1, pal::line);
    const double t1 = std::max(tNow, model::kStripWindow), t0 = t1 - model::kStripWindow;
    const float padL = TextW(m, "-0.00") + Px(10), padR = Px(40), lh = m.baseSize;
    const StripSample* last = nullptr;
    for (const StripSample& s : v) { if (s.t > tNow) break; last = &s; }

    // Top: S+, S−, R on a fixed 0–1 axis, legend in the title row, current values as direct labels
    float y = box.y + Px(6);
    Text(m, "order parameters", box.x + Px(8), y, pal::muted);
    {
        const char* names[3] = {"S+", "S−", "R"};
        const Color cols[3] = {kSeriesSp, kSeriesSm, kSeriesR};
        float lx = box.x + box.width - Px(8);
        for (int k = 2; k >= 0; k--) {
            lx -= TextW(m, names[k]);
            Text(m, names[k], lx, y, pal::fg);
            lx -= Px(14);
            DrawLineEx({lx, y + lh / 2}, {lx + Px(10), y + lh / 2}, Px(2), cols[k]);
            lx -= Px(10);
        }
    }
    y += lh + Px(8);
    const Rectangle top = {box.x + padL, y, box.width - padL - padR, Px(110)};
    for (double g : {0.0, 0.5, 1.0}) {
        const float gy = top.y + (float)(1 - g) * top.height;
        DrawLineEx({top.x, gy}, {top.x + top.width, gy}, 1, Fade(pal::line, g == 0.0 ? 1.f : 0.6f));
        const char* lab = TextFormat("%.1f", g);
        Text(m, lab, top.x - Px(6) - TextW(m, lab), gy - lh / 2, pal::muted);
    }
    StripLine(v, t0, tNow, 0, 1, top, kSeriesR, [](const StripSample& s) { return (double)s.R; });
    StripLine(v, t0, tNow, 0, 1, top, kSeriesSm, [](const StripSample& s) { return (double)s.Sm; });
    StripLine(v, t0, tNow, 0, 1, top, kSeriesSp, [](const StripSample& s) { return (double)s.Sp; });
    if (last) {  // values at the right edge, nudged apart so they don't overlap
        struct L { float y; const char* s; };
        L ls[3] = {{(float)last->Sp, TextFormat("%.2f", last->Sp)}, {(float)last->Sm, TextFormat("%.2f", last->Sm)},
                   {(float)last->R, TextFormat("%.2f", last->R)}};
        for (L& l : ls) l.y = top.y + (1 - std::clamp(l.y, 0.f, 1.f)) * top.height - lh / 2;
        std::sort(std::begin(ls), std::end(ls), [](const L& a, const L& b) { return a.y < b.y; });
        for (int k = 1; k < 3; k++) ls[k].y = std::max(ls[k].y, ls[k - 1].y + lh);
        const float lx = top.x + top.width + Px(6);
        for (const L& l : ls) Text(m, l.s, lx, l.y, pal::fg);
    }

    // Bottom: Ω = L / I, its own symmetric axis
    y = top.y + top.height + Px(12);
    Text(m, "Ω = L / I", box.x + Px(8), y, pal::muted);
    y += lh + Px(6);
    const Rectangle bot = {top.x, y, top.width, box.y + box.height - Px(8) - lh - y};
    double om = 1e-3;
    for (const StripSample& s : v)
        if (s.t >= t0 && s.t <= tNow) om = std::max(om, (double)std::fabs(s.Om));
    om = std::pow(10.0, std::ceil(std::log10(om * 1.05)) - 1) * std::ceil(om * 1.05 / std::pow(10.0, std::ceil(std::log10(om * 1.05)) - 1));
    for (int k = -1; k <= 1; k++) {
        const float gy = bot.y + bot.height * (1 - (k + 1) / 2.f);
        DrawLineEx({bot.x, gy}, {bot.x + bot.width, gy}, 1, Fade(pal::line, k == 0 ? 1.f : 0.6f));
        const char* lab = k == 0 ? "0" : TextFormat("%+.2g", k * om);
        Text(m, lab, bot.x - Px(6) - TextW(m, lab), gy - lh / 2, pal::muted);
    }
    StripLine(v, t0, tNow, -om, om, bot, pal::fg, [](const StripSample& s) { return (double)s.Om; });
    if (last) Text(m, TextFormat("%+.3f", last->Om), bot.x + bot.width + Px(6),
                   bot.y + (float)(1 - std::clamp((last->Om + om) / (2 * om), 0.0, 1.0)) * bot.height - lh / 2, pal::fg);
    // time axis
    const char* tl = TextFormat("t %.0f", t0), *tr = TextFormat("%.0f", t1);
    Text(m, tl, bot.x, box.y + box.height - Px(6) - lh, pal::muted);
    Text(m, tr, bot.x + bot.width - TextW(m, tr), box.y + box.height - Px(6) - lh, pal::muted);
}

namespace {
// Dashed polyline: dash / gap lengths in px, carried across segments.
void DashedSeg(Vector2 a, Vector2 b, float& phase, float dash, float gap, float width, Color c) {
    const float len = std::hypot(b.x - a.x, b.y - a.y);
    float pos = 0;
    while (pos < len) {
        const float period = dash + gap;
        const float inPeriod = std::fmod(phase, period);
        const float left = (inPeriod < dash ? dash : period) - inPeriod;
        const float step = std::fmin(left, len - pos);
        if (inPeriod < dash) {
            const float t0 = pos / len, t1 = (pos + step) / len;
            DrawLineEx({a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0}, {a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1},
                       width, c);
        }
        pos += step;
        phase += step;
    }
}
}  // namespace

float UiRampPlot(Rectangle canvas, const std::vector<RampSample>& log, const RampState& r) {
    if (!r.show || log.empty()) return 0;
    const Font& m = F.mono11;
    const float W = Px(model::kRampPlotW), H = Px(model::kRampPlotH), margin = Px(16), lh = m.baseSize;
    const Rectangle box = {canvas.x + canvas.width - margin - W, canvas.y + canvas.height - margin - H, W, H};
    DrawRectangleRec(box, Fade(pal::panel, 0.92f));
    DrawRectangleLinesEx(box, 1, pal::line);
    const char* pn = RampParamName(r.param);
    float y = box.y + Px(6);
    Text(m, TextFormat("ramp: order parameters vs %s", pn), box.x + Px(8), y, pal::muted);
    {  // legend: colors = series, solid = out, dashed = back
        const char* names[3] = {"S+", "S−", "R"};
        const Color cols[3] = {kSeriesSp, kSeriesSm, kSeriesR};
        float lx = box.x + box.width - Px(8);
        for (int k = 2; k >= 0; k--) {
            lx -= TextW(m, names[k]);
            Text(m, names[k], lx, y, pal::fg);
            lx -= Px(14);
            DrawLineEx({lx, y + lh / 2}, {lx + Px(10), y + lh / 2}, Px(2), cols[k]);
            lx -= Px(10);
        }
    }
    y += lh + Px(4);
    {
        const float lx = box.x + Px(8);
        DrawLineEx({lx, y + lh / 2}, {lx + Px(18), y + lh / 2}, Px(1.6f), pal::fg);
        Text(m, TextFormat("out (%+.2f → %+.2f)", r.from, r.to), lx + Px(22), y, pal::muted);
        const float lx2 = box.x + box.width / 2 + Px(10);
        float ph = 0;
        DashedSeg({lx2, y + lh / 2}, {lx2 + Px(18), y + lh / 2}, ph, Px(4), Px(3), Px(1.6f), pal::fg);
        Text(m, "back", lx2 + Px(22), y, pal::muted);
    }
    y += lh + Px(8);
    const float padL = TextW(m, "0.0") + Px(12), padR = Px(12), padB = lh + Px(10);
    const Rectangle pr = {box.x + padL, y, box.width - padL - padR, box.y + box.height - padB - y};
    for (double g : {0.0, 0.5, 1.0}) {
        const float gy = pr.y + (float)(1 - g) * pr.height;
        DrawLineEx({pr.x, gy}, {pr.x + pr.width, gy}, 1, Fade(pal::line, g == 0.0 ? 1.f : 0.6f));
        const char* lab = TextFormat("%.1f", g);
        Text(m, lab, pr.x - Px(6) - TextW(m, lab), gy - lh / 2, pal::muted);
    }
    const double lo = std::min(r.from, r.to), hi = std::max(r.from, r.to);
    const double span = std::max(hi - lo, 1e-9);
    for (int k = 0; k <= 4; k++) {  // parameter ticks
        const double v = lo + span * k / 4;
        const float gx = pr.x + pr.width * k / 4.f;
        DrawLineEx({gx, pr.y + pr.height}, {gx, pr.y + pr.height + Px(3)}, 1, pal::line);
        const char* lab = TextFormat("%+.2f", v);
        const float tw = TextW(m, lab);
        Text(m, lab, std::clamp(gx - tw / 2, box.x + Px(4), box.x + box.width - Px(4) - tw), pr.y + pr.height + Px(5),
             pal::muted);
    }
    auto map = [&](double v, double f) {
        return Vector2{pr.x + (float)((v - lo) / span) * pr.width, pr.y + (float)(1 - std::clamp(f, 0.0, 1.0)) * pr.height};
    };
    const Color cols[3] = {kSeriesR, kSeriesSm, kSeriesSp};  // R first so S± draw on top
    for (int series = 0; series < 3; series++) {
        float ph = 0;
        for (size_t i = 1; i < log.size(); i++) {
            const RampSample& a = log[i - 1];
            const RampSample& b = log[i];
            auto get = [series](const RampSample& s) { return series == 0 ? s.R : series == 1 ? s.Sm : s.Sp; };
            const Vector2 pa = map(a.value, get(a)), pb = map(b.value, get(b));
            if (b.leg == 0) DrawLineEx(pa, pb, Px(1.6f), cols[series]);
            else DashedSeg(pa, pb, ph, Px(4), Px(3), Px(1.6f), cols[series]);
        }
    }
    if (r.running) {  // current value marker
        const float gx = map(r.value, 0).x;
        DrawLineEx({gx, pr.y}, {gx, pr.y + pr.height}, 1, Fade(pal::fg, 0.35f));
    }
    return H + margin;
}

Rectangle UiPhasePlotFrame(Rectangle canvas, int type, double center, double scale, double rMax) {
    const Font& m = F.mono11;
    const float size = Px(model::kPhasePlotPx), margin = Px(model::kPhasePlotMargin);
    const Rectangle box = {canvas.x + canvas.width - margin - size, canvas.y + margin, size, size};
    DrawRectangleRec(box, Fade(pal::panel, 0.92f));
    DrawRectangleLinesEx(box, 1, pal::line);
    // Tick labels: (φ, θ) uses 0 / π / 2π on both axes; frequency axes center ± scale; radius 0..rMax
    char xt[3][16], yt[3][16];
    const char* title;
    const char *xn, *yn;
    if (type == 0) {
        for (int k = 0; k < 3; k++) { std::snprintf(xt[k], 16, "%s", k == 0 ? "0" : k == 1 ? "π" : "2π"); std::memcpy(yt[k], xt[k], 16); }
        title = "θ vs φ (angle about COM)"; xn = "φ"; yn = "θ";
    } else {
        for (int k = 0; k < 3; k++) std::snprintf(xt[k], 16, "%+.2g", center + (k - 1) * scale);
        if (type == 1) {
            for (int k = 0; k < 3; k++) std::snprintf(yt[k], 16, "%+.2g", center + (k - 1) * scale);
            title = "dθ/dt (smoothed) vs ω: locking"; xn = "ω"; yn = "θ'";
        } else {
            for (int k = 0; k < 3; k++) std::snprintf(yt[k], 16, "%.2g", rMax * k / 2);
            title = "|x − COM| vs ω"; xn = "ω"; yn = "r";
        }
    }
    float yw = 0;
    for (auto& t : yt) yw = std::fmax(yw, TextW(m, t));
    // plot area, leaving room for the tick labels on the left and bottom and a title on top
    const float padL = yw + Px(10), padB = m.baseSize + Px(10), padT = m.baseSize + Px(10), padR = Px(14);
    const Rectangle r = {box.x + padL, box.y + padT, box.width - padL - padR, box.height - padT - padB};
    DrawRectangleLinesEx(r, 1, pal::line);
    DrawLineEx({r.x + r.width / 2, r.y}, {r.x + r.width / 2, r.y + r.height}, 1, Fade(pal::line, 0.6f));
    DrawLineEx({r.x, r.y + r.height / 2}, {r.x + r.width, r.y + r.height / 2}, 1, Fade(pal::line, 0.6f));
    if (type == 1)  // θ̇ = ω: where unlocked (free-running) particles sit
        DrawLineEx({r.x, r.y + r.height}, {r.x + r.width, r.y}, 1, Fade(pal::muted, 0.5f));
    Text(m, title, box.x + Px(8), box.y + Px(5), pal::muted);
    for (int k = 0; k < 3; k++) {
        const float fx = r.x + r.width * k / 2.f, fy = r.y + r.height * (1 - k / 2.f);
        const float xw = TextW(m, xt[k]);
        Text(m, xt[k], std::clamp(fx - xw / 2, box.x + Px(2), box.x + box.width - Px(2) - xw), r.y + r.height + Px(3),
             pal::muted);
        Text(m, yt[k], r.x - Px(4) - TextW(m, yt[k]), fy - m.baseSize / 2.f, pal::muted);
    }
    Text(m, xn, r.x + r.width * 0.75f - TextW(m, xn) / 2, r.y + r.height + Px(3), pal::fg);
    Text(m, yn, r.x - Px(4) - TextW(m, yn), r.y + r.height * 0.75f - m.baseSize / 2.f, pal::fg);
    return r;
}
