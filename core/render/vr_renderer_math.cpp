#include "turismo/renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "render_internal.h"
#include "ui_bitmap_font.h"

namespace turismo {

namespace {

void flipRgbaVertical(RgbaTexture& tex) {
    if (!tex.valid() || tex.height <= 1) {
        return;
    }
    const size_t rowBytes = static_cast<size_t>(tex.width) * 4;
    std::vector<uint8_t> tmp(rowBytes);
    for (int y = 0; y < tex.height / 2; ++y) {
        uint8_t* top = tex.rgba.data() + static_cast<size_t>(y) * rowBytes;
        uint8_t* bot = tex.rgba.data() + static_cast<size_t>(tex.height - 1 - y) * rowBytes;
        std::memcpy(tmp.data(), top, rowBytes);
        std::memcpy(top, bot, rowBytes);
        std::memcpy(bot, tmp.data(), rowBytes);
    }
}

std::string formatLapTimer(double sec) {
    if (sec <= 0.0 || !std::isfinite(sec)) {
        return "--:--.---";
    }
    const int totalMs = static_cast<int>(std::llround(sec * 1000.0));
    const int mins = (totalMs / 60000) % 100;
    const int secs = (totalMs / 1000) % 60;
    const int ms = totalMs % 1000;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d.%03d", mins, secs, ms);
    return buf;
}

using render_internal::blendPixelRgba;
using render_internal::drawCircleRgba;
using render_internal::drawLineRgba;
using render_internal::drawTextRgba;
using render_internal::fillRectRgba;
using render_internal::strokeRectRgba;

void ensureRgbaCanvas(RgbaTexture& tex, int w, int h, bool zeroFill) {
    tex.width = w;
    tex.height = h;
    const size_t totalBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    if (tex.rgba.size() != totalBytes) {
        tex.rgba.resize(totalBytes);
    }
    if (zeroFill && totalBytes > 0) {
        std::memset(tex.rgba.data(), 0, totalBytes);
    }
}

void copyRgbaCanvas(RgbaTexture& dst, const RgbaTexture& src) {
    dst.width = src.width;
    dst.height = src.height;
    const size_t totalBytes = src.rgba.size();
    if (dst.rgba.size() != totalBytes) {
        dst.rgba.resize(totalBytes);
    }
    if (totalBytes > 0) {
        std::memcpy(dst.rgba.data(), src.rgba.data(), totalBytes);
    }
}

void fillRectFast(RgbaTexture& tex, int x, int y, int w, int h, ColorRgba8 c) {
    if (c.a == 0) {
        return;
    }
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(tex.width, x + w);
    const int y1 = std::min(tex.height, y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    const size_t rowStride = static_cast<size_t>(tex.width) * 4u;
    const int spanW = x1 - x0;
    if (c.a == 255) {
        uint32_t packed = 0;
        const uint8_t bytes[4] = {c.r, c.g, c.b, 255};
        std::memcpy(&packed, bytes, 4);
        for (int py = y0; py < y1; ++py) {
            auto* row32 = reinterpret_cast<uint32_t*>(
                tex.rgba.data() + static_cast<size_t>(py) * rowStride + static_cast<size_t>(x0) * 4u);
            std::fill_n(row32, spanW, packed);
        }
        return;
    }
    const uint32_t sa = c.a;
    const uint32_t invSa = 255u - sa;
    const uint32_t sr = static_cast<uint32_t>(c.r) * sa;
    const uint32_t sg = static_cast<uint32_t>(c.g) * sa;
    const uint32_t sb = static_cast<uint32_t>(c.b) * sa;
    for (int py = y0; py < y1; ++py) {
        uint8_t* p = tex.rgba.data() + static_cast<size_t>(py) * rowStride + static_cast<size_t>(x0) * 4u;
        for (int i = 0; i < spanW; ++i, p += 4) {
            const uint32_t da = p[3];
            if (da == 255u) {
                p[0] = static_cast<uint8_t>(render_internal::div255Fast(sr + static_cast<uint32_t>(p[0]) * invSa));
                p[1] = static_cast<uint8_t>(render_internal::div255Fast(sg + static_cast<uint32_t>(p[1]) * invSa));
                p[2] = static_cast<uint8_t>(render_internal::div255Fast(sb + static_cast<uint32_t>(p[2]) * invSa));
            } else if (da >= 240u) {
                p[0] = static_cast<uint8_t>(render_internal::div255Fast(sr + static_cast<uint32_t>(p[0]) * invSa));
                p[1] = static_cast<uint8_t>(render_internal::div255Fast(sg + static_cast<uint32_t>(p[1]) * invSa));
                p[2] = static_cast<uint8_t>(render_internal::div255Fast(sb + static_cast<uint32_t>(p[2]) * invSa));
                p[3] = static_cast<uint8_t>(std::min<uint32_t>(255u, sa + render_internal::div255Fast(da * invSa)));
            } else if (da == 0u) {
                p[0] = c.r;
                p[1] = c.g;
                p[2] = c.b;
                p[3] = c.a;
            } else {
                render_internal::blendPixelPtr(p, c);
            }
        }
    }
}

void strokeRectFast(RgbaTexture& tex, int x, int y, int w, int h, int thickness, ColorRgba8 c) {
    fillRectFast(tex, x, y, w, thickness, c);
    fillRectFast(tex, x, y + h - thickness, w, thickness, c);
    fillRectFast(tex, x, y + thickness, thickness, std::max(0, h - thickness * 2), c);
    fillRectFast(tex, x + w - thickness, y + thickness, thickness, std::max(0, h - thickness * 2), c);
}

void blitRgbaBilinear(RgbaTexture& dst,
                      const RgbaTexture& src,
                      int dstX,
                      int dstY,
                      int dstW,
                      int dstH,
                      float alphaScale = 1.0f) {
    if (!dst.valid() || !src.valid() || dstW <= 0 || dstH <= 0 || alphaScale <= 0.0f) {
        return;
    }
    const int dx0 = std::max(0, -dstX);
    const int dx1 = std::min(dstW, dst.width - dstX);
    const int dy0 = std::max(0, -dstY);
    const int dy1 = std::min(dstH, dst.height - dstY);
    if (dx0 >= dx1 || dy0 >= dy1) {
        return;
    }

    const int spanW = dx1 - dx0;
    std::vector<int> x0Lut(spanW);
    std::vector<int> x1Lut(spanW);
    std::vector<uint32_t> wxLut(spanW);
    for (int i = 0; i < spanW; ++i) {
        const int dx = dx0 + i;
        const float fx = ((static_cast<float>(dx) + 0.5f) / static_cast<float>(dstW)) * static_cast<float>(src.width) - 0.5f;
        const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, src.width - 1);
        x0Lut[i] = x0;
        x1Lut[i] = std::clamp(x0 + 1, 0, src.width - 1);
        const float tx = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);
        wxLut[i] = static_cast<uint32_t>(std::lround(tx * 256.0f));
    }

    const uint32_t alphaQ = static_cast<uint32_t>(std::lround(std::clamp(alphaScale, 0.0f, 1.0f) * 256.0f));
    const size_t srcStride = static_cast<size_t>(src.width) * 4;
    const size_t dstStride = static_cast<size_t>(dst.width) * 4;

    for (int dy = dy0; dy < dy1; ++dy) {
        const int py = dstY + dy;
        const float fy = ((static_cast<float>(dy) + 0.5f) / static_cast<float>(dstH)) * static_cast<float>(src.height) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, src.height - 1);
        const int y1 = std::clamp(y0 + 1, 0, src.height - 1);
        const float ty = std::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);
        const uint32_t wy = static_cast<uint32_t>(std::lround(ty * 256.0f));
        const uint32_t invWy = 256u - wy;

        const uint8_t* srcRow0 = src.rgba.data() + static_cast<size_t>(y0) * srcStride;
        const uint8_t* srcRow1 = src.rgba.data() + static_cast<size_t>(y1) * srcStride;
        uint8_t* dstPtr = dst.rgba.data() + static_cast<size_t>(py) * dstStride + static_cast<size_t>(dstX + dx0) * 4;

        for (int i = 0; i < spanW; ++i, dstPtr += 4) {
            const uint32_t wx = wxLut[i];
            const uint32_t invWx = 256u - wx;
            const uint32_t w00 = invWx * invWy;
            const uint32_t w10 = wx * invWy;
            const uint32_t w01 = invWx * wy;
            const uint32_t w11 = wx * wy;

            const size_t o0 = static_cast<size_t>(x0Lut[i]) * 4;
            const size_t o1 = static_cast<size_t>(x1Lut[i]) * 4;

            const uint32_t aSum = srcRow0[o0 + 3] * w00 + srcRow0[o1 + 3] * w10 + srcRow1[o0 + 3] * w01 + srcRow1[o1 + 3] * w11;
            const uint8_t a = static_cast<uint8_t>(std::min<uint32_t>(255u, (((aSum + 32768u) >> 16) * alphaQ + 128u) >> 8));
            if (a == 0) {
                continue;
            }
            const uint8_t r = static_cast<uint8_t>((srcRow0[o0 + 0] * w00 + srcRow0[o1 + 0] * w10 + srcRow1[o0 + 0] * w01 + srcRow1[o1 + 0] * w11 + 32768u) >> 16);
            const uint8_t g = static_cast<uint8_t>((srcRow0[o0 + 1] * w00 + srcRow0[o1 + 1] * w10 + srcRow1[o0 + 1] * w01 + srcRow1[o1 + 1] * w11 + 32768u) >> 16);
            const uint8_t b = static_cast<uint8_t>((srcRow0[o0 + 2] * w00 + srcRow0[o1 + 2] * w10 + srcRow1[o0 + 2] * w01 + srcRow1[o1 + 2] * w11 + 32768u) >> 16);
            render_internal::blendPixelPtr(dstPtr, {r, g, b, a});
        }
    }
}

void drawSlantedParallelogram(RgbaTexture& tex, int x0, int y0, int w, int h, int slantPx, const ColorRgba8& col) {
    for (int dy = 0; dy < h; ++dy) {
        const int shift = (slantPx * (h - 1 - dy)) / std::max(1, h - 1);
        fillRectRgba(tex, x0 + shift, y0 + dy, w, 1, col);
    }
}

void drawWrappedTextRgba(RgbaTexture& tex,
                         int x,
                         int y,
                         const std::string& text,
                         int scale,
                         const ColorRgba8& col,
                         int maxWidthPx,
                         int maxLines) {
    if (text.empty() || maxLines <= 0) return;
    const int charW = 6 * scale;
    const int maxChars = std::max(8, maxWidthPx / std::max(1, charW));
    const int lineStep = 7 * scale + std::max(4, scale * 3);

    size_t pos = 0;
    int lineIdx = 0;
    while (pos < text.size() && lineIdx < maxLines) {
        while (pos < text.size() && text[pos] == ' ') ++pos;
        if (pos >= text.size()) break;

        size_t take = std::min(text.size() - pos, static_cast<size_t>(maxChars));
        if (pos + take < text.size() && lineIdx + 1 < maxLines) {
            size_t sp = text.rfind(' ', pos + take);
            if (sp != std::string::npos && sp > pos) {
                take = sp - pos;
            }
        }
        drawTextRgba(tex, x, y + lineIdx * lineStep, text.substr(pos, take), scale, col, maxWidthPx);
        pos += take;
        ++lineIdx;
    }
}

void drawMenuButtonColumn(RgbaTexture& tex,
                          const VrMenuPanelState& menu,
                          int x0,
                          int colWidth,
                          int areaTop,
                          int areaBottom) {
    if (menu.buttons.empty() || colWidth <= 80) return;
    const int btnCount = static_cast<int>(menu.buttons.size());
    const int gap = (btnCount >= 14) ? 5 : ((btnCount >= 11) ? 7 : 10);
    const int slotH = std::max(28, (areaBottom - areaTop - gap * (btnCount - 1)) / btnCount);
    const int drawH = std::min(106, slotH);

    for (size_t i = 0; i < menu.buttons.size(); ++i) {
        const auto& btn = menu.buttons[i];
        const int y = areaTop + static_cast<int>(i) * (slotH + gap);
        if (y + drawH > areaBottom + 8) {
            break;
        }
        const bool focused = btn.hovered || (static_cast<int>(i) == menu.focusedIndex);
        // High-contrast GT2 dark charcoal-navy bars with crisp bright borders & amber-gold focus
        ColorRgba8 bg = focused ? ColorRgba8{46, 36, 14, 255} : ColorRgba8{14, 18, 26, 250};
        ColorRgba8 border = focused ? ColorRgba8{255, 212, 64, 255}
                                    : (btn.selected ? ColorRgba8{224, 232, 244, 248} : ColorRgba8{110, 122, 142, 235});
        if (!btn.enabled) {
            bg = {16, 18, 22, 210};
            border = {60, 66, 76, 195};
        }

        fillRectFast(tex, x0, y, colWidth, drawH, bg);
        if (btn.enabled) {
            fillRectFast(tex, x0 + 3, y + 3, colWidth - 6, 2,
                         focused ? ColorRgba8{255, 232, 150, 190} : ColorRgba8{176, 184, 198, 115});
        }

        // GT2 iconic twin slanted slashes '//' on the left (Red for Start/Race, Blue for GT Mode/Garage, Silver for others)
        ColorRgba8 slashCol{168, 174, 186, 228};
        if (i == 0) {
            slashCol = {228, 36, 40, 255};   // GT2 Crimson Red
        } else if (i == 1) {
            slashCol = {34, 108, 224, 255};  // GT2 Royal Blue
        } else if (focused) {
            slashCol = {236, 240, 246, 255}; // GT2 Bright Silver-White
        } else if (btn.selected) {
            slashCol = {236, 188, 54, 245};  // GT2 Amber Gold
        }
        if (!btn.enabled) {
            slashCol = {82, 86, 94, 180};
        }
        const int slashH = std::max(16, drawH - 22);
        const int slashY = y + (drawH - slashH) / 2;
        const int slashW = (drawH >= 72) ? 10 : 8;
        const int slantPx = (drawH >= 72) ? 11 : 8;
        drawSlantedParallelogram(tex, x0 + 16, slashY, slashW, slashH, slantPx, slashCol);
        drawSlantedParallelogram(tex, x0 + 16 + slashW + 6, slashY, slashW, slashH, slantPx, slashCol);

        strokeRectFast(tex, x0, y, colWidth, drawH, focused ? 4 : 2, border);

        const int textX = x0 + 16 + slashW * 2 + slantPx + 16;
        const int maxTextW = std::max(80, colWidth - (textX - x0) - 16);
        const int titleScale = (drawH >= 56) ? 5 : ((drawH >= 38) ? 4 : 3);
        const bool showSub = (!btn.sublabel.empty() && drawH >= 50);
        const int titleH = 7 * titleScale;
        const int subScale = (drawH >= 64) ? 3 : 2;
        const int subH = 7 * subScale;
        const int subGap = (drawH >= 68) ? 8 : 5;
        const int titleY = showSub
            ? (y + std::max(4, (drawH - (titleH + subGap + subH)) / 2))
            : (y + std::max(3, (drawH - titleH) / 2));

        render_internal::drawTextRgbaShadowed(
            tex, textX, titleY, btn.label, titleScale,
            btn.enabled ? ColorRgba8{255, 255, 255, 255} : ColorRgba8{144, 150, 160, 255},
            maxTextW, true, {0, 0, 0, 235});

        if (showSub) {
            render_internal::drawTextRgbaShadowed(
                tex, textX, titleY + titleH + subGap, btn.sublabel, subScale,
                focused ? ColorRgba8{255, 228, 120, 255} : ColorRgba8{212, 224, 240, 255},
                maxTextW, false, {0, 0, 0, 225});
        }
    }
}

void drawInfoCardRgba(RgbaTexture& tex,
                      int x,
                      int y,
                      int w,
                      int h,
                      const std::string& heading,
                      const std::vector<std::string>& lines,
                      bool highlightPodium) {
    fillRectFast(tex, x, y, w, h, {14, 18, 24, 250});
    strokeRectFast(tex, x, y, w, h, 3, {204, 214, 230, 252});
    for (int py = 0; py < 50; ++py) {
        const uint8_t v = static_cast<uint8_t>(224 - (py * 40) / 50);
        fillRectFast(tex, x + 4, y + 4 + py, w - 8, 1, {v, static_cast<uint8_t>(v + 4), static_cast<uint8_t>(v + 10), 255});
    }
    const int triSpan = (w - 8) / 3;
    fillRectFast(tex, x + 4, y + 54, triSpan, 4, {224, 36, 40, 255});
    fillRectFast(tex, x + 4 + triSpan, y + 54, triSpan, 4, {242, 246, 252, 255});
    fillRectFast(tex, x + 4 + triSpan * 2, y + 54, (w - 8) - triSpan * 2, 4, {32, 104, 220, 255});
    render_internal::drawTextRgbaShadowed(tex, x + 20, y + 14, heading, 4, {14, 18, 24, 255}, w - 40, true, {255, 255, 255, 110});

    int curY = y + 70;
    const int maxTextW = w - 44;
    const int textScale = 3;
    const int charW = 6 * textScale;
    const int lineStep = 7 * textScale + 8;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (curY + 34 > y + h - 14) break;
        ColorRgba8 rowBg = (i % 2 == 0) ? ColorRgba8{24, 28, 36, 244} : ColorRgba8{18, 22, 28, 244};
        ColorRgba8 txtCol{244, 248, 255, 255};
        if (highlightPodium) {
            if (i == 0) {
                rowBg = {68, 54, 22, 238};
                txtCol = {255, 228, 122, 255};
            } else if (i == 1) {
                rowBg = {48, 52, 60, 238};
                txtCol = {238, 242, 248, 255};
            } else if (i == 2) {
                rowBg = {58, 38, 26, 238};
                txtCol = {245, 194, 148, 255};
            }
        }
        const int lineChars = std::max(10, maxTextW / charW);
        const int neededLines = std::clamp(
            static_cast<int>((lines[i].size() + static_cast<size_t>(lineChars) - 1) / static_cast<size_t>(lineChars)),
            1, 3);
        const int boxH = neededLines * lineStep + 14;
        if (curY + boxH > y + h - 10) break;
        fillRectFast(tex, x + 14, curY, w - 28, boxH, rowBg);
        strokeRectFast(tex, x + 14, curY, w - 28, boxH, 1, {84, 92, 106, 195});
        drawWrappedTextRgba(tex, x + 24, curY + 9, lines[i], textScale, txtCol, maxTextW - 12, neededLines);
        curY += boxH + 10;
    }
}

void drawBootSplashScreen(RgbaTexture& tex, const VrMenuPanelState& menu) {
    fillRectRgba(tex, 8, 8, tex.width - 16, tex.height - 16, {4, 5, 7, 255});

    if (menu.splashArtwork != nullptr && menu.splashArtwork->valid()) {
        const int maxH = 856;
        const int maxW = tex.width - 48;
        int imgH = maxH;
        int imgW = (imgH * menu.splashArtwork->width) / std::max(1, menu.splashArtwork->height);
        if (imgW > maxW) {
            imgW = maxW;
            imgH = (imgW * menu.splashArtwork->height) / std::max(1, menu.splashArtwork->width);
        }
        const int imgX = (tex.width - imgW) / 2;
        const int imgY = 48 + (maxH - imgH) / 2;
        blitRgbaBilinear(tex, *menu.splashArtwork, imgX, imgY, imgW, imgH, 1.0f);
    } else {
        drawSlantedParallelogram(tex, 420, 320, 210, 220, 34, {30, 102, 220, 255});
        drawSlantedParallelogram(tex, 650, 320, 210, 220, 34, {222, 36, 40, 255});
        drawSlantedParallelogram(tex, 880, 320, 210, 220, 34, {196, 204, 216, 255});
        drawTextRgba(tex, 410, 580, "GRAN TURISMO 2", 6, {252, 253, 255, 255});
    }

    fillRectRgba(tex, 120, 916, tex.width - 240, 82, {12, 14, 18, 224});
    strokeRectRgba(tex, 120, 916, tex.width - 240, 82, 2, {186, 194, 208, 220});
    int infoY = 928;
    for (size_t i = 0; i < menu.infoLines.size() && i < 2; ++i) {
        const ColorRgba8 col = (i == 1) ? ColorRgba8{248, 198, 64, 255} : ColorRgba8{236, 240, 246, 255};
        drawTextRgba(tex, 152, infoY, menu.infoLines[i], 2, col, tex.width - 304);
        infoY += 32;
    }
}

void drawLoadingScreen(RgbaTexture& tex, const VrMenuPanelState& menu) {
    // Authentic 1999 PS1 GT2 Motorsport Loading Card: deep cobalt-navy card + checkered-flag strip + tri-color bar
    fillRectRgba(tex, 48, 256, tex.width - 96, 314, {14, 28, 58, 246});
    strokeRectRgba(tex, 48, 256, tex.width - 96, 314, 4, {196, 206, 224, 255});

    // Classic PS1 GT2 checkered-flag top strip
    const int chkX0 = 54;
    const int chkY0 = 262;
    const int chkW = tex.width - 108;
    const int sq = 16;
    const int cols = chkW / sq;
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < cols; ++c) {
            const bool light = ((r + c) & 1) == 0;
            fillRectRgba(tex, chkX0 + c * sq, chkY0 + r * sq, sq, sq,
                         light ? ColorRgba8{238, 242, 248, 240} : ColorRgba8{18, 32, 66, 245});
        }
    }
    const int triW = chkW / 3;
    fillRectRgba(tex, chkX0, chkY0 + 32, triW, 5, {224, 36, 40, 255});
    fillRectRgba(tex, chkX0 + triW, chkY0 + 32, triW, 5, {242, 244, 248, 255});
    fillRectRgba(tex, chkX0 + triW * 2, chkY0 + 32, chkW - triW * 2, 5, {34, 108, 224, 255});

    const float p = std::clamp(menu.loadingProgress, 0.0f, 1.0f);
    const int pct = static_cast<int>(std::lround(p * 100.0f));
    const std::string detail = menu.loadingDetail.empty()
                                   ? std::string("Preparing GT2 course & vehicle telemetry...")
                                   : menu.loadingDetail;
    drawTextRgba(tex, 84, 318, detail, 4, {248, 250, 255, 255}, tex.width - 280);
    drawTextRgba(tex, tex.width - 210, 318, std::to_string(pct) + "%", 4, {248, 198, 64, 255});

    const int barX = 84;
    const int barY = 398;
    const int barW = tex.width - 168;
    const int barH = 68;
    fillRectRgba(tex, barX, barY, barW, barH, {10, 16, 32, 255});
    strokeRectRgba(tex, barX, barY, barW, barH, 3, {192, 202, 220, 255});
    const int fillW = static_cast<int>(static_cast<float>(barW - 16) * p);
    if (fillW > 0) {
        const int s1 = std::min(fillW, (barW - 16) / 3);
        const int s2 = std::min(fillW, ((barW - 16) * 2) / 3);
        fillRectRgba(tex, barX + 8, barY + 8, s1, barH - 16, {30, 102, 220, 255});
        if (fillW > s1) {
            fillRectRgba(tex, barX + 8 + s1, barY + 8, s2 - s1, barH - 16, {236, 240, 246, 255});
        }
        if (fillW > s2) {
            fillRectRgba(tex, barX + 8 + s2, barY + 8, fillW - s2, barH - 16, {224, 36, 40, 255});
        }
    }
    drawTextRgba(tex, 84, 492, "TIP: Aim & hold Trigger on the spinning car below to move it, or Grip + Stick to spin!",
                 2, {236, 222, 138, 255}, tex.width - 168);

    const std::vector<std::string> fallbackLines = {
        "R2 Trigger: Gas | L2 Trigger: Brake (Hold at stop = Reverse)",
        "Stick or Grip Wheel Rim: Steer | A/X: Shift Up | B/Y: Shift Down",
        "R-Stick Click: Bumper / Chase Cam | Aim at Car: Move & Spin"
    };
    drawInfoCardRgba(tex, 48, 592, tex.width - 96, 388,
                     "QUICK CONTROLS REMINDER",
                     menu.infoLines.empty() ? fallbackLines : menu.infoLines,
                     false);
}

