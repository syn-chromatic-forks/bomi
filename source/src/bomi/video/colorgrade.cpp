#include "colorgrade.hpp"
#include "videocolor.hpp"
#include <QMatrix4x4>

auto colorControls() -> const QVector<ColorControl>&
{
    // value / 100 is used in the shader unless noted
    static const QVector<ColorControl> list = {
        {"exposure",   "Tone",    QT_TR_NOOP("Exposure"),          -200, 200, 0},
        {"shadows",    "Tone",    QT_TR_NOOP("Shadows"),           -100, 100, 0},
        {"highlights", "Tone",    QT_TR_NOOP("Highlights"),        -100, 100, 0},
        {"blacks",     "Tone",    QT_TR_NOOP("Blacks"),            -100, 100, 0},
        {"whites",     "Tone",    QT_TR_NOOP("Whites"),            -100, 100, 0},
        {"gamma",      "Tone",    QT_TR_NOOP("Gamma"),             -100, 100, 0},
        {"temp",       "Color",  QT_TR_NOOP("Temperature"),       -100, 100, 0},
        {"tint",       "Color",  QT_TR_NOOP("Tint"),              -100, 100, 0},
        {"vibrance",   "Color",  QT_TR_NOOP("Vibrance"),          -100, 100, 0},
        {"shtint",     "Color",  QT_TR_NOOP("Shadows cool/warm"), -100, 100, 0},
        {"hltint",     "Color",  QT_TR_NOOP("Highlights cool/warm"), -100, 100, 0},
        {"sharp",      "Detail",  QT_TR_NOOP("Sharpness"),            0, 100, 0},
        {"edges",      "Detail",  QT_TR_NOOP("Edge definition"),      0, 100, 0},
        {"clarity",    "Detail",  QT_TR_NOOP("Clarity"),           -100, 100, 0},
        {"deband",     "Detail",  QT_TR_NOOP("Deband (0 = off)"),     0,   4, 0},
        {"vignette",   "Effects", QT_TR_NOOP("Vignette"),             0, 100, 0},
        {"grain",      "Effects", QT_TR_NOOP("Film grain"),           0, 100, 0},
        {"sepia",      "Effects", QT_TR_NOOP("Sepia"),                0, 100, 0},
        {"bw",         "Effects", QT_TR_NOOP("Black & white"),        0, 100, 0},
    };
    return list;
}

static auto num(double v) -> QByteArray { return QByteArray::number(v, 'f', 4); }

