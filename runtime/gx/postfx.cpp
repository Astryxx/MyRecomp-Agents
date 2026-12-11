// Post-processing of the game picture (F1 > Video > Post-processing). It runs at the internal
// resolution before the picture is scaled to the window. FXAA 3.11 smooths the edges that MSAA
// does not change, for example leaves and fences. A contrast-adaptive filter sharpens the picture,
// as AMD CAS does. The two are off by default.
//
// Code from other projects in this file (packaging/NOTICES-windows.txt and NOTICES-linux.txt
// have the same notices):
//
// fxaa() is a shorter port of the quality version of FXAA 3.11 by Timothy Lottes. NVIDIA
// publishes FXAA under this license:
//
//   Copyright (c) 2015-21, NVIDIA CORPORATION. All rights reserved.
//
//   Redistribution and use in source and binary forms, with or without
//   modification, are permitted provided that the following conditions
//   are met:
//    * Redistributions of source code must retain the above copyright
//      notice, this list of conditions and the following disclaimer.
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//    * Neither the name of NVIDIA CORPORATION nor the names of its
//      contributors may be used to endorse or promote products derived
//      from this software without specific prior written permission.
//
//   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS "AS IS" AND ANY
//   EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
//   IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
//   PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
//   CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
//   EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
//   PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
//   PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
//   OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
//   (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
//   OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
// sharpen() is based on CasFilter in ffx_cas.h 1.20190610 of AMD FidelityFX CAS, which has this
// notice:
//
//   Copyright (c) 2017-2019 Advanced Micro Devices, Inc. All rights reserved.
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
//   files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
//   modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
//   Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
//   Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
//   WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE AUTHORS OR
//   COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
//   ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
#include "postfx.h"
#include "video.h"
#include "../config.h"
#include "../log.h"

