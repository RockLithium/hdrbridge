#pragma once

#include "hdr_preview_tiles.h"
#include <QFile>
#include <QSize>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace quick::mipmap {
using Microsoft::WRL::ComPtr;

// D3D mip extents round down. Reserve just enough space for ceil-halved
// levels, then restrict every sample to its logical rectangle.
inline QSize allocation(QSize size) {
    int step = 1;
    while (std::max(size.width(), size.height()) > 64 * step) step *= 2;
    auto padded = [step](int n) {
        int align = step;
        while (align > 1 && n <= align / 2) align /= 2;
        return (n + align - 1) & -align;
    };
    return {padded(size.width()), padded(size.height())};
}

inline ComPtr<ID3DBlob> compile(bool fp32) {
    QFile source(":/mipmap.hlsl");
    if (!source.open(QIODevice::ReadOnly)) return {};
    const auto code = source.readAll();
    const D3D_SHADER_MACRO defs[] = {{"ROUND16","1"},{nullptr,nullptr}};
    ComPtr<ID3DBlob> bytes, error;
    if (FAILED(D3DCompile(code.constData(), code.size(), "mipmap", fp32 ? nullptr : defs, nullptr,
                          "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &bytes, &error))) {
        if (error) qWarning("%s", static_cast<const char*>(error->GetBufferPointer()));
        return {};
    }
    return bytes;
}

inline bool generate(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* texture,
                     UINT width, UINT height, bool fp32) {
    if (std::max(width, height) <= 64) return true;
    static const auto half = compile(false);
    static const auto full = compile(true);
    const auto& code = fp32 ? full : half;
    ComPtr<ID3D11ComputeShader> shader;
    if (!code || FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(),
                                                    nullptr, &shader))) return false;
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = 16;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> params;
    if (FAILED(device->CreateBuffer(&desc, nullptr, &params))) return false;
    D3D11_TEXTURE2D_DESC surface{};
    texture->GetDesc(&surface);
    D3D11_SHADER_RESOURCE_VIEW_DESC in{};
    in.Format = surface.Format;
    in.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    in.Texture2D.MipLevels = 1;
    D3D11_UNORDERED_ACCESS_VIEW_DESC out{};
    out.Format = surface.Format;
    out.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11ComputeShader> oldShader;
    ComPtr<ID3D11ShaderResourceView> oldInput;
    ComPtr<ID3D11UnorderedAccessView> oldOutput;
    ComPtr<ID3D11Buffer> oldBuffer;
    ctx->CSGetShader(&oldShader, nullptr, nullptr);
    ctx->CSGetShaderResources(0, 1, &oldInput);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldOutput);
    ctx->CSGetConstantBuffers(0, 1, &oldBuffer);
    ctx->CSSetShader(shader.Get(), nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, params.GetAddressOf());
    bool ok = true;
    for (UINT i = 1; std::max(width, height) > 64; ++i) {
        ComPtr<ID3D11ShaderResourceView> src;
        ComPtr<ID3D11UnorderedAccessView> dst;
        in.Texture2D.MostDetailedMip = i - 1;
        out.Texture2D.MipSlice = i;
        if (FAILED(device->CreateShaderResourceView(texture, &in, &src)) ||
            FAILED(device->CreateUnorderedAccessView(texture, &out, &dst))) {
            ok = false;
            break;
        }
        const UINT extent[] = {width, height, 0, 0};
        ctx->UpdateSubresource(params.Get(), 0, nullptr, extent, 0, 0);
        ctx->CSSetShaderResources(0, 1, src.GetAddressOf());
        ctx->CSSetUnorderedAccessViews(0, 1, dst.GetAddressOf(), nullptr);
        width = (width + 1) / 2;
        height = (height + 1) / 2;
        ctx->Dispatch((width + 15) / 16, (height + 7) / 8, 1);
        ID3D11UnorderedAccessView* none = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
    }
    ctx->CSSetShaderResources(0, 1, oldInput.GetAddressOf());
    ctx->CSSetUnorderedAccessViews(0, 1, oldOutput.GetAddressOf(), nullptr);
    ctx->CSSetConstantBuffers(0, 1, oldBuffer.GetAddressOf());
    ctx->CSSetShader(oldShader.Get(), nullptr, 0);
    return ok;
}

// Filter straight-alpha pixels before premultiplying for interpolation.
// Retain at most two adjacent CPU levels, even for a large transparent image.
template<class T>
void uploadCpu(ID3D11DeviceContext* ctx, ID3D11Texture2D* texture, const std::vector<T>& rgba,
               UINT w, UINT h, bool alpha) {
    using namespace hdrbridge::preview;
    MipLevel current;
    for (UINT i = 0;; ++i) {
        const auto& src = i ? current.pixels<T>() : rgba;
        MipLevel next;
        if (std::max(w, h) > 64) next = downsample_2x_rgba(w, h, src.data());
        if (i || alpha) {
            if (alpha && i) premultiply_for_upload(current.pixels<T>());
            const UINT rows = alpha && !i ? std::max(1u, 262144u / w) : h;
            std::vector<T> scratch;
            for (UINT y = 0; y < h; y += rows) {
                const auto end = std::min(y + rows, h);
                const T* data = src.data() + size_t(y) * w * 4;
                if (alpha && !i) {
                    scratch.assign(data, data + size_t(end - y) * w * 4);
                    premultiply_for_upload(scratch);
                    data = scratch.data();
                }
                D3D11_BOX box{0, y, 0, w, end, 1};
                ctx->UpdateSubresource(texture, i, &box, data, w * 4 * sizeof(T), 0);
            }
        }
        if (!next.width) break;
        w = next.width;
        h = next.height;
        current = std::move(next);
    }
}
} // namespace quick::mipmap
