#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d9.h>
#include <cstdint>

namespace ui {

class Renderer {
public:
    static void OnLostDevice();
    static void ReleaseAll();
    static void SetBorderHue(uint16_t hueDegrees);

    static void DrawFilledRect(IDirect3DDevice9* dev, float x, float y, float w, float h, D3DCOLOR color);
    static void DrawGradientRectV(IDirect3DDevice9* dev, float x, float y, float w, float h, D3DCOLOR topColor, D3DCOLOR bottomColor);
    static void DrawRectOutline(IDirect3DDevice9* dev, float x, float y, float w, float h, D3DCOLOR color, float thickness = 1.0f);
    static void DrawLockIcon(IDirect3DDevice9* dev, float x, float y, D3DCOLOR bodyColor, D3DCOLOR shackleColor);
    static void DrawSearchIcon(IDirect3DDevice9* dev, float x, float y, D3DCOLOR color);
    static void DrawClearIcon(IDirect3DDevice9* dev, float x, float y, D3DCOLOR color);
    static void DrawLockButtonSprite(IDirect3DDevice9* dev, float x, float y, bool active, bool hovered, bool pressed);
    static void DrawRowLockButtonSprite(IDirect3DDevice9* dev, float x, float y, bool locked, bool hovered, bool pressed, bool mirrorX = false);
    static void DrawSlotLockCorners(IDirect3DDevice9* dev, float x, float y, float w, float h, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawSlotLockSpanFrame(IDirect3DDevice9* dev, float x, float y, float w, float h, bool withCenterClasps, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawColorPopoverBg(IDirect3DDevice9* dev, float x, float y);
    static void DrawColorPopoverClose(IDirect3DDevice9* dev, float x, float y, bool hovered, bool pressed);
    static void DrawColorPopoverSwatch(IDirect3DDevice9* dev, float x, float y, D3DCOLOR fillColor, bool selected);
    static void DrawColorPopoverSlider(IDirect3DDevice9* dev, float x, float y, uint16_t curHue);
    static void DrawStackCount(IDirect3DDevice9* dev, uint16_t count, float rightX, float bottomY, D3DCOLOR color = 0xFFFFFFFFu);
    static void DrawTextureRect(IDirect3DDevice9* dev, IDirect3DTexture9* tex, float x, float y, float w, float h, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawTextureSubRect(IDirect3DDevice9* dev, IDirect3DTexture9* tex, float texW, float texH,
                                   float x, float y, float w, float h,
                                   int srcX, int srcY, int srcW, int srcH, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawThreeSliceH(IDirect3DDevice9* dev, IDirect3DTexture9* tex, float texW, float texH,
                                float x, float y, float w, float h,
                                int srcX, int srcY, int srcW, int srcH, int capW, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawNineSlice(IDirect3DDevice9* dev, IDirect3DTexture9* tex, float texW, float texH,
                              float x, float y, float w, float h,
                              int srcX, int srcY, int srcW, int srcH,
                              int padL, int padT, int padR, int padB, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawTimerSkillIcon(IDirect3DDevice9* dev, float x, float y, float w, float h,
                                   bool active, bool showDot = true, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawTimerUiSubRect(IDirect3DDevice9* dev, float x, float y, float w, float h,
                                   int srcX, int srcY, int srcW, int srcH, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawCoopHudSubRect(IDirect3DDevice9* dev, float x, float y, float w, float h,
                                   int srcX, int srcY, int srcW, int srcH, D3DCOLOR tint = 0xFFFFFFFFu);
    static void DrawActionBarKeyLabel(IDirect3DDevice9* dev, int menuSlotIdx, float slotX, float slotY);
    static void DrawTextLabel(IDirect3DDevice9* dev, const wchar_t* text, float x, float y, D3DCOLOR color, bool bold = false, bool shadow = true);
    static void DrawOutlinedTextLabel(IDirect3DDevice9* dev, const wchar_t* text, float x, float y,
                                      D3DCOLOR color, D3DCOLOR outlineColor = 0xE8000000u, bool bold = false);
    static void MeasureTextLabel(const wchar_t* text, bool bold, int& outW, int& outH);
};

} // namespace ui
