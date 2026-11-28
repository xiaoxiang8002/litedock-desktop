#include "pch.h"

#include "dock/DockLayout.h"

namespace litedock {

namespace {

constexpr float kSeparatorWidth = 14.0f;

}  // namespace

DockLayoutResult ComputeDockLayout(const DockLayoutInput& in) {
    DockLayoutResult out;
    const size_t n = in.kinds.size();
    out.items.resize(n);
    if (n == 0) return out;

    // 1. Compress icon size if the unmagnified bar would exceed maxDockWidth
    float iconSize = in.baseIconSize;
    float spacing = in.itemSpacing;

    auto calcRestWidth = [&](float sz, float sp) {
        float w = in.paddingX * 2.0f;
        for (size_t i = 0; i < n; ++i) {
            if (i > 0) w += sp;
            w += (in.kinds[i] == DockItemKind::Separator) ? kSeparatorWidth : sz;
        }
        if (in.dropGapSlot >= 0) w += sz + sp;
        return w;
    };

    const float restWidth = calcRestWidth(iconSize, spacing);
    if (restWidth > in.maxDockWidth && in.maxDockWidth > 120.0f) {
        const float availContent = std::max(60.0f, in.maxDockWidth - in.paddingX * 2.0f);
        const float restContent = std::max(1.0f, restWidth - in.paddingX * 2.0f);
        const float ratio = availContent / restContent;
        iconSize = std::max(16.0f, iconSize * ratio);
        spacing = std::max(2.0f, spacing * ratio);
    }

    out.effectiveIconSize = iconSize;
    out.pillHeight = iconSize + in.paddingY * 2.0f;
    out.pillRadius = std::min(20.0f, out.pillHeight * 0.30f);
    out.pillY = in.canvasHeight - in.bottomMargin - out.pillHeight;
    out.baseCenterY = out.pillY + out.pillHeight * 0.5f;

    // 2. Compute rest center X positions centered in canvasWidth
    float totalRestContent = 0.0f;
    std::vector<float> restWidths(n, iconSize);
    for (size_t i = 0; i < n; ++i) {
        restWidths[i] = (in.kinds[i] == DockItemKind::Separator) ? kSeparatorWidth : iconSize;
        totalRestContent += restWidths[i];
        if (i > 0) totalRestContent += spacing;
    }

    const float gapExtra = (in.dropGapSlot >= 0) ? (iconSize + spacing) : 0.0f;
    const float startRestX = (in.canvasWidth - (totalRestContent + gapExtra)) * 0.5f;

    std::vector<float> restCenters(n, 0.0f);
    float cursor = startRestX;
    for (size_t i = 0; i < n; ++i) {
        if (in.dropGapSlot == static_cast<int>(i)) {
            cursor += iconSize + spacing;
        }
        restCenters[i] = cursor + restWidths[i] * 0.5f;
        cursor += restWidths[i] + spacing;
    }

    // 3. Apply Gaussian fisheye magnification around hoverX
    const float sigma = std::max(30.0f, in.magnifySigma);
    const float twoSigmaSq = 2.0f * sigma * sigma;
    const float strength = (in.magnifyEnabled && in.hoverActive) ? std::clamp(in.hoverStrength, 0.0f, 1.0f) : 0.0f;

    std::vector<float> widths(n, iconSize);
    float totalMagContent = gapExtra;
    for (size_t i = 0; i < n; ++i) {
        if (in.kinds[i] == DockItemKind::Separator) {
            out.items[i].scale = 1.0f;
            out.items[i].size = iconSize;
            out.items[i].width = kSeparatorWidth;
        } else {
            float scale = 1.0f;
            if (strength > 0.001f && in.magnifyScale > 1.0f) {
                if (static_cast<int>(i) == in.draggingIndex) {
                    // The lifted icon must not resize while it crosses its neighbours: its slot centre (the
                    // fisheye reference) jumps a full pitch on every reorder, which pumped its size.
                    scale = 1.0f + (in.magnifyScale - 1.0f) * strength;
                } else {
                    const float dx = in.hoverX - restCenters[i];
                    const float g = std::exp(-(dx * dx) / twoSigmaSq);
                    scale = 1.0f + (in.magnifyScale - 1.0f) * strength * g;
                }
            }
            out.items[i].scale = scale;
            out.items[i].size = iconSize * scale;
            out.items[i].width = out.items[i].size;
        }
        widths[i] = out.items[i].width;
        totalMagContent += widths[i];
        if (i > 0) totalMagContent += spacing;
    }

    // Anchor magnified strip centered around canvas center, with gentle horizontal tracking
    const float totalPillWidth = totalMagContent + in.paddingX * 2.0f;
    out.pillWidth = totalPillWidth;
    out.pillX = (in.canvasWidth - totalPillWidth) * 0.5f;

    float cx = out.pillX + in.paddingX;
    for (size_t i = 0; i < n; ++i) {
        if (in.dropGapSlot == static_cast<int>(i)) {
            cx += iconSize + spacing;
        }
        out.items[i].centerX = cx + widths[i] * 0.5f;
        // Magnified icons grow upward from the pill bottom baseline
        const float growUp = (out.items[i].size - iconSize) * 0.5f;
        out.items[i].centerY = out.baseCenterY - growUp;
        out.items[i].alpha = 1.0f;

        if (static_cast<int>(i) == in.draggingIndex) {
            out.items[i].centerX = in.dragCursorX;
            out.items[i].centerY += in.dragOffsetY;
            if (in.dragOffsetY < -55.0f) {
                const float fade = std::clamp(1.0f - (-in.dragOffsetY - 55.0f) / 50.0f, 0.25f, 1.0f);
                out.items[i].alpha = fade;
            }
        }
        cx += widths[i] + spacing;
    }

    return out;
}

int DockLayoutResult::HitTest(float x, float y, float extraTopPad) const noexcept {
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        const auto& it = items[i];
        const float halfW = it.width * 0.5f + 3.0f;
        const float halfH = it.size * 0.5f + extraTopPad;
        if (x >= it.centerX - halfW && x <= it.centerX + halfW &&
            y >= it.centerY - halfH && y <= pillY + pillHeight + 4.0f) {
            return i;
        }
    }
    return -1;
}

