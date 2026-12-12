// easings -- the curves the kernel used to carry inside itself.
//
// Every one of these names was once a row in the kernel's own easing table, and
// the arithmetic below is the very same arithmetic: it was moved, not rewritten,
// so a chart that wrote `tangent(group: 1, mod: bounceout)` before this plugin
// existed samples to the same pixels after it. What changed is only who owns the
// table.
//
// The kernel kept exactly one curve: linear. That is the whole point -- easing is
// a language feature with no engine behind it, so it belongs on the plugin side
// of the line, and the kernel keeps the part only it can do: deciding where to
// sample and writing the rows.
//
// A curve is a pure function of progress, so nothing here knows about clocks,
// windows, units or groups:
//
//   #plugin easings(1.0)
//   tangent(group: 1, mod: bounce-out)
//
// Names are matched through the kernel's own normalisation (lowercase, non
// alphanumeric dropped), so `cubic-out`, `cubic out` and `CubicOut` all land on
// the same entry. The bare family name means in-out.

#include "wmove_plugin.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;

// inout of a symmetric pair: first half is "in" played twice as fast.
double EaseInOut(double (*in)(double), double (*out)(double), double t) {
    if (t < 0.5) {
        return in(2.0 * t) * 0.5;
    }
    return 1.0 - out(2.0 - 2.0 * t) * 0.5;
}

double SineIn(double t)  { return 1.0 - std::cos(t * kPi * 0.5); }
double SineOut(double t) { return std::sin(t * kPi * 0.5); }

double QuadIn(double t)  { return t * t; }
double QuadOut(double t) { const double r = 1.0 - t; return 1.0 - r * r; }

double CubicIn(double t)  { return t * t * t; }
double CubicOut(double t) { const double r = 1.0 - t; return 1.0 - r * r * r; }

double QuartIn(double t)  { const double s = t * t; return s * s; }
double QuartOut(double t) {
    const double r = 1.0 - t;
    const double s = r * r;
    return 1.0 - s * s;
}

double QuintIn(double t)  { return t * t * t * t * t; }
double QuintOut(double t) {
    const double r = 1.0 - t;
    return 1.0 - r * r * r * r * r;
}

double ExpoIn(double t)  { return (t <= 0.0) ? 0.0 : std::pow(2.0, 10.0 * t - 10.0); }
double ExpoOut(double t) { return (t >= 1.0) ? 1.0 : 1.0 - std::pow(2.0, -10.0 * t); }

double CircIn(double t)  { return 1.0 - std::sqrt(std::max(0.0, 1.0 - t * t)); }
double CircOut(double t) {
    const double r = t - 1.0;
    return std::sqrt(std::max(0.0, 1.0 - r * r));
}

// back: pulls slightly backwards first, then overshoots the end.
constexpr double kBackC1 = 1.70158;
constexpr double kBackC3 = kBackC1 + 1.0;

double BackIn(double t) { return kBackC3 * t * t * t - kBackC1 * t * t; }
double BackOut(double t) {
    const double r = t - 1.0;
    return 1.0 + kBackC3 * r * r * r + kBackC1 * r * r;
}
double BackInOut(double t) {
    const double c2 = kBackC1 * 1.525;
    if (t < 0.5) {
        const double s = 2.0 * t;
        return (s * s * ((c2 + 1.0) * s - c2)) * 0.5;
    }
    const double s = 2.0 * t - 2.0;
    return (s * s * ((c2 + 1.0) * s + c2) + 2.0) * 0.5;
}

// elastic: springy overshoot, several wobbles at the end.
constexpr double kElasticC4 = (2.0 * kPi) / 3.0;
constexpr double kElasticC5 = (2.0 * kPi) / 4.5;

