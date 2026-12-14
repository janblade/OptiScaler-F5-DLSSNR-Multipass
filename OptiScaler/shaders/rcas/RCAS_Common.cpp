#include "pch.h"

#include "RCAS_Common.h"

void RCAS_Common::FillMotionConstants(InternalConstants& OutConstants, const RcasConstants& InConstants)
{
    if (Config::Instance()->ContrastEnabled.value_or_default())
        OutConstants.Contrast = Config::Instance()->Contrast.value_or_default();
    else
        OutConstants.Contrast = 0.0f;

    OutConstants.Sharpness = InConstants.Sharpness;
    OutConstants.MvScaleX = InConstants.MvScaleX;
    OutConstants.MvScaleY = InConstants.MvScaleY;

    OutConstants.DisplaySizeMV =
        (OutConstants.MotionWidth == OutConstants.OutputWidth && OutConstants.MotionHeight == OutConstants.OutputHeight)
            ? 1
            : 0;

    OutConstants.DynamicSharpenEnabled = Config::Instance()->MotionSharpnessEnabled.value_or_default() ? 1 : 0;
    OutConstants.MotionSharpness = Config::Instance()->MotionSharpness.value_or_default();
    OutConstants.Debug = Config::Instance()->MotionSharpnessDebug.value_or_default() ? 1 : 0;
    OutConstants.Threshold = Config::Instance()->MotionThreshold.value_or_default();
    OutConstants.ScaleLimit = Config::Instance()->MotionScaleLimit.value_or_default();
}

void RCAS_Common::SetTimedShader(SharpenShader InShader)
{
    // Same names as the Method combo of the menu
    const char* name = "RCAS";

    switch (InShader)
    {
    case SharpenShader::DepthAware:
        name = "Depth Aware (RCAS)";
        break;
    case SharpenShader::LocalContrastDepthAware:
        name = "Depth Aware (DAS)";
        break;
    case SharpenShader::BabaNeural:
        name = "Neural (BaBa)";
        break;
    case SharpenShader::OptiSharpen:
        name = "OptiSharpen";
        break;
    default:
        break;
    }

    _timedShaderName = name;
}

void RCAS_Common::FillMotionConstants(InternalConstantsDA& OutConstants, const RcasConstants& InConstants)
{
    OutConstants.Sharpness = InConstants.Sharpness * 2.0f;
    OutConstants.MvScaleX = InConstants.MvScaleX;
    OutConstants.MvScaleY = InConstants.MvScaleY;

    OutConstants.DynamicSharpenEnabled = Config::Instance()->MotionSharpnessEnabled.value_or_default() ? 1 : 0;
    OutConstants.Debug = Config::Instance()->MotionSharpnessDebug.value_or_default() ? 3 : 0;
    OutConstants.MotionSharpness = Config::Instance()->MotionSharpness.value_or_default();
    OutConstants.MotionThreshold = Config::Instance()->MotionThreshold.value_or_default();
    OutConstants.MotionScaleLimit = Config::Instance()->MotionScaleLimit.value_or_default();

    OutConstants.DepthIsLinear = InConstants.DepthIsLinear ? 1 : 0;
    OutConstants.DepthIsReversed = InConstants.DepthIsReversed ? 1 : 0;
    OutConstants.DepthScale =
        Config::Instance()->DADepthScale.value_or(OutConstants.DepthIsLinear == 0 ? 35.0f : 250.0f);
    OutConstants.DepthBias =
        Config::Instance()->DADepthBias.value_or(OutConstants.DepthIsLinear == 0 ? 0.001f : 0.0015f);

    OutConstants.DepthLinearA = InConstants.CameraNear * InConstants.CameraFar;
    OutConstants.DepthLinearB = InConstants.CameraFar;
    OutConstants.DepthLinearC = InConstants.CameraFar - InConstants.CameraNear;

    OutConstants.DepthTextureScale = (float) OutConstants.DepthWidth / (float) OutConstants.OutputWidth;
    // true clamps to 0..1; unset: an SDR picture is clamped, an HDR one is not
    OutConstants.ClampOutput = Config::Instance()->DAClampOutput.value_or(!InConstants.IsHdr) ? 1 : 0;

    OutConstants.DisplaySizeMV =
        (OutConstants.MotionWidth == OutConstants.OutputWidth && OutConstants.MotionHeight == OutConstants.OutputHeight)
            ? 1
            : 0;
}

