#ifndef MPCHMAP_HPP
#define MPCHMAP_HPP
// mpv port: minimal stand-in for the old bundled mpv's audio/chmap.h.
// Bomi only uses it to describe channel layouts for its channel-mapping UI and to
// build the lavfi 'pan' filter; mpv internals are no longer linked.
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#include <algorithm>

enum mp_speaker_id {
    MP_SPEAKER_ID_FL = 0, MP_SPEAKER_ID_FR, MP_SPEAKER_ID_FC, MP_SPEAKER_ID_LFE,
    MP_SPEAKER_ID_BL, MP_SPEAKER_ID_BR, MP_SPEAKER_ID_FLC, MP_SPEAKER_ID_FRC,
    MP_SPEAKER_ID_BC, MP_SPEAKER_ID_SL, MP_SPEAKER_ID_SR, MP_SPEAKER_ID_TC,
    MP_SPEAKER_ID_TFL, MP_SPEAKER_ID_TFC, MP_SPEAKER_ID_TFR, MP_SPEAKER_ID_TBL,
    MP_SPEAKER_ID_TBC, MP_SPEAKER_ID_TBR,
    MP_SPEAKER_ID_DL = 29, MP_SPEAKER_ID_DR, MP_SPEAKER_ID_WL, MP_SPEAKER_ID_WR,
    MP_SPEAKER_ID_SDL, MP_SPEAKER_ID_SDR, MP_SPEAKER_ID_LFE2,
    MP_SPEAKER_ID_NA = 64,
    MP_SPEAKER_ID_COUNT
};

#define MP_NUM_CHANNELS 64

struct mp_chmap {
    uint8_t num = 0;
    uint8_t speaker[MP_NUM_CHANNELS] = {};
};

namespace mpchmap {
// speaker id -> {mpv short name, FFmpeg channel name (used for lavfi pan)}
inline auto names(int sp) -> const char*const*
{
    static const char *const t[][2] = {
        {"fl","FL"},{"fr","FR"},{"fc","FC"},{"lfe","LFE"},{"bl","BL"},{"br","BR"},
        {"flc","FLC"},{"frc","FRC"},{"bc","BC"},{"sl","SL"},{"sr","SR"},{"tc","TC"},
        {"tfl","TFL"},{"tfc","TFC"},{"tfr","TFR"},{"tbl","TBL"},{"tbc","TBC"},{"tbr","TBR"},
    };
    static const char *const t2[][2] = {
        {"dl","DL"},{"dr","DR"},{"wl","WL"},{"wr","WR"},{"sdl","SDL"},{"sdr","SDR"},{"lfe2","LFE2"}
    };
    static const char *const na[2] = {"na", "NA"};
    if (sp >= 0 && sp <= MP_SPEAKER_ID_TBR) return t[sp];
    if (sp >= MP_SPEAKER_ID_DL && sp <= MP_SPEAKER_ID_LFE2) return t2[sp - MP_SPEAKER_ID_DL];
    return na;
}
inline auto layouts() -> const char *const (*)[2]
{
    static const char *const t[][2] = {
        {"empty",""},{"mono","fc"},{"1.0","fc"},{"stereo","fl-fr"},{"2.0","fl-fr"},
        {"2.1","fl-fr-lfe"},{"3.0","fl-fr-fc"},{"3.0(back)","fl-fr-bc"},{"4.0","fl-fr-fc-bc"},
        {"quad","fl-fr-bl-br"},{"quad(side)","fl-fr-sl-sr"},{"3.1","fl-fr-fc-lfe"},
        {"3.1(back)","fl-fr-lfe-bc"},{"5.0","fl-fr-fc-bl-br"},{"5.0(alsa)","fl-fr-bl-br-fc"},
        {"5.0(side)","fl-fr-fc-sl-sr"},{"4.1","fl-fr-fc-lfe-bc"},{"4.1(alsa)","fl-fr-bl-br-lfe"},
        {"5.1","fl-fr-fc-lfe-bl-br"},{"5.1(alsa)","fl-fr-bl-br-fc-lfe"},{"5.1(side)","fl-fr-fc-lfe-sl-sr"},
        {"6.0","fl-fr-fc-bc-sl-sr"},{"6.0(front)","fl-fr-flc-frc-sl-sr"},{"hexagonal","fl-fr-fc-bl-br-bc"},
        {"6.1","fl-fr-fc-lfe-bc-sl-sr"},{"6.1(back)","fl-fr-fc-lfe-bl-br-bc"},{"6.1(top)","fl-fr-fc-lfe-bl-br-tc"},
        {"6.1(front)","fl-fr-lfe-flc-frc-sl-sr"},{"7.0","fl-fr-fc-bl-br-sl-sr"},
        {"7.0(front)","fl-fr-fc-flc-frc-sl-sr"},{"7.0(rear)","fl-fr-fc-bl-br-sdl-sdr"},
        {"7.1","fl-fr-fc-lfe-bl-br-sl-sr"},{"7.1(alsa)","fl-fr-bl-br-fc-lfe-sl-sr"},
        {"7.1(wide)","fl-fr-fc-lfe-bl-br-flc-frc"},{"7.1(wide-side)","fl-fr-fc-lfe-flc-frc-sl-sr"},
        {"7.1(rear)","fl-fr-fc-lfe-bl-br-sdl-sdr"},{"octagonal","fl-fr-fc-bl-br-bc-sl-sr"},
        {"downmix","dl-dr"},{nullptr,nullptr}
    };
    return t;
}
inline auto speakerFromName(const char *s, size_t len) -> int
{
    for (int sp = 0; sp < MP_SPEAKER_ID_COUNT; ++sp) {
        const char *n = names(sp)[0];
        if (std::strlen(n) == len && !std::strncmp(n, s, len) && (sp == MP_SPEAKER_ID_NA || std::strcmp(n, "na")))
            return sp;
    }
    return -1;
}
}