#include <SDL3/SDL.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace
{
const char* kPostHLSL = R"(
cbuffer C : register(b0) { float4 uvRect; float4 rcpFrame; float4 params; };
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

// one triangle that covers the target; uv spans uvRect of the source
V vs(uint id : SV_VertexID)
{
    V o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.pos = float4(t.x * 2 - 1, 1 - t.y * 2, 0, 1);
    o.uv = uvRect.xy + t * (uvRect.zw - uvRect.xy);
    return o;
}

float3 Rgb(float2 uv) { return tex.SampleLevel(samp, uv, 0).rgb; }
float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float LumaAt(float2 uv) { return Luma(Rgb(uv)); }

// FXAA 3.11, quality variant (Timothy Lottes, NVIDIA), on the gamma-space picture; the edge
// search takes up to 12 steps, growing as in the high quality presets
float4 fxaa(V i) : SV_Target
{
    float2 px = rcpFrame.xy;
    float2 uv = i.uv;
    float3 rgbM = Rgb(uv);
    float lumaM = Luma(rgbM);
    float lumaN = LumaAt(uv + float2(0, -px.y));
    float lumaS = LumaAt(uv + float2(0, px.y));
    float lumaW = LumaAt(uv + float2(-px.x, 0));
    float lumaE = LumaAt(uv + float2(px.x, 0));
    float maxL = max(max(lumaN, lumaS), max(lumaW, max(lumaE, lumaM)));
    float minL = min(min(lumaN, lumaS), min(lumaW, min(lumaE, lumaM)));
    float range = maxL - minL;
    if (range < max(0.0312, maxL * 0.125))   // edge threshold min / edge threshold
        return float4(rgbM, 1);
    float lumaNW = LumaAt(uv + float2(-px.x, -px.y));
    float lumaNE = LumaAt(uv + float2(px.x, -px.y));
    float lumaSW = LumaAt(uv + float2(-px.x, px.y));
    float lumaSE = LumaAt(uv + float2(px.x, px.y));
    float lumaNS = lumaN + lumaS, lumaWE = lumaW + lumaE;
    float lumaNWSW = lumaNW + lumaSW, lumaNESE = lumaNE + lumaSE;
    float lumaNWNE = lumaNW + lumaNE, lumaSWSE = lumaSW + lumaSE;
    float edgeHorz = abs(-2 * lumaW + lumaNWSW) + abs(-2 * lumaM + lumaNS) * 2 + abs(-2 * lumaE + lumaNESE);
    float edgeVert = abs(-2 * lumaS + lumaSWSE) + abs(-2 * lumaM + lumaWE) * 2 + abs(-2 * lumaN + lumaNWNE);
    bool horzSpan = edgeHorz >= edgeVert;

    float subpixC = saturate(abs(((lumaNS + lumaWE) * 2 + lumaNWSW + lumaNESE) / 12 - lumaM) / range);
    float subpixF = (-2 * subpixC + 3) * subpixC * subpixC;
    float subpixH = subpixF * subpixF * 0.75;   // subpixel quality

    float lengthSign = horzSpan ? px.y : px.x;
    if (!horzSpan) { lumaN = lumaW; lumaS = lumaE; }
    float gradientN = lumaN - lumaM, gradientS = lumaS - lumaM;
    float lumaNN = lumaN + lumaM, lumaSS = lumaS + lumaM;
    bool pairN = abs(gradientN) >= abs(gradientS);
    float gradient = max(abs(gradientN), abs(gradientS));
    if (pairN) lengthSign = -lengthSign;
    else lumaNN = lumaSS;

    float2 posB = uv;
    float2 offNP = horzSpan ? float2(px.x, 0) : float2(0, px.y);
    if (horzSpan) posB.y += lengthSign * 0.5;
    else posB.x += lengthSign * 0.5;
    float2 posN = posB - offNP, posP = posB + offNP;
    float lumaEndN = LumaAt(posN) - lumaNN * 0.5, lumaEndP = LumaAt(posP) - lumaNN * 0.5;
    float gradientScaled = gradient * 0.25;
    bool lumaMLTZero = lumaM - lumaNN * 0.5 < 0;
    bool doneN = abs(lumaEndN) >= gradientScaled, doneP = abs(lumaEndP) >= gradientScaled;
    static const float kStep[11] = { 1.5, 2, 2, 2, 2, 4, 8, 8, 8, 8, 8 };
    [loop] for (int k = 0; k < 11 && !(doneN && doneP); k++)
    {
        if (!doneN)
        {
            posN -= offNP * kStep[k];
            lumaEndN = LumaAt(posN) - lumaNN * 0.5;
            doneN = abs(lumaEndN) >= gradientScaled;
        }
        if (!doneP)
        {
            posP += offNP * kStep[k];
            lumaEndP = LumaAt(posP) - lumaNN * 0.5;
            doneP = abs(lumaEndP) >= gradientScaled;
        }
    }
    float dstN = horzSpan ? uv.x - posN.x : uv.y - posN.y;
    float dstP = horzSpan ? posP.x - uv.x : posP.y - uv.y;
    bool directionN = dstN < dstP;
    bool goodSpan = directionN ? (lumaEndN < 0) != lumaMLTZero : (lumaEndP < 0) != lumaMLTZero;
    float pixelOffset = goodSpan ? 0.5 - min(dstN, dstP) / (dstN + dstP) : 0;
    float offset = max(pixelOffset, subpixH);
    if (horzSpan) uv.y += offset * lengthSign;
    else uv.x += offset * lengthSign;
    return float4(Rgb(uv), 1);
}

// Contrast-adaptive sharpening, based on AMD FidelityFX CAS. The filter is weaker where the
// contrast is already high, to prevent halos at edges. params.x: strength, 0 to 1.
float4 sharpen(V i) : SV_Target
{
    float2 px = rcpFrame.xy;
    float3 a = Rgb(i.uv + float2(-px.x, -px.y)), b = Rgb(i.uv + float2(0, -px.y)), c = Rgb(i.uv + float2(px.x, -px.y));
    float3 d = Rgb(i.uv + float2(-px.x, 0)), e = Rgb(i.uv), f = Rgb(i.uv + float2(px.x, 0));
    float3 g = Rgb(i.uv + float2(-px.x, px.y)), h = Rgb(i.uv + float2(0, px.y)), k = Rgb(i.uv + float2(px.x, px.y));
    float3 mn = min(min(min(d, e), min(f, b)), h);
    float3 mx = max(max(max(d, e), max(f, b)), h);
    mn += min(mn, min(min(a, c), min(g, k)));   // the corners soften the estimate
    mx += max(mx, max(max(a, c), max(g, k)));
    float3 amp = sqrt(saturate(min(mn, 2.0 - mx) / max(mx, 1e-5)));
    float3 w = amp * (-1.0 / lerp(8.0, 5.0, params.x));
    float3 o = (b * w + d * w + f * w + h * w + e) / (1.0 + 4.0 * w);
    return float4(saturate(o), 1);
}
)";