void drawControlsTutorialScreen(RgbaTexture& tex, const VrMenuPanelState& menu) {
    // Visual Quest 3 Touch Controllers schematic + big callout boxes (y = 248..864)
    fillRectRgba(tex, 40, 248, tex.width - 80, 612, {15, 21, 32, 242});
    strokeRectRgba(tex, 40, 248, tex.width - 80, 612, 3, {58, 118, 200, 255});

    // Left Touch Controller graphic
    const int lx = 480;
    const int ly = 420;
    drawCircleRgba(tex, lx, ly, 84, {72, 148, 235, 255});
    drawCircleRgba(tex, lx, ly, 72, {24, 34, 50, 255});
    fillRectRgba(tex, lx - 32, ly + 44, 64, 108, {36, 48, 68, 255});
    strokeRectRgba(tex, lx - 32, ly + 44, 64, 108, 3, {78, 152, 238, 255});
    drawCircleRgba(tex, lx, ly - 12, 24, {115, 215, 255, 255});
    drawCircleRgba(tex, lx - 44, ly + 16, 14, {225, 190, 70, 255});
    drawCircleRgba(tex, lx - 24, ly + 40, 14, {225, 190, 70, 255});
    drawTextRgba(tex, lx - 60, ly + 166, "LEFT TOUCH", 2, {175, 215, 255, 255});

    // Right Touch Controller graphic
    const int rx = 1056;
    const int ry = 420;
    drawCircleRgba(tex, rx, ry, 84, {225, 72, 68, 255});
    drawCircleRgba(tex, rx, ry, 72, {24, 34, 50, 255});
    fillRectRgba(tex, rx - 32, ry + 44, 64, 108, {36, 48, 68, 255});
    strokeRectRgba(tex, rx - 32, ry + 44, 64, 108, 3, {225, 82, 76, 255});
    drawCircleRgba(tex, rx, ry - 12, 24, {255, 165, 120, 255});
    drawCircleRgba(tex, rx + 44, ry + 16, 14, {120, 240, 160, 255});
    drawCircleRgba(tex, rx + 24, ry + 40, 14, {255, 130, 120, 255});
    drawTextRgba(tex, rx - 66, ry + 166, "RIGHT TOUCH", 2, {250, 192, 186, 255});

    auto drawCallout = [&](int bx, int by, int bw, int targetX, int targetY,
                           const std::string& head, const std::string& sub, const ColorRgba8& accent) {
        const int bh = 72;
        fillRectRgba(tex, bx, by, bw, bh, {20, 28, 42, 244});
        strokeRectRgba(tex, bx, by, bw, bh, 3, accent);
        drawTextRgba(tex, bx + 14, by + 12, head, 2, accent, bw - 28);
        drawTextRgba(tex, bx + 14, by + 40, sub, 2, {232, 240, 252, 255}, bw - 28);
        const int lineX = (targetX < bx) ? bx : (bx + bw);
        drawLineRgba(tex, static_cast<float>(lineX), static_cast<float>(by + bh / 2),
                     static_cast<float>(targetX), static_cast<float>(targetY), 3.0f, accent);
    };

    // Left callouts
    drawCallout(60, 272, 316, lx - 48, ly - 48, "L2 TRIGGER", "BRAKE / HOLD=REV", {110, 210, 255, 255});
    drawCallout(60, 364, 316, lx - 20, ly - 12, "L-STICK / GRIP", "STEER (6DoF WHEEL)", {110, 210, 255, 255});
    drawCallout(60, 456, 316, lx - 40, ly + 16, "X + STICKS", "ADJUST SEAT POS", {240, 200, 90, 255});
    drawCallout(60, 548, 316, lx - 24, ly + 40, "Y / MENU", "PAUSE / GUIDE / SET", {190, 210, 235, 255});

    // Right callouts
    drawCallout(1160, 272, 316, rx + 48, ry - 48, "R2 TRIGGER", "GAS / THROTTLE", {255, 120, 110, 255});
    drawCallout(1160, 364, 316, rx + 40, ry + 16, "A / B BUTTONS", "SHIFT UP / DOWN", {130, 240, 165, 255});
    drawCallout(1160, 456, 316, rx + 20, ry - 12, "STICK CLICK", "RECENTER VR VIEW", {120, 225, 255, 255});
    drawCallout(1160, 548, 316, rx, ry + 84, "GRIP TRIGGER", "GRAB 3D STEERING", {245, 195, 110, 255});

    // Driving & Cornering Pro-Tips Box
    fillRectRgba(tex, 60, 652, tex.width - 120, 184, {22, 32, 48, 242});
    strokeRectRgba(tex, 60, 652, tex.width - 120, 184, 2, {75, 145, 220, 255});
    drawTextRgba(tex, 84, 668, "GT2 BRAKING & CORNERING GUIDE:", 2, {252, 214, 102, 255});
    drawTextRgba(tex, 84, 704, "1. Brake BEFORE turns in a straight line; ease off L2 before apex.", 2,
                 {230, 240, 252, 255}, tex.width - 168);
    drawTextRgba(tex, 84, 740, "2. Steer smoothly through corners; look far ahead toward the exit.", 2,
                 {230, 240, 252, 255}, tex.width - 168);
    drawTextRgba(tex, 84, 776, "3. Y / Menu opens Settings & Guide anytime; hold L2 at stop = Reverse.", 2,
                 {185, 228, 255, 255}, tex.width - 168);

    // Back button aligned inside bottom of button area
    drawMenuButtonColumn(tex, menu, 40, tex.width - 80, 880, 988);
}

}  // namespace

Pose VrRenderer::computeComfortCameraAnchor(const Pose& carBodyPose,
                                            const Vec3& driverEyeLocal,
                                            const ComfortSettings& comfort,
                                            const SeatCalibration& seat) {
    // Apply seat height/fore-aft calibration in car-local space only.
    // OpenXR recenterOrigin/yawOffsetRad is applied by core/vr to head/hand poses.
    const Vec3 eyeLocal = driverEyeLocal + seat.seatOffsetMeters;
    const Vec3 worldPos = carBodyPose.transformPoint(eyeLocal);

    Quat anchorOrient = carBodyPose.orientation.normalized();
    if (comfort.horizonLockEnabled) {
        const float strength = std::clamp(comfort.horizonLockStrength, 0.0f, 1.0f);
        if (strength > 1e-4f) {
            const Vec3 carFwd = anchorOrient.rotate({0.0f, 0.0f, -1.0f});
            const Vec3 flatFwd{carFwd.x, 0.0f, carFwd.z};
            if (flatFwd.lengthSq() > 1e-6f) {
                const Vec3 fwdNorm = flatFwd.normalized();
                const float yaw = std::atan2(-fwdNorm.x, -fwdNorm.z);
                const Quat yawOnly = Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, yaw);
                anchorOrient = Quat::slerp(anchorOrient, yawOnly, strength);
            }
        }
    }

    return Pose{anchorOrient.normalized(), worldPos};
}

float VrRenderer::computeComfortVignette(float speedMps,
                                         float impactImpulse,
                                         const ComfortSettings& comfort) {
    if (!comfort.vignetteEnabled) {
        return 0.0f;
    }
    const float absSpeed = std::isfinite(speedMps) ? std::abs(speedMps) : 0.0f;
    const float safeImpulse = (std::isfinite(impactImpulse) && impactImpulse > 0.0f) ? impactImpulse : 0.0f;

    const float speedT = std::clamp((absSpeed - 15.0f) / 55.0f, 0.0f, 1.0f);
    const float speedVignette = speedT * 0.55f;

    const float impactT = std::clamp(safeImpulse / 10.0f, 0.0f, 1.0f);
    const float impactVignette = impactT * 0.90f;

    const float combined = std::clamp(
        std::max(speedVignette, impactVignette) + 0.15f * std::min(speedVignette, impactVignette),
        0.0f, 1.0f);
    const float maxIntensity = std::clamp(comfort.vignetteMaxIntensity, 0.0f, 1.0f);
    return std::clamp(combined * maxIntensity, 0.0f, 1.0f);
}

bool VrRenderer::intersectRayCurvedPanel(const Vec3& rayOrigin,
                                         const Vec3& rayDir,
                                         const Pose& panelPose,
                                         float panelRadiusM,
                                         float panelWidthM,
                                         float panelHeightM,
                                         Vec2& outUv) {
    if (panelWidthM <= 1e-4f || panelHeightM <= 1e-4f) {
        return false;
    }
    const float dirLenSq = rayDir.lengthSq();
    if (dirLenSq <= 1e-8f) {
        return false;
    }

    const Pose invPanel = panelPose.inverse();
    const Vec3 o = invPanel.transformPoint(rayOrigin);
    const Vec3 d = invPanel.transformDirection(rayDir).normalized();

    // Flat fallback if radius is invalid or practically infinite.
    if (panelRadiusM <= 0.05f || panelRadiusM > 1000.0f) {
        if (std::abs(d.z) < 1e-5f) {
            return false;
        }
        const float t = -o.z / d.z;
        if (t <= 0.0f) {
            return false;
        }
        const Vec3 hit = o + d * t;
        const float u = 0.5f + hit.x / panelWidthM;
        const float v = 0.5f + hit.y / panelHeightM;
        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) {
            return false;
        }
        outUv = {u, v};
        return true;
    }

    // Cylinder centered at (0, 0, 0) in panel-local space; panel arc on -Z hemisphere at radius R.
    const float R = panelRadiusM;
    const float halfAngle = std::min(kPi * 0.49f, (panelWidthM * 0.5f) / R);
    const float a = d.x * d.x + d.z * d.z;
    if (a <= 1e-8f) {
        return false;
    }
    const float b = 2.0f * (o.x * d.x + o.z * d.z);
    const float c = o.x * o.x + o.z * o.z - R * R;
    const float disc = b * b - 4.0f * a * c;
    if (disc < 0.0f) {
        return false;
    }

    const float sqrtDisc = std::sqrt(disc);
    const float inv2a = 0.5f / a;
    const float tCandidates[2] = {(-b - sqrtDisc) * inv2a, (-b + sqrtDisc) * inv2a};

    float bestT = 1e30f;
    Vec2 bestUv{};
    bool found = false;

    for (float t : tCandidates) {
        if (t <= 1e-4f || t >= bestT) {
            continue;
        }
        const Vec3 hit = o + d * t;
        // Must lie on the front concave arc (-Z hemisphere)
        if (hit.z >= 0.0f) {
            continue;
        }
        const float theta = std::atan2(hit.x, -hit.z);
        if (std::abs(theta) > halfAngle) {
            continue;
        }
        const float v = 0.5f + hit.y / panelHeightM;
        if (v < 0.0f || v > 1.0f) {
            continue;
        }
        const float u = 0.5f + theta / (2.0f * halfAngle);
        bestT = t;
        bestUv = {std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f)};
        found = true;
    }

    if (found) {
        outUv = bestUv;
    }
    return found;
}

namespace render_internal {

SubMesh buildCurvedPanelMesh(float radiusM,
                             float widthM,
                             float heightM,
                             int cols,
                             int rows) {
    SubMesh mesh{};
    cols = std::max(2, cols);
    rows = std::max(1, rows);

    const bool curved = (radiusM > 0.05f && radiusM <= 1000.0f);
    const float halfAngle = curved ? std::min(kPi * 0.49f, (widthM * 0.5f) / radiusM) : 0.0f;

    for (int r = 0; r <= rows; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rows);
        const float y = (v - 0.5f) * heightM;
        for (int c = 0; c <= cols; ++c) {
            const float u = static_cast<float>(c) / static_cast<float>(cols);
            Vec3 pos{};
            Vec3 normal{0.0f, 0.0f, 1.0f};
            if (curved) {
                const float theta = (u - 0.5f) * 2.0f * halfAngle;
                pos = {radiusM * std::sin(theta), y, -radiusM * std::cos(theta)};
                normal = Vec3{-std::sin(theta), 0.0f, std::cos(theta)}.normalized();
            } else {
                pos = {(u - 0.5f) * widthM, y, 0.0f};
            }
            mesh.vertices.push_back(Vertex{pos, normal, {u, v}, {255, 255, 255, 255}, 0.0f});
        }
    }

    const int stride = cols + 1;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const uint32_t i00 = static_cast<uint32_t>(r * stride + c);
            const uint32_t i10 = i00 + 1;
            const uint32_t i01 = static_cast<uint32_t>((r + 1) * stride + c);
            const uint32_t i11 = i01 + 1;
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i10);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i01);
        }
    }
    return mesh;
}

RgbaTexture buildCockpitMaterialAtlasTexture() {
    RgbaTexture tex{};
    tex.width = 2048;
    tex.height = 2048;
    tex.rgba.assign(static_cast<size_t>(tex.width) * tex.height * 4, 255);

    const int W = tex.width;
    const int H = tex.height;
    auto setPx = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        if (x < 0 || y < 0 || x >= W || y >= H) return;
        const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 4;
        tex.rgba[idx + 0] = r;
        tex.rgba[idx + 1] = g;
        tex.rgba[idx + 2] = b;
        tex.rgba[idx + 3] = a;
    };

    // Remember: flipRgbaVertical(tex) runs at the end, so top-down pixel y maps to v = 1.0 - y / H.
    // Tile A: u 0.00..0.50, v 0.00..0.50 -> x 0..1024, y 1024..2048 (High-Res 2x2 Twill Carbon Fiber)
    for (int y = 1024; y < 2048; ++y) {
        for (int x = 0; x < 1024; ++x) {
            const int cellX = x / 6;
            const int cellY = y / 6;
            const int phase = (cellX + cellY) & 3;
            const bool warp = (phase < 2);
            const float uCell = static_cast<float>(x % 6) / 6.0f;
            const float vCell = static_cast<float>(y % 6) / 6.0f;
            const float fiber = warp ? std::sin(uCell * kPi) : std::sin(vCell * kPi);
            const float crossFade = warp ? (0.85f + 0.15f * std::sin(vCell * kPi))
                                         : (0.85f + 0.15f * std::sin(uCell * kPi));
            const float shade = warp ? (24.0f + 34.0f * fiber * crossFade)
                                     : (16.0f + 22.0f * fiber * crossFade);
            const uint8_t c = static_cast<uint8_t>(std::clamp(shade, 12.0f, 68.0f));
            setPx(x, y, c, static_cast<uint8_t>(c + 2), static_cast<uint8_t>(c + 6));
        }
    }

    // Tile B: u 0.50..1.00, v 0.00..0.50 -> x 1024..2048, y 1024..2048
    // Smooth Satin Fine-Grain Dash Leather (NO chunky dots!) + delicate double-stitch only in v: 0.015..0.042
    for (int y = 1024; y < 2048; ++y) {
        const float v = 1.0f - static_cast<float>(y) / static_cast<float>(H);
        const bool stitchLine = (std::abs(v - 0.022f) < 0.0014f) || (std::abs(v - 0.035f) < 0.0014f);
        for (int x = 1024; x < 2048; ++x) {
            const uint32_t ux = static_cast<uint32_t>(x);
            const uint32_t uy = static_cast<uint32_t>(y);
            const uint32_t h1 = (ux * 73856093u) ^ (uy * 19349663u);
            const uint32_t h2 = ((ux >> 1) * 83492791u) ^ ((uy >> 1) * 2971215073u);
            const int finePebble = static_cast<int>((h1 & 3u) + ((h2 >> 4) & 3u));
            const float subtleWave = std::sin(static_cast<float>(x) * 0.03f) * std::cos(static_cast<float>(y) * 0.03f) * 1.5f;
            const uint8_t base = static_cast<uint8_t>(std::clamp(32.0f + static_cast<float>(finePebble) * 0.8f + subtleWave, 26.0f, 44.0f));
            if (stitchLine && ((x % 14) < 8)) {
                setPx(x, y, 215, 40, 36);
            } else {
                setPx(x, y, base, static_cast<uint8_t>(base + 1), static_cast<uint8_t>(base + 4));
            }
        }
    }

    // Tile C: u 0.00..0.50, v 0.50..0.75 -> x 0..1024, y 512..1024 (Bright Machined Brushed Billet Aluminum)
    for (int y = 512; y < 1024; ++y) {
        const uint32_t rowNoise = (static_cast<uint32_t>(y * 2654435761u) >> 24) & 15u;
        const float sheenBand = std::sin(static_cast<float>(y - 512) / 512.0f * kPi) * 12.0f;
        for (int x = 0; x < 1024; ++x) {
            const float streak = std::sin(static_cast<float>(x) * 0.035f + static_cast<float>(y) * 0.18f) * 6.0f;
            const uint32_t grain = ((static_cast<uint32_t>(x * 1664525u + y * 1013904223u)) >> 28) & 7u;
            const float val = 158.0f + sheenBand + static_cast<float>(rowNoise) * 0.65f + streak + static_cast<float>(grain) * 0.7f;
            const uint8_t r = static_cast<uint8_t>(std::clamp(val - 3.0f, 128.0f, 226.0f));
            const uint8_t g = static_cast<uint8_t>(std::clamp(val + 1.0f, 132.0f, 230.0f));
            const uint8_t b = static_cast<uint8_t>(std::clamp(val + 8.0f, 138.0f, 238.0f));
            setPx(x, y, r, g, b);
        }
    }

    // Tile D: u 0.50..1.00, v 0.50..0.75 -> x 1024..2048, y 512..1024
    // Rich Dark Alcantara/Carpet (x < 1536) + Crisp Speaker Mesh Grille (x >= 1536)
    for (int y = 512; y < 1024; ++y) {
        for (int x = 1024; x < 2048; ++x) {
            if (x < 1536) {
                const uint32_t fuzz = (((static_cast<uint32_t>(x) * 83492791u) ^ (static_cast<uint32_t>(y) * 2971215073u)) >> 27) & 7u;
                const float rib = std::sin(static_cast<float>(x) * 0.18f) * 2.5f;
                const uint8_t c = static_cast<uint8_t>(std::clamp(25.0f + rib + static_cast<float>(fuzz) * 0.8f, 18.0f, 38.0f));
                setPx(x, y, c, static_cast<uint8_t>(c + 1), static_cast<uint8_t>(c + 3));
            } else {
                const int gx = (x % 8) - 4;
                const int gy = ((y + ((x / 8) & 1) * 4) % 8) - 4;
                const bool hole = (gx * gx + gy * gy) <= 4;
                const uint8_t c = hole ? 10 : 54;
                setPx(x, y, c, static_cast<uint8_t>(c + 2), static_cast<uint8_t>(c + 6));
            }
        }
    }

    // Tile E: u 0.00..0.50, v 0.75..1.00 -> x 0..1024, y 0..512 (Razor-Sharp Illuminated 90s JDM Center Stack)
    fillRectRgba(tex, 0, 0, 1024, 512, {16, 18, 24, 255});
    strokeRectRgba(tex, 12, 12, 1000, 488, 4, {72, 82, 98, 255});

    // Top section (y 22..198): Triple gauges (TURBO BAR / OIL TEMP / OIL PRESS)
    fillRectRgba(tex, 28, 24, 968, 174, {10, 12, 16, 255});
    strokeRectRgba(tex, 28, 24, 968, 174, 3, {96, 106, 124, 255});
    const char* auxTitles[3] = {"TURBO BAR", "OIL TEMP", "OIL PRESS"};
    const float needleAngles[3] = {0.42f, -0.15f, 0.28f};
    for (int g = 0; g < 3; ++g) {
        const int gcx = 192 + g * 320;
        const int gcy = 110;
        drawCircleRgba(tex, gcx, gcy, 74, {18, 20, 26, 255}, 5, {188, 198, 212, 255});
        drawCircleRgba(tex, gcx, gcy, 66, {14, 16, 22, 255}, 2, {54, 62, 76, 255});
        for (int t = 0; t <= 12; ++t) {
            const float ang = -2.15f + (static_cast<float>(t) / 12.0f) * 4.30f;
            const float dx = std::sin(ang);
            const float dy = -std::cos(ang);
            const ColorRgba8 tc = (t >= 9) ? ColorRgba8{255, 68, 45, 255} : ColorRgba8{245, 248, 255, 255};
            const float rIn = (t % 3 == 0) ? 44.0f : 52.0f;
            drawLineRgba(tex, gcx + dx * rIn, gcy + dy * rIn, gcx + dx * 61.0f, gcy + dy * 61.0f,
                         (t % 3 == 0) ? 3.5f : 2.0f, tc);
        }
        drawTextRgba(tex, gcx - static_cast<int>(std::strlen(auxTitles[g]) * 6) / 2, gcy + 22, auxTitles[g], 1, {255, 196, 95, 255});
        drawLineRgba(tex, static_cast<float>(gcx), static_cast<float>(gcy),
                     gcx + std::sin(needleAngles[g]) * 52.0f, gcy - std::cos(needleAngles[g]) * 52.0f,
                     4.0f, {255, 58, 32, 255});
        drawCircleRgba(tex, gcx, gcy, 8, {45, 48, 56, 255}, 2, {210, 218, 230, 255});
    }

    // Middle section (y 212..354): Crisp GT-1 EQ / Radio Spectrum Display + Climate Readout
    fillRectRgba(tex, 28, 212, 968, 140, {12, 20, 24, 255});
    strokeRectRgba(tex, 28, 212, 968, 140, 3, {78, 96, 116, 255});
    fillRectRgba(tex, 46, 226, 636, 112, {12, 34, 30, 255});
    strokeRectRgba(tex, 46, 226, 636, 112, 3, {62, 220, 175, 255});
    drawTextRgba(tex, 66, 242, "GT-2 STUDIO   99.9 FM", 3, {125, 255, 208, 255});
    drawTextRgba(tex, 66, 276, "A/C AUTO  20.5 C  STEREO", 2, {255, 202, 92, 255});
    // Glowing EQ spectrum bars
    const std::array<int, 14> eqHeights{18, 30, 42, 36, 48, 44, 28, 38, 46, 34, 24, 40, 32, 20};
    for (size_t b = 0; b < eqHeights.size(); ++b) {
        const int bx = 420 + static_cast<int>(b) * 18;
        const int bh = eqHeights[b];
        fillRectRgba(tex, bx, 324 - bh, 12, bh, (bh > 40) ? ColorRgba8{255, 165, 55, 255} : ColorRgba8{75, 245, 185, 255});
    }
    // Climate / Audio rotary dial surrounds on right
    drawCircleRgba(tex, 766, 282, 42, {34, 38, 46, 255}, 4, {188, 198, 214, 255});
    drawCircleRgba(tex, 902, 282, 42, {34, 38, 46, 255}, 4, {188, 198, 214, 255});
    drawTextRgba(tex, 748, 314, "VOL", 1, {160, 210, 245, 255});
    drawTextRgba(tex, 882, 314, "TEMP", 1, {255, 190, 100, 255});

    // Bottom section (y 368..490): Glowing buttons + Red ENGINE START + Toggle Switch Plates
    fillRectRgba(tex, 28, 368, 968, 120, {18, 20, 26, 255});
    const char* btnLbls[4] = {"MODE", "A/C", "DEF", "HAZ"};
    for (int b = 0; b < 4; ++b) {
        const int bx = 44 + b * 144;
        fillRectRgba(tex, bx, 386, 124, 82, {26, 32, 42, 255});
        strokeRectRgba(tex, bx, 386, 124, 82, 3, (b == 3) ? ColorRgba8{255, 72, 55, 255} : ColorRgba8{255, 175, 65, 255});
        fillRectRgba(tex, bx + 22, 402, 80, 10, (b == 1) ? ColorRgba8{70, 230, 255, 255} : ColorRgba8{255, 195, 80, 255});
        drawTextRgba(tex, bx + 32, 430, btnLbls[b], 2, {235, 242, 252, 255});
    }
    // Red ENGINE START button
    drawCircleRgba(tex, 712, 427, 46, {212, 26, 22, 255}, 5, {212, 220, 232, 255});
    drawTextRgba(tex, 678, 410, "ENGINE", 2, {255, 245, 240, 255});
    drawTextRgba(tex, 684, 432, "START", 2, {255, 245, 240, 255});
    // Dual toggle switch plates with red safety covers
    for (int sw = 0; sw < 2; ++sw) {
        const int sx = 804 + sw * 90;
        fillRectRgba(tex, sx, 384, 72, 86, {34, 38, 46, 255});
        strokeRectRgba(tex, sx, 384, 72, 86, 2, {155, 165, 180, 255});
        fillRectRgba(tex, sx + 12, 392, 48, 34, {210, 32, 28, 255});
        fillRectRgba(tex, sx + 26, 434, 20, 26, {195, 205, 218, 255});
    }

    // Tile F: u 0.50..1.00, v 0.75..1.00 -> x 1024..2048, y 0..512
    // Racing Bucket Seat Suede (1024..1600) + Crimson Bolster/Piping/Harness (1600..2048)
    for (int y = 0; y < 512; ++y) {
        for (int x = 1024; x < 2048; ++x) {
            const uint32_t grain = ((static_cast<uint32_t>(x * 48271u ^ y * 16807u)) >> 26) & 7u;
            if (x < 1600) {
                const int stitch = ((y % 96) < 2) ? 8 : 0;
                const uint8_t c = static_cast<uint8_t>(std::clamp(28 + static_cast<int>(grain) + stitch, 20, 50));
                setPx(x, y, c, c, static_cast<uint8_t>(c + 4));
            } else if (x < 1880) {
                const uint8_t r = static_cast<uint8_t>(std::clamp(172 + static_cast<int>(grain) * 2, 155, 212));
                const uint8_t g = static_cast<uint8_t>(std::clamp(26 + static_cast<int>(grain) / 2, 20, 40));
                const uint8_t b = static_cast<uint8_t>(std::clamp(28 + static_cast<int>(grain) / 2, 22, 42));
                setPx(x, y, r, g, b);
            } else {
                // Woven racing harness nylon strap weave
                const float weave = 0.85f + 0.15f * std::sin(static_cast<float>(y) * 0.75f);
                const bool edgeStripe = (x < 1900 || x > 2028);
                if (edgeStripe) {
                    setPx(x, y, 36, 38, 42);
                } else {
                    setPx(x, y,
                          static_cast<uint8_t>(std::clamp(198.0f * weave, 140.0f, 225.0f)),
                          26, 24);
                }
            }
        }
    }

    flipRgbaVertical(tex);
    return tex;
}