inline auto bstr0(const char *s) -> const char* { return s; }

inline auto mp_chmap_equals(const mp_chmap *a, const mp_chmap *b) -> bool
{
    return a->num == b->num && !std::memcmp(a->speaker, b->speaker, a->num);
}

// accepts standard layout names ("5.1(side)") or speaker lists ("fl-fr-lfe")
inline auto mp_chmap_from_str(mp_chmap *dst, const char *str) -> bool
{
    if (!str) return false;
    for (auto l = mpchmap::layouts(); (*l)[0]; ++l) {
        if (!std::strcmp((*l)[0], str)) { str = (*l)[1]; break; }
    }
    mp_chmap res;
    const char *p = str;
    while (*p) {
        const char *e = std::strchr(p, '-');
        const size_t len = e ? size_t(e - p) : std::strlen(p);
        const int sp = mpchmap::speakerFromName(p, len);
        if (sp < 0 || res.num >= MP_NUM_CHANNELS) return false;
        res.speaker[res.num++] = sp;
        p += len; if (*p == '-') ++p;
    }
    if (!res.num) return false;
    *dst = res;
    return true;
}

inline auto mp_chmap_reorder_norm(mp_chmap *map) -> void
{
    std::sort(map->speaker, map->speaker + map->num);
}

inline auto mp_chmap_to_str_buf(char *buf, size_t size, const mp_chmap *map) -> char*
{
    if (!size) return buf;
    buf[0] = 0;
    std::string s;
    for (int i = 0; i < map->num; ++i) {
        if (i) s += '-';
        s += mpchmap::names(map->speaker[i])[0];
    }
    for (auto l = mpchmap::layouts(); (*l)[0]; ++l) {
        if (s == (*l)[1] && s.size()) { s = (*l)[0]; break; }
    }
    std::snprintf(buf, size, "%s", s.c_str());
    return buf;
}

#endif // MPCHMAP_HPP