double ElasticIn(double t) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    return -std::pow(2.0, 10.0 * t - 10.0) * std::sin((10.0 * t - 10.75) * kElasticC4);
}
double ElasticOut(double t) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    return std::pow(2.0, -10.0 * t) * std::sin((10.0 * t - 0.75) * kElasticC4) + 1.0;
}
double ElasticInOut(double t) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    if (t < 0.5) {
        return -(std::pow(2.0, 20.0 * t - 10.0) * std::sin((20.0 * t - 11.125) * kElasticC5)) *
               0.5;
    }
    return (std::pow(2.0, -20.0 * t + 10.0) * std::sin((20.0 * t - 11.125) * kElasticC5)) *
               0.5 + 1.0;
}

// bounce: hits the floor a few times before staying down.
double BounceOut(double t) {
    constexpr double n1 = 7.5625;
    constexpr double d1 = 2.75;
    if (t < 1.0 / d1) return n1 * t * t;
    if (t < 2.0 / d1) {
        const double s = t - 1.5 / d1;
        return n1 * s * s + 0.75;
    }
    if (t < 2.5 / d1) {
        const double s = t - 2.25 / d1;
        return n1 * s * s + 0.9375;
    }
    const double s = t - 2.625 / d1;
    return n1 * s * s + 0.984375;
}
double BounceIn(double t) { return 1.0 - BounceOut(1.0 - t); }
double BounceInOut(double t) {
    return (t < 0.5) ? (1.0 - BounceOut(1.0 - 2.0 * t)) * 0.5
                     : (1.0 + BounceOut(2.0 * t - 1.0)) * 0.5;
}

// The crossfade family: the three curves a transform block can blend on. `cross`
// and `crossfade` are its older names.
double TransformIn(double t)  { return t * t; }
double TransformOut(double t) { return 1.0 - (1.0 - t) * (1.0 - t); }
double TransformInOut(double t) { return t * t * (3.0 - 2.0 * t); }

// ---- the contract's shape ------------------------------------------------
//
// One adapter per curve, because a curve in the contract takes a `user` pointer
// it is free to ignore. A macro keeps the table below readable; each entry is
// still one plain function, not a lookup happening at call time.

double CurveSine(void*, double u) { return EaseInOut(SineIn, SineOut, u); }
double CurveQuad(void*, double u) { return EaseInOut(QuadIn, QuadOut, u); }
double CurveCubic(void*, double u) { return EaseInOut(CubicIn, CubicOut, u); }
double CurveQuart(void*, double u) { return EaseInOut(QuartIn, QuartOut, u); }
double CurveQuint(void*, double u) { return EaseInOut(QuintIn, QuintOut, u); }
double CurveExpo(void*, double u) { return EaseInOut(ExpoIn, ExpoOut, u); }
double CurveCirc(void*, double u) { return EaseInOut(CircIn, CircOut, u); }

double CurveSineIn(void*, double u) { return SineIn(u); }
double CurveSineOut(void*, double u) { return SineOut(u); }
double CurveQuadIn(void*, double u) { return QuadIn(u); }
double CurveQuadOut(void*, double u) { return QuadOut(u); }
double CurveCubicIn(void*, double u) { return CubicIn(u); }
double CurveCubicOut(void*, double u) { return CubicOut(u); }
double CurveQuartIn(void*, double u) { return QuartIn(u); }
double CurveQuartOut(void*, double u) { return QuartOut(u); }
double CurveQuintIn(void*, double u) { return QuintIn(u); }
double CurveQuintOut(void*, double u) { return QuintOut(u); }
double CurveExpoIn(void*, double u) { return ExpoIn(u); }
double CurveExpoOut(void*, double u) { return ExpoOut(u); }
double CurveCircIn(void*, double u) { return CircIn(u); }
double CurveCircOut(void*, double u) { return CircOut(u); }

double CurveBack(void*, double u) { return BackInOut(u); }
double CurveBackIn(void*, double u) { return BackIn(u); }
double CurveBackOut(void*, double u) { return BackOut(u); }

double CurveElastic(void*, double u) { return ElasticInOut(u); }
double CurveElasticIn(void*, double u) { return ElasticIn(u); }
double CurveElasticOut(void*, double u) { return ElasticOut(u); }