RgbaTexture buildGaugeClusterFaceTexture(float redlineRpm, float maxRpm, bool useMph) {
    RgbaTexture tex{};
    tex.width = 1024;
    tex.height = 512;
    tex.rgba.assign(static_cast<size_t>(tex.width) * tex.height * 4, 0);

    fillRectRgba(tex, 0, 0, tex.width, tex.height, {10, 12, 18, 255});
    strokeRectRgba(tex, 4, 4, tex.width - 8, tex.height - 8, 4, {52, 62, 80, 255});

    auto drawDial = [&](int cx, int cy, int rad, int numTicks, int redStartTick, const char* unitLabel, int stepVal) {
        drawCircleRgba(tex, cx, cy, rad, {14, 18, 26, 255}, 6, {125, 140, 162, 255});
        drawCircleRgba(tex, cx, cy, rad - 8, {16, 20, 28, 255}, 2, {48, 60, 78, 255});

        // Glowing arc accent inside outer rim
        for (int s = 0; s < 160; ++s) {
            const float t = static_cast<float>(s) / 160.0f;
            const float ang = -2.2f + t * 4.4f;
            const float dx = std::sin(ang);
            const float dy = -std::cos(ang);
            const bool isRed = (redStartTick >= 0 && t >= (static_cast<float>(redStartTick) / static_cast<float>(numTicks)));
            const ColorRgba8 arcCol = isRed ? ColorRgba8{245, 50, 42, 255} : ColorRgba8{55, 145, 225, 210};
            fillRectRgba(tex,
                         static_cast<int>(std::lround(cx + dx * (rad - 14))) - 1,
                         static_cast<int>(std::lround(cy + dy * (rad - 14))) - 1,
                         3, 3, arcCol);
        }

        for (int i = 0; i <= numTicks; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(numTicks);
            // Matches computeTachNeedleAngleRad/computeSpeedNeedleAngleRad: -2.2..+2.2 rad, 0 = 12 o'clock
            const float ang = -2.2f + t * 4.4f;
            const float dx = std::sin(ang);
            const float dy = -std::cos(ang);  // 12 o'clock is -Y in image space
            const bool isRed = (redStartTick >= 0 && i >= redStartTick);
            const ColorRgba8 tickCol = isRed ? ColorRgba8{255, 68, 52, 255} : ColorRgba8{235, 242, 252, 255};
            const float rOuter = static_cast<float>(rad - 18);
            const float rInner = static_cast<float>(rad - ((i % 2 == 0) ? 42 : 30));
            drawLineRgba(tex, cx + dx * rInner, cy + dy * rInner, cx + dx * rOuter, cy + dy * rOuter,
                         (i % 2 == 0) ? 4.0f : 2.2f, tickCol);

            if (i % 2 == 0) {
                char numBuf[8];
                std::snprintf(numBuf, sizeof(numBuf), "%d", i * stepVal);
                const int lx = static_cast<int>(std::lround(cx + dx * (rad - 66))) - 12;
                const int ly = static_cast<int>(std::lround(cy + dy * (rad - 66))) - 8;
                drawTextRgba(tex, lx, ly, numBuf, 2, tickCol);
            }
        }
        drawTextRgba(tex, cx - 32, cy + 56, unitLabel, 2, {165, 200, 240, 255});
    };

    const float safeMaxRpm = std::max(maxRpm, 4000.0f);
    const int rpmSteps = std::clamp(static_cast<int>(std::lround(safeMaxRpm / 1000.0f)), 5, 12);
    const int redStart = std::clamp(static_cast<int>(std::floor((redlineRpm / safeMaxRpm) * (rpmSteps * 2))), 1, rpmSteps * 2);
    // rad=168 at x=200 (right edge 368) and x=824 (left edge 656) leaves crisp clearance around LCD x=392..632
    drawDial(200, 256, 168, rpmSteps * 2, redStart, "x1000", 1);

    drawDial(824, 256, 168, 14, -1, useMph ? "MPH" : "KM/H", 20);

    // Center digital bay frame (x=392..632, width 240, zero dial overlap)
    fillRectRgba(tex, 392, 92, 240, 328, {8, 12, 18, 255});
    strokeRectRgba(tex, 392, 92, 240, 328, 3, {52, 92, 134, 255});

    flipRgbaVertical(tex);
    return tex;
}

void buildDigitalClusterTextureInto(const CockpitTelemetry& telemetry,
                                    RgbaTexture& tex,
                                    bool flipVertical) {
    // Apply ClusterTheme palette
    ColorRgba8 borderCol{70, 175, 245, 255};
    ColorRgba8 dialRingCol{82, 108, 138, 255};
    ColorRgba8 dialBgCol{14, 19, 28, 255};
    ColorRgba8 tachNeedleCol{245, 58, 46, 255};
    ColorRgba8 speedNeedleCol{245, 248, 255, 255};
    ColorRgba8 unitLabelCol{140, 185, 230, 255};
    ColorRgba8 gearNormalCol{255, 205, 55, 255};
    ColorRgba8 speedTextCol{235, 245, 255, 255};
    switch (telemetry.clusterTheme) {
        case ClusterTheme::Gt2Amber:
            borderCol = {245, 168, 42, 255};
            dialRingCol = {148, 104, 46, 255};
            dialBgCol = {18, 14, 10, 255};
            tachNeedleCol = {255, 92, 32, 255};
            speedNeedleCol = {255, 204, 96, 255};
            unitLabelCol = {235, 176, 82, 255};
            gearNormalCol = {255, 192, 52, 255};
            speedTextCol = {255, 224, 160, 255};
            break;
        case ClusterTheme::TokyoCyan:
            borderCol = {56, 212, 255, 255};
            dialRingCol = {58, 132, 168, 255};
            dialBgCol = {10, 18, 28, 255};
            tachNeedleCol = {68, 232, 255, 255};
            speedNeedleCol = {225, 248, 255, 255};
            unitLabelCol = {112, 216, 248, 255};
            gearNormalCol = {88, 234, 255, 255};
            speedTextCol = {220, 246, 255, 255};
            break;
        case ClusterTheme::MotorsportRed:
            borderCol = {232, 46, 48, 255};
            dialRingCol = {148, 56, 62, 255};
            dialBgCol = {20, 12, 14, 255};
            tachNeedleCol = {255, 52, 46, 255};
            speedNeedleCol = {250, 250, 252, 255};
            unitLabelCol = {238, 122, 122, 255};
            gearNormalCol = {255, 96, 72, 255};
            speedTextCol = {252, 236, 236, 255};
            break;
        case ClusterTheme::PureWhite:
            borderCol = {216, 224, 236, 255};
            dialRingCol = {148, 156, 170, 255};
            dialBgCol = {16, 18, 22, 255};
            tachNeedleCol = {248, 72, 56, 255};
            speedNeedleCol = {248, 250, 255, 255};
            unitLabelCol = {210, 218, 232, 255};
            gearNormalCol = {245, 248, 255, 255};
            speedTextCol = {248, 250, 255, 255};
            break;
        case ClusterTheme::IndigloGreen:
            borderCol = {54, 232, 138, 255};
            dialRingCol = {46, 136, 92, 255};
            dialBgCol = {8, 22, 16, 255};
            tachNeedleCol = {255, 118, 42, 255};
            speedNeedleCol = {160, 255, 205, 255};
            unitLabelCol = {110, 236, 168, 255};
            gearNormalCol = {92, 248, 162, 255};
            speedTextCol = {188, 255, 218, 255};
            break;
    }

    auto putPxOn = [](RgbaTexture& dst, int x, int y, const ColorRgba8& c) {
        if (x >= 0 && x < dst.width && y >= 0 && y < dst.height) {
            const size_t idx = (static_cast<size_t>(y) * dst.width + static_cast<size_t>(x)) * 4u;
            dst.rgba[idx + 0] = c.r;
            dst.rgba[idx + 1] = c.g;
            dst.rgba[idx + 2] = c.b;
            dst.rgba[idx + 3] = c.a;
        }
    };
    auto drawThickLineOn = [&](RgbaTexture& dst, float x0, float y0, float x1, float y1, float halfW, const ColorRgba8& c) {
        const float dx = x1 - x0;
        const float dy = y1 - y0;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.5f) return;
        const int steps = static_cast<int>(std::ceil(len * 2.0f));
        const int r = std::max(0, static_cast<int>(std::ceil(halfW)));
        const int r2Limit = r * r + 1;
        for (int s = 0; s <= steps; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(steps);
            const int px = static_cast<int>(std::lround(x0 + dx * t));
            const int py = static_cast<int>(std::lround(y0 + dy * t));
            for (int oy = -r; oy <= r; ++oy) {
                for (int ox = -r; ox <= r; ++ox) {
                    if (ox * ox + oy * oy <= r2Limit) putPxOn(dst, px + ox, py + oy, c);
                }
            }
        }
    };

    const float maxRpm = std::max(4000.0f, telemetry.maxRpm);
    const float rpmFrac = telemetry.rpm / maxRpm;
    const float redFrac = std::clamp(telemetry.redlineRpm / maxRpm, 0.65f, 0.96f);
    const int redFracQuant = static_cast<int>(std::lround(redFrac * 100.0f));
    const uint32_t staticKey =
        (static_cast<uint32_t>(telemetry.clusterTheme) << 16) |
        (static_cast<uint32_t>(telemetry.useMph ? 1u : 0u) << 8) |
        static_cast<uint32_t>(redFracQuant & 0xFF);

    constexpr float aStart = 2.35619f;  // +135 deg
    constexpr float aSpan = 4.71239f;   // 270 deg

    struct ClusterBaseEntry {
        uint32_t key = 0xFFFFFFFFu;
        RgbaTexture baseTex;
    };
    struct ClusterBaseCache {
        std::mutex mtx;
        std::array<ClusterBaseEntry, 6> slots{};
        size_t nextSlot = 0;
    };
    static ClusterBaseCache s_clusterCache;

    {
        std::lock_guard<std::mutex> lock(s_clusterCache.mtx);
        const RgbaTexture* found = nullptr;
        for (const auto& slot : s_clusterCache.slots) {
            if (slot.key == staticKey && slot.baseTex.valid()) {
                found = &slot.baseTex;
                break;
            }
        }
        if (found == nullptr) {
            ClusterBaseEntry& dstSlot = s_clusterCache.slots[s_clusterCache.nextSlot];
            s_clusterCache.nextSlot = (s_clusterCache.nextSlot + 1) % s_clusterCache.slots.size();
            dstSlot.key = staticKey;
            ensureRgbaCanvas(dstSlot.baseTex, 512, 256, false);

            fillRectFast(dstSlot.baseTex, 0, 0, 512, 256, {10, 14, 20, 255});
            strokeRectFast(dstSlot.baseTex, 3, 3, 506, 250, 3, dialRingCol);

            auto bakeStaticDial = [&](int cx, int cy, int rad, float redStartFrac, const char* unitLbl) {
                const int rInner2 = (rad - 2) * (rad - 2);
                const int rOuter2 = (rad + 2) * (rad + 2);
                for (int y = cy - rad - 3; y <= cy + rad + 3; ++y) {
                    for (int x = cx - rad - 3; x <= cx + rad + 3; ++x) {
                        const int dx = x - cx;
                        const int dy = y - cy;
                        const int d2 = dx * dx + dy * dy;
                        if (d2 <= rInner2) {
                            putPxOn(dstSlot.baseTex, x, y, dialBgCol);
                        } else if (d2 <= rOuter2) {
                            putPxOn(dstSlot.baseTex, x, y, dialRingCol);
                        }
                    }
                }
                constexpr int ticks = 18;
                for (int ti = 0; ti <= ticks; ++ti) {
                    const float f = static_cast<float>(ti) / static_cast<float>(ticks);
                    const float a = aStart + f * aSpan;
                    const float ca = std::cos(a), sa = std::sin(a);
                    const bool major = (ti % 2 == 0);
                    const float rIn = rad - (major ? 16.0f : 10.0f);
                    const float rOut = rad - 3.0f;
                    const ColorRgba8 tCol = (f >= redStartFrac)
                                                ? ColorRgba8{238, 52, 46, 255}
                                                : (major ? ColorRgba8{220, 232, 245, 255} : ColorRgba8{115, 135, 160, 255});
                    drawThickLineOn(dstSlot.baseTex, cx + ca * rIn, cy + sa * rIn,
                                    cx + ca * rOut, cy + sa * rOut, major ? 1.5f : 0.8f, tCol);
                }
                drawTextRgba(dstSlot.baseTex, cx - 18, cy + rad - 34, unitLbl, 2, unitLabelCol);
            };

            bakeStaticDial(104, 136, 86, static_cast<float>(redFracQuant) * 0.01f, "RPM");
            bakeStaticDial(408, 136, 86, 0.88f, telemetry.useMph ? "MPH" : "KMH");

            fillRectFast(dstSlot.baseTex, 212, 42, 88, 96, dialBgCol);
            strokeRectFast(dstSlot.baseTex, 212, 42, 88, 96, 2, borderCol);
            fillRectFast(dstSlot.baseTex, 208, 198, 96, 10, {26, 32, 40, 255});
            fillRectFast(dstSlot.baseTex, 208, 214, 96, 10, {26, 32, 40, 255});
            found = &dstSlot.baseTex;
        }
        copyRgbaCanvas(tex, *found);
    }

    auto drawDynamicNeedle = [&](int cx, int cy, int rad, float frac, const ColorRgba8& needleCol) {
        const float nAng = aStart + std::clamp(frac, 0.0f, 1.0f) * aSpan;
        const float ca = std::cos(nAng), sa = std::sin(nAng);
        drawThickLineOn(tex, cx - ca * 14.0f, cy - sa * 14.0f,
                        cx + ca * (rad - 12.0f), cy + sa * (rad - 12.0f),
                        2.0f, needleCol);
        for (int y = cy - 8; y <= cy + 8; ++y) {
            for (int x = cx - 8; x <= cx + 8; ++x) {
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 64) {
                    putPxOn(tex, x, y, {180, 188, 198, 255});
                }
            }
        }
    };

    // Top shift-light LED strip (larger & brighter for instant peripheral shift cues)
    constexpr int kLeds = 12;
    for (int i = 0; i < kLeds; ++i) {
        const float f = static_cast<float>(i + 1) / static_cast<float>(kLeds);
        const bool lit = (rpmFrac >= 0.42f + f * 0.50f);
        ColorRgba8 col{24, 28, 36, 255};
        if (lit) {
            col = (i < 6) ? ColorRgba8{54, 240, 120, 255}
                          : ((i < 9) ? ColorRgba8{255, 206, 40, 255} : ColorRgba8{255, 48, 42, 255});
        }
        fillRectFast(tex, 148 + i * 18, 10, 14, 14, col);
    }

    // Left & Right Analog Needles
    drawDynamicNeedle(104, 136, 86, rpmFrac, tachNeedleCol);
    const float spd = telemetry.useMph ? telemetry.speedMph : telemetry.speedKmh;
    const float maxSpd = telemetry.useMph ? 220.0f : 340.0f;
    drawDynamicNeedle(408, 136, 86, spd / maxSpd, speedNeedleCol);

    // Center Digital Gear, Shift Prompt, Numeric RPM & Speed Text
    char gearBuf[8];
    if (telemetry.gear <= 0) std::snprintf(gearBuf, sizeof(gearBuf), "R");
    else std::snprintf(gearBuf, sizeof(gearBuf), "%d", std::clamp(static_cast<int>(telemetry.gear), 1, 9));
    const bool shiftUpCue = (telemetry.rpm >= telemetry.redlineRpm * 0.90f && telemetry.gear > 0 && telemetry.gear < 6);
    const bool shiftDnCue = (telemetry.rpm < 2200.0f && telemetry.gear >= 2 && telemetry.speedKmh > 12.0f);
    const ColorRgba8 gearCol = shiftUpCue
                                   ? ColorRgba8{255, 62, 48, 255}
                                   : gearNormalCol;
    drawTextRgba(tex, 240, 44, gearBuf, 8, gearCol);

    if (shiftUpCue) {
        fillRectFast(tex, 286, 48, 44, 24, {220, 32, 32, 255});
        drawTextRgba(tex, 294, 53, "UP", 2, {255, 245, 220, 255});
    } else if (shiftDnCue) {
        fillRectFast(tex, 286, 48, 44, 24, {24, 118, 198, 255});
        drawTextRgba(tex, 294, 53, "DN", 2, {235, 250, 255, 255});
    }

    char rpmBuf[20];
    std::snprintf(rpmBuf, sizeof(rpmBuf), "%4d RPM", std::max(0, static_cast<int>(std::lround(telemetry.rpm))));
    drawTextRgba(tex, 206, 108, rpmBuf, 2, shiftUpCue ? ColorRgba8{255, 110, 90, 255} : ColorRgba8{228, 236, 248, 255});

    char spdBuf[16];
    std::snprintf(spdBuf, sizeof(spdBuf), "%3d", std::max(0, static_cast<int>(std::lround(spd))));
    drawTextRgba(tex, 214, 134, spdBuf, 4, speedTextCol);

    // Throttle (green), Brake (red), and Manual Clutch (cyan) bars at center bottom
    const int thrW = static_cast<int>(std::lround(std::clamp(telemetry.throttle, 0.0f, 1.0f) * 96.0f));
    if (thrW > 0) fillRectFast(tex, 208, 186, thrW, 10, {55, 225, 115, 255});

    const int brkW = static_cast<int>(std::lround(std::clamp(telemetry.brake, 0.0f, 1.0f) * 96.0f));
    if (brkW > 0) fillRectFast(tex, 208, 200, brkW, 10, {240, 62, 56, 255});

    if (telemetry.manualTransmission) {
        fillRectFast(tex, 208, 216, 96, 10, {26, 32, 42, 255});
        const int cluW = static_cast<int>(std::lround(std::clamp(telemetry.clutch, 0.0f, 1.0f) * 96.0f));
        if (cluW > 0) fillRectFast(tex, 208, 216, cluW, 10, {64, 212, 255, 255});
        drawTextRgba(tex, 180, 217, "CLU", 1, {160, 228, 255, 255});
    }

    if (flipVertical) {
        flipRgbaVertical(tex);
    }
}

