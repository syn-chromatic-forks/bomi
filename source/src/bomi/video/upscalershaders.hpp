#ifndef UPSCALERSHADERS_HPP
#define UPSCALERSHADERS_HPP

// full paths of the shaders for an upscaler mode (video_upscaler), used by the player and the export
inline auto upscalerShaders(int upscaler) -> QStringList
{
    // upscaler modes 4..12: neural/FSR shader chains (files shipped in <bomi>/shaders); mpv's
    // scaler (ewa_lanczossharp) does whatever scaling the shaders leave
    static const QVector<QStringList> chains = {
        {}, {}, {}, {},
        { u"FSR.glsl"_q },
        { u"FSRCNNX_x2_8-0-4-1.glsl"_q },
        { u"FSRCNNX_x2_16-0-4-1.glsl"_q },
        { u"Anime4K_Clamp_Highlights.glsl"_q, u"Anime4K_Restore_CNN_M.glsl"_q, u"Anime4K_Upscale_CNN_x2_M.glsl"_q,
          u"Anime4K_AutoDownscalePre_x2.glsl"_q, u"Anime4K_AutoDownscalePre_x4.glsl"_q, u"Anime4K_Upscale_CNN_x2_S.glsl"_q },
        { u"Anime4K_Clamp_Highlights.glsl"_q, u"Anime4K_Restore_CNN_VL.glsl"_q, u"Anime4K_Upscale_CNN_x2_VL.glsl"_q,
          u"Anime4K_AutoDownscalePre_x2.glsl"_q, u"Anime4K_AutoDownscalePre_x4.glsl"_q, u"Anime4K_Upscale_CNN_x2_M.glsl"_q },
        { u"Anime4K_Clamp_Highlights.glsl"_q, u"Anime4K_Restore_CNN_Soft_M.glsl"_q, u"Anime4K_Upscale_CNN_x2_M.glsl"_q,
          u"Anime4K_AutoDownscalePre_x2.glsl"_q, u"Anime4K_AutoDownscalePre_x4.glsl"_q, u"Anime4K_Upscale_CNN_x2_S.glsl"_q },
        { u"Anime4K_Clamp_Highlights.glsl"_q, u"Anime4K_Restore_CNN_Soft_VL.glsl"_q, u"Anime4K_Upscale_CNN_x2_VL.glsl"_q,
          u"Anime4K_AutoDownscalePre_x2.glsl"_q, u"Anime4K_AutoDownscalePre_x4.glsl"_q, u"Anime4K_Upscale_CNN_x2_M.glsl"_q },
        { u"Anime4K_Clamp_Highlights.glsl"_q, u"Anime4K_Upscale_Denoise_CNN_x2_M.glsl"_q,
          u"Anime4K_AutoDownscalePre_x2.glsl"_q, u"Anime4K_AutoDownscalePre_x4.glsl"_q, u"Anime4K_Upscale_CNN_x2_S.glsl"_q },
        { u"Anime4K_Clamp_Highlights.glsl"_q, u"Anime4K_Upscale_Denoise_CNN_x2_VL.glsl"_q,
          u"Anime4K_AutoDownscalePre_x2.glsl"_q, u"Anime4K_AutoDownscalePre_x4.glsl"_q, u"Anime4K_Upscale_CNN_x2_M.glsl"_q },
    };
    QStringList paths;
    if (upscaler >= 0 && upscaler < chains.size()) {
        const QString dir = QCoreApplication::applicationDirPath() % "/shaders/"_a; // QString, not auto (QStringBuilder)
        for (auto &file : chains[upscaler])
            paths.push_back(dir % file);
    }
    return paths;
}

#endif // UPSCALERSHADERS_HPP
