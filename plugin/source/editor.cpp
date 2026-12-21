// Signal Buckle - record-style editor. Everything is drawn in code (vector shapes); the only
// images are the generated label and backdrop textures in plugin/resources (see THIRD_PARTY.md).
#include "editor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <typeinfo>
#include <string>

#include "ids.h"
#include "pluginterfaces/base/keycodes.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "public.sdk/source/vst/vsteditcontroller.h"
#include "sb/params.h"
#include "sb/presets.h"
#include "sb/state.h"
#include "sb/motion.h"
#include "vstgui/lib/cbitmap.h"
#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cgradient.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/cgraphicstransform.h"
#include "vstgui/lib/coffscreencontext.h"
#include "vstgui/lib/controls/ccontrol.h"
#include "vstgui/lib/controls/coptionmenu.h"
#include "vstgui/lib/cvstguitimer.h"
#include "vstgui/lib/events.h"
#if SMTG_OS_LINUX
#include "public.sdk/source/vst/vstgui_linux_runloop_support.h"
#include "vstgui/lib/platform/linux/linuxfactory.h"
#include "vstgui/lib/platform/platform_x11.h"
#include "vstgui/lib/platform/platformfactory.h"
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace VSTGUI;

namespace SignalBuckle {
namespace ui {

// ---- palette and type -------------------------------------------------------------------------
const CColor kBg(28, 26, 24);
const CColor kCream(237, 227, 208);
const CColor kDim(156, 146, 131);
const CColor kFaint(237, 227, 208, 38);
const CColor kRust(201, 80, 42);
const CColor kRustDim(201, 80, 42, 90);
const CColor kVinyl(16, 15, 14);
const CColor kKnobBody(44, 41, 37);

SharedPointer<CFontDesc> font(double size, int32_t style = 0) { return makeOwned<CFontDesc>("Sans", size, style); }

// caps labels with letter spacing (pango has no tracking control through VSTGUI)
void drawSpaced(CDrawContext* ctx, const std::string& s, CPoint at, double spacing, bool center = false) {
    double total = 0;
    for (char ch : s) total += ctx->getStringWidth(std::string(1, ch).c_str()) + spacing;
    if (center) at.x -= (total - spacing) / 2;
    for (char ch : s) {
        const std::string c(1, ch);
        ctx->drawString(c.c_str(), at);
        at.x += ctx->getStringWidth(c.c_str()) + spacing;
    }
}

double clamp01(double v) { return std::min(1.0, std::max(0.0, v)); }

// ---- shared behaviour of every parameter control ----------------------------------------------
// Mouse: drag (Shift = fine), wheel, double click = default. Keyboard (when focused, Tab moves):
// arrows = small step, Shift+arrows = fine, PageUp/PageDown = large step, Home/End = min/max,
// Delete/Backspace = default. Stepped parameters (Shape, Seed) move one step at a time.
class ParamControl : public CControl {
public:
    ParamControl(const CRect& r, Editor* ed, int32_t tag, std::string label)
        : CControl(r, ed, tag), ed_(ed), label_(std::move(label)) {
        const auto* p = sb::findParam(ParamID(tag));
        steps_ = p ? p->steps : 0;
        if (p) setDefaultValue(float(sb::toNormalized(*p, p->def)));
        setWantsFocus(true);
    }

    void edit(double v) {
        if (steps_ > 0) v = std::round(clamp01(v) * steps_) / steps_;
        beginEdit();
        setValueNormalized(float(clamp01(v)));
        valueChanged();
        endEdit();
        invalid();
    }

    double smallStep(bool fine) const { return steps_ > 0 ? 1.0 / steps_ : (fine ? 0.001 : 0.01); }
    double bigStep() const { return steps_ > 0 ? std::max(1.0, steps_ / 10.0) / steps_ : 0.1; }

    void onKeyboardEvent(KeyboardEvent& e) override {
        if (e.type != EventType::KeyDown) return;
        const bool fine = e.modifiers.has(ModifierKey::Shift);
        const double v = getValueNormalized();
        switch (e.virt) {
            case VirtualKey::Up: case VirtualKey::Right: edit(v + smallStep(fine)); break;
            case VirtualKey::Down: case VirtualKey::Left: edit(v - smallStep(fine)); break;
            case VirtualKey::PageUp: edit(v + bigStep()); break;
            case VirtualKey::PageDown: edit(v - bigStep()); break;
            case VirtualKey::Home: edit(0); break;
            case VirtualKey::End: edit(1); break;
            case VirtualKey::Delete: case VirtualKey::Back: edit(getDefaultValue()); break;
            default: return;
        }
        e.consumed = true;
    }

    void onMouseWheelEvent(MouseWheelEvent& e) override {
        const double d = e.deltaY != 0 ? e.deltaY : -e.deltaX;
        if (d == 0) return;
        edit(getValueNormalized() + (d > 0 ? 1 : -1) * smallStep(e.modifiers.has(ModifierKey::Shift)));
        e.consumed = true;
    }

    std::string text() const { return ed_->valueText(ParamID(getTag()), getValueNormalized()); }

protected:
    Editor* ed_;
    std::string label_;
    int steps_ = 0;
    // drag state
    CPoint start_;
    double startValue_ = 0;
    bool dragging_ = false;
};

// ---- big knob: label above, value with units below ---------------------------------------------
class Knob : public ParamControl {
public:
    using ParamControl::ParamControl;
    CLASS_METHODS(Knob, ParamControl)

    void draw(CDrawContext* ctx) override {
        ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
        const CRect r = getViewSize();
        const CPoint c(r.getCenter().x, r.top + 60);
        const double rad = 30, v = getValueNormalized();

        ctx->setFont(font(11, kBoldFace));
        ctx->setFontColor(kDim);
        drawSpaced(ctx, label_, CPoint(c.x, r.top + 13), 1.6, true);

        auto arc = [&](double from, double to, const CColor& col, double w) {
            auto path = VSTGUI::owned(ctx->createGraphicsPath());
            if (!path) return;
            path->addArc(CRect(c.x - rad, c.y - rad, c.x + rad, c.y + rad), from, to, true);
            ctx->setFrameColor(col);
            ctx->setLineWidth(w);
            ctx->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
            ctx->drawGraphicsPath(path, CDrawContext::kPathStroked);
        };
        arc(135, 405, kFaint, 4);
        if (v > 0.002) arc(135, 135 + 270 * v, kRust, 4);

        ctx->setFillColor(kKnobBody);
        ctx->drawEllipse(CRect(c.x - 22, c.y - 22, c.x + 22, c.y + 22), kDrawFilled);
        ctx->setFrameColor(CColor(255, 255, 255, 22));
        ctx->setLineWidth(1);
        ctx->drawEllipse(CRect(c.x - 22, c.y - 22, c.x + 22, c.y + 22), kDrawStroked);
        const double a = (135 + 270 * v) * M_PI / 180.0;
        ctx->setFrameColor(kCream);
        ctx->setLineWidth(2.5);
        ctx->drawLine(CPoint(c.x + 8 * std::cos(a), c.y + 8 * std::sin(a)),
                      CPoint(c.x + 19 * std::cos(a), c.y + 19 * std::sin(a)));

        ctx->setFont(font(13));
        ctx->setFontColor(kCream);
        ctx->drawString(text().c_str(), CRect(r.left, r.top + 98, r.right, r.top + 118), kCenterText);
        setDirty(false);
    }