RgbaTexture buildDigitalClusterTexture(const CockpitTelemetry& telemetry) {
    RgbaTexture tex{};
    buildDigitalClusterTextureInto(telemetry, tex, true);
    return tex;
}

void buildMenuPanelTextureInto(const VrMenuPanelState& menu,
                               RgbaTexture& tex,
                               bool flipVertical) {
    const bool allowBackdrop =
        (menu.backdropArtwork != nullptr && menu.backdropArtwork->valid() &&
         menu.kind != MenuPanelKind::Standard);
    const RgbaTexture* keyPtr = allowBackdrop ? menu.backdropArtwork : nullptr;
    const int keyW = keyPtr ? keyPtr->width : 0;
    const int keyH = keyPtr ? keyPtr->height : 0;
    const bool isTitleKind = (menu.kind == MenuPanelKind::Title);
    const uint32_t keySample = (keyPtr && keyPtr->rgba.size() >= 8)
                                   ? (static_cast<uint32_t>(keyPtr->rgba[0]) |
                                      (static_cast<uint32_t>(keyPtr->rgba[1]) << 8) |
                                      (static_cast<uint32_t>(keyPtr->rgba[keyPtr->rgba.size() - 2]) << 16) |
                                      (static_cast<uint32_t>(keyPtr->rgba[keyPtr->rgba.size() - 1]) << 24))
                                   : 0u;

    struct BackdropCacheSlot {
        bool valid = false;
        bool allowBackdrop = false;
        bool isTitleKind = false;
        const RgbaTexture* backdropPtr = nullptr;
        int backdropW = 0;
        int backdropH = 0;
        uint32_t backdropSample = 0;
        RgbaTexture baseTex;
    };
    struct BackdropCache {
        std::mutex mtx;
        std::array<BackdropCacheSlot, 3> slots{};
        size_t nextEvict = 0;
    };
    static BackdropCache cache;

    {
        std::lock_guard<std::mutex> lock(cache.mtx);
        const BackdropCacheSlot* hitSlot = nullptr;
        for (const auto& s : cache.slots) {
            if (s.valid &&
                s.allowBackdrop == allowBackdrop &&
                s.isTitleKind == isTitleKind &&
                s.backdropPtr == keyPtr &&
                s.backdropW == keyW &&
                s.backdropH == keyH &&
                s.backdropSample == keySample) {
                hitSlot = &s;
                break;
            }
        }
        if (hitSlot == nullptr) {
            BackdropCacheSlot& slot = cache.slots[cache.nextEvict];
            cache.nextEvict = (cache.nextEvict + 1) % cache.slots.size();
            ensureRgbaCanvas(slot.baseTex, 1536, 1024, false);
            RgbaTexture& base = slot.baseTex;

            // Authentic 1999 GT2 brushed titanium & charcoal-graphite studio canvas
            fillRectFast(base, 0, 0, base.width, base.height, {18, 20, 24, 244});
            if (allowBackdrop) {
                blitRgbaBilinear(base, *keyPtr, 8, 8, base.width - 16, base.height - 16, 1.0f);
                if (isTitleKind) {
                    // Preserve 100% vibrant GT2 arc_topmenu_usa emblem (top) & tunnel cars + copyright (bottom);
                    // feather a smoked band ONLY over the baked-in PS1 text strip (y = 520..860)
                    for (int y = 520; y <= 860; ++y) {
                        float alphaF = 252.0f;
                        if (y < 556) {
                            alphaF = 252.0f * static_cast<float>(y - 520) / 36.0f;
                        } else if (y > 824) {
                            alphaF = 252.0f * static_cast<float>(860 - y) / 36.0f;
                        }
                        fillRectFast(base, 8, y, base.width - 16, 1,
                                     {8, 10, 14, static_cast<uint8_t>(std::clamp(alphaF, 0.0f, 252.0f))});
                    }
                } else {
                    for (int y = 8; y < base.height - 8; ++y) {
                        const float t = static_cast<float>(y) / static_cast<float>(base.height);
                        const float baseScrim = 0.72f + t * 0.16f;
                        const uint8_t scrimA = static_cast<uint8_t>(std::clamp(baseScrim * 255.0f, 150.0f, 238.0f));
                        fillRectFast(base, 8, y, base.width - 16, 1, {12, 24, 52, scrimA});
                    }
                }
            } else {
                // Classic 1999 PS1 GT2 Simulation Mode deep royal-navy metallic gradient + subtle scanline & grid
                for (int y = 8; y < base.height - 8; ++y) {
                    const float t = static_cast<float>(y) / static_cast<float>(base.height);
                    const float arc = std::sin(t * kPi);
                    const uint8_t sheen = ((y % 4) == 0) ? 3u : 0u;
                    const uint8_t cr = static_cast<uint8_t>(std::clamp(13.0f + 10.0f * arc + sheen, 0.0f, 255.0f));
                    const uint8_t cg = static_cast<uint8_t>(std::clamp(25.0f + 19.0f * arc + sheen, 0.0f, 255.0f));
                    const uint8_t cb = static_cast<uint8_t>(std::clamp(56.0f + 36.0f * arc + sheen, 0.0f, 255.0f));
                    fillRectFast(base, 8, y, base.width - 16, 1, {cr, cg, cb, 246});
                }
                for (int gx = 48; gx < base.width - 16; gx += 48) {
                    fillRectFast(base, gx, 8, 1, base.height - 16, {34, 58, 108, 90});
                }
                for (int gy = 48; gy < base.height - 16; gy += 48) {
                    fillRectFast(base, 8, gy, base.width - 16, 1, {34, 58, 108, 90});
                }
            }

            // GT2 brushed metallic silver outer bezel frame
            strokeRectFast(base, 2, 2, base.width - 4, base.height - 4, 4, {196, 202, 212, 248});
            strokeRectFast(base, 6, 6, base.width - 12, base.height - 12, 2, {62, 68, 78, 244});

            slot.valid = true;
            slot.allowBackdrop = allowBackdrop;
            slot.isTitleKind = isTitleKind;
            slot.backdropPtr = keyPtr;
            slot.backdropW = keyW;
            slot.backdropH = keyH;
            slot.backdropSample = keySample;
            hitSlot = &slot;
        }
        copyRgbaCanvas(tex, hitSlot->baseTex);
    }

    // Optional top Window Drag Bar (inside vTopDown in [0.00, 0.09] = y 0..92)
    const int hdrTop = menu.showWindowChrome ? 44 : 12;
    if (menu.showWindowChrome) {
        const ColorRgba8 barBg = menu.titleBarDragging
                                     ? ColorRgba8{72, 58, 26, 248}
                                     : (menu.titleBarHovered ? ColorRgba8{56, 62, 72, 246} : ColorRgba8{30, 34, 40, 246});
        const ColorRgba8 gripCol = (menu.titleBarHovered || menu.titleBarDragging)
                                       ? ColorRgba8{246, 204, 78, 255}
                                       : ColorRgba8{182, 188, 200, 228};
        fillRectRgba(tex, 8, 8, tex.width - 16, 34, barBg);
        fillRectRgba(tex, 8, 40, tex.width - 16, 2, gripCol);
        for (int g = 0; g < 3; ++g) {
            fillRectRgba(tex, tex.width / 2 - 48, 15 + g * 8, 96, 4, gripCol);
        }
        if (menu.titleBarHovered || menu.titleBarDragging) {
            drawTextRgba(tex, 28, 17, menu.titleBarDragging ? "MOVING WINDOW" : "DRAG TO MOVE", 2, gripCol);
        }
    }

    const bool hasCleanLogo = (menu.titleLogoArtwork != nullptr && menu.titleLogoArtwork->valid());
    const bool suppressFullHeader = (menu.kind == MenuPanelKind::Title && allowBackdrop);
    const int subRightEdge = menu.showMiniMusicPlayer ? 872 : (tex.width - 40);

    if (suppressFullHeader) {
        // Real GT2 Top Menu: keep arc_topmenu_usa emblem unobstructed; show compact status pill top-left
        fillRectRgba(tex, 24, hdrTop + 4, 430, 42, {12, 14, 18, 212});
        strokeRectRgba(tex, 24, hdrTop + 4, 430, 42, 2, {172, 180, 194, 210});
        drawTextRgba(tex, 40, hdrTop + 17, menu.statusBanner, 2, {248, 210, 96, 255}, 398);
    } else {
        // Authentic 1999 GT2 Brushed Metallic-Platinum Header Bar + Dark Charcoal Typography + Red/White/Blue Stripe
        const int hdrH = 132 - hdrTop;
        for (int py = 0; py < hdrH; ++py) {
            const uint8_t v = static_cast<uint8_t>(216 - (py * 48) / std::max(1, hdrH));
            fillRectRgba(tex, 12, hdrTop + py, tex.width - 24, 1,
                         {v, static_cast<uint8_t>(v + 4), static_cast<uint8_t>(v + 10), 248});
        }
        const int accentSpan = menu.showMiniMusicPlayer ? 860 : (tex.width - 24);
        const int triAccent = accentSpan / 3;
        fillRectRgba(tex, 12, 130, triAccent, 6, {224, 34, 38, 255});
        fillRectRgba(tex, 12 + triAccent, 130, triAccent, 6, {242, 244, 248, 255});
        fillRectRgba(tex, 12 + triAccent * 2, 130, accentSpan - triAccent * 2, 6, {30, 102, 220, 255});

        const int titleTextY = menu.showWindowChrome ? 46 : 24;
        const int subTextY = menu.showWindowChrome ? 92 : 76;
        if (hasCleanLogo && !menu.showMiniMusicPlayer) {
            blitRgbaBilinear(tex, *menu.titleLogoArtwork, tex.width - 240, hdrTop + 4, 200, 122 - hdrTop, 1.0f);
            drawTextRgba(tex, 40, titleTextY, menu.title, 5, {18, 22, 28, 255}, tex.width - 300);
            drawTextRgba(tex, 40, subTextY, menu.subtitle, 3, {46, 52, 64, 255}, tex.width - 300);
        } else {
            drawSlantedParallelogram(tex, tex.width - 216, hdrTop + 8, 68, 28, 12, {30, 102, 220, 255});
            drawSlantedParallelogram(tex, tex.width - 136, hdrTop + 8, 68, 28, 12, {222, 36, 40, 255});
            drawTextRgba(tex, 40, titleTextY, menu.title, 5, {18, 22, 28, 255}, tex.width - 280);
            drawTextRgba(tex, 40, subTextY, menu.subtitle, 3, {46, 52, 64, 255}, std::max(240, subRightEdge - 40));
        }

        // Status banner (narrowed on the left when compact Mini Music Player widget is docked top-right)
        const int bannerW = menu.showMiniMusicPlayer ? 836 : (tex.width - 72);
        fillRectRgba(tex, 36, 148, bannerW, 84, {14, 18, 24, 248});
        strokeRectRgba(tex, 36, 148, bannerW, 84, 2, {184, 196, 214, 240});
        drawWrappedTextRgba(tex, 54, 160, menu.statusBanner, 3, {255, 222, 112, 255}, std::max(160, bannerW - 36), 2);
    }

    // Top-right persistent compact Mini Music Player widget (exact UV hit-test bounds from renderer.h)
    if (menu.showMiniMusicPlayer) {
        const int mx0 = static_cast<int>(std::lround(kMiniMusicMinU * static_cast<float>(tex.width)));
        const int mx1 = static_cast<int>(std::lround(kMiniMusicMaxU * static_cast<float>(tex.width)));
        const int my0 = static_cast<int>(std::lround(kMiniMusicMinV * static_cast<float>(tex.height)));
        const int my1 = static_cast<int>(std::lround(kMiniMusicMaxV * static_cast<float>(tex.height)));
        const int mw = std::max(80, mx1 - mx0);
        const int mh = std::max(56, my1 - my0);

        fillRectRgba(tex, mx0, my0, mw, mh, {22, 24, 30, 246});
        strokeRectRgba(tex, mx0, my0, mw, mh, 2, {182, 190, 204, 242});
        fillRectRgba(tex, mx0 + 2, my0 + 2, (mw - 4) / 2, 4, {224, 36, 40, 255});
        fillRectRgba(tex, mx0 + 2 + (mw - 4) / 2, my0 + 2, (mw - 4) - (mw - 4) / 2, 4, {236, 188, 54, 255});

        // Mini 4-bar EQ indicator on top-left of widget
        const ColorRgba8 eqCol = menu.miniMusicPaused
                                     ? ColorRgba8{235, 178, 72, 232}
                                     : ColorRgba8{246, 206, 86, 255};
        const int eqHeights[4] = {14, 26, 20, 30};
        for (int b = 0; b < 4; ++b) {
            const int bh = menu.miniMusicPaused ? 8 : eqHeights[b];
            fillRectRgba(tex, mx0 + 14 + b * 8, my0 + 44 - bh, 6, bh, eqCol);
        }

        // Status pill on top-right ("BGM" or "PAUSED")
        const std::string statusTag = menu.miniMusicPaused ? "PAUSED" : "BGM";
        const int pillW = menu.miniMusicPaused ? 92 : 62;
        const int pillX = mx1 - pillW - 12;
        const int pillY = my0 + 12;
        const ColorRgba8 pillBg = menu.miniMusicPaused
                                      ? ColorRgba8{66, 46, 16, 240}
                                      : ColorRgba8{44, 48, 56, 240};
        const ColorRgba8 pillFg = menu.miniMusicPaused
                                      ? ColorRgba8{255, 206, 86, 255}
                                      : ColorRgba8{236, 240, 248, 255};
        fillRectRgba(tex, pillX, pillY, pillW, 30, pillBg);
        strokeRectRgba(tex, pillX, pillY, pillW, 30, 2, pillFg);
        drawTextRgba(tex, pillX + (pillW - static_cast<int>(statusTag.size()) * 12 + 2) / 2, pillY + 8,
                     statusTag, 2, pillFg);

        // Track title clipped cleanly between EQ icon and status pill
        const std::string trackTitle =
            menu.miniMusicTrackTitle.empty() ? "GT2 SOUNDTRACK" : menu.miniMusicTrackTitle;
        const int titleX = mx0 + 54;
        const int titleMaxW = std::max(80, pillX - titleX - 12);
        drawTextRgba(tex, titleX, my0 + 20, trackTitle, 2, {245, 250, 255, 255}, titleMaxW);

        // 4 interactive transport buttons mapped 1:1 to getMiniMusicButtonRect(1..4)
        for (int btn = 1; btn <= 4; ++btn) {
            const MiniMusicBtnRect r = getMiniMusicButtonRect(static_cast<uint8_t>(btn));
            const int bx0 = static_cast<int>(std::lround(r.minU * static_cast<float>(tex.width)));
            const int bx1 = static_cast<int>(std::lround(r.maxU * static_cast<float>(tex.width)));
            const int by0 = static_cast<int>(std::lround(r.minVTopDown * static_cast<float>(tex.height)));
            const int by1 = static_cast<int>(std::lround(r.maxVTopDown * static_cast<float>(tex.height)));
            const int bw = std::max(32, bx1 - bx0);
            const int bh = std::max(28, by1 - by0);
            const bool hovered = (menu.miniMusicHoveredBtn == static_cast<uint8_t>(btn));

            ColorRgba8 bBg{30, 34, 40, 242};
            ColorRgba8 bBorder{122, 130, 144, 232};
            ColorRgba8 bFg{240, 244, 250, 255};
            if (btn == 2 && !hovered) {
                bBg = menu.miniMusicPaused ? ColorRgba8{58, 44, 18, 242} : ColorRgba8{40, 46, 56, 242};
                bBorder = menu.miniMusicPaused ? ColorRgba8{236, 188, 56, 238} : ColorRgba8{186, 194, 208, 238};
            }
            if (hovered) {
                bBg = {72, 58, 26, 252};
                bBorder = {246, 206, 86, 255};
                bFg = {255, 255, 255, 255};
            }
            fillRectRgba(tex, bx0, by0, bw, bh, bBg);
            strokeRectRgba(tex, bx0, by0, bw, bh, hovered ? 4 : 2, bBorder);

            const int cx = bx0 + bw / 2;
            const int iconTop = by0 + 10;
            const int labelY = by0 + bh - 24;

            if (btn == 1) {
                fillRectRgba(tex, cx - 16, iconTop + 2, 4, 20, bFg);
                for (int row = 0; row < 20; ++row) {
                    const int span = std::min(row, 19 - row) + 1;
                    fillRectRgba(tex, cx + 12 - span * 2, iconTop + 2 + row, span * 2, 1, bFg);
                }
                drawTextRgba(tex, cx - 24, labelY, "PREV", 2, bFg);
            } else if (btn == 2) {
                if (menu.miniMusicPaused) {
                    for (int row = 0; row < 20; ++row) {
                        const int span = std::min(row, 19 - row) + 1;
                        fillRectRgba(tex, cx - 8, iconTop + 2 + row, span * 2, 1, bFg);
                    }
                    drawTextRgba(tex, cx - 24, labelY, "PLAY", 2, bFg);
                } else {
                    fillRectRgba(tex, cx - 12, iconTop + 2, 8, 20, bFg);
                    fillRectRgba(tex, cx + 4, iconTop + 2, 8, 20, bFg);
                    drawTextRgba(tex, cx - 30, labelY, "PAUSE", 2, bFg);
                }
            } else if (btn == 3) {
                for (int row = 0; row < 20; ++row) {
                    const int span = std::min(row, 19 - row) + 1;
                    fillRectRgba(tex, cx - 12, iconTop + 2 + row, span * 2, 1, bFg);
                }
                fillRectRgba(tex, cx + 12, iconTop + 2, 4, 20, bFg);
                drawTextRgba(tex, cx - 24, labelY, "NEXT", 2, bFg);
            } else {
                fillRectRgba(tex, cx - 16, iconTop + 4, 32, 4, bFg);
                fillRectRgba(tex, cx - 16, iconTop + 12, 24, 4, bFg);
                fillRectRgba(tex, cx - 16, iconTop + 20, 32, 4, bFg);
                drawTextRgba(tex, cx - 18, labelY, "LIB", 2, bFg);
            }
        }
    }

    // Buttons list & rich v8 layouts (exact vertical button bounds 248..988 -> 0.242..0.965)
    constexpr int kBtnAreaTop = 248;
    constexpr int kBtnAreaBottom = 988;

    switch (menu.kind) {
        case MenuPanelKind::BootSplash:
            drawBootSplashScreen(tex, menu);
            break;

        case MenuPanelKind::Loading:
            drawLoadingScreen(tex, menu);
            break;

        case MenuPanelKind::ControlsTutorial:
            drawControlsTutorialScreen(tex, menu);
            break;

        case MenuPanelKind::Showroom: {
            drawMenuButtonColumn(tex, menu, 36, 760, kBtnAreaTop, kBtnAreaBottom);
            drawInfoCardRgba(tex, 816, kBtnAreaTop, tex.width - 852, kBtnAreaBottom - kBtnAreaTop,
                             "VEHICLE SPECIFICATIONS", menu.infoLines, false);
            break;
        }

        case MenuPanelKind::Results: {
            drawMenuButtonColumn(tex, menu, 36, 580, kBtnAreaTop, kBtnAreaBottom);
            drawInfoCardRgba(tex, 640, kBtnAreaTop, tex.width - 676, kBtnAreaBottom - kBtnAreaTop,
                             "FINAL RACE STANDINGS", menu.infoLines, true);
            break;
        }

        case MenuPanelKind::Title: {
            // Iconic GT2 2-column x 3-row floating menu inside the feathered smoked band (y = 548..836)
            for (size_t i = 0; i < menu.buttons.size() && i < 6; ++i) {
                const auto& btn = menu.buttons[i];
                const int col = static_cast<int>(i / 3);
                const int row = static_cast<int>(i % 3);
                const int bx = (col == 0) ? 104 : 792;
                const int bw = 640;
                const int bh = 90;
                const int by = 548 + row * 97;
                const bool focused = btn.hovered || (static_cast<int>(i) == menu.focusedIndex);

                if (focused) {
                    fillRectRgba(tex, bx, by, bw, bh, {58, 64, 76, 228});
                    fillRectRgba(tex, bx + 4, by + 3, bw - 8, 2, {255, 232, 150, 195});
                    strokeRectRgba(tex, bx, by, bw, bh, 3, {248, 194, 52, 255});
                }

                ColorRgba8 slashCol{216, 222, 232, 245};
                if (i == 0) slashCol = {228, 36, 40, 255};
                else if (i == 1) slashCol = {34, 108, 224, 255};
                else if (focused) slashCol = {248, 194, 52, 255};
                drawSlantedParallelogram(tex, bx + 18, by + 16, 11, bh - 32, 12, slashCol);
                drawSlantedParallelogram(tex, bx + 36, by + 16, 11, bh - 32, 12, slashCol);

                const int tx = bx + 68;
                const int maxTw = bw - 84;
                render_internal::drawTextRgbaShadowed(
                    tex, tx, by + 12, btn.label, 4,
                    focused ? ColorRgba8{255, 246, 198, 255} : ColorRgba8{255, 255, 255, 255},
                    maxTw, true, {0, 0, 0, 235});
                if (!btn.sublabel.empty()) {
                    render_internal::drawTextRgbaShadowed(
                        tex, tx, by + 52, btn.sublabel, 3,
                        focused ? ColorRgba8{255, 220, 104, 255} : ColorRgba8{210, 222, 240, 255},
                        maxTw, false, {0, 0, 0, 225});
                }
            }
            break;
        }

        case MenuPanelKind::Customize: {
            // Wide 62% button column so large scale=3 customization labels never truncate!
            drawMenuButtonColumn(tex, menu, 36, 948, kBtnAreaTop, kBtnAreaBottom);
            drawInfoCardRgba(tex, 1004, kBtnAreaTop, tex.width - 1040, kBtnAreaBottom - kBtnAreaTop,
                             "LIVE BUILD", menu.infoLines, false);
            const int tipY = kBtnAreaBottom - 134;
            fillRectRgba(tex, 1018, tipY, tex.width - 1068, 118, {12, 20, 34, 246});
            strokeRectRgba(tex, 1018, tipY, tex.width - 1068, 118, 2, {94, 174, 250, 235});
            drawTextRgba(tex, 1034, tipY + 12, "QUICK TIPS", 3, {255, 220, 104, 255});
            drawTextRgba(tex, 1034, tipY + 42, "STICK L/R: STEP VALUES", 2, {236, 244, 255, 255}, tex.width - 1100);
            drawTextRgba(tex, 1034, tipY + 66, "TOP BAR: DRAG WINDOW", 2, {204, 230, 255, 255}, tex.width - 1100);
            drawTextRgba(tex, 1034, tipY + 90, "CORNER: RESIZE WINDOW", 2, {204, 230, 255, 255}, tex.width - 1100);
            break;
        }

        case MenuPanelKind::CustomizeCockpit: {
            // Authentic 1999 GT2 Cockpit Studio: deep metallic carbon-slate, Crimson + Cobalt split top accent, Championship Gold active border
            const int cardX = 1004;
            const int cardW = tex.width - 1040;
            const int cardH = kBtnAreaBottom - kBtnAreaTop;
            fillRectRgba(tex, cardX, kBtnAreaTop, cardW, cardH, {18, 20, 26, 240});
            const int halfSplit = cardW / 2;
            fillRectRgba(tex, cardX, kBtnAreaTop, halfSplit, 6, {224, 34, 38, 255});
            fillRectRgba(tex, cardX + halfSplit, kBtnAreaTop, cardW - halfSplit, 6, {30, 102, 220, 255});
            strokeRectRgba(tex, cardX, kBtnAreaTop + 6, cardW, cardH - 6, 3, {248, 194, 52, 242});

            drawMenuButtonColumn(tex, menu, 36, 948, kBtnAreaTop, kBtnAreaBottom);
            drawInfoCardRgba(tex, cardX + 6, kBtnAreaTop + 10, cardW - 12, cardH - 150,
                             "COCKPIT STUDIO", menu.infoLines, false);

            const int tipY = kBtnAreaBottom - 134;
            fillRectRgba(tex, 1018, tipY, tex.width - 1068, 118, {14, 18, 26, 248});
            strokeRectRgba(tex, 1018, tipY, tex.width - 1068, 118, 2, {255, 206, 64, 240});
            drawTextRgba(tex, 1034, tipY + 12, "DRIVER SEAT PREVIEW", 3, {255, 208, 68, 255});
            drawTextRgba(tex, 1034, tipY + 42, "STICK L/R: CYCLE PART", 2, {244, 248, 255, 255}, tex.width - 1100);
            drawTextRgba(tex, 1034, tipY + 66, "LOOK AROUND: INSPECT CABIN", 2, {210, 228, 255, 255}, tex.width - 1100);
            drawTextRgba(tex, 1034, tipY + 90, "TRIGGER: TOGGLE / APPLY", 2, {210, 228, 255, 255}, tex.width - 1100);
            break;
        }

        case MenuPanelKind::Music: {
            drawMenuButtonColumn(tex, menu, 36, 916, kBtnAreaTop, kBtnAreaBottom);
            drawInfoCardRgba(tex, 972, kBtnAreaTop, tex.width - 1008, kBtnAreaBottom - kBtnAreaTop,
                             "AUDIO DECK", menu.infoLines, false);
            // Stylized equalizer bars at bottom of audio card
            for (int b = 0; b < 14; ++b) {
                const int bh = 28 + ((b * 34 + 14) % 76);
                const ColorRgba8 eqCol = (b < 7) ? ColorRgba8{65, 198, 255, 235} : ColorRgba8{238, 78, 72, 235};
                fillRectRgba(tex, 996 + b * 34, kBtnAreaBottom - 32 - bh, 22, bh, eqCol);
            }
            break;
        }

        case MenuPanelKind::Standard:
        default: {
            if (!menu.infoLines.empty()) {
                drawMenuButtonColumn(tex, menu, 36, 860, kBtnAreaTop, kBtnAreaBottom);
                drawInfoCardRgba(tex, 916, kBtnAreaTop, tex.width - 952, kBtnAreaBottom - kBtnAreaTop,
                                 "DETAILS", menu.infoLines, false);
            } else {
                drawMenuButtonColumn(tex, menu, 40, tex.width - 80, kBtnAreaTop, kBtnAreaBottom);
            }
            break;
        }
    }

    // Bottom-right resize handle (u >= 0.90, vTopDown >= 0.90 -> x >= 1382, y >= 922)
    if (menu.showWindowChrome) {
        const bool active = menu.resizeHandleHovered || menu.resizeDragging;
        const ColorRgba8 gripCol = menu.resizeDragging
                                       ? ColorRgba8{255, 210, 75, 255}
                                       : (active ? ColorRgba8{110, 228, 255, 255} : ColorRgba8{152, 174, 206, 224});
        if (active) {
            fillRectRgba(tex, 1384, 932, 144, 84, {22, 48, 86, 238});
            strokeRectRgba(tex, 1384, 932, 144, 84, 4, gripCol);
            const int pct = static_cast<int>(std::lround(std::clamp(menu.windowScale, kWindowScaleMin, kWindowScaleMax) * 100.0f));
            drawTextRgba(tex, 1400, 946, std::to_string(pct) + "%", 2, gripCol);
        } else {
            drawTextRgba(tex, 1396, 988, "RESIZE", 2, {164, 184, 214, 195});
        }
        drawLineRgba(tex, 1484.0f, 1012.0f, 1524.0f, 972.0f, 4.0f, gripCol);
        drawLineRgba(tex, 1498.0f, 1012.0f, 1524.0f, 986.0f, 4.0f, gripCol);
        drawLineRgba(tex, 1512.0f, 1012.0f, 1524.0f, 1000.0f, 4.0f, gripCol);
    }

    if (flipVertical) {
        flipRgbaVertical(tex);
    }
}