int DockLayoutResult::ComputeDropSlot(float x, int firstAppIndex, int appCount) const noexcept {
    if (appCount <= 0) return firstAppIndex;
    const int end = std::min(static_cast<int>(items.size()), firstAppIndex + appCount);
    for (int i = std::max(0, firstAppIndex); i < end; ++i) {
        if (x < items[i].centerX) return i;
    }
    return end;
}

int ComputeDragTargetSlot(const DockLayoutInput& in, float cursorX, int firstAppIndex, int appCount) {
    const int n = static_cast<int>(in.kinds.size());
    const int first = std::max(0, firstAppIndex);
    const int end = std::min(n, firstAppIndex + appCount);
    if (n <= 0 || appCount <= 0 || end <= first) return first;

    const int skip = in.draggingIndex;
    float iconSize = in.baseIconSize;
    float spacing = in.itemSpacing;

    auto measure = [&](float sz, float sp) {
        float w = in.paddingX * 2.0f;
        for (int i = 0; i < n; ++i) {
            if (i > 0) w += sp;
            w += (in.kinds[i] == DockItemKind::Separator) ? kSeparatorWidth : sz;
        }
        return w;
    };

    // Mirror the overflow compression of ComputeDockLayout so the boundaries sit where the icons are drawn.
    float rowWidth = measure(iconSize, spacing);
    if (rowWidth > in.maxDockWidth && in.maxDockWidth > 120.0f) {
        const float availContent = std::max(60.0f, in.maxDockWidth - in.paddingX * 2.0f);
        const float restContent = std::max(1.0f, rowWidth - in.paddingX * 2.0f);
        const float ratio = availContent / restContent;
        iconSize = std::max(16.0f, iconSize * ratio);
        spacing = std::max(2.0f, spacing * ratio);
        rowWidth = measure(iconSize, spacing);
    }

    // Rest geometry of the row the user actually sees: the lifted icon still owns its slot (a hole), every
    // other icon sits at its resting size. Deliberately *not* the magnified layout, whose boundaries follow
    // the cursor -- feeding that back into the drop decision is what made the icons flicker.
    float x = (in.canvasWidth - rowWidth) * 0.5f + in.paddingX;
    std::vector<float> centers;
    centers.reserve(n);
    for (int i = 0; i < n; ++i) {
        const float w = (in.kinds[i] == DockItemKind::Separator) ? kSeparatorWidth : iconSize;
        if (i != skip) centers.push_back(x + w * 0.5f);
        x += w + spacing;
    }

    int slot = 0;
    for (float c : centers) {
        if (c < cursorX) ++slot;
    }

    // Symmetric dead band around the crossed boundary, and never more than one slot per call: without it a
    // hand resting on a boundary flips the order back and forth, and a jump of several slots swipes icons
    // past the pointer in one frame.
    constexpr float kBoundaryBias = 5.0f;
    if (skip >= 0) {
        const int current = std::clamp(skip, first, end - 1);
        const int centerCount = static_cast<int>(centers.size());
        if (slot == current + 1 && current < centerCount) {
            if (cursorX < centers[current] + kBoundaryBias) slot = current;
        } else if (slot == current - 1 && current - 1 >= 0) {
            if (cursorX > centers[current - 1] - kBoundaryBias) slot = current;
        }
    }

    // `slot` is the number of icons left of the cursor, i.e. exactly the model index the dragged item lands
    // on after erase+insert. Because the hole keeps the same width, that answer is a pure function of the
    // cursor and does not depend on the order this call is about to produce.
    return std::clamp(slot, first, end - 1);
}

}  // namespace litedock