    bool getFocusPath(CGraphicsPath& path) override {
        const CRect r = getViewSize();
        const CPoint c(r.getCenter().x, r.top + 60);
        // the frame fills this path even-odd: two contours make a ring
        path.addEllipse(CRect(c.x - 38, c.y - 38, c.x + 38, c.y + 38));
        path.addEllipse(CRect(c.x - 36, c.y - 36, c.x + 36, c.y + 36));
        return true;
    }

    void onMouseDownEvent(MouseDownEvent& e) override {
        if (!e.buttonState.isLeft()) return;
        if (e.clickCount == 2) {
            edit(getDefaultValue());
        } else {
            start_ = e.mousePosition;
            startValue_ = getValueNormalized();
            dragging_ = true;
            beginEdit();
        }
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override {
        if (!dragging_) return;
        const double k = e.modifiers.has(ModifierKey::Shift) ? 0.0005 : 0.005;  // 200 px = full range
        double v = clamp01(startValue_ + (start_.y - e.mousePosition.y) * k);
        if (steps_ > 0) v = std::round(v * steps_) / steps_;
        if (std::abs(v - getValueNormalized()) > 1e-7) {
            setValueNormalized(float(v));
            valueChanged();
            invalid();
        }
        e.consumed = true;
    }
    void onMouseUpEvent(MouseUpEvent& e) override {
        if (dragging_) endEdit();
        dragging_ = false;
        e.consumed = true;
    }
    void onMouseCancelEvent(MouseCancelEvent& e) override {
        if (dragging_) endEdit();
        dragging_ = false;
        e.consumed = true;
    }
};

// ---- advanced row: label, bar, value ----------------------------------------------------------
class Slider : public ParamControl {
public:
    using ParamControl::ParamControl;
    CLASS_METHODS(Slider, ParamControl)
    static constexpr double kLabelW = 84, kBarW = 64;

    CRect bar() const {
        const CRect r = getViewSize();
        return CRect(r.left + kLabelW, r.top + 11, r.left + kLabelW + kBarW, r.top + 17);
    }

    void draw(CDrawContext* ctx) override {
        ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
        const CRect r = getViewSize();
        const CRect b = bar();
        const double v = getValueNormalized();
        ctx->setFont(font(11.5));
        ctx->setFontColor(kDim);
        ctx->drawString(label_.c_str(), CRect(r.left, r.top, r.left + kLabelW - 6, r.bottom), kLeftText);

        auto rr = VSTGUI::owned(ctx->createGraphicsPath());
        if (rr) {
            rr->addRoundRect(b, 3);
            ctx->setFillColor(kFaint);
            ctx->drawGraphicsPath(rr, CDrawContext::kPathFilled);
        }
        const auto* p = sb::findParam(ParamID(getTag()));
        // bipolar parameters (Bend, Trim) fill from their neutral point
        const double zero = p && p->min < 0 ? sb::toNormalized(*p, 0.0) : 0.0;
        CRect f(b.left + b.getWidth() * std::min(zero, v), b.top, b.left + b.getWidth() * std::max(zero, v), b.bottom);
        if (f.getWidth() > 0.5) {
            auto fp = VSTGUI::owned(ctx->createGraphicsPath());
            if (fp) {
                fp->addRoundRect(f, 3);
                ctx->setFillColor(kRust);
                ctx->drawGraphicsPath(fp, CDrawContext::kPathFilled);
            }
        }
        ctx->setFillColor(kCream);
        const double x = b.left + b.getWidth() * v;
        ctx->drawEllipse(CRect(x - 4.5, b.getCenter().y - 4.5, x + 4.5, b.getCenter().y + 4.5), kDrawFilled);

        ctx->setFont(font(11.5));
        ctx->setFontColor(kCream);
        ctx->drawString(text().c_str(), CRect(b.right + 8, r.top, r.right, r.bottom), kLeftText);
        setDirty(false);
    }

    void onMouseDownEvent(MouseDownEvent& e) override {
        if (!e.buttonState.isLeft()) return;
        if (e.clickCount == 2) {
            edit(getDefaultValue());
            e.consumed = true;
            return;
        }
        start_ = e.mousePosition;
        startValue_ = getValueNormalized();
        dragging_ = true;
        beginEdit();
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override {
        if (!dragging_) return;
        const double k = e.modifiers.has(ModifierKey::Shift) ? 0.1 : 1.0;
        double v = clamp01(startValue_ + (e.mousePosition.x - start_.x) / kBarW * k);
        if (steps_ > 0) v = std::round(v * steps_) / steps_;
        if (std::abs(v - getValueNormalized()) > 1e-7) {
            setValueNormalized(float(v));
            valueChanged();
            invalid();
        }
        e.consumed = true;
    }
    void onMouseUpEvent(MouseUpEvent& e) override {
        if (dragging_) endEdit();
        dragging_ = false;
        e.consumed = true;
    }
    void onMouseCancelEvent(MouseCancelEvent& e) override {
        if (dragging_) endEdit();
        dragging_ = false;
        e.consumed = true;
    }
};

// ---- buttons: Trigger is momentary (press = 1, release = 0: the rising edge fires one event),
// Hold and Bypass toggle. Space / Return work like a click when the button has focus.
class Button : public ParamControl {
public:
    Button(const CRect& r, Editor* ed, int32_t tag, std::string label, bool momentary)
        : ParamControl(r, ed, tag, std::move(label)), momentary_(momentary) {}
    CLASS_METHODS(Button, ParamControl)

