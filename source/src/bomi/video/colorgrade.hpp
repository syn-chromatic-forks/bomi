#ifndef COLORGRADE_HPP
#define COLORGRADE_HPP

class VideoColor;

// The color editor's controls and the mpv shaders they make, for the player and the export
struct ColorControl { const char *key, *tab, *label; int min, max, def; };
using ColorValues = QMap<QString, int>; // key -> value; missing ones have their default
struct ColorShaders { QByteArray main, scaled; int deband = 0; }; // main: before upscaling, scaled: after it

auto colorControls() -> const QVector<ColorControl>&;
auto makeColorShaders(const ColorValues &values) -> ColorShaders;
auto makeColorShader(const VideoColor &color) -> QByteArray; // brightness, contrast, ...; empty if nothing is changed

#endif // COLORGRADE_HPP
