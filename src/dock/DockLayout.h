#pragma once

#include "dock/DockModel.h"

#include <vector>

namespace litedock {

struct DockLayoutInput {
    std::vector<DockItemKind> kinds;
    float canvasWidth = 1920.0f;
    float canvasHeight = 200.0f;
    float baseIconSize = 48.0f;
    float itemSpacing = 8.0f;
    float paddingX = 12.0f;
    float paddingY = 8.0f;
    float bottomMargin = 8.0f;
    float maxDockWidth = 1720.0f;

    bool magnifyEnabled = true;
    float magnifyScale = 1.55f;
    float magnifySigma = 110.0f;
    bool hoverActive = false;
    float hoverX = 0.0f;
    float hoverStrength = 0.0f;  // 0..1

    int draggingIndex = -1;
    float dragOffsetX = 0.0f;
    float dragOffsetY = 0.0f;
    // Canvas X of the pointer while dragging. The lifted icon is placed here instead of at slot+offset:
    // the slot centre moves with the fisheye and with every reorder, so an offset captured once kept the
    // icon drifting away from the pointer.
    float dragCursorX = 0.0f;
    int dropGapSlot = -1;  // absolute item index where drop gap opens
};

struct DockItemLayout {
    float centerX = 0.0f;
    float centerY = 0.0f;
    float size = 48.0f;
    float width = 48.0f;
    float scale = 1.0f;
    float alpha = 1.0f;
};

struct DockLayoutResult {
    float effectiveIconSize = 48.0f;
    float pillX = 0.0f;
    float pillY = 0.0f;
    float pillWidth = 0.0f;
    float pillHeight = 0.0f;
    float pillRadius = 18.0f;
    float baseCenterY = 0.0f;
    std::vector<DockItemLayout> items;

    int HitTest(float x, float y, float extraTopPad = 6.0f) const noexcept;
    int ComputeDropSlot(float x, int firstAppIndex, int appCount) const noexcept;
};

DockLayoutResult ComputeDockLayout(const DockLayoutInput& in);

// Where the item being dragged should land for the given cursor X. Deliberately measured on the *rest*
// row (no fisheye, dragged item excluded) instead of on DockLayoutResult: a boundary taken from the live
// layout moves with the very item it is deciding about, so every mouse move re-decided the slot the other
// way and the icons flipped back and forth.
int ComputeDragTargetSlot(const DockLayoutInput& in, float cursorX, int firstAppIndex, int appCount);

}  // namespace litedock
