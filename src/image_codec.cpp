#include "a3fr/image_codec.hpp"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace a3fr::codec {

namespace {

struct ComScope {
    bool initialized = false;
    ComScope() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized = (hr == S_OK || hr == S_FALSE);
    }
    ~ComScope() {
        if (initialized) {
            CoUninitialize();
        }
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
};

} // namespace

EncodeResult CompressFileToJpeg(
    const std::filesystem::path& filePath,
    uint32_t maxDim,
    float quality,
    const CropRect& crop) {
    EncodeResult res;
    ComScope com;

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        res.errorCode = "wic_init_failed";
        return res;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromFilename(
        filePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(hr) || !decoder) {
        res.errorCode = "decode_failed";
        return res;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) {
        res.errorCode = "frame_failed";
        return res;
    }

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0) {
        res.errorCode = "invalid_dimensions";
        return res;
    }

    ComPtr<IWICBitmapSource> source = frame;
    UINT curW = srcW;
    UINT curH = srcH;

    // Optional normalized crop matching the phone viewfinder rectangle.
    if (crop.enabled && crop.w > 0.05f && crop.h > 0.05f) {
        const float cx = std::clamp(crop.x, 0.0f, 0.95f);
        const float cy = std::clamp(crop.y, 0.0f, 0.95f);
        const float cw = std::clamp(crop.w, 0.05f, 1.0f - cx);
        const float ch = std::clamp(crop.h, 0.05f, 1.0f - cy);

        WICRect rc;
        rc.X = static_cast<INT>(cx * static_cast<float>(srcW));
        rc.Y = static_cast<INT>(cy * static_cast<float>(srcH));
        rc.Width = (std::max)(1, static_cast<INT>(cw * static_cast<float>(srcW)));
        rc.Height = (std::max)(1, static_cast<INT>(ch * static_cast<float>(srcH)));
        if (rc.X + rc.Width > static_cast<INT>(srcW)) {
            rc.Width = static_cast<INT>(srcW) - rc.X;
        }
        if (rc.Y + rc.Height > static_cast<INT>(srcH)) {
            rc.Height = static_cast<INT>(srcH) - rc.Y;
        }

        ComPtr<IWICBitmapClipper> clipper;
        hr = factory->CreateBitmapClipper(&clipper);
        if (SUCCEEDED(hr) && clipper && SUCCEEDED(clipper->Initialize(source.Get(), &rc))) {
            source = clipper;
            curW = static_cast<UINT>(rc.Width);
            curH = static_cast<UINT>(rc.Height);
        }
    }

    UINT dstW = curW;
    UINT dstH = curH;

    if (maxDim > 0 && (curW > maxDim || curH > maxDim)) {
        const double ratio = static_cast<double>(maxDim) / static_cast<double>((std::max)(curW, curH));
        dstW = (std::max)(1u, static_cast<UINT>(curW * ratio));
        dstH = (std::max)(1u, static_cast<UINT>(curH * ratio));

        ComPtr<IWICBitmapScaler> scaler;
        hr = factory->CreateBitmapScaler(&scaler);
        if (FAILED(hr) || FAILED(scaler->Initialize(source.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
            res.errorCode = "scale_failed";
            return res;
        }
        source = scaler;
    }

    ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(&converter);
    if (FAILED(hr) || FAILED(converter->Initialize(
            source.Get(),
            GUID_WICPixelFormat24bppBGR,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom))) {
        res.errorCode = "convert_failed";
        return res;
    }

    ComPtr<IStream> memStream;
    hr = CreateStreamOnHGlobal(nullptr, TRUE, &memStream);
    if (FAILED(hr) || !memStream) {
        res.errorCode = "stream_failed";
        return res;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder);
    if (FAILED(hr) || FAILED(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache))) {
        res.errorCode = "encoder_init_failed";
        return res;
    }

    ComPtr<IWICBitmapFrameEncode> frameEnc;
    ComPtr<IPropertyBag2> props;
    hr = encoder->CreateNewFrame(&frameEnc, &props);
    if (FAILED(hr) || !frameEnc) {
        res.errorCode = "encoder_frame_failed";
        return res;
    }

    if (props) {
        PROPBAG2 opt = {};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT var;
        VariantInit(&var);
        var.vt = VT_R4;
        var.fltVal = std::clamp(quality, 0.1f, 1.0f);
        props->Write(1, &opt, &var);
    }

    if (FAILED(frameEnc->Initialize(props.Get())) ||
        FAILED(frameEnc->SetSize(dstW, dstH))) {
        res.errorCode = "encoder_config_failed";
        return res;
    }

    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    frameEnc->SetPixelFormat(&fmt);

    if (FAILED(frameEnc->WriteSource(converter.Get(), nullptr)) ||
        FAILED(frameEnc->Commit()) ||
        FAILED(encoder->Commit())) {
        res.errorCode = "encode_failed";
        return res;
    }

    HGLOBAL hGlobal = nullptr;
    if (FAILED(GetHGlobalFromStream(memStream.Get(), &hGlobal)) || !hGlobal) {
        res.errorCode = "stream_extract_failed";
        return res;
    }

    const SIZE_T byteLen = GlobalSize(hGlobal);
    const void* locked = GlobalLock(hGlobal);
    if (!locked || byteLen == 0) {
        if (locked) {
            GlobalUnlock(hGlobal);
        }
        res.errorCode = "empty_output";
        return res;
    }

    res.jpegBytes.resize(byteLen);
    std::memcpy(res.jpegBytes.data(), locked, byteLen);
    GlobalUnlock(hGlobal);

    res.ok = true;
    res.width = dstW;
    res.height = dstH;
    return res;
}

} // namespace a3fr::codec
