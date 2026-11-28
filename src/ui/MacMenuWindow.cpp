#include "pch.h"

#include "core/Log.h"
#include "ui/MacMenuWindow.h"

namespace litedock {

namespace {
constexpr wchar_t kMacMenuClass[] = L"LiteDockMacMenuWindow";
}  // namespace

MacMenuWindow::~MacMenuWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

void MacMenuWindow::Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp) {
    m_hInst = hInst;
    m_gfx = &gfx;
    m_comp = &comp;
}

void MacMenuWindow::EnsureWindowCreated() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = m_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &MacMenuWindow::WndProc;
    wc.lpszClassName = kMacMenuClass;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kMacMenuClass, L"", WS_POPUP,
        0, 0, 200, 120, nullptr, nullptr, m_hInst, this);

    if (m_hwnd && m_comp) {
        m_target = m_comp->CreateWindowTarget(m_hwnd, true);
        if (m_target) {
            const auto& c = m_comp->GetCompositor();
            m_root = c.CreateContainerVisual();
            m_root.RelativeSizeAdjustment({1.0f, 1.0f});
            m_target.Root(m_root);

            m_glass.Initialize(*m_comp, 9.0f, GlassSurfaceKind::Menu);
            m_contentVisual = c.CreateSpriteVisual();

            m_root.Children().InsertAtTop(m_glass.Visual());
            m_root.Children().InsertAtTop(m_contentVisual);
        }
    }
}

void MacMenuWindow::ComputeLayout(float dpiScale) {
    m_rowTops.clear();
    m_rowHeights.clear();

    float maxTextW = 120.0f;
    if (m_gfx && m_gfx->DWriteFactory()) {
        IDWriteFactory* dw = m_gfx->DWriteFactory();
        winrt::com_ptr<IDWriteTextFormat> fmt;
        if (SUCCEEDED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                           DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"zh-CN",
                                           fmt.put())) &&
            fmt) {
            for (const auto& it : m_items) {
                if (it.separator || it.text.empty()) continue;
                winrt::com_ptr<IDWriteTextLayout> tl;
                if (SUCCEEDED(dw->CreateTextLayout(it.text.c_str(), static_cast<UINT32>(it.text.size()), fmt.get(),
                                                   400.0f, 32.0f, tl.put())) &&
                    tl) {
                    DWRITE_TEXT_METRICS tm{};
                    if (SUCCEEDED(tl->GetMetrics(&tm))) {
                        maxTextW = std::max(maxTextW, tm.width);
                    }
                }
            }
        }
    }

    m_menuW = std::clamp(std::ceil(maxTextW) + 34.0f, 160.0f, 290.0f);

    float y = kPadY;
    for (const auto& it : m_items) {
        m_rowTops.push_back(y);
        const float h = it.separator ? kSepH : kRowH;
        m_rowHeights.push_back(h);
        y += h;
    }
    m_menuH = y + kPadY;
    (void)dpiScale;
}