    void draw(CDrawContext* ctx) override {
        ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
        const CRect r = getViewSize();
        const bool on = getValueNormalized() >= 0.5;
        auto path = VSTGUI::owned(ctx->createGraphicsPath());
        if (path) {
            CRect b = r;
            b.inset(4, 4);  // margin inside the view for the focus ring (focus drawing is clipped to the view)
            path->addRoundRect(b, 7);
            ctx->setFillColor(on ? kRust : CColor(255, 255, 255, 10));
            ctx->drawGraphicsPath(path, CDrawContext::kPathFilled);
            ctx->setFrameColor(on ? kRust : CColor(237, 227, 208, 70));
            ctx->setLineWidth(1.2);
            ctx->drawGraphicsPath(path, CDrawContext::kPathStroked);
        }
        ctx->setFont(font(12.5, kBoldFace));
        ctx->setFontColor(on ? kCream : kCream);
        drawSpaced(ctx, label_, CPoint(r.getCenter().x, r.getCenter().y + 4.5), 2.0, true);
        setDirty(false);
    }

    bool getFocusPath(CGraphicsPath& path) override {
        CRect b = getViewSize();
        b.inset(0.5, 0.5);
        path.addRoundRect(b, 10);  // filled even-odd by the frame: outer and inner contour = ring
        b.inset(2, 2);
        path.addRoundRect(b, 8);
        return true;
    }

    void press() {
        if (momentary_) {
            if (held_) return;
            held_ = true;
            beginEdit();
            setValueNormalized(1.f);
            valueChanged();
        } else {
            beginEdit();
            setValueNormalized(getValueNormalized() >= 0.5 ? 0.f : 1.f);
            valueChanged();
            endEdit();
        }
        invalid();
    }
    void release() {
        if (!momentary_ || !held_) return;
        held_ = false;
        setValueNormalized(0.f);
        valueChanged();
        endEdit();
        invalid();
    }

    void onMouseDownEvent(MouseDownEvent& e) override {
        if (!e.buttonState.isLeft()) return;
        press();
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override { e.consumed = true; }
    void onMouseUpEvent(MouseUpEvent& e) override {
        release();
        e.consumed = true;
    }
    void onMouseCancelEvent(MouseCancelEvent& e) override {
        release();
        e.consumed = true;
    }
    void onKeyboardEvent(KeyboardEvent& e) override {
        if (e.virt != VirtualKey::Space && e.virt != VirtualKey::Return && e.virt != VirtualKey::Enter) return;
        if (e.type == EventType::KeyDown && !e.isRepeat) press();
        else if (e.type == EventType::KeyUp) release();
        e.consumed = true;
    }
    void looseFocus() override {
        release();  // never leave Trigger stuck on
        ParamControl::looseFocus();
    }
    void onMouseWheelEvent(MouseWheelEvent&) override {}

private:
    bool momentary_;
    bool held_ = false;
};

// ---- preset list -------------------------------------------------------------------------------
class PresetMenu : public COptionMenu {
public:
    PresetMenu(const CRect& r, IControlListener* l, int32_t tag) : COptionMenu(r, l, tag) {
        for (int i = 0; i < sb::kNumPresets; ++i) addEntry(sb::kPresets[i].name);
        setWantsFocus(true);
    }
    void setTitle(const std::string& t) {
        if (t != title_) {
            title_ = t;
            invalid();
        }
    }
    void draw(CDrawContext* ctx) override {
        ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
        const CRect r = getViewSize();
        auto path = VSTGUI::owned(ctx->createGraphicsPath());
        if (path) {
            CRect b = r;
            b.inset(0.5, 0.5);
            path->addRoundRect(b, 6);
            ctx->setFillColor(CColor(255, 255, 255, 10));
            ctx->drawGraphicsPath(path, CDrawContext::kPathFilled);
            ctx->setFrameColor(CColor(237, 227, 208, 70));
            ctx->setLineWidth(1);
            ctx->drawGraphicsPath(path, CDrawContext::kPathStroked);
        }
        ctx->setFont(font(10, kBoldFace));
        ctx->setFontColor(kDim);
        drawSpaced(ctx, "PRESET", CPoint(r.left + 12, r.getCenter().y + 4), 1.4);
        ctx->setFont(font(13));
        ctx->setFontColor(kCream);
        ctx->drawString(title_.c_str(), CRect(r.left + 74, r.top, r.right - 26, r.bottom), kLeftText);
        // down arrow
        auto tri = VSTGUI::owned(ctx->createGraphicsPath());
        if (tri) {
            const CPoint c(r.right - 16, r.getCenter().y + 1);
            tri->beginSubpath(c.x - 5, c.y - 3);
            tri->addLine(c.x + 5, c.y - 3);
            tri->addLine(c.x, c.y + 3);
            tri->closeSubpath();
            ctx->setFillColor(kDim);
            ctx->drawGraphicsPath(tri, CDrawContext::kPathFilled);
        }
        setDirty(false);
    }

private:
    std::string title_ = "Custom";
};

// ---- Dry / Effect / Hold / Return -------------------------------------------------------------
class StateStrip : public CView {
public:
    explicit StateStrip(const CRect& r) : CView(r) { setMouseEnabled(false); }
    void setState(int s) {
        if (s != state_) {
            state_ = s;
            invalid();
        }
    }
    void draw(CDrawContext* ctx) override {
        ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
        static const char* names[] = {"DRY", "EFFECT", "HOLD", "RETURN"};
        const CRect r = getViewSize();
        const double gap = 8, w = (r.getWidth() - 3 * gap) / 4;
        for (int i = 0; i < 4; ++i) {
            CRect b(r.left + i * (w + gap), r.top, r.left + i * (w + gap) + w, r.bottom);
            b.inset(0.5, 0.5);
            const bool on = i == state_;
            auto path = VSTGUI::owned(ctx->createGraphicsPath());
            if (path) {
                path->addRoundRect(b, b.getHeight() / 2);
                if (on) {
                    ctx->setFillColor(i == 0 ? CColor(237, 227, 208, 40) : kRust);
                    ctx->drawGraphicsPath(path, CDrawContext::kPathFilled);
                }
                ctx->setFrameColor(on ? (i == 0 ? kDim : kRust) : CColor(237, 227, 208, 45));
                ctx->setLineWidth(1);
                ctx->drawGraphicsPath(path, CDrawContext::kPathStroked);
            }
            ctx->setFont(font(11, kBoldFace));
            ctx->setFontColor(on ? kCream : CColor(237, 227, 208, 90));
            drawSpaced(ctx, names[i], CPoint(b.getCenter().x, b.getCenter().y + 4), 1.6, true);
        }
        setDirty(false);
    }

private:
    int state_ = 0;
};

// ---- the record --------------------------------------------------------------------------------
// The label turns while the host plays, a little faster or slower with the current pitch offset.
// The tonearm rests beside the record when dry, drops to the outer groove when an event starts,
// travels inward with the event's progress, stays at the end state in Hold and goes back during
// Return. It trembles slightly with the current pitch modulation. It is display only.
class RecordView : public CView {
public:
    static constexpr double kR = 160;  // record radius

