#ifndef FRAMEGEN_HPP
#define FRAMEGEN_HPP

// Scripts for frame generation with RIFE, for the player and the export

// what TensorRT needs for a model and video size; one engine file per plan
struct TrtPlan {
    int model = 46;             // vs-mlrt's number
    double scale = 1;           // of the motion estimation
    int padW = 0, padH = 0;     // borders: the sizes have to be divisible by 32, 64 or 128
    QString key;
    // model: index of video_frame_gen_trt_model, motion: 0 auto, 1 full, 2 half resolution
    static auto make(int model, int motion, int w, int h) -> TrtPlan;
    static auto modelName(int model) -> QString;
    auto marker(const QString &vsDir) const -> QString; // exists when the engine is ready
};

struct FrameGenParams {
    QString vsDir;              // Addons::runtimeDir()
    QByteArray target;          // frame rate as a Python Fraction; src is the video's own
    bool keepFormat = false;    // for RTX Video, which needs the source's format
    bool trt = false;           // else Vulkan
    TrtPlan plan;
    int motion = 0;
    QByteArray gpuArg;          // for Vulkan: ", gpu_id=1" or empty
};

auto frameGenScript(const FrameGenParams &params) -> QByteArray;
// run by python.exe to build an engine ahead of time; w and h with the plan's borders
auto trtBuildScript(const QString &vsDir, int model, double scale, int w, int h, const QString &marker) -> QByteArray;

#endif // FRAMEGEN_HPP