double CurveBounce(void*, double u) { return BounceInOut(u); }
double CurveBounceIn(void*, double u) { return BounceIn(u); }
double CurveBounceOut(void*, double u) { return BounceOut(u); }

double CurveTransformIn(void*, double u) { return TransformIn(u); }
double CurveTransformOut(void*, double u) { return TransformOut(u); }
double CurveTransformInOut(void*, double u) { return TransformInOut(u); }

// One entry per name the old kernel table accepted, spelled the way a person
// writes them; several names may share a curve.
#define EASE(name, fn) { name, WM_ENTRY_FUNCTION, nullptr, nullptr, nullptr, &fn }

const WmEntry kEntries[] = {
    EASE(L"ease", CurveSine),
    EASE(L"easein", CurveSineIn),
    EASE(L"easeout", CurveSineOut),
    EASE(L"easeinout", CurveSine),

    EASE(L"sin", CurveSine),
    EASE(L"sine", CurveSine),
    EASE(L"sinein", CurveSineIn),
    EASE(L"sineout", CurveSineOut),
    EASE(L"sineinout", CurveSine),

    EASE(L"quad", CurveQuad),
    EASE(L"quadratic", CurveQuad),
    EASE(L"quadin", CurveQuadIn),
    EASE(L"quadout", CurveQuadOut),
    EASE(L"quadinout", CurveQuad),

    EASE(L"cubic", CurveCubic),
    EASE(L"cubicin", CurveCubicIn),
    EASE(L"cubicout", CurveCubicOut),
    EASE(L"cubicinout", CurveCubic),

    EASE(L"quart", CurveQuart),
    EASE(L"quartic", CurveQuart),
    EASE(L"quartin", CurveQuartIn),
    EASE(L"quartout", CurveQuartOut),
    EASE(L"quartinout", CurveQuart),

    EASE(L"quint", CurveQuint),
    EASE(L"quintic", CurveQuint),
    EASE(L"quintin", CurveQuintIn),
    EASE(L"quintout", CurveQuintOut),
    EASE(L"quintinout", CurveQuint),

    EASE(L"expo", CurveExpo),
    EASE(L"exponential", CurveExpo),
    EASE(L"expoin", CurveExpoIn),
    EASE(L"expoout", CurveExpoOut),
    EASE(L"expoinout", CurveExpo),

    EASE(L"circ", CurveCirc),
    EASE(L"circle", CurveCirc),
    EASE(L"circin", CurveCircIn),
    EASE(L"circout", CurveCircOut),
    EASE(L"circinout", CurveCirc),

    EASE(L"back", CurveBack),
    EASE(L"backin", CurveBackIn),
    EASE(L"backout", CurveBackOut),
    EASE(L"backinout", CurveBack),

    EASE(L"elastic", CurveElastic),
    EASE(L"elasticin", CurveElasticIn),
    EASE(L"elasticout", CurveElasticOut),
    EASE(L"elasticinout", CurveElastic),

    EASE(L"bounce", CurveBounce),
    EASE(L"bouncein", CurveBounceIn),
    EASE(L"bounceout", CurveBounceOut),
    EASE(L"bounceinout", CurveBounce),

    EASE(L"transform", CurveTransformInOut),
    EASE(L"transformin", CurveTransformIn),
    EASE(L"transformout", CurveTransformOut),
    EASE(L"transforminout", CurveTransformInOut),
    EASE(L"cross", CurveTransformInOut),
    EASE(L"crossfade", CurveTransformInOut),
};

#undef EASE

const WmPluginInfo kInfo{
    WMOVE_PLUGIN_ABI,
    L"easings",
    L"1.0",
    kEntries,
    static_cast<int>(sizeof(kEntries) / sizeof(kEntries[0])),
    nullptr,   // never emits chunks, so it owes no reader
};

} // namespace

extern "C" WMOVE_PLUGIN_EXPORT int wmove_plugin_register(const WmPluginInfo** out) {
    if (out == nullptr) {
        return 0;
    }
    *out = &kInfo;
    return 1;
}