auto makeColorShaders(const ColorValues &values) -> ColorShaders
{
    ColorShaders shaders;
    shaders.deband = values.value(u"deband"_q);
    bool any = false;
    for (auto &c : colorControls())
        any |= values.value(_L(c.key), c.def) != c.def;
    const auto v = [&] (const char *key) { return values.value(_L(key)) / 100.0; };
    if (any) {
        // tone + color + effects on MAIN (RGB, before the upscaler)
        shaders.main = "//!HOOK MAIN\n//!BIND HOOKED\n//!DESC bomi advanced color\n"
               "float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }\n"
               "vec4 hook() {\n vec4 col = HOOKED_texOff(0);\n vec3 c = col.rgb;\n"
               " const vec3 W = vec3(0.2126, 0.7152, 0.0722);\n"
               " c *= exp2(" + num(v("exposure")) + ");\n"
               " float bl = " + num(v("blacks") * 0.25) + ", wh = 1.0 - " + num(v("whites") * 0.25) + ";\n"
               " c = (c - bl) / max(wh - bl, 0.05);\n"
               " float l = dot(clamp(c, 0.0, 1.0), W);\n"
               " float sw = 1.0 - smoothstep(0.0, 0.5, l), hw = smoothstep(0.5, 1.0, l);\n"
               " c += " + num(v("shadows") * 0.3) + " * sw + " + num(v("highlights") * 0.3) + " * hw;\n"
               " c = pow(max(c, 0.0), vec3(1.0 / " + num(1.0 + v("gamma") * 0.5) + "));\n"
               " c *= vec3(1.0 + " + num(v("temp") * 0.15) + ", 1.0 - " + num(v("tint") * 0.1) + ", 1.0 - " + num(v("temp") * 0.15) + ");\n"
               " c += sw * " + num(v("shtint") * 0.08) + " * vec3(1.0, 0.0, -1.0) + hw * " + num(v("hltint") * 0.08) + " * vec3(1.0, 0.0, -1.0);\n"
               " l = dot(c, W);\n"
               " float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));\n"
               " c = mix(vec3(l), c, 1.0 + " + num(v("vibrance")) + " * (1.0 - clamp(sat, 0.0, 1.0)));\n"
               " vec3 sep = vec3(dot(c, vec3(0.393, 0.769, 0.189)), dot(c, vec3(0.349, 0.686, 0.168)), dot(c, vec3(0.272, 0.534, 0.131)));\n"
               " c = mix(c, sep, " + num(v("sepia")) + ");\n"
               " c = mix(c, vec3(dot(c, W)), " + num(v("bw")) + ");\n"
               " vec2 p = HOOKED_pos - 0.5;\n"
               " c *= 1.0 - " + num(v("vignette")) + " * smoothstep(0.25, 0.75, length(p) * 1.414);\n"
               " c += (hash(HOOKED_pos * 1000.0 + float(frame)) - 0.5) * " + num(v("grain") * 0.15) + ";\n"
               " return vec4(clamp(c, 0.0, 1.0), col.a);\n}\n";
        const double sharp = v("sharp"), edges = v("edges"), clarity = v("clarity");
        if (sharp > 0 || edges > 0 || clarity != 0)
            // sharpening at output resolution, after the upscaler
            shaders.scaled = "//!HOOK SCALED\n//!BIND HOOKED\n//!DESC bomi detail\n"
                     "vec4 hook() {\n vec4 col = HOOKED_texOff(0);\n vec3 c = col.rgb;\n"
                     " vec3 n = HOOKED_texOff(vec2(0,-1)).rgb, s = HOOKED_texOff(vec2(0,1)).rgb;\n"
                     " vec3 e = HOOKED_texOff(vec2(1,0)).rgb, w = HOOKED_texOff(vec2(-1,0)).rgb;\n"
                     " vec3 blur = (n + s + e + w) * 0.25;\n"
                     " float edge = clamp(length(e - w) + length(n - s), 0.0, 1.0);\n"
                     " vec3 wide = (HOOKED_texOff(vec2(4,0)).rgb + HOOKED_texOff(vec2(-4,0)).rgb + HOOKED_texOff(vec2(0,4)).rgb + HOOKED_texOff(vec2(0,-4)).rgb) * 0.25;\n"
                     " c += (c - blur) * (" + num(sharp * 1.5) + " + " + num(edges * 3.0) + " * edge);\n"
                     " float l = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"
                     " c += (c - wide) * " + num(clarity * 0.8) + " * (1.0 - abs(l - 0.5) * 2.0);\n"
                     " return vec4(clamp(c, 0.0, 1.0), col.a);\n}\n";
    }
    return shaders;
}

auto makeColorShader(const VideoColor &color) -> QByteArray
{
    if (color.isZero())
        return QByteArray();
    const auto m = color.matrix();
    QByteArray text;
    for (int c = 0; c < 4; ++c) {
        text += c ? ", vec4(" : "vec4(";
        for (int r = 0; r < 4; ++r)
            text += (r ? ", " : "") + QByteArray::number(m(r, c), 'e');
        text += ')';
    }
    return "//!HOOK MAIN\n//!BIND HOOKED\n//!DESC bomi color matrix\n"
           "vec4 hook() {\n    return mat4(" + text + ") * HOOKED_texOff(0);\n}\n";
}