void RCAS_Common::FillMotionConstants(InternalConstantsBaba& OutConstants, const RcasConstants& InConstants)
{
    // Like the depth aware shaders: 0.5 is the ReShade shader's Intensity 1.0, 1.0 its maximum 2.0
    OutConstants.Sharpness = InConstants.Sharpness * 2.0f;
    OutConstants.EdgeResponse = std::clamp(Config::Instance()->BabaEdgeResponse.value_or_default(), -1.0f, 1.0f);
    OutConstants.Model = Config::Instance()->BabaModel.value_or_default();
    OutConstants.ViewMode = Config::Instance()->BabaDebugView.value_or_default();

    // HDR input is scene-linear: the shader gamma encodes its luma for the network. Off unless asked for: a game that
    // reports SDR can still send values above 1 (pre-tonemap colour), the shader scales for that
    OutConstants.HdrInput = InConstants.IsHdr ? 1 : 0;
    OutConstants.ClampOutput = Config::Instance()->DAClampOutput.value_or(false) ? 1 : 0;

    OutConstants.MvScaleX = InConstants.MvScaleX;
    OutConstants.MvScaleY = InConstants.MvScaleY;

    // No motion texture, nothing to read the motion from
    OutConstants.DynamicSharpenEnabled = (Config::Instance()->MotionSharpnessEnabled.value_or_default() &&
                                          OutConstants.MotionWidth > 0 && OutConstants.MotionHeight > 0)
                                             ? 1
                                             : 0;
    OutConstants.Debug = Config::Instance()->MotionSharpnessDebug.value_or_default() ? 1 : 0;
    OutConstants.MotionSharpness = Config::Instance()->MotionSharpness.value_or_default();
    OutConstants.MotionThreshold = Config::Instance()->MotionThreshold.value_or_default();
    OutConstants.MotionScaleLimit = Config::Instance()->MotionScaleLimit.value_or_default();

    OutConstants.DisplaySizeMV =
        (OutConstants.MotionWidth == OutConstants.OutputWidth && OutConstants.MotionHeight == OutConstants.OutputHeight)
            ? 1
            : 0;
}

int RCAS_Common::OptiClampVariant(int InVariant) { return std::clamp(InVariant, 0, kOptiVariantCount - 1); }

bool RCAS_Common::OptiIsFp16(int InVariant)
{
    int variant = OptiClampVariant(InVariant);
    return variant == 2 || variant == 3 || (variant >= 4 && (variant & 1) == 1);
}

int RCAS_Common::OptiFp32Variant(int InVariant)
{
    int variant = OptiClampVariant(InVariant);
    if (variant == 2 || variant == 3)
        return variant - 2;
    if (variant >= 4)
        return variant & ~1;
    return variant;
}

int RCAS_Common::OptiDx11Slot(int InVariant)
{
    int variant = OptiFp32Variant(InVariant);
    if (variant <= 1)
        return variant;
    return 2 + (variant - 4) / 2; // 4 -> 2 (V4p2), 6 -> 3 (B50-E1), 8 -> 4 (T-Sel)
}

const char* RCAS_Common::OptiVariantName(int InVariant)
{
    switch (InVariant)
    {
    case 0:
        return "Natural fp32";
    case 1:
        return "Crisp fp32";
    case 2:
        return "Natural fp16 packed";
    case 3:
        return "Crisp fp16 packed";
    case 4:
        return "V4p2 fp32";
    case 5:
        return "V4p2 fp16 packed";
    case 6:
        return "B50-E1 fp32";
    case 7:
        return "B50-E1 fp16 packed";
    case 8:
        return "T-Sel fp32";
    case 9:
        return "T-Sel fp16 packed";
    default:
        return "Natural fp32";
    }
}

const char* RCAS_Common::OptiDx11Name(int InSlot)
{
    switch (InSlot)
    {
    case 1:
        return "Crisp fp32";
    case 2:
        return "V4p2 fp32";
    case 3:
        return "B50-E1 fp32";
    case 4:
        return "T-Sel fp32";
    default:
        return "Natural fp32";
    }
}

void RCAS_Common::FillMotionConstantsOpti(InternalConstantsBaba& OutConstants, const RcasConstants& InConstants)
{
    // Same parameter block, strength mapping, clamp and motion values as Neural (BaBa)
    FillMotionConstants(OutConstants, InConstants);

    OutConstants.EdgeResponse = 0.0f;
    // The preset is compiled into each shader (OPTI_MODEL), Model only keeps the constants the same as before:
    // Crisp, B50-E1 and T-Sel are model 1 of their shader source, the others model 0
    const int variant = OptiClampVariant(Config::Instance()->OptiSharpenModel.value_or_default());
    OutConstants.Model = (variant == 1 || variant == 3 || variant >= 6) ? 1 : 0;
    OutConstants.ViewMode = std::clamp(Config::Instance()->OptiSharpenDebugView.value_or_default(), 0, 2);

    // The shader's maths is the same for SDR and HDR
    OutConstants.HdrInput = 0;
}