void MacMenuWindow::Redraw() {
    if (!m_comp || !m_gfx || !m_contentVisual) return;
    try {
        const auto px = [&](float dip) { return dip * m_dpiScale; };
        const int pxW = std::max(16, static_cast<int>(std::round(px(m_menuW))));
        const int pxH = std::max(16, static_cast<int>(std::round(px(m_menuH))));

        if (!m_contentSurface || m_contentSurfW != pxW || m_contentSurfH != pxH) {
            m_contentSurface = m_comp->CreateDrawingSurface(pxW, pxH);
            if (!m_contentSurface) return;
            m_contentSurfW = pxW;
            m_contentSurfH = pxH;
            m_contentBrush = m_comp->GetCompositor().CreateSurfaceBrush(m_contentSurface);
            m_contentBrush.Stretch(wuc::CompositionStretch::Fill);
            m_contentVisual.Brush(m_contentBrush);
        }

        const bool dark = m_glass.IsDarkEffective();
        IDWriteFactory* dw = m_gfx->DWriteFactory();
        if (!dw) return;

        m_comp->Draw(m_contentSurface, pxW, pxH, [&](ID2D1DeviceContext* ctx) {
            ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

            winrt::com_ptr<ID2D1SolidColorBrush> textBr, textDisBr, textDestBr, whiteBr, haloBr, hoverRimBr, sepBr,
                accentBr, dangerHoverBr;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.98f) : D2D1::ColorF(0.05f, 0.07f, 0.11f, 0.98f),
                textBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.75f, 0.78f, 0.85f, 0.48f) : D2D1::ColorF(0.22f, 0.25f, 0.31f, 0.50f),
                textDisBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 0.42f, 0.39f, 0.98f) : D2D1::ColorF(0.78f, 0.09f, 0.12f, 0.98f),
                textDestBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f), whiteBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.45f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f),
                haloBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.36f), hoverRimBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.11f),
                sepBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.95f), accentBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.90f, 0.20f, 0.18f, 0.96f), dangerHoverBr.put());

            winrt::com_ptr<IDWriteTextFormat> fmtNormal, fmtBold;
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, px(13.2f), L"zh-CN", fmtNormal.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, px(13.2f), L"zh-CN", fmtBold.put());
            if (fmtNormal) fmtNormal->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (fmtBold) fmtBold->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            for (size_t i = 0; i < m_items.size(); ++i) {
                const auto& it = m_items[i];
                const float top = px(m_rowTops[i]);
                const float h = px(m_rowHeights[i]);

                if (it.separator) {
                    const float ly = top + h * 0.5f;
                    ctx->DrawLine({px(12.0f), ly}, {static_cast<float>(pxW) - px(12.0f), ly}, sepBr.get(), 1.0f);
                    continue;
                }

                const bool hovered = (static_cast<int>(i) == m_hoveredIdx && !it.disabled);
                if (hovered) {
                    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                        D2D1::RectF(px(kPadX), top, static_cast<float>(pxW) - px(kPadX), top + h),
                        px(6.5f), px(6.5f));
                    ctx->FillRoundedRectangle(pill, it.destructive ? dangerHoverBr.get() : accentBr.get());
                    ctx->DrawLine({px(kPadX + 4.0f), top + 0.8f},
                                  {static_cast<float>(pxW) - px(kPadX + 4.0f), top + 0.8f}, hoverRimBr.get(),
                                  px(1.0f));
                }

                ID2D1SolidColorBrush* br = textBr.get();
                if (it.disabled) br = textDisBr.get();
                else if (hovered) br = whiteBr.get();
                else if (it.destructive) br = textDestBr.get();

                IDWriteTextFormat* tf = hovered && fmtBold ? fmtBold.get() : fmtNormal.get();
                if (tf) {
                    const float tx0 = px(kPadX + 10.0f);
                    const float tx1 = static_cast<float>(pxW) - px(kPadX + 10.0f);
                    if (!hovered && !it.disabled) {
                        const float dy = px(0.7f);
                        ctx->DrawText(it.text.c_str(), static_cast<UINT32>(it.text.size()), tf,
                                      D2D1::RectF(tx0, top + dy, tx1, top + h + dy), haloBr.get());
                    }
                    ctx->DrawText(it.text.c_str(), static_cast<UINT32>(it.text.size()), tf,
                                  D2D1::RectF(tx0, top, tx1, top + h), br);
                }
            }
        });

        m_contentVisual.Offset({px(kShadowPad), px(kShadowPad), 0.0f});
        m_contentVisual.Size({static_cast<float>(pxW), static_cast<float>(pxH)});
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"MacMenuWindow::Redraw winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