RgbaTexture buildMenuPanelTexture(const VrMenuPanelState& menu) {
    RgbaTexture tex{};
    buildMenuPanelTextureInto(menu, tex, true);
    return tex;
}

RgbaTexture buildEnvironmentMapTexture(const ColorRgba8& skyColor, const ColorRgba8& groundColor) {
    RgbaTexture tex{};
    tex.width = 256;
    tex.height = 128;
    tex.rgba.resize(static_cast<size_t>(tex.width) * tex.height * 4);

    const Vec3 sunDir = Vec3{0.45f, 0.72f, -0.52f}.normalized();
    for (int y = 0; y < tex.height; ++y) {
        // OpenGL row 0 = bottom (v = 0, -Y ground), row height-1 = top (v = 1, +Y zenith)
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(tex.height);
        const float elev = (v - 0.5f) * kPi;  // [-pi/2, +pi/2]
        const float sinE = std::sin(elev);
        const float cosE = std::cos(elev);

        for (int x = 0; x < tex.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(tex.width);
            const float azim = (u - 0.5f) * 2.0f * kPi;
            const Vec3 dir{cosE * std::sin(azim), sinE, -cosE * std::cos(azim)};

            float r = 0.0f, g = 0.0f, b = 0.0f;
            if (sinE >= 0.0f) {
                const float horizonBlend = std::pow(1.0f - sinE, 3.0f);
                const float band = 0.5f + 0.5f * std::sin(azim * 3.0f) * horizonBlend;
                r = skyColor.r * (1.0f - horizonBlend) + (215.0f + 25.0f * band) * horizonBlend;
                g = skyColor.g * (1.0f - horizonBlend) + (225.0f + 20.0f * band) * horizonBlend;
                b = skyColor.b * (1.0f - horizonBlend) + 245.0f * horizonBlend;
            } else {
                const float groundBlend = std::clamp(-sinE * 2.5f, 0.0f, 1.0f);
                r = 165.0f * (1.0f - groundBlend) + groundColor.r * groundBlend;
                g = 170.0f * (1.0f - groundBlend) + groundColor.g * groundBlend;
                b = 178.0f * (1.0f - groundBlend) + groundColor.b * groundBlend;
            }

            // Crisp GT2 specular sun & cloud streaks
            const float sunDot = std::max(0.0f, dir.dot(sunDir));
            const float sunGlow = std::pow(sunDot, 48.0f) * 240.0f + std::pow(sunDot, 6.0f) * 45.0f;
            r = std::clamp(r + sunGlow, 0.0f, 255.0f);
            g = std::clamp(g + sunGlow * 0.95f, 0.0f, 255.0f);
            b = std::clamp(b + sunGlow * 0.85f, 0.0f, 255.0f);

            const size_t idx = (static_cast<size_t>(y) * tex.width + x) * 4;
            tex.rgba[idx + 0] = static_cast<uint8_t>(r);
            tex.rgba[idx + 1] = static_cast<uint8_t>(g);
            tex.rgba[idx + 2] = static_cast<uint8_t>(b);
            tex.rgba[idx + 3] = 255;
        }
    }
    return tex;
}

RgbaTexture buildShowroomEnvironmentMapTexture() {
    RgbaTexture tex{};
    tex.width = 256;
    tex.height = 128;
    tex.rgba.resize(static_cast<size_t>(tex.width) * tex.height * 4);

    for (int y = 0; y < tex.height; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(tex.height);
        const float elev = (v - 0.5f) * kPi;
        const float sinE = std::sin(elev);

        for (int x = 0; x < tex.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(tex.width);
            const float azim = (u - 0.5f) * 2.0f * kPi;

            // Dark charcoal garage studio with crisp overhead & side softbox light strips
            float r = 18.0f;
            float g = 22.0f;
            float b = 32.0f;
            if (sinE > 0.0f) {
                const float overhead = std::pow(sinE, 0.7f);
                const float stripWave = 0.5f + 0.5f * std::cos(azim * 2.0f);
                const float softbox = (sinE > 0.35f && sinE < 0.85f) ? (std::pow(stripWave, 4.0f) * 215.0f) : 0.0f;
                const float keyStrip = (std::abs(sinE - 0.24f) < 0.07f) ? (120.0f * (0.5f + 0.5f * std::sin(azim * 3.0f))) : 0.0f;
                r += 24.0f * overhead + softbox * 0.96f + keyStrip * 0.75f;
                g += 32.0f * overhead + softbox * 0.98f + keyStrip * 0.88f;
                b += 54.0f * overhead + softbox * 1.00f + keyStrip * 1.00f;
            } else {
                const float rim = std::pow(1.0f - std::min(1.0f, -sinE * 3.0f), 2.0f);
                r += 20.0f * rim;
                g += 28.0f * rim;
                b += 46.0f * rim;
            }

            const size_t idx = (static_cast<size_t>(y) * tex.width + x) * 4;
            tex.rgba[idx + 0] = static_cast<uint8_t>(std::clamp(r, 0.0f, 255.0f));
            tex.rgba[idx + 1] = static_cast<uint8_t>(std::clamp(g, 0.0f, 255.0f));
            tex.rgba[idx + 2] = static_cast<uint8_t>(std::clamp(b, 0.0f, 255.0f));
            tex.rgba[idx + 3] = 255;
        }
    }
    return tex;
}

SubMesh buildShowroomStudioFloorMesh() {
    SubMesh sm{};
    // Intimate enclosed 1999 PS1 GT2 Dealership / Showroom Hall:
    // X in [-5.8, +5.8] (11.6m wide), Z in [-6.8, +3.8] (10.6m deep), Y in [-0.025, +4.38] (4.4m tall)
    constexpr float minX = -5.8f, maxX = 5.8f;
    constexpr float minZ = -6.8f, maxZ = 3.8f;
    constexpr float floorY = -0.025f;
    constexpr float ceilY = 4.38f;

    auto emitQuad = [&](const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d,
                        const Vec3& n, ColorRgba8 col, float envW) {
        const uint32_t base = static_cast<uint32_t>(sm.vertices.size());
        sm.vertices.push_back(Vertex{a, n, {0.0f, 0.0f}, col, envW});
        sm.vertices.push_back(Vertex{b, n, {1.0f, 0.0f}, col, envW});
        sm.vertices.push_back(Vertex{c, n, {1.0f, 1.0f}, col, envW});
        sm.vertices.push_back(Vertex{d, n, {0.0f, 1.0f}, col, envW});
        sm.indices.push_back(base + 0); sm.indices.push_back(base + 1); sm.indices.push_back(base + 2);
        sm.indices.push_back(base + 0); sm.indices.push_back(base + 2); sm.indices.push_back(base + 3);
    };

    // 1. Checkered motorsport dealership tile floor (inward +Y normal -> CCW from above)
    constexpr int kTilesX = 12;
    constexpr int kTilesZ = 10;
    const float dx = (maxX - minX) / kTilesX;
    const float dz = (maxZ - minZ) / kTilesZ;
    for (int iz = 0; iz < kTilesZ; ++iz) {
        for (int ix = 0; ix < kTilesX; ++ix) {
            const float x0 = minX + static_cast<float>(ix) * dx;
            const float x1 = x0 + dx;
            const float z0 = minZ + static_cast<float>(iz) * dz;
            const float z1 = z0 + dz;
            const bool alt = ((ix + iz) & 1) == 0;
            const ColorRgba8 col = alt ? ColorRgba8{24, 32, 48, 255} : ColorRgba8{54, 62, 78, 255};
            const float envW = alt ? 0.25f : 0.40f;
            // +Y normal: (x0,z0) -> (x0,z1) -> (x1,z1) -> (x1,z0)
            emitQuad({x0, floorY, z0}, {x0, floorY, z1}, {x1, floorY, z1}, {x1, floorY, z0},
                     {0.0f, 1.0f, 0.0f}, col, envW);
        }
    }

    // 2. Four enclosed PS1 GT2 Showroom walls with horizontal speed-stripe & structural pilasters
    auto emitWall = [&](const Vec3& p0, const Vec3& p1, const Vec3& nIn, float lengthM) {
        const Vec3 dir = (p1 - p0).normalized();
        auto addBand = [&](float y0, float y1, ColorRgba8 col, float envW) {
            const Vec3 a = p0 + Vec3{0, y0, 0};
            const Vec3 b = p1 + Vec3{0, y0, 0};
            const Vec3 c = p1 + Vec3{0, y1, 0};
            const Vec3 d = p0 + Vec3{0, y1, 0};
            emitQuad(a, b, c, d, nIn, col, envW);
        };
        // Brushed aluminum lower wainscoting
        addBand(floorY, 0.95f, {74, 82, 96, 255}, 0.35f);
        // Classic GT2 Crimson / White / Royal Blue speed stripe
        addBand(0.95f, 1.05f, {224, 36, 40, 255}, 0.25f);
        addBand(1.05f, 1.13f, {240, 244, 248, 255}, 0.25f);
        addBand(1.13f, 1.24f, {30, 104, 224, 255}, 0.25f);
        // Deep GT2 Simulation Mode royal-navy upper wall
        addBand(1.24f, 3.85f, {20, 38, 76, 255}, 0.22f);
        // Brushed silver upper cornice
        addBand(3.85f, ceilY, {92, 100, 114, 255}, 0.35f);

        // Vertical silver pilasters every ~2.8m
        const int numCols = std::max(2, static_cast<int>(lengthM / 2.8f));
        for (int k = 0; k <= numCols; ++k) {
            const float s = (static_cast<float>(k) / numCols) * lengthM;
            const float hw = 0.08f;
            const float s0 = std::max(0.0f, s - hw);
            const float s1 = std::min(lengthM, s + hw);
            const Vec3 q0 = p0 + dir * s0 + nIn * 0.02f;
            const Vec3 q1 = p0 + dir * s1 + nIn * 0.02f;
            emitQuad(q0 + Vec3{0, floorY, 0}, q1 + Vec3{0, floorY, 0},
                     q1 + Vec3{0, ceilY, 0}, q0 + Vec3{0, ceilY, 0},
                     nIn, {126, 134, 148, 255}, 0.45f);
        }

        // Illuminated dealership wall display panel in center of wall
        const float midS = lengthM * 0.5f;
        const float panHalfW = std::min(1.9f, lengthM * 0.22f);
        const Vec3 f0 = p0 + dir * (midS - panHalfW) + nIn * 0.03f;
        const Vec3 f1 = p0 + dir * (midS + panHalfW) + nIn * 0.03f;
        emitQuad(f0 + Vec3{0, 1.55f, 0}, f1 + Vec3{0, 1.55f, 0},
                 f1 + Vec3{0, 3.25f, 0}, f0 + Vec3{0, 3.25f, 0},
                 nIn, {156, 166, 182, 255}, 0.45f);
        const Vec3 i0 = p0 + dir * (midS - panHalfW + 0.08f) + nIn * 0.045f;
        const Vec3 i1 = p0 + dir * (midS + panHalfW - 0.08f) + nIn * 0.045f;
        emitQuad(i0 + Vec3{0, 1.63f, 0}, i1 + Vec3{0, 1.63f, 0},
                 i1 + Vec3{0, 3.17f, 0}, i0 + Vec3{0, 3.17f, 0},
                 nIn, {46, 98, 178, 255}, 0.30f);
    };

    // CCW winding looking from inside the room toward each wall:
    emitWall({minX, 0, minZ}, {maxX, 0, minZ}, { 0, 0,  1}, maxX - minX);  // Front/far wall (Z = -6.8, faces +Z)
    emitWall({maxX, 0, maxZ}, {minX, 0, maxZ}, { 0, 0, -1}, maxX - minX);  // Rear wall (Z = +3.8, faces -Z)
    emitWall({minX, 0, maxZ}, {minX, 0, minZ}, { 1, 0,  0}, maxZ - minZ);  // Left wall (X = -5.8, faces +X)
    emitWall({maxX, 0, minZ}, {maxX, 0, maxZ}, {-1, 0,  0}, maxZ - minZ);  // Right wall (X = +5.8, faces -X)

    // 3. Ceiling + 4 bright studio overhead softbox light bays (normal -Y)
    emitQuad({minX, ceilY, minZ}, {maxX, ceilY, minZ}, {maxX, ceilY, maxZ}, {minX, ceilY, maxZ},
             {0.0f, -1.0f, 0.0f}, {22, 28, 42, 255}, 0.15f);
    const std::array<Vec2, 4> lightCenters = {{{-2.4f, -2.65f}, {2.4f, -2.65f}, {-2.4f, 0.2f}, {2.4f, 0.2f}}};
    for (const Vec2& lc : lightCenters) {
        emitQuad({lc.x - 1.1f, ceilY - 0.02f, lc.y - 0.65f},
                 {lc.x + 1.1f, ceilY - 0.02f, lc.y - 0.65f},
                 {lc.x + 1.1f, ceilY - 0.02f, lc.y + 0.65f},
                 {lc.x - 1.1f, ceilY - 0.02f, lc.y + 0.65f},
                 {0.0f, -1.0f, 0.0f}, {235, 244, 255, 255}, 0.0f);
    }

    return sm;
}

SubMesh buildShowroomTurntableHighlightMesh() {
    SubMesh sm{};
    sm.textureIndex = -1;
    sm.semiTransparent = true;
    constexpr int kSlices = 64;
    const float y = 0.03f;
    const float rIn = 2.66f;
    const float rOut = 2.84f;
    const ColorRgba8 col{255, 255, 255, 255};
    for (int i = 0; i < kSlices; ++i) {
        const float a0 = (static_cast<float>(i) / kSlices) * 2.0f * kPi;
        const float a1 = (static_cast<float>(i + 1) / kSlices) * 2.0f * kPi;
        const float c0 = std::cos(a0), s0 = std::sin(a0);
        const float c1 = std::cos(a1), s1 = std::sin(a1);
        const uint32_t base = static_cast<uint32_t>(sm.vertices.size());
        sm.vertices.push_back(Vertex{{rIn  * c0, y, rIn  * s0}, {0, 1, 0}, {0, 0}, col, 0.0f});
        sm.vertices.push_back(Vertex{{rIn  * c1, y, rIn  * s1}, {0, 1, 0}, {1, 0}, col, 0.0f});
        sm.vertices.push_back(Vertex{{rOut * c1, y, rOut * s1}, {0, 1, 0}, {1, 1}, col, 0.0f});
        sm.vertices.push_back(Vertex{{rOut * c0, y, rOut * s0}, {0, 1, 0}, {0, 1}, col, 0.0f});
        sm.indices.push_back(base + 0); sm.indices.push_back(base + 1); sm.indices.push_back(base + 2);
        sm.indices.push_back(base + 0); sm.indices.push_back(base + 2); sm.indices.push_back(base + 3);
    }
    return sm;
}