ID3D11VertexShader* s_vs = nullptr;
ID3D11PixelShader* s_fxaaPS = nullptr;
ID3D11PixelShader* s_sharpenPS = nullptr;
ID3D11Buffer* s_cb = nullptr;
ID3D11SamplerState* s_sampler = nullptr;
ID3D11RasterizerState* s_rs = nullptr;
bool s_initTried = false, s_ok = false;

struct Target
{
    ID3D11Texture2D* tex = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    int w = 0, h = 0;

    bool Ensure(int width, int height)
    {
        if (tex && w == width && h == height) return true;
        Release();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = width; td.Height = height; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_device->CreateTexture2D(&td, nullptr, &tex)) || FAILED(g_device->CreateRenderTargetView(tex, nullptr, &rtv)) ||
            FAILED(g_device->CreateShaderResourceView(tex, nullptr, &srv)))
        {
            Release();
            return false;
        }
        w = width;
        h = height;
        return true;
    }
    void Release()
    {
        if (srv) srv->Release();
        if (rtv) rtv->Release();
        if (tex) tex->Release();
        srv = nullptr; rtv = nullptr; tex = nullptr;
        w = h = 0;
    }
};
Target s_targets[2];

ID3DBlob* Compile(const char* entry, const char* target)
{
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hr = D3DCompile(kPostHLSL, strlen(kPostHLSL), "postfx", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                            &blob, &err);
    if (FAILED(hr)) LOG_ERROR("post-processing shader {} failed to compile: {}", entry, err ? (const char*)err->GetBufferPointer() : "?");
    if (err) err->Release();
    return SUCCEEDED(hr) ? blob : nullptr;
}

bool Init()
{
    s_initTried = true;
    ID3DBlob* vs = Compile("vs", "vs_5_0");
    ID3DBlob* fx = Compile("fxaa", "ps_5_0");
    ID3DBlob* sh = Compile("sharpen", "ps_5_0");
    bool ok = vs && fx && sh &&
              SUCCEEDED(g_device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &s_vs)) &&
              SUCCEEDED(g_device->CreatePixelShader(fx->GetBufferPointer(), fx->GetBufferSize(), nullptr, &s_fxaaPS)) &&
              SUCCEEDED(g_device->CreatePixelShader(sh->GetBufferPointer(), sh->GetBufferSize(), nullptr, &s_sharpenPS));
    for (ID3DBlob* b : { vs, fx, sh })
        if (b) b->Release();
    if (!ok) return false;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 48;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    return SUCCEEDED(g_device->CreateBuffer(&bd, nullptr, &s_cb)) && SUCCEEDED(g_device->CreateSamplerState(&smp, &s_sampler)) &&
           SUCCEEDED(g_device->CreateRasterizerState(&rs, &s_rs));
}