    explicit RecordView(const CRect& r) : CView(r) {
        setMouseEnabled(false);
        label_ = makeOwned<CBitmap>(CResourceDescription("label.png"));
    }

    // dt in seconds; progress 0..1; state 0 Dry, 1 Effect, 2 Hold, 3 Return
    void update(double dt, double progress, int state, double cents, bool playing) {
        dt = std::min(dt, 0.1);
        const double rpm = 33.333 * (1.0 + cents * 0.01);  // exaggerated so a wobble is visible
        if (playing) angle_ = std::fmod(angle_ + dt * rpm * 6.0, 360.0);
        const double target = state == 0 ? -0.18 : progress;  // < 0: resting beside the record
        arm_ += (target - arm_) * (1.0 - std::exp(-dt / 0.07));
        const double jitter = state == 0 ? 0.0 : cents * 0.05;  // degrees of tremble per cent of pitch offset
        const bool changed = playing || std::abs(target - arm_) > 1e-4 || jitter != jitter_ ||
                             progress != progress_ || state != state_;
        jitter_ = jitter;
        progress_ = progress;
        state_ = state;
        if (changed) invalid();
    }

    void draw(CDrawContext* ctx) override {
        ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
        const CRect r = getViewSize();
        const CPoint c(r.left + 170, r.top + 170);
        drawDisc(ctx, c);
        drawLabel(ctx, c);
        drawProgress(ctx, c);
        drawArm(ctx, c);
        setDirty(false);
    }

private:
    void drawDisc(CDrawContext* ctx, const CPoint& c) {
        // static part (shadow, vinyl, grooves, sheen) cached in an offscreen bitmap
        const double sf = ctx->getScaleFactor();
        if (!disc_ || discScale_ != sf) {
            discScale_ = sf;
            disc_ = nullptr;
            if (auto off = COffscreenContext::create(CPoint(2 * kR + 24, 2 * kR + 24), sf)) {
                off->beginDraw();
                paintDisc(off, CPoint(kR + 12, kR + 12));
                off->endDraw();
                disc_ = off->getBitmap();
            }
        }
        if (disc_) ctx->drawBitmap(disc_, CRect(c.x - kR - 12, c.y - kR - 12, c.x + kR + 12, c.y + kR + 12));
        else paintDisc(ctx, c);
    }

    static void paintDisc(CDrawContext* ctx, const CPoint& c) {
        ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
        const double R = kR;
        ctx->setFillColor(CColor(0, 0, 0, 70));
        ctx->drawEllipse(CRect(c.x - R - 3, c.y - R + 3, c.x + R + 3, c.y + R + 9), kDrawFilled);
        ctx->setFillColor(kVinyl);
        ctx->drawEllipse(CRect(c.x - R, c.y - R, c.x + R, c.y + R), kDrawFilled);
        // grooves: fine rings with slightly uneven brightness, a track gap and the run-out area
        uint32_t seed = 12345;
        auto rnd = [&seed] { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / double(1u << 24); };
        ctx->setLineWidth(0.7);
        for (double rr = 0.43 * R; rr < 0.985 * R; rr += 2.1) {
            const bool gap = std::abs(rr - 0.71 * R) < 2.2 || std::abs(rr - 0.86 * R) < 2.2;
            ctx->setFrameColor(CColor(255, 255, 255, uint8_t(gap ? 4 : 9 + 9 * rnd())));
            ctx->drawEllipse(CRect(c.x - rr, c.y - rr, c.x + rr, c.y + rr), kDrawStroked);
        }
        ctx->setFrameColor(CColor(255, 255, 255, 30));
        ctx->setLineWidth(1.2);
        ctx->drawEllipse(CRect(c.x - R + 0.6, c.y - R + 0.6, c.x + R - 0.6, c.y + R - 0.6), kDrawStroked);
        // fixed light reflection: two soft wedges
        auto g = VSTGUI::owned(CGradient::create({{0.0, CColor(255, 255, 255, 0)}, {0.45, CColor(255, 255, 255, 3)},
                                                  {0.75, CColor(255, 255, 255, 4)}, {1.0, CColor(255, 255, 255, 0)}}));
        for (double mid : {218.0, 38.0})
            for (double half : {24.0, 17.0, 11.0, 6.0}) {  // stacked: soft edges, brightest in the middle
                auto w = VSTGUI::owned(ctx->createGraphicsPath());
                if (!w || !g) continue;
                w->beginSubpath(c);
                w->addArc(CRect(c.x - R, c.y - R, c.x + R, c.y + R), mid - half, mid + half, true);
                w->closeSubpath();
                ctx->fillRadialGradient(w, *g, c, R);
            }
    }

    void drawLabel(CDrawContext* ctx, const CPoint& c) {
        const double d = 130;
        if (label_ && label_->getPlatformBitmap()) {
            const CPoint sz = label_->getSize();
            CGraphicsTransform t;
            t.translate(-sz.x / 2, -sz.y / 2).scale(d / sz.x, d / sz.y).rotate(angle_).translate(c.x, c.y);
            CDrawContext::Transform tr(*ctx, t);
            ctx->setBitmapInterpolationQuality(BitmapInterpolationQuality::kHigh);
            ctx->drawBitmap(label_, CRect(0, 0, sz.x, sz.y));
        } else {  // resources missing: plain vector label
            ctx->setFillColor(CColor(236, 223, 200));
            ctx->drawEllipse(CRect(c.x - d / 2, c.y - d / 2, c.x + d / 2, c.y + d / 2), kDrawFilled);
            ctx->setFrameColor(kRust);
            ctx->setLineWidth(6);
            ctx->drawEllipse(CRect(c.x - d / 2 + 3, c.y - d / 2 + 3, c.x + d / 2 - 3, c.y + d / 2 - 3), kDrawStroked);
        }
        // spindle
        ctx->setFillColor(CColor(120, 116, 110));
        ctx->drawEllipse(CRect(c.x - 4.5, c.y - 4.5, c.x + 4.5, c.y + 4.5), kDrawFilled);
        ctx->setFillColor(CColor(205, 200, 190));
        ctx->drawEllipse(CRect(c.x - 2.2, c.y - 3, c.x + 1.2, c.y + 0.4), kDrawFilled);
    }

    void drawProgress(CDrawContext* ctx, const CPoint& c) {
        if (state_ == 0) return;
        const double R = kR + 7;
        auto path = VSTGUI::owned(ctx->createGraphicsPath());
        if (!path) return;
        ctx->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
        path->addArc(CRect(c.x - R, c.y - R, c.x + R, c.y + R), -90, 270, true);
        ctx->setFrameColor(CColor(201, 80, 42, 50));
        ctx->setLineWidth(2.5);
        ctx->drawGraphicsPath(path, CDrawContext::kPathStroked);
        const double p = clamp01(progress_);
        if (p > 0.002) {
            auto pp = VSTGUI::owned(ctx->createGraphicsPath());
            if (!pp) return;
            pp->addArc(CRect(c.x - R, c.y - R, c.x + R, c.y + R), -90, -90 + 360 * p, true);
            ctx->setFrameColor(kRust);
            ctx->drawGraphicsPath(pp, CDrawContext::kPathStroked);
        }
    }