SubMesh buildShowroomTurntableMesh() {
    SubMesh sm{};
    constexpr int kSlices = 64;
    const float topY = 0.02f;
    const float botY = -0.025f;
    const float innerR = 2.48f;
    const float outerR = 2.66f;
    const float rimOuterR = 2.74f;

    // Top carbon deck: center vertex + concentric rings with subtle radial panel spokes so spin is obvious
    sm.vertices.push_back(Vertex{{0.0f, topY, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.5f, 0.5f}, {32, 36, 44, 255}, 0.25f});
    auto addTopRing = [&](float r, ColorRgba8 baseCol, ColorRgba8 spokeCol, float envW) {
        const uint32_t startIdx = static_cast<uint32_t>(sm.vertices.size());
        for (int i = 0; i <= kSlices; ++i) {
            const float a = (static_cast<float>(i) / static_cast<float>(kSlices)) * 2.0f * kPi;
            const float x = r * std::cos(a);
            const float z = r * std::sin(a);
            const bool isSpoke = (i % 8 == 0);
            const ColorRgba8 c = isSpoke ? spokeCol : baseCol;
            sm.vertices.push_back(Vertex{{x, topY, z}, {0.0f, 1.0f, 0.0f}, {0.5f, 0.5f}, c, envW});
        }
        return startIdx;
    };

    const uint32_t rMid = addTopRing(1.45f, {38, 41, 46, 255}, {76, 82, 92, 255}, 0.35f);
    const uint32_t rDeck = addTopRing(innerR, {46, 49, 56, 255}, {148, 156, 168, 255}, 0.44f);
    const uint32_t rTrim = addTopRing(outerR, {168, 174, 186, 255}, {236, 206, 112, 255}, 0.80f);

    for (int i = 0; i < kSlices; ++i) {
        sm.indices.push_back(0);
        sm.indices.push_back(rMid + static_cast<uint32_t>(i + 1));
        sm.indices.push_back(rMid + static_cast<uint32_t>(i));
    }
    auto connectRings = [&](uint32_t a0, uint32_t b0) {
        for (int i = 0; i < kSlices; ++i) {
            const uint32_t i00 = a0 + static_cast<uint32_t>(i);
            const uint32_t i10 = i00 + 1;
            const uint32_t i01 = b0 + static_cast<uint32_t>(i);
            const uint32_t i11 = i01 + 1;
            sm.indices.push_back(i00);
            sm.indices.push_back(i11);
            sm.indices.push_back(i10);
            sm.indices.push_back(i00);
            sm.indices.push_back(i01);
            sm.indices.push_back(i11);
        }
    };
    connectRings(rMid, rDeck);
    connectRings(rDeck, rTrim);

    // Beveled outer brushed-titanium & warm-gold accent skirt dropping to studio floor
    const uint32_t skirtTop = static_cast<uint32_t>(sm.vertices.size());
    for (int i = 0; i <= kSlices; ++i) {
        const float a = (static_cast<float>(i) / static_cast<float>(kSlices)) * 2.0f * kPi;
        const float c = std::cos(a), s = std::sin(a);
        const Vec3 n = Vec3{c, 0.35f, s}.normalized();
        sm.vertices.push_back(Vertex{{outerR * c, topY, outerR * s}, n, {0.0f, 1.0f}, {228, 192, 96, 255}, 0.68f});
    }
    const uint32_t skirtBot = static_cast<uint32_t>(sm.vertices.size());
    for (int i = 0; i <= kSlices; ++i) {
        const float a = (static_cast<float>(i) / static_cast<float>(kSlices)) * 2.0f * kPi;
        const float c = std::cos(a), s = std::sin(a);
        const Vec3 n = Vec3{c, 0.25f, s}.normalized();
        sm.vertices.push_back(Vertex{{rimOuterR * c, botY, rimOuterR * s}, n, {0.0f, 0.0f}, {36, 39, 46, 255}, 0.30f});
    }
    for (int i = 0; i < kSlices; ++i) {
        const uint32_t i00 = skirtTop + static_cast<uint32_t>(i);
        const uint32_t i10 = i00 + 1;
        const uint32_t i01 = skirtBot + static_cast<uint32_t>(i);
        const uint32_t i11 = i01 + 1;
        sm.indices.push_back(i00);
        sm.indices.push_back(i10);
        sm.indices.push_back(i11);
        sm.indices.push_back(i00);
        sm.indices.push_back(i11);
        sm.indices.push_back(i01);
    }
    return sm;
}

SubMesh buildHorizonGroundMesh() {
    SubMesh sm{};
    constexpr int kSlices = 48;
    const float rInner = 220.0f;
    const float rOuter = 1280.0f;
    const float y = -28.0f;

    sm.vertices.push_back(Vertex{{0.0f, y, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.5f, 0.5f}, {72, 82, 70, 255}, 0.0f});
    auto addRing = [&](float r, ColorRgba8 c) {
        const uint32_t base = static_cast<uint32_t>(sm.vertices.size());
        for (int i = 0; i <= kSlices; ++i) {
            const float a = (static_cast<float>(i) / static_cast<float>(kSlices)) * 2.0f * kPi;
            sm.vertices.push_back(Vertex{{r * std::cos(a), y, r * std::sin(a)}, {0.0f, 1.0f, 0.0f}, {0.5f, 0.5f}, c, 0.0f});
        }
        return base;
    };
    const uint32_t r0 = addRing(rInner, {76, 86, 74, 255});
    const uint32_t r1 = addRing(rOuter, {145, 160, 175, 255});

    for (int i = 0; i < kSlices; ++i) {
        sm.indices.push_back(0);
        sm.indices.push_back(r0 + static_cast<uint32_t>(i + 1));
        sm.indices.push_back(r0 + static_cast<uint32_t>(i));
    }
    for (int i = 0; i < kSlices; ++i) {
        const uint32_t a0 = r0 + static_cast<uint32_t>(i);
        const uint32_t a1 = a0 + 1;
        const uint32_t b0 = r1 + static_cast<uint32_t>(i);
        const uint32_t b1 = b0 + 1;
        sm.indices.push_back(a0);
        sm.indices.push_back(b1);
        sm.indices.push_back(a1);
        sm.indices.push_back(a0);
        sm.indices.push_back(b0);
        sm.indices.push_back(b1);
    }
    return sm;
}

RgbaTexture buildBuiltinDecalTexture(int index, int customNumber) {
    RgbaTexture tex{};
    if (index <= 0) {
        return tex;
    }
    tex.width = 256;
    tex.height = 256;
    tex.rgba.assign(static_cast<size_t>(tex.width) * tex.height * 4, 0);

    switch (index) {
        case 1: {
            // GT Racing Stripes: crisp twin center stripes + red/blue pinlines
            fillRectRgba(tex, 88, 6, 32, 244, {245, 248, 255, 242});
            fillRectRgba(tex, 136, 6, 32, 244, {245, 248, 255, 242});
            fillRectRgba(tex, 76, 6, 8, 244, {225, 42, 38, 238});
            fillRectRgba(tex, 172, 6, 8, 244, {36, 126, 238, 238});
            break;
        }
        case 2: {
            // #77 Motorsport Roundel
            drawCircleRgba(tex, 128, 128, 108, {18, 22, 28, 245});
            drawCircleRgba(tex, 128, 128, 98, {248, 248, 252, 248});
            drawCircleRgba(tex, 128, 128, 92, {220, 42, 38, 235});
            drawCircleRgba(tex, 128, 128, 84, {248, 248, 252, 250});
            drawTextRgba(tex, 60, 72, "77", 12, {18, 22, 30, 255});
            drawTextRgba(tex, 86, 178, "TURISMO", 2, {34, 105, 220, 255});
            break;
        }
        case 3: {
            // Rising Sun motorsport emblem
            for (int y = 0; y < 256; ++y) {
                for (int x = 0; x < 256; ++x) {
                    const float dx = static_cast<float>(x - 128);
                    const float dy = static_cast<float>(y - 128);
                    const float r = std::hypot(dx, dy);
                    if (r > 118.0f) continue;
                    const float ang = std::atan2(dy, dx);
                    const int sector = static_cast<int>(std::floor((ang + kPi) / (kPi / 8.0f)));
                    const bool redRay = (r < 44.0f) || ((sector & 1) == 0);
                    const float alphaFade = std::clamp((118.0f - r) / 10.0f, 0.0f, 1.0f);
                    const uint8_t a = static_cast<uint8_t>(235.0f * alphaFade);
                    if (redRay) {
                        blendPixelRgba(tex, x, y, {220, 32, 36, a});
                    } else {
                        blendPixelRgba(tex, x, y, {246, 246, 250, static_cast<uint8_t>(a * 0.85f)});
                    }
                }
            }
            break;
        }
        case 4: {
            // Carbon Racing Crest + GT chevrons
            fillRectRgba(tex, 42, 36, 172, 184, {22, 26, 34, 238});
            strokeRectRgba(tex, 42, 36, 172, 184, 5, {195, 208, 228, 248});
            fillRectRgba(tex, 52, 48, 72, 64, {36, 122, 235, 245});
            fillRectRgba(tex, 132, 48, 72, 64, {225, 40, 38, 245});
            drawTextRgba(tex, 74, 58, "G", 5, {252, 252, 255, 255});
            drawTextRgba(tex, 154, 58, "T", 5, {252, 252, 255, 255});
            drawLineRgba(tex, 58.0f, 140.0f, 128.0f, 168.0f, 8.0f, {240, 195, 70, 245});
            drawLineRgba(tex, 198.0f, 140.0f, 128.0f, 168.0f, 8.0f, {240, 195, 70, 245});
            drawTextRgba(tex, 72, 182, "TURISMO VR", 2, {235, 242, 255, 255});
            break;
        }
        case 5: {
            // Twin Viper Wide Stripes: aggressive broad double stripes with dark outline & metallic sheen
            fillRectRgba(tex, 38, 4, 78, 248, {20, 24, 32, 242});
            fillRectRgba(tex, 140, 4, 78, 248, {20, 24, 32, 242});
            fillRectRgba(tex, 44, 4, 66, 248, {244, 246, 252, 248});
            fillRectRgba(tex, 146, 4, 66, 248, {244, 246, 252, 248});
            // Subtle inner silver sheen & center pinlines
            fillRectRgba(tex, 52, 4, 14, 248, {210, 222, 238, 125});
            fillRectRgba(tex, 154, 4, 14, 248, {210, 222, 238, 125});
            fillRectRgba(tex, 121, 4, 4, 248, {225, 42, 38, 220});
            fillRectRgba(tex, 131, 4, 4, 248, {225, 42, 38, 220});
            break;
        }
        case 6: {
            // JDM Touge Katana Slash Banner: diagonal carbon sash + crimson/white blade slash + TOUGE SPEC
            for (int y = 0; y < 256; ++y) {
                for (int x = 0; x < 256; ++x) {
                    const float diag = static_cast<float>(x) * 0.62f + static_cast<float>(y) * 0.78f - 178.0f;
                    if (std::abs(diag) < 58.0f) {
                        const bool carbonCheck = (((x / 4) + (y / 4)) & 1) == 0;
                        const uint8_t c = carbonCheck ? 24 : 34;
                        blendPixelRgba(tex, x, y, {c, static_cast<uint8_t>(c + 3), static_cast<uint8_t>(c + 8), 238});
                    }
                    if (std::abs(diag + 34.0f) < 6.0f || std::abs(diag - 34.0f) < 6.0f) {
                        blendPixelRgba(tex, x, y, {228, 38, 42, 248});
                    }
                    if (std::abs(diag - 44.0f) < 3.0f) {
                        blendPixelRgba(tex, x, y, {245, 202, 72, 245});
                    }
                }
            }
            // Razor-sharp white/silver katana sweep
            drawLineRgba(tex, 16.0f, 224.0f, 236.0f, 44.0f, 16.0f, {246, 248, 255, 250});
            drawLineRgba(tex, 20.0f, 232.0f, 242.0f, 52.0f, 5.0f, {225, 36, 40, 248});
            drawLineRgba(tex, 14.0f, 214.0f, 230.0f, 36.0f, 3.0f, {165, 210, 255, 235});
            fillRectRgba(tex, 38, 198, 180, 34, {14, 18, 26, 236});
            strokeRectRgba(tex, 38, 198, 180, 34, 2, {228, 42, 42, 248});
            drawTextRgba(tex, 68, 208, "TOUGE SPEC", 2, {248, 250, 255, 255});
            break;
        }
        case 7: {
            // Checkered Flag Diagonal Tear: waving high-contrast racing checks with crimson ribbon border
            for (int y = 0; y < 256; ++y) {
                for (int x = 0; x < 256; ++x) {
                    const float fx = static_cast<float>(x);
                    const float fy = static_cast<float>(y);
                    const float wave = std::sin(fx * 0.045f) * 14.0f;
                    const float band = (fy - 220.0f + fx * 0.72f) + wave;
                    if (band < -64.0f || band > 64.0f) continue;
                    const float edge = 64.0f - std::abs(band);
                    const uint8_t alpha = static_cast<uint8_t>(std::clamp(edge * 28.0f, 0.0f, 248.0f));
                    if (edge < 8.0f) {
                        blendPixelRgba(tex, x, y, {225, 36, 38, alpha});
                        continue;
                    }
                    const int cx = static_cast<int>(std::floor((fx + wave * 0.5f) / 22.0f));
                    const int cy = static_cast<int>(std::floor((fy + wave) / 22.0f));
                    const bool whiteSq = ((cx + cy) & 1) == 0;
                    if (whiteSq) {
                        blendPixelRgba(tex, x, y, {248, 250, 255, alpha});
                    } else {
                        blendPixelRgba(tex, x, y, {16, 20, 28, alpha});
                    }
                }
            }
            break;
        }
        case 8: {
            // Racing Flame Blade: sharp sweeping 5-tongue motorsport flames (crimson -> orange -> gold)
            for (int y = 0; y < 256; ++y) {
                const float ny = static_cast<float>(y) / 255.0f;  // 0 top (tips) -> 1 bottom (base)
                for (int x = 0; x < 256; ++x) {
                    const float nx = (static_cast<float>(x) - 128.0f) / 116.0f;
                    const float ax = std::abs(nx);
                    // Sharp S-curved racing flame licks
                    const float sway = 0.08f * std::sin(ny * 7.5f);
                    const float dCenter = std::abs(nx - sway * 0.55f);
                    const float dMid = std::abs(ax - (0.42f + 0.08f * (1.0f - ny) - sway * 0.45f));
                    const float dOuter = std::abs(ax - (0.78f + 0.06f * (1.0f - ny) + sway * 0.35f));

                    const float tipCenter = 0.05f + 1.45f * std::pow(dCenter, 0.72f);
                    const float tipMid = 0.16f + 1.65f * std::pow(dMid, 0.72f);
                    const float tipOuter = 0.32f + 1.85f * std::pow(dOuter, 0.72f);
                    const float flameTop = std::min({tipCenter, tipMid, tipOuter});
                    const float mask = ny - flameTop;
                    if (mask <= 0.0f || ax > 0.98f || ny > 0.97f) continue;
                    const float edgeA = std::clamp(mask * 36.0f, 0.0f, 1.0f);
                    const uint8_t a = static_cast<uint8_t>(248.0f * edgeA);
                    if (mask < 0.075f) {
                        blendPixelRgba(tex, x, y, {205, 22, 24, a});
                    } else if (mask < 0.22f) {
                        blendPixelRgba(tex, x, y, {245, 98, 20, a});
                    } else {
                        blendPixelRgba(tex, x, y, {255, 218, 52, a});
                    }
                }
            }
            break;
        }
        case 9: {
            // Generic Motorsport Contingency Stack (100% original generic names, zero real trademarks)
            struct BadgeRow {
                const char* text;
                ColorRgba8 bg;
                ColorRgba8 border;
                ColorRgba8 fg;
            };
            const BadgeRow rows[5] = {
                {"TURISMO", {18, 52, 118, 244}, {230, 52, 48, 255}, {250, 252, 255, 255}},
                {"APEX",    {24, 26, 32, 244},  {245, 198, 52, 255}, {255, 215, 78, 255}},
                {"SPEC-R",  {168, 24, 28, 244}, {245, 248, 255, 255}, {252, 252, 255, 255}},
                {"STAGE-3", {14, 34, 48, 244},  {64, 212, 245, 255}, {145, 242, 255, 255}},
                {"90HZ VR", {26, 30, 40, 244},  {185, 198, 218, 255}, {235, 242, 252, 255}},
            };
            fillRectRgba(tex, 24, 12, 208, 232, {10, 12, 18, 210});
            strokeRectRgba(tex, 24, 12, 208, 232, 2, {120, 136, 160, 225});
            for (int i = 0; i < 5; ++i) {
                const int ry = 20 + i * 44;
                fillRectRgba(tex, 34, ry, 188, 36, rows[i].bg);
                strokeRectRgba(tex, 34, ry, 188, 36, 2, rows[i].border);
                fillRectRgba(tex, 36, ry + 2, 8, 32, rows[i].border);
                const int len = static_cast<int>(std::strlen(rows[i].text));
                const int tx = 48 + std::max(0, (168 - len * 12) / 2);
                drawTextRgba(tex, tx, ry + 11, rows[i].text, 2, rows[i].fg, 172);
            }
            break;
        }
        case 10:
        default: {
            // Custom Racing Number Roundel (#00..#99)
            const int clampedNum = std::clamp(customNumber, 0, 99);
            char numBuf[8];
            std::snprintf(numBuf, sizeof(numBuf), "%02d", clampedNum);

            drawCircleRgba(tex, 128, 128, 114, {16, 20, 28, 250});
            drawCircleRgba(tex, 128, 128, 105, {248, 250, 255, 252});
            drawCircleRgba(tex, 128, 128, 97, {34, 112, 228, 245});
            drawCircleRgba(tex, 128, 128, 90, {250, 250, 254, 252});

            // Top GT class stripe + bottom crimson motorsport accent
            fillRectRgba(tex, 68, 42, 120, 18, {20, 24, 34, 246});
            fillRectRgba(tex, 68, 59, 60, 3, {36, 122, 235, 255});
            fillRectRgba(tex, 128, 59, 60, 3, {225, 40, 38, 255});
            drawTextRgba(tex, 104, 47, "GT CLASS", 1, {245, 248, 255, 255});

            // Giant high-contrast racing number centered in roundel
            drawTextRgba(tex, 64, 84, numBuf, 12, {185, 195, 212, 220});
            drawTextRgba(tex, 61, 81, numBuf, 12, {14, 18, 26, 255});

            fillRectRgba(tex, 74, 174, 108, 24, {220, 38, 38, 248});
            drawTextRgba(tex, 87, 179, "TURISMO", 2, {252, 252, 255, 255});
            break;
        }
    }

    flipRgbaVertical(tex);
    return tex;
}

RgbaTexture buildCountdownHudTexture(int stage) {
    RgbaTexture tex{};
    tex.width = 512;
    tex.height = 192;
    tex.rgba.assign(static_cast<size_t>(tex.width) * tex.height * 4, 0);

    fillRectRgba(tex, 4, 4, tex.width - 8, tex.height - 8, {12, 16, 26, 224});
    const bool isGo = (stage <= 0);
    const ColorRgba8 borderCol = isGo ? ColorRgba8{65, 240, 120, 255} : ColorRgba8{235, 70, 55, 255};
    strokeRectRgba(tex, 4, 4, tex.width - 8, tex.height - 8, 3, borderCol);

    // 3 classic Gran Turismo starting gantry lamps
    const int litCount = isGo ? 3 : std::clamp(4 - stage, 1, 3);
    for (int i = 0; i < 3; ++i) {
        const int cx = 110 + i * 90;
        const int cy = 62;
        drawCircleRgba(tex, cx, cy, 30, {28, 34, 44, 255});
        if (isGo) {
            drawCircleRgba(tex, cx, cy, 24, {55, 235, 110, 255});
            drawCircleRgba(tex, cx, cy, 13, {195, 255, 210, 255});
        } else if (i < litCount) {
            drawCircleRgba(tex, cx, cy, 24, {245, 50, 42, 255});
            drawCircleRgba(tex, cx, cy, 13, {255, 175, 150, 255});
        } else {
            drawCircleRgba(tex, cx, cy, 24, {48, 22, 24, 255});
        }
    }

    if (isGo) {
        drawTextRgba(tex, 376, 36, "GO!", 6, {90, 255, 145, 255});
        drawTextRgba(tex, 86, 136, "GREEN FLAG — FULL THROTTLE!", 2, {215, 255, 225, 255});
    } else {
        const std::string num = std::to_string(std::clamp(stage, 1, 3));
        drawTextRgba(tex, 404, 34, num, 7, {255, 215, 95, 255});
        drawTextRgba(tex, 58, 136, "HOLD R2 TO REV — LAUNCH ON GREEN!", 2, {240, 230, 190, 255});
    }

    flipRgbaVertical(tex);
    return tex;
}

RgbaTexture buildControlsHintHudTexture() {
    RgbaTexture tex{};
    tex.width = 1024;
    tex.height = 88;
    tex.rgba.assign(static_cast<size_t>(tex.width) * tex.height * 4, 0);

    fillRectRgba(tex, 2, 2, tex.width - 4, tex.height - 4, {22, 26, 33, 224});
    strokeRectRgba(tex, 2, 2, tex.width - 4, tex.height - 4, 2, {158, 168, 184, 235});
    drawTextRgba(tex, 24, 14, "R2: GAS  |  L2: BRAKE (HOLD=REV)  |  STICK / GRIP WHEEL: STEER", 2,
                 {240, 248, 255, 255}, tex.width - 48);
    drawTextRgba(tex, 24, 48, "A/B: SHIFT  |  STICK CLICK: RECENTER  |  X+STICKS: SEAT  |  Y/MENU: PAUSE", 2,
                 {155, 215, 255, 255}, tex.width - 48);

    flipRgbaVertical(tex);
    return tex;
}

void buildRaceTimingHudTextureInto(const CockpitTelemetry& telemetry,
                                   RgbaTexture& tex,
                                   bool flipVertical) {
    ensureRgbaCanvas(tex, 512, 160, true);

    // Smoked translucent GT2 motorsport glass pod + silver hairline + GT2 red/silver/blue stripe
    fillRectFast(tex, 4, 4, tex.width - 8, tex.height - 8, {14, 16, 20, 182});
    const int hudTri = (tex.width - 8) / 3;
    fillRectFast(tex, 4, 4, hudTri, 4, {225, 38, 40, 245});
    fillRectFast(tex, 4 + hudTri, 4, hudTri, 4, {220, 226, 236, 245});
    fillRectFast(tex, 4 + hudTri * 2, 4, (tex.width - 8) - hudTri * 2, 4, {32, 106, 224, 245});
    strokeRectFast(tex, 4, 4, tex.width - 8, tex.height - 8, 1, {180, 186, 198, 200});

    // Left Position Badge ("1ST / 6")
    const int rank = std::clamp(telemetry.rank, 1, 99);
    const int total = std::max(rank, telemetry.totalCars);
    const char* suffix = "TH";
    if (rank % 100 < 11 || rank % 100 > 13) {
        if (rank % 10 == 1) suffix = "ST";
        else if (rank % 10 == 2) suffix = "ND";
        else if (rank % 10 == 3) suffix = "RD";
    }
    ColorRgba8 rankCol{220, 232, 248, 255};
    if (rank == 1) rankCol = {255, 212, 68, 255};
    else if (rank == 2) rankCol = {228, 236, 250, 255};
    else if (rank == 3) rankCol = {242, 166, 98, 255};

    char rankBuf[16];
    std::snprintf(rankBuf, sizeof(rankBuf), "%d", rank);
    drawTextRgba(tex, 20, 32, rankBuf, 7, rankCol);
    drawTextRgba(tex, 66, 36, suffix, 3, rankCol);
    char totBuf[16];
    std::snprintf(totBuf, sizeof(totBuf), "/ %d", total);
    drawTextRgba(tex, 26, 102, "POS", 2, {135, 168, 208, 240});
    drawTextRgba(tex, 74, 102, totBuf, 2, {188, 204, 228, 240});

    // Subtle vertical separator
    fillRectFast(tex, 146, 18, 2, tex.height - 36, {120, 142, 175, 130});

    // Right column: LAP, LIVE TIME, BEST TIME
    char lapBuf[32];
    if (telemetry.totalLaps > 0) {
        std::snprintf(lapBuf, sizeof(lapBuf), "LAP  %d / %d",
                      std::max(1, telemetry.currentLap), telemetry.totalLaps);
    } else {
        std::snprintf(lapBuf, sizeof(lapBuf), "LAP  %d   TIME TRIAL", std::max(1, telemetry.currentLap));
    }
    drawTextRgba(tex, 168, 20, lapBuf, 3, {244, 248, 255, 255}, 328);

    const std::string curT = formatLapTimer(telemetry.lapTimeSec);
    const std::string bestT = formatLapTimer(telemetry.bestLapTimeSec);
    drawTextRgba(tex, 168, 66, "TIME", 2, {125, 188, 245, 245});
    drawTextRgba(tex, 244, 62, curT, 3, {150, 255, 208, 255});

    drawTextRgba(tex, 168, 112, "BEST", 2, {158, 174, 198, 235});
    drawTextRgba(tex, 244, 108, bestT, 3, {226, 234, 246, 245});

    if (flipVertical) {
        flipRgbaVertical(tex);
    }
}

