// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// This file keeps the ids of the imaging component, so no library is needed for them.
#include <initguid.h>

#include "app/logo.h"

#include <objbase.h>
#include <wincodec.h>

namespace app {

namespace {

template <typename T>
class Held {
public:
    Held() = default;
    ~Held() {
        if (pointer_) pointer_->Release();
    }
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
    T** put() { return &pointer_; }
    T* get() const { return pointer_; }
    T* operator->() const { return pointer_; }

private:
    T* pointer_ = nullptr;
};

}  // namespace

void Logo::clear() {
    if (bitmap_) DeleteObject(bitmap_);
    bitmap_ = nullptr;
    width_ = 0;
    height_ = 0;
}

bool Logo::load(int width) {
    clear();
    const HRSRC found = FindResourceW(nullptr, L"LOGO", RT_RCDATA);
    if (!found) return false;
    const DWORD bytes = SizeofResource(nullptr, found);
    void* data = LockResource(LoadResource(nullptr, found));
    if (!data || bytes == 0 || width <= 0) return false;

    Held<IWICImagingFactory> factory;
    Held<IWICStream> stream;
    Held<IWICBitmapDecoder> decoder;
    Held<IWICBitmapFrameDecode> frame;
    Held<IWICFormatConverter> converter;
    Held<IWICBitmapScaler> scaler;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                                reinterpret_cast<void**>(factory.put()))) ||
        FAILED(factory->CreateStream(stream.put())) ||
        FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(data), bytes)) ||
        FAILED(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                decoder.put())) ||
        FAILED(decoder->GetFrame(0, frame.put())) || FAILED(factory->CreateFormatConverter(converter.put())) ||
        FAILED(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom)) ||
        FAILED(factory->CreateBitmapScaler(scaler.put()))) {
        return false;
    }
    UINT fullWidth = 0;
    UINT fullHeight = 0;
    if (FAILED(converter->GetSize(&fullWidth, &fullHeight)) || fullWidth == 0) return false;
    const int height = MulDiv(width, static_cast<int>(fullHeight), static_cast<int>(fullWidth));
    if (height <= 0 || FAILED(scaler->Initialize(converter.get(), static_cast<UINT>(width), static_cast<UINT>(height),
                                                 WICBitmapInterpolationModeFant))) {
        return false;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;  // the first row on top
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap) return false;
    const UINT row = static_cast<UINT>(width) * 4;
    if (FAILED(scaler->CopyPixels(nullptr, row, row * static_cast<UINT>(height), static_cast<BYTE*>(pixels)))) {
        DeleteObject(bitmap);
        return false;
    }
    bitmap_ = bitmap;
    width_ = width;
    height_ = height;
    return true;
}

void Logo::draw(HDC to, int x, int y) const {
    if (!bitmap_) return;
    const HDC from = CreateCompatibleDC(to);
    const HGDIOBJ before = SelectObject(from, bitmap_);
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    GdiAlphaBlend(to, x, y, width_, height_, from, 0, 0, width_, height_, blend);
    SelectObject(from, before);
    DeleteDC(from);
}

}  // namespace app