int MacMenuWindow::ShowModal(HWND owner, POINT screenPt, const std::vector<MacMenuItem>& items, const DockConfig& cfg,
                             float dpiScale) {
    if (items.empty()) return 0;

    try {
        m_dpiScale = std::max(1.0f, dpiScale);
        m_items = items;
        m_hoveredIdx = -1;
        m_resultId = 0;

        EnsureWindowCreated();
        if (!m_hwnd || !m_target) return 0;

        ComputeLayout(m_dpiScale);

        const float totalDipW = m_menuW + kShadowPad * 2.0f;
        const float totalDipH = m_menuH + kShadowPad * 2.0f;
        const int pxW = static_cast<int>(std::round(totalDipW * m_dpiScale));
        const int pxH = static_cast<int>(std::round(totalDipH * m_dpiScale));
        const int padPx = static_cast<int>(std::round(kShadowPad * m_dpiScale));
        const int menuPxW = static_cast<int>(std::round(m_menuW * m_dpiScale));
        const int menuPxH = static_cast<int>(std::round(m_menuH * m_dpiScale));

        HMONITOR mon = MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);

        // Prefer opening below-right; flip cleanly if near right or bottom edge (e.g. Dock)
        int menuLeft = screenPt.x;
        int menuTop = screenPt.y;
        if (menuLeft + menuPxW > mi.rcMonitor.right - 8) {
            menuLeft = std::max<int>(mi.rcMonitor.left + 8, screenPt.x - menuPxW);
        }
        if (menuTop + menuPxH > mi.rcMonitor.bottom - 8) {
            menuTop = std::max<int>(mi.rcMonitor.top + 8, screenPt.y - menuPxH);
        }

        m_glass.ApplyTheme(cfg.theme, cfg.glassOpacity, m_dpiScale);
        m_glass.SetBounds(static_cast<float>(padPx), static_cast<float>(padPx),
                          static_cast<float>(menuPxW), static_cast<float>(menuPxH), 12.0f * m_dpiScale);
        Redraw();

        m_active = true;
        m_openedTick = GetTickCount64();

        SetWindowPos(m_hwnd, HWND_TOPMOST, menuLeft - padPx, menuTop - padPx, pxW, pxH, SWP_SHOWWINDOW);
        AllowSetForegroundWindow(ASFW_ANY);
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);

        MSG msg{};
        while (m_active && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                m_active = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (m_hwnd && IsWindow(m_hwnd)) {
            ShowWindow(m_hwnd, SW_HIDE);
        }
        m_contentSurface = nullptr;
        m_contentBrush = nullptr;
        m_contentSurfW = 0;
        m_contentSurfH = 0;
        if (m_contentVisual) m_contentVisual.Brush(nullptr);
        (void)owner;
        return m_resultId;
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"MacMenuWindow::ShowModal winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
        return 0;
    } catch (...) {
        return 0;
    }
}

int MacMenuWindow::HitTestRow(float panelDipX, float panelDipY) const noexcept {
    if (panelDipX < kPadX || panelDipX > m_menuW - kPadX) return -1;
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].separator || m_items[i].disabled) continue;
        if (panelDipY >= m_rowTops[i] && panelDipY < m_rowTops[i] + m_rowHeights[i]) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void MacMenuWindow::MoveSelection(int delta) {
    if (m_items.empty()) return;
    int idx = m_hoveredIdx;
    for (size_t step = 0; step < m_items.size(); ++step) {
        if (idx < 0) idx = (delta > 0) ? 0 : static_cast<int>(m_items.size()) - 1;
        else idx = (idx + delta + static_cast<int>(m_items.size())) % static_cast<int>(m_items.size());

        if (!m_items[idx].separator && !m_items[idx].disabled) {
            if (idx != m_hoveredIdx) {
                m_hoveredIdx = idx;
                Redraw();
            }
            return;
        }
    }
}

void MacMenuWindow::CloseWithResult(int cmdId) {
    m_resultId = cmdId;
    m_active = false;
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
}

LRESULT CALLBACK MacMenuWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MacMenuWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MacMenuWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<MacMenuWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT MacMenuWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    try {
        switch (msg) {
            case WM_ACTIVATE:
                if (LOWORD(wParam) == WA_INACTIVE && m_active && (GetTickCount64() - m_openedTick) >= 100) {
                    CloseWithResult(0);
                }
                return 0;

            case WM_KEYDOWN:
                if (wParam == VK_ESCAPE) {
                    CloseWithResult(0);
                    return 0;
                }
                if (wParam == VK_UP) {
                    MoveSelection(-1);
                    return 0;
                }
                if (wParam == VK_DOWN) {
                    MoveSelection(1);
                    return 0;
                }
                if (wParam == VK_RETURN) {
                    if (m_hoveredIdx >= 0 && m_hoveredIdx < static_cast<int>(m_items.size()) &&
                        !m_items[m_hoveredIdx].disabled && !m_items[m_hoveredIdx].separator) {
                        CloseWithResult(m_items[m_hoveredIdx].id);
                    }
                    return 0;
                }
                break;

            case WM_MOUSEMOVE: {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const int hit = HitTestRow(x, y);
                if (hit != m_hoveredIdx) {
                    m_hoveredIdx = hit;
                    Redraw();
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                if (m_hoveredIdx != -1) {
                    m_hoveredIdx = -1;
                    Redraw();
                }
                return 0;

            case WM_LBUTTONUP:
            case WM_RBUTTONUP: {
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const int hit = HitTestRow(x, y);
                if (hit >= 0) {
                    CloseWithResult(m_items[hit].id);
                } else if (x < 0.0f || x > m_menuW || y < 0.0f || y > m_menuH) {
                    CloseWithResult(0);
                }
                return 0;
            }
        }
    } catch (const std::exception&) {
        CloseWithResult(0);
    } catch (...) {
        CloseWithResult(0);
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace litedock