RgbaTexture buildRaceTimingHudTexture(const CockpitTelemetry& telemetry) {
    RgbaTexture tex{};
    buildRaceTimingHudTextureInto(telemetry, tex, true);
    return tex;
}

MinimapBakeData bakeCourseMinimapBase(const CourseModel& course) {
    MinimapBakeData data{};
    constexpr int kSize = 256;
    data.baseTex.width = kSize;
    data.baseTex.height = kSize;
    data.baseTex.rgba.assign(static_cast<size_t>(kSize) * kSize * 4, 0);

    // Translucent smoked glass backing + subtle corner brackets
    fillRectRgba(data.baseTex, 4, 4, kSize - 8, kSize - 8, {8, 12, 20, 148});
    strokeRectRgba(data.baseTex, 4, 4, kSize - 8, kSize - 8, 1, {115, 138, 170, 125});
    // Corner ticks
    const ColorRgba8 bracketCol{215, 228, 245, 220};
    fillRectRgba(data.baseTex, 4, 4, 16, 2, bracketCol);
    fillRectRgba(data.baseTex, 4, 4, 2, 16, bracketCol);
    fillRectRgba(data.baseTex, kSize - 20, 4, 16, 2, bracketCol);
    fillRectRgba(data.baseTex, kSize - 6, 4, 2, 16, bracketCol);
    fillRectRgba(data.baseTex, 4, kSize - 6, 16, 2, bracketCol);
    fillRectRgba(data.baseTex, 4, kSize - 20, 2, 16, bracketCol);
    fillRectRgba(data.baseTex, kSize - 20, kSize - 6, 16, 2, bracketCol);
    fillRectRgba(data.baseTex, kSize - 6, kSize - 20, 2, 16, bracketCol);

    if (!course.sectors.empty()) {
        float minX = 1e9f, maxX = -1e9f, minZ = 1e9f, maxZ = -1e9f;
        for (const auto& s : course.sectors) {
            minX = std::min(minX, s.center.x);
            maxX = std::max(maxX, s.center.x);
            minZ = std::min(minZ, s.center.z);
            maxZ = std::max(maxZ, s.center.z);
        }
        const float spanX = std::max(20.0f, maxX - minX);
        const float spanZ = std::max(20.0f, maxZ - minZ);
        const float availW = static_cast<float>(kSize - 44);
        const float availH = static_cast<float>(kSize - 58);
        const float scale = std::min(availW / spanX, availH / spanZ);
        const float drawW = spanX * scale;
        const float drawH = spanZ * scale;
        const float padX = (static_cast<float>(kSize) - drawW) * 0.5f;
        const float padY = 20.0f + (availH - drawH) * 0.5f;

        data.minX = minX;
        data.maxX = maxX;
        data.minZ = minZ;
        data.maxZ = maxZ;
        data.scale = scale;
        data.padX = padX;
        data.padY = padY;
        data.valid = true;

        auto toPx = [&](float wx, float wz) -> Vec2 {
            return {padX + (wx - minX) * scale, padY + (wz - minZ) * scale};
        };

        // Pass 1: dark outer road casing
        for (size_t i = 0; i < course.sectors.size(); ++i) {
            const auto& s = course.sectors[i];
            const size_t nextIdx = (s.nextIndex < course.sectors.size()) ? s.nextIndex : ((i + 1) % course.sectors.size());
            const Vec2 a = toPx(s.center.x, s.center.z);
            const Vec2 b = toPx(course.sectors[nextIdx].center.x, course.sectors[nextIdx].center.z);
            drawLineRgba(data.baseTex, a.x, a.y, b.x, b.y, 7.5f, {10, 14, 22, 225});
        }
        // Pass 2: crisp silver-white track ribbon
        for (size_t i = 0; i < course.sectors.size(); ++i) {
            const auto& s = course.sectors[i];
            const size_t nextIdx = (s.nextIndex < course.sectors.size()) ? s.nextIndex : ((i + 1) % course.sectors.size());
            const Vec2 a = toPx(s.center.x, s.center.z);
            const Vec2 b = toPx(course.sectors[nextIdx].center.x, course.sectors[nextIdx].center.z);
            drawLineRgba(data.baseTex, a.x, a.y, b.x, b.y, 3.5f, {218, 228, 244, 240});
        }

        // Start/Finish perpendicular gate at sector 0
        const auto& s0 = course.sectors[0];
        const Vec2 p0 = toPx(s0.center.x, s0.center.z);
        Vec2 nXZ{s0.normal.x, s0.normal.z};
        const float nLen = nXZ.length();
        Vec2 perp{1.0f, 0.0f};
        if (nLen > 1e-4f) {
            nXZ = nXZ * (1.0f / nLen);
            perp = {-nXZ.y, nXZ.x};
        }
        drawLineRgba(data.baseTex,
                     p0.x - perp.x * 8.0f, p0.y - perp.y * 8.0f,
                     p0.x + perp.x * 8.0f, p0.y + perp.y * 8.0f,
                     3.0f, {235, 52, 48, 255});
        fillRectRgba(data.baseTex, static_cast<int>(p0.x) - 1, static_cast<int>(p0.y) - 1, 3, 3, {255, 255, 255, 255});
    }

    const std::string label = course.summary.name.empty() ? std::string("COURSE MAP") : course.summary.name;
    drawTextRgba(data.baseTex, 12, kSize - 20, label, 1, {188, 212, 242, 230}, kSize - 24);
    return data;
}

void compositeTrackMinimapTextureInto(const MinimapBakeData& base,
                                      const std::vector<MinimapCarDot>& cars,
                                      RgbaTexture& tex,
                                      bool flipVertical) {
    if (base.baseTex.valid()) {
        copyRgbaCanvas(tex, base.baseTex);
    } else {
        ensureRgbaCanvas(tex, 256, 256, true);
    }

    if (base.valid) {
        auto toPx = [&](float wx, float wz) -> Vec2 {
            return {
                std::clamp(base.padX + (wx - base.minX) * base.scale, 10.0f, static_cast<float>(tex.width - 10)),
                std::clamp(base.padY + (wz - base.minZ) * base.scale, 10.0f, static_cast<float>(tex.height - 26))
            };
        };

        // Pass 1: AI opponent markers
        for (const auto& c : cars) {
            if (c.isPlayer) continue;
            const Vec2 p = toPx(c.posXZ.x, c.posXZ.y);
            const int ix = static_cast<int>(std::lround(p.x));
            const int iy = static_cast<int>(std::lround(p.y));
            drawCircleRgba(tex, ix, iy, 5, {10, 12, 18, 245});
            drawCircleRgba(tex, ix, iy, 3, {255, 148, 48, 255});
        }

        // Pass 2: Player directional arrow + glowing cyan halo on top
        for (const auto& c : cars) {
            if (!c.isPlayer) continue;
            const Vec2 p = toPx(c.posXZ.x, c.posXZ.y);
            const int ix = static_cast<int>(std::lround(p.x));
            const int iy = static_cast<int>(std::lround(p.y));
            const float dx = -std::sin(c.yawRad);
            const float dy = -std::cos(c.yawRad);
            drawCircleRgba(tex, ix, iy, 7, {8, 12, 18, 250});
            drawCircleRgba(tex, ix, iy, 5, {56, 212, 255, 255});
            drawLineRgba(tex, p.x, p.y, p.x + dx * 10.0f, p.y + dy * 10.0f, 3.0f, {250, 252, 255, 255});
            drawCircleRgba(tex, ix, iy, 2, {255, 255, 255, 255});
        }
    }

    if (flipVertical) {
        flipRgbaVertical(tex);
    }
}

RgbaTexture compositeTrackMinimapTexture(const MinimapBakeData& base,
                                         const std::vector<MinimapCarDot>& cars) {
    RgbaTexture tex{};
    compositeTrackMinimapTextureInto(base, cars, tex, true);
    return tex;
}

void buildDashTelemetryHudTextureInto(const CockpitTelemetry& telemetry,
                                      RgbaTexture& tex,
                                      bool flipVertical) {
    ensureRgbaCanvas(tex, 512, 128, true);

    // Slim GT2 smoked-titanium dash-top strip
    fillRectFast(tex, 4, 4, tex.width - 8, tex.height - 8, {18, 21, 27, 168});
    fillRectFast(tex, 4, 4, tex.width - 8, 2, {192, 198, 208, 195});
    fillRectFast(tex, 4, tex.height - 6, tex.width - 8, 2, {212, 148, 38, 175});

    // Left: Gear Indicator Pill
    fillRectFast(tex, 14, 14, 80, 100, {24, 28, 36, 218});
    strokeRectFast(tex, 14, 14, 80, 100, 1, {162, 170, 184, 210});
    char gearBuf[8];
    if (telemetry.gear <= 0) {
        std::snprintf(gearBuf, sizeof(gearBuf), "R");
    } else {
        std::snprintf(gearBuf, sizeof(gearBuf), "%d", std::clamp(static_cast<int>(telemetry.gear), 1, 9));
    }
    const bool atRedline = (telemetry.rpm >= telemetry.redlineRpm * 0.96f);
    const ColorRgba8 gearCol = atRedline ? ColorRgba8{255, 68, 52, 255} : ColorRgba8{255, 206, 68, 255};
    drawTextRgba(tex, 36, 30, gearBuf, 7, gearCol);
    drawTextRgba(tex, 34, 92, "GEAR", 1, {186, 194, 208, 230});

    // Center: Segmented GT2 RPM Tach Bar + Throttle / Brake bars
    const float maxRpm = std::max(4000.0f, telemetry.maxRpm);
    const float rpmFrac = std::clamp(telemetry.rpm / maxRpm, 0.0f, 1.0f);
    const float redFrac = std::clamp(telemetry.redlineRpm / maxRpm, 0.55f, 0.96f);

    constexpr int kSegs = 18;
    const int rpmX = 110;
    const int rpmY = 14;
    const int segW = 10;
    const int segGap = 3;
    const int segH = 42;
    if (telemetry.rpm >= telemetry.redlineRpm * 0.92f) {
        strokeRectFast(tex, rpmX - 4, rpmY - 3, kSegs * (segW + segGap) + 5, segH + 6, 2, {255, 64, 52, 245});
    }
    const int litSegs = static_cast<int>(std::lround(rpmFrac * static_cast<float>(kSegs)));
    for (int s = 0; s < kSegs; ++s) {
        const float sf = (static_cast<float>(s) + 0.5f) / static_cast<float>(kSegs);
        const int bx = rpmX + s * (segW + segGap);
        ColorRgba8 offCol{24, 30, 42, 200};
        ColorRgba8 onCol{65, 170, 248, 255};
        if (sf >= redFrac) {
            offCol = {46, 18, 20, 205};
            onCol = {245, 55, 48, 255};
        } else if (sf >= redFrac - 0.14f) {
            onCol = {255, 188, 52, 255};
        } else if (sf >= 0.42f) {
            onCol = {72, 235, 155, 255};
        }
        fillRectRgba(tex, bx, rpmY, segW, segH, (s < litSegs) ? onCol : offCol);
    }

    char rpmBuf[24];
    std::snprintf(rpmBuf, sizeof(rpmBuf), "%4d RPM", std::max(0, static_cast<int>(std::lround(telemetry.rpm))));
    drawTextRgba(tex, 110, 60, rpmBuf, 2, {218, 232, 248, 245});

    // Slim GAS + BRK bars
    auto drawPedalBar = [&](int bx, int by, int bw, const char* tag, float val, const ColorRgba8& fillCol) {
        drawTextRgba(tex, bx, by + 2, tag, 1, {180, 198, 222, 235});
        const int barX = bx + 28;
        const int barW = bw - 28;
        fillRectRgba(tex, barX, by, barW, 12, {18, 24, 34, 210});
        strokeRectRgba(tex, barX, by, barW, 12, 1, {75, 92, 118, 180});
        const int wFill = static_cast<int>(std::clamp(val, 0.0f, 1.0f) * static_cast<float>(barW - 4));
        if (wFill > 0) {
            fillRectRgba(tex, barX + 2, by + 2, wFill, 8, fillCol);
        }
    };
    drawPedalBar(110, 84, 232, "GAS", telemetry.throttle, {68, 235, 132, 255});
    drawPedalBar(110, 102, 232, "BRK", telemetry.brake, {242, 68, 62, 255});

    // Right: Large Speed + Unit
    const float spd = telemetry.useMph ? telemetry.speedMph : telemetry.speedKmh;
    char spdBuf[16];
    std::snprintf(spdBuf, sizeof(spdBuf), "%3d", std::max(0, static_cast<int>(std::lround(spd))));
    drawTextRgba(tex, 362, 26, spdBuf, 6, {245, 249, 255, 255});
    drawTextRgba(tex, 424, 86, telemetry.useMph ? "MPH" : "KM/H", 2, {125, 196, 255, 245});

    if (flipVertical) {
        flipRgbaVertical(tex);
    }
}

RgbaTexture buildDashTelemetryHudTexture(const CockpitTelemetry& telemetry) {
    RgbaTexture tex{};
    buildDashTelemetryHudTextureInto(telemetry, tex, true);
    return tex;
}

Mat4 makePerspectiveMatrix(float fovYRad, float aspect, float nearZ, float farZ) {
    const float halfTan = std::tan(fovYRad * 0.5f);
    const float safeAspect = std::max(aspect, 0.1f);
    Mat4 out{};
    out.m.fill(0.0f);
    out.m[0] = 1.0f / (safeAspect * halfTan);
    out.m[5] = 1.0f / halfTan;
    out.m[10] = -(farZ + nearZ) / (farZ - nearZ);
    out.m[11] = -1.0f;
    out.m[14] = -(2.0f * farZ * nearZ) / (farZ - nearZ);
    return out;
}

Mat4 makeViewMatrixFromPose(const Pose& worldPose) {
    return Mat4::fromPose(worldPose.inverse());
}

Mat4 makeTranslateMatrix(const Vec3& t) {
    Mat4 out = Mat4::identity();
    out.m[12] = t.x;
    out.m[13] = t.y;
    out.m[14] = t.z;
    return out;
}

Mat4 makeRotateAxisAngleMatrix(const Vec3& axis, float radians) {
    return Mat4::fromPose(Pose{Quat::fromAxisAngle(axis, radians), {}});
}

namespace {

ColorRgba8 rimFinishColor(RimFinish finish) {
    switch (finish) {
        case RimFinish::Bronze:     return {166, 126, 78, 255};
        case RimFinish::Gold:       return {218, 174, 62, 255};
        case RimFinish::Gunmetal:   return {84, 90, 100, 255};
        case RimFinish::GlossBlack: return {30, 32, 36, 255};
        case RimFinish::White:      return {238, 240, 244, 255};
        case RimFinish::RacingRed:  return {212, 38, 38, 255};
        case RimFinish::Chrome:     return {242, 245, 250, 255};
        case RimFinish::Silver:
        default:                    return {210, 214, 222, 255};
    }
}

ColorRgba8 caliperColorRgba(CaliperColor color) {
    switch (color) {
        case CaliperColor::MotorsportGold: return {218, 174, 52, 255};
        case CaliperColor::Gt2Blue:        return {36, 108, 224, 255};
        case CaliperColor::AcidYellow:     return {220, 232, 42, 255};
        case CaliperColor::BilletSilver:   return {198, 204, 214, 255};
        case CaliperColor::StealthBlack:   return {32, 34, 38, 255};
        case CaliperColor::BremboRed:
        default:                           return {215, 36, 36, 255};
    }
}

ColorRgba8 tireSidewallAccentRgba(TireSidewallStyle style) {
    switch (style) {
        case TireSidewallStyle::WhiteLettering: return {236, 238, 244, 255};
        case TireSidewallStyle::RedTrackStripe: return {224, 42, 42, 255};
        case TireSidewallStyle::YellowRally:    return {244, 204, 36, 255};
        case TireSidewallStyle::StreetClean:
        default:                                return {38, 40, 46, 255};
    }
}

void pushWheelTri(SubMesh& sm,
                  const Vec3& a, const Vec3& b, const Vec3& c,
                  const Vec3& n, ColorRgba8 col, float envW) {
    const uint32_t base = static_cast<uint32_t>(sm.vertices.size());
    sm.vertices.push_back(Vertex{a, n, {0.0f, 0.0f}, col, envW});
    sm.vertices.push_back(Vertex{b, n, {1.0f, 0.0f}, col, envW});
    sm.vertices.push_back(Vertex{c, n, {0.5f, 1.0f}, col, envW});
    sm.indices.push_back(base + 0);
    sm.indices.push_back(base + 1);
    sm.indices.push_back(base + 2);
}

void pushWheelQuad(SubMesh& sm,
                   const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d,
                   const Vec3& n, ColorRgba8 col, float envW) {
    pushWheelTri(sm, a, b, c, n, col, envW);
    pushWheelTri(sm, a, c, d, n, col, envW);
}

}  // namespace