    void drawArm(CDrawContext* ctx, const CPoint& c) {
        const CPoint P(c.x + 172, c.y - 118);  // pivot
        const double L = 190;
        // stylus radius: outer groove at progress 0, inner groove at 1, beside the record below 0
        const double r = 0.95 * kR - arm_ * (0.95 - 0.50) * kR;
        const double dx = c.x - P.x, dy = c.y - P.y, d = std::sqrt(dx * dx + dy * dy);
        const double cosT = std::clamp((d * d + L * L - r * r) / (2 * d * L), -1.0, 1.0);
        const double a = -std::acos(cosT) + jitter_ * M_PI / 180.0;
        const double ux = dx / d, uy = dy / d;
        const double sx = ux * std::cos(a) - uy * std::sin(a), sy = ux * std::sin(a) + uy * std::cos(a);
        const CPoint S(P.x + L * sx, P.y + L * sy);
        const CPoint B(P.x - 30 * sx, P.y - 30 * sy);  // counterweight side
        const CPoint H(P.x + (L - 26) * sx, P.y + (L - 26) * sy);

        ctx->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
        // shadow
        ctx->setFrameColor(CColor(0, 0, 0, 90));
        ctx->setLineWidth(6);
        ctx->drawLine(CPoint(B.x + 3, B.y + 5), CPoint(H.x + 3, H.y + 5));
        // base
        ctx->setFillColor(CColor(52, 49, 45));
        ctx->drawEllipse(CRect(P.x - 17, P.y - 17, P.x + 17, P.y + 17), kDrawFilled);
        ctx->setFrameColor(CColor(255, 255, 255, 30));
        ctx->setLineWidth(1);
        ctx->drawEllipse(CRect(P.x - 17, P.y - 17, P.x + 17, P.y + 17), kDrawStroked);
        // tube and counterweight
        ctx->setFrameColor(CColor(196, 190, 178));
        ctx->setLineWidth(4);
        ctx->drawLine(B, H);
        ctx->setFillColor(CColor(84, 80, 74));
        ctx->drawEllipse(CRect(B.x - 9, B.y - 9, B.x + 9, B.y + 9), kDrawFilled);
        ctx->setFillColor(CColor(150, 145, 136));
        ctx->drawEllipse(CRect(P.x - 6, P.y - 6, P.x + 6, P.y + 6), kDrawFilled);
        // headshell: a short wide segment ending at the stylus
        ctx->setFrameColor(CColor(222, 216, 204));
        ctx->setLineWidth(9);
        ctx->setLineStyle(CLineStyle(CLineStyle::kLineCapButt));
        ctx->drawLine(H, CPoint(S.x - 4 * sx, S.y - 4 * sy));
        ctx->setFillColor(state_ == 0 ? kDim : kRust);  // stylus tip mark
        ctx->drawEllipse(CRect(S.x - 3, S.y - 3, S.x + 3, S.y + 3), kDrawFilled);
    }