// One pass: src (its region u0..v1, sw x sh texels) into dst, which has the region's size.
void Pass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* src, const float uv[4], int sw, int sh, Target& dst, float strength)
{
    float cb[12] = { uv[0], uv[1], uv[2], uv[3], 1.0f / sw, 1.0f / sh, 0, 0, strength, 0, 0, 0 };
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(g_ctx->Map(s_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, cb, sizeof(cb));
    g_ctx->Unmap(s_cb, 0);
    D3D11_VIEWPORT vp{ 0, 0, (float)dst.w, (float)dst.h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->OMSetRenderTargets(1, &dst.rtv, nullptr);
    g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(nullptr, 0);
    g_ctx->RSSetState(s_rs);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(s_vs, nullptr, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &s_cb);
    g_ctx->GSSetShader(nullptr, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetConstantBuffers(0, 1, &s_cb);
    g_ctx->PSSetShaderResources(0, 1, &src);
    g_ctx->PSSetSamplers(0, 1, &s_sampler);
    g_ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    g_ctx->PSSetShaderResources(0, 1, &none);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
}
}   // namespace

ID3D11ShaderResourceView* PostFx_Apply(ID3D11ShaderResourceView* srv, float& u0, float& v0, float& u1, float& v1)
{
    const bool fxaa = g_config.fxaa;
    const float sharpen = std::clamp(g_config.sharpen, 0, 100) * 0.01f;
    // Test aid for the automatic resolution on a fast graphics card: BKR_GPU_STRESS=<n> adds n
    // full-screen passes to each frame and discards the result. BKR_GPU_STRESS_SECONDS=<s> stops
    // this after s seconds.
    static const int stressPasses = [] { const char* e = getenv("BKR_GPU_STRESS"); return e ? std::clamp(atoi(e), 0, 1000) : 0; }();
    static const uint64_t stressUntil = [] { const char* e = getenv("BKR_GPU_STRESS_SECONDS"); return e ? atoi(e) * 1000ull : ~0ull; }();
    const int stress = stressPasses && SDL_GetTicks() < stressUntil ? stressPasses : 0;
    if (!srv || (!fxaa && sharpen <= 0 && !stress)) return srv;
    if (!s_initTried && !(s_ok = Init())) LOG_WARN("post-processing is off: its shaders could not be made");
    if (!s_ok) return srv;
    ID3D11Resource* res = nullptr;
    srv->GetResource(&res);
    D3D11_TEXTURE2D_DESC sd{};
    ((ID3D11Texture2D*)res)->GetDesc(&sd);
    res->Release();
    // the passes work on the picture's region only, at its size in texels
    const int w = std::max(1, (int)std::lround((u1 - u0) * sd.Width));
    const int h = std::max(1, (int)std::lround((v1 - v0) * sd.Height));
    float uv[4] = { u0, v0, u1, v1 };
    int sw = (int)sd.Width, sh = (int)sd.Height;
    if (stress && s_targets[1].Ensure(w, h))
        for (int i = 0; i < stress; i++) Pass(s_sharpenPS, srv, uv, sw, sh, s_targets[1], 1.0f);
    int next = 0;
    if (fxaa && s_targets[next].Ensure(w, h))
    {
        Pass(s_fxaaPS, srv, uv, sw, sh, s_targets[next], 0);
        srv = s_targets[next].srv;
        uv[0] = uv[1] = 0; uv[2] = uv[3] = 1;
        sw = w; sh = h;
        next = 1;
    }
    if (sharpen > 0 && s_targets[next].Ensure(w, h))
    {
        Pass(s_sharpenPS, srv, uv, sw, sh, s_targets[next], sharpen);
        srv = s_targets[next].srv;
        uv[0] = uv[1] = 0; uv[2] = uv[3] = 1;
    }
    u0 = uv[0]; v0 = uv[1]; u1 = uv[2]; v1 = uv[3];
    return srv;
}