SubMesh buildCustomRimWheelMesh(RimStyle style,
                                RimFinish finish,
                                float radius,
                                float width,
                                TireSidewallStyle sidewall) {
    SubMesh sm;
    sm.textureIndex = -1;

    const float tireR = std::max(0.20f, radius);
    const float shoulderR = tireR * 0.94f;
    const float halfW = std::max(0.06f, width * 0.5f);
    const float treadHalfW = halfW * 0.86f;
    const float rimOuterR = tireR * 0.70f;
    const float rimInnerR = rimOuterR * 0.87f;
    const float hubR = rimOuterR * 0.25f;
    constexpr int kSegs = 28;

    const ColorRgba8 treadCol{26, 28, 32, 255};
    const ColorRgba8 sidewallCol{38, 40, 46, 255};
    const ColorRgba8 barrelDark{30, 33, 40, 255};
    const ColorRgba8 lugCol{188, 194, 204, 255};
    const ColorRgba8 rimCol = rimFinishColor(finish);
    const float rimEnv = (finish == RimFinish::Chrome) ? 0.98f : 0.88f;
    const ColorRgba8 rimLipCol{
        static_cast<uint8_t>(std::min(255, static_cast<int>(rimCol.r) + 22)),
        static_cast<uint8_t>(std::min(255, static_cast<int>(rimCol.g) + 22)),
        static_cast<uint8_t>(std::min(255, static_cast<int>(rimCol.b) + 22)),
        255
    };
    const ColorRgba8 hubCol{
        static_cast<uint8_t>(std::max(18, static_cast<int>(rimCol.r) * 7 / 10)),
        static_cast<uint8_t>(std::max(18, static_cast<int>(rimCol.g) * 7 / 10)),
        static_cast<uint8_t>(std::max(18, static_cast<int>(rimCol.b) * 7 / 10)),
        255
    };

    // Tire tread, rounded shoulders, sidewalls, outer lip & recessed barrel
    for (int i = 0; i < kSegs; ++i) {
        const float a0 = (static_cast<float>(i) / kSegs) * 2.0f * kPi;
        const float a1 = (static_cast<float>(i + 1) / kSegs) * 2.0f * kPi;
        const float c0 = std::cos(a0), s0 = std::sin(a0);
        const float c1 = std::cos(a1), s1 = std::sin(a1);
        const Vec3 radN = Vec3{0.0f, (c0 + c1) * 0.5f, (s0 + s1) * 0.5f}.normalized();

        // Tread
        pushWheelQuad(sm,
                      {-treadHalfW, c0 * tireR, s0 * tireR},
                      {-treadHalfW, c1 * tireR, s1 * tireR},
                      { treadHalfW, c1 * tireR, s1 * tireR},
                      { treadHalfW, c0 * tireR, s0 * tireR},
                      radN, treadCol, 0.05f);

        // Rounded tire shoulders
        const Vec3 shNLeft = (radN + Vec3{-0.65f, 0.0f, 0.0f}).normalized();
        const Vec3 shNRight = (radN + Vec3{0.65f, 0.0f, 0.0f}).normalized();
        pushWheelQuad(sm,
                      {-halfW,      c0 * shoulderR, s0 * shoulderR},
                      {-halfW,      c1 * shoulderR, s1 * shoulderR},
                      {-treadHalfW, c1 * tireR,     s1 * tireR},
                      {-treadHalfW, c0 * tireR,     s0 * tireR},
                      shNLeft, treadCol, 0.06f);
        pushWheelQuad(sm,
                      { treadHalfW, c0 * tireR,     s0 * tireR},
                      { treadHalfW, c1 * tireR,     s1 * tireR},
                      { halfW,      c1 * shoulderR, s1 * shoulderR},
                      { halfW,      c0 * shoulderR, s0 * shoulderR},
                      shNRight, treadCol, 0.06f);

        // Sidewalls
        pushWheelQuad(sm,
                      {-halfW, c0 * rimOuterR, s0 * rimOuterR},
                      {-halfW, c1 * rimOuterR, s1 * rimOuterR},
                      {-halfW, c1 * shoulderR, s1 * shoulderR},
                      {-halfW, c0 * shoulderR, s0 * shoulderR},
                      {-1.0f, 0.0f, 0.0f}, sidewallCol, 0.05f);
        pushWheelQuad(sm,
                      { halfW, c0 * rimOuterR, s0 * rimOuterR},
                      { halfW, c0 * shoulderR, s0 * shoulderR},
                      { halfW, c1 * shoulderR, s1 * shoulderR},
                      { halfW, c1 * rimOuterR, s1 * rimOuterR},
                      { 1.0f, 0.0f, 0.0f}, sidewallCol, 0.05f);

        // Sidewall stripe ring (when selected)
        if (sidewall != TireSidewallStyle::StreetClean) {
            const float stInR = rimOuterR * 1.10f;
            const float stOutR = std::min(shoulderR * 0.96f, rimOuterR * 1.21f);
            const float stX = halfW * 1.003f;
            const ColorRgba8 stCol = tireSidewallAccentRgba(sidewall);
            pushWheelQuad(sm,
                          {-stX, c0 * stInR,  s0 * stInR},
                          {-stX, c1 * stInR,  s1 * stInR},
                          {-stX, c1 * stOutR, s1 * stOutR},
                          {-stX, c0 * stOutR, s0 * stOutR},
                          {-1.0f, 0.0f, 0.0f}, stCol, 0.08f);
            pushWheelQuad(sm,
                          { stX, c0 * stInR,  s0 * stInR},
                          { stX, c0 * stOutR, s0 * stOutR},
                          { stX, c1 * stOutR, s1 * stOutR},
                          { stX, c1 * stInR,  s1 * stInR},
                          { 1.0f, 0.0f, 0.0f}, stCol, 0.08f);
        }

        // Outer metallic rim lip + recessed barrel
        const float lipX = halfW * 0.96f;
        const float barrelX = halfW * 0.56f;
        pushWheelQuad(sm,
                      {-lipX, c0 * rimInnerR, s0 * rimInnerR},
                      {-lipX, c1 * rimInnerR, s1 * rimInnerR},
                      {-lipX, c1 * rimOuterR, s1 * rimOuterR},
                      {-lipX, c0 * rimOuterR, s0 * rimOuterR},
                      {-1.0f, 0.0f, 0.0f}, rimLipCol, rimEnv);
        pushWheelQuad(sm,
                      { lipX, c0 * rimInnerR, s0 * rimInnerR},
                      { lipX, c0 * rimOuterR, s0 * rimOuterR},
                      { lipX, c1 * rimOuterR, s1 * rimOuterR},
                      { lipX, c1 * rimInnerR, s1 * rimInnerR},
                      { 1.0f, 0.0f, 0.0f}, rimLipCol, rimEnv);

        // Dark inner barrel wall
        pushWheelQuad(sm,
                      {-barrelX, c0 * rimInnerR, s0 * rimInnerR},
                      {-barrelX, c1 * rimInnerR, s1 * rimInnerR},
                      { barrelX, c1 * rimInnerR, s1 * rimInnerR},
                      { barrelX, c0 * rimInnerR, s0 * rimInnerR},
                      -radN, barrelDark, 0.15f);
    }

    // Helper to emit a 3D concave spoke between two radii on both -X and +X faces
    auto addSpoke = [&](float angleRad, float r0, float r1, float w0, float w1,
                        float skewRad, ColorRgba8 col) {
        const float a0 = angleRad;
        const float a1 = angleRad + skewRad;
        const float ca0 = std::cos(a0), sa0 = std::sin(a0);
        const float ca1 = std::cos(a1), sa1 = std::sin(a1);
        const Vec3 p0{0.0f, ca0 * r0, sa0 * r0};
        const Vec3 p1{0.0f, ca1 * r1, sa1 * r1};
        const Vec3 t0{0.0f, -sa0, ca0};
        const Vec3 t1{0.0f, -sa1, ca1};
        // Concave profile: hub end is recessed inward, outer rim end steps outward
        const float hubFaceX = halfW * 0.72f;
        const float rimFaceX = halfW * 0.87f;
        const float hubDepthX = halfW * 0.56f;
        const float rimDepthX = halfW * 0.68f;

        for (int side = -1; side <= 1; side += 2) {
            const float sgn = static_cast<float>(side);
            const float fx0 = hubFaceX * sgn;
            const float fx1 = rimFaceX * sgn;
            const float bx0 = hubDepthX * sgn;
            const float bx1 = rimDepthX * sgn;
            const Vec3 fn{sgn, 0.0f, 0.0f};
            const Vec3 v00{fx0, p0.y - t0.y * w0, p0.z - t0.z * w0};
            const Vec3 v01{fx0, p0.y + t0.y * w0, p0.z + t0.z * w0};
            const Vec3 v11{fx1, p1.y + t1.y * w1, p1.z + t1.z * w1};
            const Vec3 v10{fx1, p1.y - t1.y * w1, p1.z - t1.z * w1};
            const Vec3 b00{bx0, v00.y, v00.z};
            const Vec3 b01{bx0, v01.y, v01.z};
            const Vec3 b11{bx1, v11.y, v11.z};
            const Vec3 b10{bx1, v10.y, v10.z};

            if (side < 0) {
                pushWheelQuad(sm, v00, v01, v11, v10, fn, col, rimEnv);
                pushWheelQuad(sm, v00, v10, b10, b00, -t0, hubCol, 0.65f);
                pushWheelQuad(sm, v01, b01, b11, v11,  t0, hubCol, 0.65f);
            } else {
                pushWheelQuad(sm, v00, v10, v11, v01, fn, col, rimEnv);
                pushWheelQuad(sm, v00, b00, b10, v10, -t0, hubCol, 0.65f);
                pushWheelQuad(sm, v01, v11, b11, b01,  t0, hubCol, 0.65f);
            }
        }
    };

    // Recessed center lug hub + 5 lug nuts
    const float hubX = halfW * 0.74f;
    for (int i = 0; i < 12; ++i) {
        const float a0 = (static_cast<float>(i) / 12.0f) * 2.0f * kPi;
        const float a1 = (static_cast<float>(i + 1) / 12.0f) * 2.0f * kPi;
        pushWheelTri(sm, {-hubX, 0.0f, 0.0f}, {-hubX, std::cos(a0) * hubR, std::sin(a0) * hubR},
                     {-hubX, std::cos(a1) * hubR, std::sin(a1) * hubR}, {-1.0f, 0.0f, 0.0f}, hubCol, 0.85f);
        pushWheelTri(sm, { hubX, 0.0f, 0.0f}, { hubX, std::cos(a1) * hubR, std::sin(a1) * hubR},
                     { hubX, std::cos(a0) * hubR, std::sin(a0) * hubR}, { 1.0f, 0.0f, 0.0f}, hubCol, 0.85f);
    }
    const float lugRingR = hubR * 0.62f;
    const float lugR = hubR * 0.14f;
    const float lugX = halfW * 0.765f;
    for (int n = 0; n < 5; ++n) {
        const float la = (static_cast<float>(n) / 5.0f) * 2.0f * kPi;
        const float cy = std::cos(la) * lugRingR;
        const float cz = std::sin(la) * lugRingR;
        for (int i = 0; i < 6; ++i) {
            const float a0 = (static_cast<float>(i) / 6.0f) * 2.0f * kPi;
            const float a1 = (static_cast<float>(i + 1) / 6.0f) * 2.0f * kPi;
            pushWheelTri(sm, {-lugX, cy, cz},
                         {-lugX, cy + std::cos(a0) * lugR, cz + std::sin(a0) * lugR},
                         {-lugX, cy + std::cos(a1) * lugR, cz + std::sin(a1) * lugR},
                         {-1.0f, 0.0f, 0.0f}, lugCol, 0.90f);
            pushWheelTri(sm, { lugX, cy, cz},
                         { lugX, cy + std::cos(a1) * lugR, cz + std::sin(a1) * lugR},
                         { lugX, cy + std::cos(a0) * lugR, cz + std::sin(a0) * lugR},
                         { 1.0f, 0.0f, 0.0f}, lugCol, 0.90f);
        }
    }

    // Distinct 3D spokes per RimStyle (all 10 styles)
    switch (style) {
        case RimStyle::Te37_6Spoke:
            for (int k = 0; k < 6; ++k) {
                addSpoke((static_cast<float>(k) / 6.0f) * 2.0f * kPi, hubR * 0.85f, rimInnerR * 1.01f,
                         rimOuterR * 0.115f, rimOuterR * 0.088f, 0.0f, rimCol);
            }
            break;
        case RimStyle::Star_5Spoke:
            for (int k = 0; k < 5; ++k) {
                addSpoke((static_cast<float>(k) / 5.0f) * 2.0f * kPi, hubR * 0.80f, rimInnerR * 1.01f,
                         rimOuterR * 0.145f, rimOuterR * 0.085f, 0.0f, rimCol);
            }
            break;
        case RimStyle::BbsMesh:
            for (int k = 0; k < 10; ++k) {
                const float baseA = (static_cast<float>(k) / 10.0f) * 2.0f * kPi;
                addSpoke(baseA, hubR * 0.90f, rimInnerR * 1.01f,
                         rimOuterR * 0.036f, rimOuterR * 0.028f,  0.22f, rimCol);
                addSpoke(baseA, hubR * 0.90f, rimInnerR * 1.01f,
                         rimOuterR * 0.036f, rimOuterR * 0.028f, -0.22f, rimCol);
            }
            break;
        case RimStyle::Watanabe_8Spoke:
            for (int k = 0; k < 8; ++k) {
                addSpoke((static_cast<float>(k) / 8.0f) * 2.0f * kPi, hubR * 0.85f, rimInnerR * 1.00f,
                         rimOuterR * 0.082f, rimOuterR * 0.068f, 0.0f, rimCol);
            }
            break;
        case RimStyle::AeroTurbine:
            for (int k = 0; k < 12; ++k) {
                addSpoke((static_cast<float>(k) / 12.0f) * 2.0f * kPi, hubR * 0.90f, rimInnerR * 1.01f,
                         rimOuterR * 0.072f, rimOuterR * 0.095f, 0.36f, rimCol);
            }
            break;
        case RimStyle::Track_10Spoke:
            for (int k = 0; k < 10; ++k) {
                addSpoke((static_cast<float>(k) / 10.0f) * 2.0f * kPi, hubR * 0.82f, rimInnerR * 1.01f,
                         rimOuterR * 0.052f, rimOuterR * 0.040f, 0.0f, rimCol);
            }
            break;
        case RimStyle::SpeedlineCorse:
            for (int k = 0; k < 6; ++k) {
                const float baseA = (static_cast<float>(k) / 6.0f) * 2.0f * kPi;
                addSpoke(baseA, hubR * 0.86f, rimInnerR * 1.00f,
                         rimOuterR * 0.065f, rimOuterR * 0.055f, 0.14f, rimCol);
                addSpoke(baseA, hubR * 0.86f, rimInnerR * 1.00f,
                         rimOuterR * 0.065f, rimOuterR * 0.055f, -0.14f, rimCol);
            }
            break;
        case RimStyle::AdvanRg:
            for (int k = 0; k < 6; ++k) {
                addSpoke((static_cast<float>(k) / 6.0f) * 2.0f * kPi, hubR * 0.80f, rimInnerR * 1.01f,
                         rimOuterR * 0.092f, rimOuterR * 0.058f, 0.0f, rimCol);
            }
            break;
        case RimStyle::WorkEquip:
            for (int k = 0; k < 5; ++k) {
                const float baseA = (static_cast<float>(k) / 5.0f) * 2.0f * kPi;
                addSpoke(baseA, hubR * 0.84f, rimInnerR * 0.99f,
                         rimOuterR * 0.125f, rimOuterR * 0.105f, 0.0f, rimCol);
            }
            break;
        case RimStyle::Stock:
        default:
            for (int k = 0; k < 5; ++k) {
                addSpoke((static_cast<float>(k) / 5.0f) * 2.0f * kPi, hubR * 0.85f, rimInnerR * 1.00f,
                         rimOuterR * 0.105f, rimOuterR * 0.080f, 0.0f, rimCol);
            }
            break;
    }

    return sm;
}

SubMesh buildBrakeAssemblyMesh(float radius, float width, CaliperColor color) {
    SubMesh sm;
    sm.textureIndex = -1;

    const float tireR = std::max(0.20f, radius);
    const float halfW = std::max(0.06f, width * 0.5f);
    const float rotorR = tireR * 0.54f;
    const float hatR = rotorR * 0.45f;
    const float discX = halfW * 0.36f;
    const float hatX = halfW * 0.42f;
    const ColorRgba8 rotorCol{142, 148, 158, 255};
    const ColorRgba8 hatCol{58, 62, 70, 255};
    const ColorRgba8 calCol = caliperColorRgba(color);
    constexpr int kSegs = 24;

    for (int i = 0; i < kSegs; ++i) {
        const float a0 = (static_cast<float>(i) / kSegs) * 2.0f * kPi;
        const float a1 = (static_cast<float>(i + 1) / kSegs) * 2.0f * kPi;
        const float c0 = std::cos(a0), s0 = std::sin(a0);
        const float c1 = std::cos(a1), s1 = std::sin(a1);
        // Steel rotor (+X outward face)
        pushWheelTri(sm, {discX, 0.0f, 0.0f}, {discX, c1 * rotorR, s1 * rotorR}, {discX, c0 * rotorR, s0 * rotorR},
                     {1.0f, 0.0f, 0.0f}, rotorCol, 0.55f);
        // Rotor hat
        pushWheelTri(sm, {hatX, 0.0f, 0.0f}, {hatX, c1 * hatR, s1 * hatR}, {hatX, c0 * hatR, s0 * hatR},
                     {1.0f, 0.0f, 0.0f}, hatCol, 0.30f);
    }

    // 3D Brake Caliper on top-rear (+Y, -Z/+Z arc) on +X outward side
    const float cx0 = halfW * 0.24f;
    const float cx1 = halfW * 0.48f;
    const float y0 = rotorR * 0.56f;
    const float y1 = rotorR * 1.02f;
    const float z0 = -rotorR * 0.24f;
    const float z1 = rotorR * 0.24f;
    pushWheelQuad(sm, {cx1, y0, z0}, {cx1, y0, z1}, {cx1, y1, z1}, {cx1, y1, z0}, { 1.0f,  0.0f,  0.0f}, calCol, 0.45f);
    pushWheelQuad(sm, {cx0, y0, z0}, {cx0, y1, z0}, {cx0, y1, z1}, {cx0, y0, z1}, {-1.0f,  0.0f,  0.0f}, calCol, 0.45f);
    pushWheelQuad(sm, {cx0, y1, z0}, {cx1, y1, z0}, {cx1, y1, z1}, {cx0, y1, z1}, { 0.0f,  1.0f,  0.0f}, calCol, 0.45f);
    pushWheelQuad(sm, {cx0, y0, z0}, {cx0, y0, z1}, {cx1, y0, z1}, {cx1, y0, z0}, { 0.0f, -1.0f,  0.0f}, calCol, 0.45f);
    pushWheelQuad(sm, {cx0, y0, z1}, {cx0, y1, z1}, {cx1, y1, z1}, {cx1, y0, z1}, { 0.0f,  0.0f,  1.0f}, calCol, 0.45f);
    pushWheelQuad(sm, {cx0, y0, z0}, {cx1, y0, z0}, {cx1, y1, z0}, {cx0, y1, z0}, { 0.0f,  0.0f, -1.0f}, calCol, 0.45f);

    return sm;
}

SubMesh buildGt2SteeringWheelMesh(float radius) {
    SubMesh sm;
    sm.textureIndex = -1;
    const float R = std::max(0.11f, radius);
    const float tubeR = 0.0185f;
    constexpr int kRingSegs = 28;
    constexpr int kTubeSegs = 10;

    // 1. Torus wheel rim in X-Y plane (driver faces -Z, 12 o'clock is +Y)
    for (int i = 0; i < kRingSegs; ++i) {
        const float u0 = (static_cast<float>(i) / kRingSegs) * 2.0f * kPi;
        const float u1 = (static_cast<float>(i + 1) / kRingSegs) * 2.0f * kPi;
        const float um = 0.5f * (u0 + u1);
        // 12 o'clock (+Y -> angle ~ pi/2) gets GT2 Crimson top stripe
        const float topDist = std::abs(std::sin(um) - 1.0f);
        const ColorRgba8 segCol = (topDist < 0.04f && std::sin(um) > 0.0f)
            ? ColorRgba8{228, 36, 40, 255}
            : ColorRgba8{28, 31, 36, 255};
        const float envW = (topDist < 0.04f) ? 0.35f : 0.15f;

        for (int j = 0; j < kTubeSegs; ++j) {
            const float v0 = (static_cast<float>(j) / kTubeSegs) * 2.0f * kPi;
            const float v1 = (static_cast<float>(j + 1) / kTubeSegs) * 2.0f * kPi;

            auto pt = [&](float u, float v) -> std::pair<Vec3, Vec3> {
                const float cu = std::cos(u), su = std::sin(u);
                const float cv = std::cos(v), sv = std::sin(v);
                const float rr = R + tubeR * cv;
                return {
                    {rr * cu, rr * su, tubeR * sv},
                    Vec3{cv * cu, cv * su, sv}.normalized()
                };
            };

            const auto [p00, n00] = pt(u0, v0);
            const auto [p10, n10] = pt(u1, v0);
            const auto [p11, n11] = pt(u1, v1);
            const auto [p01, n01] = pt(u0, v1);
            const uint32_t base = static_cast<uint32_t>(sm.vertices.size());
            sm.vertices.push_back(Vertex{p00, n00, {0, 0}, segCol, envW});
            sm.vertices.push_back(Vertex{p10, n10, {1, 0}, segCol, envW});
            sm.vertices.push_back(Vertex{p11, n11, {1, 1}, segCol, envW});
            sm.vertices.push_back(Vertex{p01, n01, {0, 1}, segCol, envW});
            sm.indices.push_back(base + 0); sm.indices.push_back(base + 1); sm.indices.push_back(base + 2);
            sm.indices.push_back(base + 0); sm.indices.push_back(base + 2); sm.indices.push_back(base + 3);
        }
    }

    // 2. Three brushed-aluminum motorsport spokes (9 o'clock, 3 o'clock, 6 o'clock)
    const std::array<float, 3> spokeAngles = {kPi, 0.0f, -kPi * 0.5f};
    const ColorRgba8 spokeCol{188, 194, 206, 255};
    for (float ang : spokeAngles) {
        const Vec3 dir{std::cos(ang), std::sin(ang), 0.0f};
        const Vec3 perp{-dir.y, dir.x, 0.0f};
        const float rIn = 0.036f;
        const float rOut = R - tubeR * 0.65f;
        const float hwIn = 0.018f;
        const float hwOut = 0.013f;
        const float zF = 0.004f;
        const float zB = -0.010f;
        const Vec3 f0 = dir * rIn - perp * hwIn + Vec3{0, 0, zF};
        const Vec3 f1 = dir * rIn + perp * hwIn + Vec3{0, 0, zF};
        const Vec3 f2 = dir * rOut + perp * hwOut + Vec3{0, 0, zF};
        const Vec3 f3 = dir * rOut - perp * hwOut + Vec3{0, 0, zF};
        pushWheelQuad(sm, f0, f1, f2, f3, {0, 0, 1}, spokeCol, 0.85f);
        const Vec3 b0{f0.x, f0.y, zB}, b1{f1.x, f1.y, zB}, b2{f2.x, f2.y, zB}, b3{f3.x, f3.y, zB};
        pushWheelQuad(sm, b0, b3, b2, b1, {0, 0, -1}, {110, 116, 126, 255}, 0.55f);
        pushWheelQuad(sm, f0, f3, b3, b0, -perp, {130, 136, 146, 255}, 0.55f);
        pushWheelQuad(sm, f1, b1, b2, f2,  perp, {130, 136, 146, 255}, 0.55f);
    }

    // 3. Center hub + GT2 crimson/blue center emblem + column stalk
    constexpr int kHubSegs = 16;
    const float hubR = 0.044f;
    const float colR = 0.032f;
    for (int i = 0; i < kHubSegs; ++i) {
        const float a0 = (static_cast<float>(i) / kHubSegs) * 2.0f * kPi;
        const float a1 = (static_cast<float>(i + 1) / kHubSegs) * 2.0f * kPi;
        const Vec3 p0{std::cos(a0) * hubR, std::sin(a0) * hubR, 0.010f};
        const Vec3 p1{std::cos(a1) * hubR, std::sin(a1) * hubR, 0.010f};
        pushWheelTri(sm, {0, 0, 0.012f}, p0, p1, {0, 0, 1}, {24, 26, 32, 255}, 0.30f);
        // Inner GT2 crest disc (red top half, blue bottom half)
        const ColorRgba8 crestCol = (std::sin(0.5f * (a0 + a1)) >= 0.0f)
            ? ColorRgba8{224, 36, 40, 255}
            : ColorRgba8{32, 106, 224, 255};
        const Vec3 e0{std::cos(a0) * 0.020f, std::sin(a0) * 0.020f, 0.013f};
        const Vec3 e1{std::cos(a1) * 0.020f, std::sin(a1) * 0.020f, 0.013f};
        pushWheelTri(sm, {0, 0, 0.014f}, e0, e1, {0, 0, 1}, crestCol, 0.50f);

        // Steering column behind hub
        const Vec3 c0{std::cos(a0) * colR, std::sin(a0) * colR, -0.010f};
        const Vec3 c1{std::cos(a1) * colR, std::sin(a1) * colR, -0.010f};
        const Vec3 d0{c0.x, c0.y, -0.14f};
        const Vec3 d1{c1.x, c1.y, -0.14f};
        const Vec3 cn = Vec3{std::cos(0.5f * (a0 + a1)), std::sin(0.5f * (a0 + a1)), 0.0f};
        pushWheelQuad(sm, c0, d0, d1, c1, cn, {32, 35, 40, 255}, 0.15f);
    }
    return sm;
}

SubMesh buildGt2WheelHighlightRingMesh(float radius) {
    SubMesh sm;
    sm.textureIndex = -1;
    sm.semiTransparent = true;
    const float rIn = std::max(0.10f, radius - 0.022f);
    const float rOut = radius + 0.024f;
    constexpr int kSegs = 36;
    const ColorRgba8 col{255, 255, 255, 255};
    for (int i = 0; i < kSegs; ++i) {
        const float a0 = (static_cast<float>(i) / kSegs) * 2.0f * kPi;
        const float a1 = (static_cast<float>(i + 1) / kSegs) * 2.0f * kPi;
        const float c0 = std::cos(a0), s0 = std::sin(a0);
        const float c1 = std::cos(a1), s1 = std::sin(a1);
        pushWheelQuad(sm,
                      {c0 * rIn,  s0 * rIn,  0.022f},
                      {c0 * rOut, s0 * rOut, 0.022f},
                      {c1 * rOut, s1 * rOut, 0.022f},
                      {c1 * rIn,  s1 * rIn,  0.022f},
                      {0, 0, 1}, col, 0.0f);
    }
    return sm;
}

}  // namespace render_internal

}  // namespace turismo