    SharedPointer<CBitmap> label_, disc_;
    double discScale_ = 0;
    double angle_ = 0, arm_ = -0.18, jitter_ = 0, progress_ = 0;
    int state_ = 0;
};

// Playback editor: points are ordinary host parameters and are saved with projects/presets.
class MotionCanvas : public CView {
public:
    MotionCanvas(const CRect& r,Editor* ed):CView(r),ed_(ed) { setWantsFocus(true); }
    void refresh() { if(!dragging_) load(); invalid(); }
    void load() {
        if(int(ed_->plain(sb::kGesture))<8) curve_.factory(int(ed_->plain(sb::kGesture)));
        else {
            sb::ParamSet p;
            for(const auto& info:sb::kParams) p.v[info.id]=ed_->plain(info.id);
            curve_.custom(p.v);
        }
    }
    CRect graph() const { auto r=getViewSize(); r.inset(16,38); return r; }
    CPoint point(int i) const {
        const auto r=graph(); const auto p=curve_.points[i];
        return {r.left+r.getWidth()*p.t/curve_.duration,r.bottom-r.getHeight()*p.speed/4};
    }
    void store() {
        ed_->setPlain(sb::kCurveCount,curve_.count);
        for(int i=0;i<curve_.count;++i) {
            ed_->setPlain(sb::kCurveTime0+3*i,curve_.points[i].t/curve_.duration);
            ed_->setPlain(sb::kCurveTime0+3*i+1,curve_.points[i].speed);
            ed_->setPlain(sb::kCurveTime0+3*i+2,curve_.points[i].smooth);
        }
        ed_->setPlain(sb::kReboundLo,curve_.reboundLo/curve_.duration);
        ed_->setPlain(sb::kReboundHi,curve_.reboundHi/curve_.duration);
        ed_->setPlain(sb::kCurveEntry,curve_.entry);
        ed_->setPlain(sb::kGesture,8);
        load(); invalid();
    }
    void draw(CDrawContext* ctx) override {
        const auto r=getViewSize(),g=graph();
        ctx->setFillColor(kVinyl); ctx->drawRect(r,kDrawFilled);
        ctx->setFont(font(12,kBoldFace)); ctx->setFontColor(kCream);
        char label[192];
        const double speed=ed_->getController()->getParamNormalized(kMeterSpeed)*4;
        const double offset=ed_->getController()->getParamNormalized(kMeterOffset)*5500-4000;
        std::snprintf(label,sizeof label,"%s   |   %.0f ms   |   %.3fx   |   position %+.1f ms",
            sb::gestureName(int(ed_->plain(sb::kGesture))),ed_->plain(sb::kDuration),speed,offset);
        ctx->drawString(label,CPoint(r.left+16,r.top+22));
        ctx->setLineWidth(1);
        for(int j=0;j<=4;++j) {
            const double y=g.bottom-g.getHeight()*j/4;
            ctx->setFrameColor(j==1?kDim:kFaint);
            ctx->drawLine({g.left,y},{g.right,y});
        }
        const double depth=ed_->plain(sb::kDepth)/100;
        CPoint prevRaw,prevActual;
        for(int i=0;i<=500;++i) {
            const double t=curve_.duration*i/500.0;
            const double x=g.left+g.getWidth()*i/500;
            CPoint raw{x,g.bottom-g.getHeight()*std::clamp(curve_.raw(t),0.0,4.0)/4};
            CPoint actual{x,g.bottom-g.getHeight()*std::clamp(1+(curve_.rate(t)-1)*depth,0.0,4.0)/4};
            if(i) {
                ctx->setFrameColor(kDim); ctx->drawLine(prevRaw,raw);
                ctx->setFrameColor(kRust); ctx->drawLine(prevActual,actual);
            }
            prevRaw=raw; prevActual=actual;
        }
        for(int i=0;i<curve_.count;++i) {
            const auto p=point(i);
            ctx->setFillColor(i==selected_?kRust:kCream);
            ctx->drawEllipse({p.x-4,p.y-4,p.x+4,p.y+4},kDrawFilled);
        }
        const double progress=ed_->getController()->getParamNormalized(kMeterProgress);
        const double x=g.left+progress*g.getWidth();
        ctx->setFrameColor(kCream); ctx->drawLine({x,g.top},{x,g.bottom});
        ctx->setFont(font(10)); ctx->setFontColor(kDim);
        ctx->drawString("Double-click: add | drag: move/stretch | wheel: smooth | Delete: remove | I: invert",
            CPoint(r.left+16,r.bottom-18));
        ctx->drawString("Grey: control curve   Orange: depth + rebound correction   Edits apply on next Trigger",
            CPoint(r.left+16,r.bottom-4));
        setDirty(false);
    }
    void onMouseDownEvent(MouseDownEvent& e) override {
        load(); selected_=-1;
        for(int i=0;i<curve_.count;++i) {
            const auto p=point(i);
            if(std::hypot(p.x-e.mousePosition.x,p.y-e.mousePosition.y)<12) { selected_=i; break; }
        }
        if(e.buttonState.isRight()) { erase(); e.consumed=true; return; }
        if(!e.buttonState.isLeft()) return;
        if(selected_<0 && e.clickCount==2 && curve_.count<sb::kCurvePoints) {
            const auto g=graph();
            const double t=std::clamp((e.mousePosition.x-g.left)/g.getWidth(),.0001,.9999)*curve_.duration;
            int at=1; while(at<curve_.count-1 && curve_.points[at].t<t) ++at;
            for(int i=curve_.count;i>at;--i) curve_.points[i]=curve_.points[i-1];
            curve_.points[at]={t,std::clamp((g.bottom-e.mousePosition.y)/g.getHeight()*4,0.0,4.0),1};
            ++curve_.count; selected_=at; store();
        }
        dragging_=selected_>=0;
        e.consumed=true; invalid();
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override {
        if(!dragging_) return;
        const auto g=graph(); auto& p=curve_.points[selected_];
        p.speed=std::clamp((g.bottom-e.mousePosition.y)/g.getHeight()*4,0.0,4.0);
        if(selected_>0 && selected_<curve_.count-1)
            p.t=std::clamp((e.mousePosition.x-g.left)/g.getWidth()*curve_.duration,
                curve_.points[selected_-1].t+1e-5,curve_.points[selected_+1].t-1e-5);
        store(); e.consumed=true;
    }
    void onMouseUpEvent(MouseUpEvent& e) override { dragging_=false; e.consumed=true; }
    void onMouseCancelEvent(MouseCancelEvent& e) override { dragging_=false; e.consumed=true; }
    void erase() {
        if(selected_<=0 || selected_>=curve_.count-1) return;
        for(int i=selected_;i<curve_.count-1;++i) curve_.points[i]=curve_.points[i+1];
        --curve_.count; selected_=-1; store();
    }
    void onMouseWheelEvent(MouseWheelEvent& e) override {
        if(selected_<0) return;
        curve_.points[selected_].smooth=std::clamp(curve_.points[selected_].smooth+(e.deltaY>0?.1:-.1),0.0,1.0);
        store(); e.consumed=true;
    }
    void onKeyboardEvent(KeyboardEvent& e) override {
        if(e.type!=EventType::KeyDown) return;
        if(e.virt==VirtualKey::Delete || e.virt==VirtualKey::Back) erase();
        else if(e.character=='i' || e.character=='I') {
            for(int i=0;i<curve_.count;++i) curve_.points[i].speed=std::clamp(2-curve_.points[i].speed,0.0,4.0);
            store();
        } else return;
        e.consumed=true;
    }
private:
    Editor* ed_; sb::SpeedCurve curve_; int selected_=-1; bool dragging_=false;
};

class XYPad : public CView {
public:
    XYPad(const CRect& r,Editor* ed):CView(r),ed_(ed) {}
    void draw(CDrawContext* ctx) override {
        auto r=getViewSize(); ctx->setFillColor(kVinyl); ctx->drawRect(r,kDrawFilled);
        ctx->setFont(font(11)); ctx->setFontColor(kDim);
        ctx->drawString("XY  |  X: Speed 0..4x   Y: Depth",CPoint(r.left+10,r.top+18));
        const CPoint p{r.left+r.getWidth()*ed_->plain(sb::kSpeed)/4,
            r.bottom-r.getHeight()*ed_->plain(sb::kDepth)/100};
        ctx->setFrameColor(kRust); ctx->drawLine({p.x,r.top},{p.x,r.bottom});
        ctx->drawLine({r.left,p.y},{r.right,p.y});
        ctx->setFillColor(kCream); ctx->drawEllipse({p.x-4,p.y-4,p.x+4,p.y+4},kDrawFilled);
        setDirty(false);
    }
    void move(CPoint p) {
        const auto r=getViewSize();
        ed_->setPlain(sb::kSpeed,std::clamp((p.x-r.left)/r.getWidth()*4,0.0,4.0));
        ed_->setPlain(sb::kDepth,std::clamp((r.bottom-p.y)/r.getHeight()*100,0.0,100.0));
        invalid();
    }
    void onMouseDownEvent(MouseDownEvent& e) override {
        if(!e.buttonState.isLeft()) return;
        ed_->setPlain(sb::kMotionMode,1); dragging_=true; move(e.mousePosition); e.consumed=true;
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override { if(dragging_) { move(e.mousePosition); e.consumed=true; } }
    void onMouseUpEvent(MouseUpEvent& e) override { dragging_=false; e.consumed=true; }
    void onMouseCancelEvent(MouseCancelEvent& e) override { dragging_=false; e.consumed=true; }
private: Editor* ed_; bool dragging_=false;
};

// ---- static decoration: title, rules, section headings, short help --------------------------
class Decor : public CView {
public:
    explicit Decor(const CRect& r) : CView(r) { setMouseEnabled(false); }
    void draw(CDrawContext* ctx) override {
        ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
        ctx->setFont(font(17, kBoldFace));
        ctx->setFontColor(kCream);
        drawSpaced(ctx, "SIGNAL BUCKLE", CPoint(24, 36), 3.2);
        ctx->setFont(font(11));
        ctx->setFontColor(kDim);
        ctx->drawString("v" SB_VERSION_STR, CPoint(222, 36));

        ctx->setFrameColor(CColor(237, 227, 208, 30));
        ctx->setLineWidth(1);
        ctx->drawLine(CPoint(16, 58.5), CPoint(1084, 58.5));

        ctx->setFont(font(11));
        ctx->setFontColor(kDim);
        ctx->drawString("Playback physics  |  latency 1500 ms / DAW compensated", CPoint(340, 35));
        ctx->drawString("MIDI 60: Trigger | 61: Hit | 62: Push | 63: Brake | 64: Hold | 65: Release | 66: Shake", CPoint(24, 786));
        ctx->drawString("Save custom curves with the host's preset/project controls. Tab + arrows: parameter navigation.", CPoint(24, 805));

        ctx->setFont(font(10.5, kBoldFace));
        ctx->setFontColor(kRust);
        drawSpaced(ctx, "PERFORMANCE", CPoint(24, 454), 2.0);
        setDirty(false);
    }
};

// SB_DEBUG_UI=1: print every key event the editor receives (for tests/gui_e2e.sh diagnostics)
class KeyLog : public IKeyboardHook {
public:
    void onKeyboardEvent(KeyboardEvent& e, CFrame* f) override {
        auto* fv = f ? f->getFocusView() : nullptr;
        std::fprintf(stderr, "sb-ui key %s virt=%u char=%u mods=%u focus=%s\n", e.type == EventType::KeyDown ? "down" : "up",
                     unsigned(e.virt), unsigned(e.character), unsigned(e.modifiers.empty() ? 0 : 1),
                     fv ? typeid(*fv).name() : "none");
    }
};
KeyLog gKeyLog;

}  // namespace ui

// =================================================================================================

namespace {
constexpr int32_t kTagPresetMenu = 10000;
ViewRect editorRect() { return ViewRect(0, 0, Editor::kWidth, Editor::kHeight); }
}  // namespace

Editor::Editor(EditController* controller) : VSTGUIEditor(controller, nullptr) {
    ViewRect r = editorRect();
    setRect(r);
    setIdleRate(33);  // ~30 updates a second for the record and the meters
}

std::string Editor::valueText(ParamID id, double normalized) const {
    auto* c = const_cast<Editor*>(this)->getController();
    String128 s{};
    if (!c || c->getParamStringByValue(id, normalized, s) != kResultOk) return {};
    char a[128] = {};
    UString(s, 128).toAscii(a, 128);
    return a;
}

double Editor::plain(uint32_t id) const {
    const auto* p=sb::findParam(id);
    return p ? sb::toPlain(*p,const_cast<Editor*>(this)->getController()->getParamNormalized(id)) : 0;
}
void Editor::setPlain(uint32_t id,double value) {
    auto* c=getController(); const auto* p=sb::findParam(id);
    if(!c || !p) return;
    const double n=sb::toNormalized(*p,value);
    if(std::abs(c->getParamNormalized(id)-n)<1e-10) return;
    c->beginEdit(id); c->setParamNormalized(id,n); c->performEdit(id,n); c->endEdit(id);
}
void Editor::selectGesture(int index) {
    if(index<0 || index>8) return;
    setPlain(sb::kMotionMode,2);
    setPlain(sb::kGesture,index);
    if(index<8) {
        sb::SpeedCurve curve; curve.factory(index);
        setPlain(sb::kDuration,curve.duration*1000);
    }
    poll();
}

bool PLUGIN_API Editor::open(void* parent, const PlatformType& platformType) {
    if (frame) return false;

#if SMTG_OS_LINUX
    // Linux has no global event loop: VSTGUI must use the host's run loop. Hosts give it through
    // the plug-in factory context or through the view's frame; accept either.
    auto* lf = getPlatformFactory().asLinuxFactory();
    if (lf && !lf->getRunLoop() && plugFrame) Steinberg::Linux::setupVSTGUIRunloop(plugFrame);
    if (!lf || !lf->getRunLoop()) return false;  // no run loop: the host shows its generic editor
    X11::FrameConfig x11config;
    x11config.runLoop = lf->getRunLoop();
    IPlatformFrameConfig* config = &x11config;
#else
    IPlatformFrameConfig* config = nullptr;
#endif

    frame = new CFrame(CRect(0, 0, kWidth, kHeight), this);
    auto backdrop = makeOwned<CBitmap>(CResourceDescription("backdrop.png"));
    if (backdrop->getPlatformBitmap()) frame->setBackground(backdrop);
    else frame->setBackgroundColor(ui::kBg);
    frame->setFocusDrawingEnabled(true);
    frame->setFocusColor(ui::kRust);
    frame->setFocusWidth(1.5);

    frame->addView(new ui::Decor(CRect(0, 0, kWidth, kHeight)));
    presetMenu_ = new ui::PresetMenu(CRect(800, 14, 1076, 44), this, kTagPresetMenu);
    frame->addView(presetMenu_);

    states_ = new ui::StateStrip(CRect(716, 70, 1076, 98));
    frame->addView(states_);
    gestureMenu_=new COptionMenu(CRect(365,70,680,100),this,10001);
    for(int i=0;i<9;++i) gestureMenu_->addEntry(sb::gestureName(i));
    frame->addView(gestureMenu_);
    motionCanvas_=new ui::MotionCanvas(CRect(24,112,740,428),this);
    frame->addView(motionCanvas_);
    xy_=new ui::XYPad(CRect(760,112,1076,280),this);
    frame->addView(xy_);

    paramControls_.clear();
    auto add = [this](CControl* c) {
        frame->addView(c);
        paramControls_.push_back(c);
    };
    add(new ui::Slider(CRect(24,70,350,100),this,sb::kMotionMode,"Mode"));
    const struct { sb::ParamId id; const char* label; } knobs[] = {
        {sb::kSpeed,"SPEED"},{sb::kDepth,"DEPTH"},{sb::kInertia,"INERTIA"},{sb::kTension,"TENSION"},
        {sb::kDamping,"DAMPING"},{sb::kChaos,"CHAOS"},{sb::kAsymmetry,"ASYMMETRY"},{sb::kVelocity,"IMPACT"}
    };
    for(int i=0;i<8;++i) {
        const double x=24+i*132;
        add(new ui::Knob(CRect(x,462,x+124,584),this,knobs[i].id,knobs[i].label));
    }
    const struct { sb::ParamId id; const char* label; bool momentary; } buttons[]={
        {sb::kTrigger,"TRIGGER",true},{sb::kHit,"HIT",true},{sb::kPush,"PUSH",true},
        {sb::kBrake,"BRAKE",true},{sb::kFreeze,"HOLD",false},{sb::kLetGo,"RELEASE",true},
        {sb::kShake,"SHAKE",true},{sb::kBypass,"BYPASS",false}
    };
    for(int i=0;i<8;++i) {
        const double x=24+i*132;
        add(new ui::Button(CRect(x,592,x+124,640),this,buttons[i].id,buttons[i].label,buttons[i].momentary));
    }
    const struct { sb::ParamId id; const char* label; } controls[]={
        {sb::kDuration,"Duration"},{sb::kMix,"Mix"},{sb::kSync,"Return"},
        {sb::kOutputTrim,"Output"},{sb::kSeed,"Seed"},{sb::kSidechain,"Sidechain"},
        {sb::kThreshold,"Threshold"},{sb::kRetrigger,"Retrigger"}
    };
    for(int i=0;i<8;++i) {
        const double x=24+(i%3)*356,y=654+(i/3)*34;
        add(new ui::Slider(CRect(x,y,x+340,y+28),this,controls[i].id,controls[i].label));
    }
    add(new ui::Slider(CRect(760,302,1076,330),this,sb::kReboundLo,"Rebound in"));
    add(new ui::Slider(CRect(760,336,1076,364),this,sb::kReboundHi,"Rebound out"));
    add(new ui::Slider(CRect(760,370,1076,398),this,sb::kCurveEntry,"Curve splice"));

    if (const char* dbg = std::getenv("SB_DEBUG_UI"); dbg && dbg[0] == '1') frame->registerKeyboardHook(&ui::gKeyLog);
    frame->open(parent, platformType, config);
    lastPoll_ = std::chrono::steady_clock::now();
    poll();
    return true;
}

tresult PLUGIN_API Editor::attached(void* parent, FIDString type) {
    const tresult r = VSTGUIEditor::attached(parent, type);
    if (!frame) {
        EditorView::removed();
        return kResultFalse;
    }
    return r;
}

void PLUGIN_API Editor::close() {
    paramControls_.clear();
    record_ = nullptr;
    states_ = nullptr;
    presetMenu_ = nullptr;
    motionCanvas_=nullptr; xy_=nullptr; gestureMenu_=nullptr;
    if (frame) {
        // close(), not forget(): it also ends an open popup menu, which would otherwise keep the
        // frame alive with its fd and timer still registered in the host's run loop
        if (const char* dbg = std::getenv("SB_DEBUG_UI"); dbg && dbg[0] == '1') frame->unregisterKeyboardHook(&ui::gKeyLog);
        frame->close();
        frame = nullptr;
    }
}

void Editor::valueChanged(CControl* control) {
    auto* c = getController();
    if (!c) return;
    const int32_t tag = control->getTag();
    if (tag == kTagPresetMenu) {
        applyPreset(presetMenu_ ? presetMenu_->getCurrentIndex() : -1);
        return;
    }
    if(tag==10001) {
        selectGesture(gestureMenu_ ? gestureMenu_->getCurrentIndex() : -1);
        return;
    }
    if (!sb::findParam(ParamID(tag))) return;
    const double v = control->getValueNormalized();
    if(tag==sb::kLetGo && v>=.5) {
        setPlain(sb::kFreeze,0); setPlain(sb::kBrake,0); setPlain(sb::kSpeed,1);
    }
    c->setParamNormalized(ParamID(tag), v);
    c->performEdit(ParamID(tag), v);
}

void Editor::beginEdit(VSTGUI_INT32 index) {
    if (sb::findParam(ParamID(index))) VSTGUIEditor::beginEdit(index);
}
void Editor::endEdit(VSTGUI_INT32 index) {
    if (sb::findParam(ParamID(index))) VSTGUIEditor::endEdit(index);
}

CMessageResult Editor::notify(CBaseObject* sender, const char* message) {
    if (message == CVSTGUITimer::kMsgTimer && frame) poll();
    return VSTGUIEditor::notify(sender, message);
}

void Editor::applyPreset(int index) {
    auto* c = getController();
    if (!c || index < 0 || index >= sb::kNumPresets) return;
    const auto& pr = sb::kPresets[index];
    setPlain(sb::kMotionMode,0);
    FUnknownPtr<IComponentHandler2> group(c->getComponentHandler());
    if (group) group->startGroupEdit();
    for (int k = 0; k < pr.count; ++k) {
        const auto* p = sb::findParam(pr.values[k].id);
        if (!p) continue;
        const double n = sb::toNormalized(*p, pr.values[k].value);
        c->beginEdit(p->id);
        c->setParamNormalized(p->id, n);
        c->performEdit(p->id, n);
        c->endEdit(p->id);
    }
    if (group) group->finishGroupEdit();
    poll();
}

int Editor::matchingPreset() const {
    auto* c = const_cast<Editor*>(this)->getController();
    if (!c) return -1;
    for (int i = 0; i < sb::kNumPresets; ++i) {
        const auto& pr = sb::kPresets[i];
        bool same = true;
        for (int k = 0; k < pr.count && same; ++k) {
            const auto* p = sb::findParam(pr.values[k].id);
            same = p && std::abs(c->getParamNormalized(p->id) - sb::toNormalized(*p, pr.values[k].value)) < 1e-4;
        }
        if (same) return i;
    }
    return -1;
}

void Editor::poll() {
    auto* c = getController();
    if (!c || !frame) return;
    for (auto* ctl : paramControls_) {
        if (ctl->isEditing()) continue;
        const float v = float(c->getParamNormalized(ParamID(ctl->getTag())));
        if (std::abs(v - ctl->getValueNormalized()) > 1e-6f) {
            ctl->setValueNormalized(v);
            ctl->invalid();
        }
    }
    const auto now = std::chrono::steady_clock::now();
    const double dt = std::chrono::duration<double>(now - lastPoll_).count();
    lastPoll_ = now;
    const int state = int(std::lround(c->getParamNormalized(kMeterState) * 3));
    const double cents = c->getParamNormalized(kMeterPitch) * 200.0 - 100.0;
    if (record_)
        record_->update(dt, c->getParamNormalized(kMeterProgress), state, cents,
                        c->getParamNormalized(kMeterPlaying) >= 0.5);
    if (states_) states_->setState(state);
    if(motionCanvas_) motionCanvas_->refresh();
    if(xy_) xy_->invalid();
    if(gestureMenu_) gestureMenu_->setValue(float(plain(sb::kGesture)));
    if (presetMenu_) {
        const int m = matchingPreset();
        presetMenu_->setTitle(m >= 0 ? sb::kPresets[m].name : "Custom");
    }
}

}  // namespace SignalBuckle
