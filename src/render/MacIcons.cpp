#include "pch.h"

#include "core/Config.h"
#include "render/MacIcons.h"

namespace litedock {

namespace {

bool ContainsAny(const std::wstring& hay, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (hay.find(n) != std::wstring::npos) return true;
    }
    return false;
}

std::wstring FileNameLower(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

winrt::com_ptr<ID2D1SolidColorBrush> Solid(ID2D1DeviceContext* ctx, float r, float g, float b, float a = 1.0f) {
    winrt::com_ptr<ID2D1SolidColorBrush> br;
    ctx->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), br.put());
    return br;
}

winrt::com_ptr<ID2D1LinearGradientBrush> LinGrad(ID2D1DeviceContext* ctx, float x0, float y0, float x1, float y1,
                                                 D2D1_COLOR_F c0, D2D1_COLOR_F c1) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, c0}, {1.0f, c1}};
    winrt::com_ptr<ID2D1GradientStopCollection> col;
    ctx->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, col.put());
    winrt::com_ptr<ID2D1LinearGradientBrush> br;
    if (col) {
        ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({x0, y0}, {x1, y1}), col.get(), br.put());
    }
    return br;
}

winrt::com_ptr<ID2D1StrokeStyle> RoundStroke(ID2D1Factory* factory) {
    winrt::com_ptr<ID2D1StrokeStyle> st;
    if (!factory) return st;
    const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    factory->CreateStrokeStyle(props, nullptr, 0, st.put());
    return st;
}

void DrawSquircleBase(ID2D1DeviceContext* ctx, float s, ID2D1Brush* fill, bool lightRim = true) {
    const float pad = s * 0.08f;
    const float rad = s * 0.225f;

    // Soft contact shadow
    for (int i = 3; i >= 1; --i) {
        const float ex = static_cast<float>(i) * s * 0.010f;
        const float yOff = static_cast<float>(i) * s * 0.011f;
        auto sh = Solid(ctx, 0.0f, 0.0f, 0.0f, 0.055f * (4 - i));
        ctx->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(pad - ex, pad - ex * 0.3f + yOff, s - pad + ex, s - pad + ex + yOff),
                              rad + ex, rad + ex),
            sh.get());
    }

    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(pad, pad, s - pad, s - pad), rad, rad);
    ctx->FillRoundedRectangle(rr, fill);

    auto rim = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad,
                       D2D1::ColorF(1.0f, 1.0f, 1.0f, lightRim ? 0.44f : 0.22f),
                       D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f));
    const float inset = std::max(0.8f, s * 0.008f);
    ctx->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(pad + inset, pad + inset, s - pad - inset, s - pad - inset),
                          rad - inset, rad - inset),
        rim.get(), std::max(1.0f, s * 0.012f));
}

void DrawFinderIcon(ID2D1DeviceContext* ctx, ID2D1Factory* factory, float s) {
    const float pad = s * 0.08f;
    const float rad = s * 0.225f;
    const D2D1_ROUNDED_RECT baseRR = D2D1::RoundedRect(D2D1::RectF(pad, pad, s - pad, s - pad), rad, rad);

    auto rightBg = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad,
                           D2D1::ColorF(0.85f, 0.94f, 1.0f, 1.0f),
                           D2D1::ColorF(0.68f, 0.84f, 0.99f, 1.0f));
    DrawSquircleBase(ctx, s, rightBg.get(), true);

    winrt::com_ptr<ID2D1RoundedRectangleGeometry> clipGeo;
    factory->CreateRoundedRectangleGeometry(baseRR, clipGeo.put());
    winrt::com_ptr<ID2D1Layer> layer;
    ctx->CreateLayer(nullptr, layer.put());
    if (clipGeo && layer) {
        ctx->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clipGeo.get()), layer.get());

        // Left deep-blue curved face
        winrt::com_ptr<ID2D1PathGeometry> leftFace;
        factory->CreatePathGeometry(leftFace.put());
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (leftFace && SUCCEEDED(leftFace->Open(sink.put()))) {
            sink->BeginFigure({pad, pad}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine({s * 0.54f, pad});
            sink->AddBezier(D2D1::BezierSegment({s * 0.45f, s * 0.34f}, {s * 0.43f, s * 0.50f}, {s * 0.44f, s * 0.59f}));
            sink->AddLine({s * 0.54f, s * 0.59f});
            sink->AddBezier(D2D1::BezierSegment({s * 0.49f, s * 0.72f}, {s * 0.48f, s * 0.84f}, {s * 0.53f, s - pad}));
            sink->AddLine({pad, s - pad});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
        auto leftGrad = LinGrad(ctx, pad, pad, s * 0.54f, s - pad,
                                D2D1::ColorF(0.24f, 0.65f, 1.0f, 1.0f),
                                D2D1::ColorF(0.06f, 0.40f, 0.92f, 1.0f));
        if (leftFace) ctx->FillGeometry(leftFace.get(), leftGrad.get());

        // Subtle center divider line
        auto divBrush = Solid(ctx, 0.03f, 0.19f, 0.46f, 0.32f);
        auto st = RoundStroke(factory);
        winrt::com_ptr<ID2D1PathGeometry> ridge;
        factory->CreatePathGeometry(ridge.put());
        winrt::com_ptr<ID2D1GeometrySink> rSink;
        if (ridge && SUCCEEDED(ridge->Open(rSink.put()))) {
            rSink->BeginFigure({s * 0.54f, pad}, D2D1_FIGURE_BEGIN_HOLLOW);
            rSink->AddBezier(D2D1::BezierSegment({s * 0.45f, s * 0.34f}, {s * 0.43f, s * 0.50f}, {s * 0.44f, s * 0.59f}));
            rSink->AddLine({s * 0.54f, s * 0.59f});
            rSink->AddBezier(D2D1::BezierSegment({s * 0.49f, s * 0.72f}, {s * 0.48f, s * 0.84f}, {s * 0.53f, s - pad}));
            rSink->EndFigure(D2D1_FIGURE_END_OPEN);
            rSink->Close();
            ctx->DrawGeometry(ridge.get(), divBrush.get(), std::max(1.2f, s * 0.015f), st.get());
        }
        ctx->PopLayer();
    }

    auto featBrush = Solid(ctx, 0.07f, 0.16f, 0.32f, 0.90f);
    auto st = RoundStroke(factory);
    const float eyeW = s * 0.042f;
    const float eyeH = s * 0.105f;
    ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(s * 0.30f - eyeW * 0.5f, s * 0.33f,
                                                            s * 0.30f + eyeW * 0.5f, s * 0.33f + eyeH),
                                                eyeW * 0.5f, eyeW * 0.5f),
                              featBrush.get());
    ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(s * 0.70f - eyeW * 0.5f, s * 0.33f,
                                                            s * 0.70f + eyeW * 0.5f, s * 0.33f + eyeH),
                                                eyeW * 0.5f, eyeW * 0.5f),
                              featBrush.get());

    winrt::com_ptr<ID2D1PathGeometry> smile;
    factory->CreatePathGeometry(smile.put());
    winrt::com_ptr<ID2D1GeometrySink> sSink;
    if (smile && SUCCEEDED(smile->Open(sSink.put()))) {
        sSink->BeginFigure({s * 0.28f, s * 0.67f}, D2D1_FIGURE_BEGIN_HOLLOW);
        sSink->AddBezier(D2D1::BezierSegment({s * 0.39f, s * 0.79f}, {s * 0.61f, s * 0.79f}, {s * 0.72f, s * 0.67f}));
        sSink->EndFigure(D2D1_FIGURE_END_OPEN);
        sSink->Close();
        ctx->DrawGeometry(smile.get(), featBrush.get(), std::max(2.0f, s * 0.036f), st.get());
    }
}

void DrawSafariIcon(ID2D1DeviceContext* ctx, ID2D1Factory* factory, float s) {
    const float pad = s * 0.08f;
    auto bg = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad,
                      D2D1::ColorF(0.98f, 0.99f, 1.0f, 1.0f),
                      D2D1::ColorF(0.89f, 0.91f, 0.95f, 1.0f));
    DrawSquircleBase(ctx, s, bg.get(), true);

    const float cx = s * 0.5f;
    const float cy = s * 0.5f;
    const float r = s * 0.335f;

    auto dialGrad = LinGrad(ctx, cx, cy - r, cx, cy + r,
                            D2D1::ColorF(0.18f, 0.72f, 1.0f, 1.0f),
                            D2D1::ColorF(0.06f, 0.42f, 0.94f, 1.0f));
    ctx->FillEllipse(D2D1::Ellipse({cx, cy}, r, r), dialGrad.get());

    auto tickBrush = Solid(ctx, 1.0f, 1.0f, 1.0f, 0.85f);
    for (int i = 0; i < 24; ++i) {
        const float ang = static_cast<float>(i) * (3.14159265f * 2.0f / 24.0f);
        const float inner = (i % 2 == 0) ? r * 0.78f : r * 0.85f;
        const float outer = r * 0.93f;
        ctx->DrawLine({cx + std::cos(ang) * inner, cy + std::sin(ang) * inner},
                      {cx + std::cos(ang) * outer, cy + std::sin(ang) * outer},
                      tickBrush.get(), std::max(1.0f, s * 0.012f));
    }

    // Diagonal compass needle (NE red, SW white)
    const float nx = std::cos(-0.785398f);
    const float ny = std::sin(-0.785398f);
    const float px = -ny;
    const float py = nx;
    const float tipLen = r * 0.78f;
    const float halfW = r * 0.16f;

    auto fillTri = [&](D2D1_POINT_2F p0, D2D1_POINT_2F p1, D2D1_POINT_2F p2, ID2D1Brush* br) {
        winrt::com_ptr<ID2D1PathGeometry> pg;
        factory->CreatePathGeometry(pg.put());
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (pg && SUCCEEDED(pg->Open(sink.put()))) {
            sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(p1);
            sink->AddLine(p2);
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ctx->FillGeometry(pg.get(), br);
        }
    };

    auto redBr = Solid(ctx, 0.98f, 0.25f, 0.22f, 1.0f);
    auto whiteBr = Solid(ctx, 0.98f, 0.98f, 1.0f, 1.0f);
    fillTri({cx + nx * tipLen, cy + ny * tipLen}, {cx + px * halfW, cy + py * halfW},
            {cx - px * halfW, cy - py * halfW}, redBr.get());
    fillTri({cx - nx * tipLen, cy - ny * tipLen}, {cx + px * halfW, cy + py * halfW},
            {cx - px * halfW, cy - py * halfW}, whiteBr.get());

    auto centerPin = Solid(ctx, 0.85f, 0.88f, 0.92f, 1.0f);
    ctx->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.025f, s * 0.025f), centerPin.get());
}

void DrawLaunchpadIcon(ID2D1DeviceContext* ctx, float s) {
    const float pad = s * 0.08f;
    auto bg = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad,
                      D2D1::ColorF(0.24f, 0.26f, 0.31f, 1.0f),
                      D2D1::ColorF(0.11f, 0.12f, 0.16f, 1.0f));
    DrawSquircleBase(ctx, s, bg.get(), true);

    const D2D1_COLOR_F colors[9] = {
        D2D1::ColorF(1.0f, 0.38f, 0.36f, 1.0f), D2D1::ColorF(1.0f, 0.72f, 0.20f, 1.0f),
        D2D1::ColorF(0.32f, 0.85f, 0.45f, 1.0f), D2D1::ColorF(0.24f, 0.72f, 1.0f, 1.0f),
        D2D1::ColorF(0.65f, 0.45f, 1.0f, 1.0f), D2D1::ColorF(1.0f, 0.45f, 0.76f, 1.0f),
        D2D1::ColorF(0.25f, 0.82f, 0.80f, 1.0f), D2D1::ColorF(0.95f, 0.96f, 0.99f, 1.0f),
        D2D1::ColorF(0.35f, 0.62f, 1.0f, 1.0f),
    };
    const float gridSpan = s * 0.56f;
    const float tile = s * 0.145f;
    const float gap = (gridSpan - tile * 3.0f) * 0.5f;
    const float start = (s - gridSpan) * 0.5f;
    const float r = tile * 0.28f;

    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            const float x = start + static_cast<float>(col) * (tile + gap);
            const float y = start + static_cast<float>(row) * (tile + gap);
            auto br = Solid(ctx, colors[row * 3 + col].r, colors[row * 3 + col].g, colors[row * 3 + col].b, 1.0f);
            ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + tile, y + tile), r, r), br.get());
        }
    }
}

void DrawTerminalIcon(ID2D1DeviceContext* ctx, ID2D1Factory* factory, float s) {
    const float pad = s * 0.08f;
    auto frame = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad,
                         D2D1::ColorF(0.84f, 0.86f, 0.90f, 1.0f),
                         D2D1::ColorF(0.60f, 0.63f, 0.69f, 1.0f));
    DrawSquircleBase(ctx, s, frame.get(), true);

    const float inPad = s * 0.14f;
    const float inRad = s * 0.16f;
    auto screen = LinGrad(ctx, 0.0f, inPad, 0.0f, s - inPad,
                          D2D1::ColorF(0.14f, 0.15f, 0.18f, 1.0f),
                          D2D1::ColorF(0.07f, 0.08f, 0.10f, 1.0f));
    ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(inPad, inPad, s - inPad, s - inPad), inRad, inRad),
                              screen.get());

    auto st = RoundStroke(factory);
    auto fg = Solid(ctx, 0.96f, 0.97f, 1.0f, 0.96f);
    const float sw = std::max(2.0f, s * 0.045f);
    ctx->DrawLine({s * 0.25f, s * 0.34f}, {s * 0.40f, s * 0.46f}, fg.get(), sw, st.get());
    ctx->DrawLine({s * 0.40f, s * 0.46f}, {s * 0.25f, s * 0.58f}, fg.get(), sw, st.get());
    ctx->DrawLine({s * 0.45f, s * 0.60f}, {s * 0.63f, s * 0.60f}, fg.get(), sw, st.get());
}

void DrawNotesIcon(ID2D1DeviceContext* ctx, ID2D1Factory* factory, float s) {
    const float pad = s * 0.08f;
    const float rad = s * 0.225f;
    const D2D1_ROUNDED_RECT baseRR = D2D1::RoundedRect(D2D1::RectF(pad, pad, s - pad, s - pad), rad, rad);

    auto paper = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad,
                         D2D1::ColorF(1.0f, 1.0f, 0.99f, 1.0f),
                         D2D1::ColorF(0.95f, 0.95f, 0.94f, 1.0f));
    DrawSquircleBase(ctx, s, paper.get(), true);

    winrt::com_ptr<ID2D1RoundedRectangleGeometry> clipGeo;
    factory->CreateRoundedRectangleGeometry(baseRR, clipGeo.put());
    winrt::com_ptr<ID2D1Layer> layer;
    ctx->CreateLayer(nullptr, layer.put());
    if (clipGeo && layer) {
        ctx->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clipGeo.get()), layer.get());
        auto header = LinGrad(ctx, 0.0f, pad, 0.0f, s * 0.32f,
                              D2D1::ColorF(1.0f, 0.84f, 0.18f, 1.0f),
                              D2D1::ColorF(0.96f, 0.72f, 0.05f, 1.0f));
        ctx->FillRectangle(D2D1::RectF(pad, pad, s - pad, s * 0.31f), header.get());

        auto lineBr = Solid(ctx, 0.80f, 0.82f, 0.86f, 0.80f);
        for (int i = 0; i < 4; ++i) {
            const float y = s * (0.44f + 0.12f * static_cast<float>(i));
            ctx->DrawLine({pad, y}, {s - pad, y}, lineBr.get(), std::max(1.0f, s * 0.015f));
        }
        ctx->PopLayer();
    }
}

void DrawCalculatorIcon(ID2D1DeviceContext* ctx, float s) {
    const float pad = s * 0.08f;
    auto body = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad,
                        D2D1::ColorF(0.24f, 0.25f, 0.28f, 1.0f),
                        D2D1::ColorF(0.12f, 0.13f, 0.15f, 1.0f));
    DrawSquircleBase(ctx, s, body.get(), true);

    auto disp = Solid(ctx, 0.07f, 0.08f, 0.09f, 0.90f);
    ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(s * 0.18f, s * 0.18f, s * 0.82f, s * 0.34f),
                                                s * 0.05f, s * 0.05f),
                              disp.get());

    auto grayBtn = Solid(ctx, 0.42f, 0.44f, 0.48f, 1.0f);
    auto orangeBtn = Solid(ctx, 1.0f, 0.58f, 0.08f, 1.0f);
    const float btn = s * 0.135f;
    const float gap = s * 0.032f;
    const float startX = (s - (btn * 4.0f + gap * 3.0f)) * 0.5f;
    const float startY = s * 0.40f;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float x = startX + static_cast<float>(c) * (btn + gap);
            const float y = startY + static_cast<float>(r) * (btn + gap);
            ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + btn, y + btn), btn * 0.35f, btn * 0.35f),
                                      (c == 3) ? orangeBtn.get() : grayBtn.get());
        }
    }
}

void DrawSettingsIcon(ID2D1DeviceContext* ctx, float s) {
    const float pad = s * 0.08f;
    auto bg = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad,
                      D2D1::ColorF(0.78f, 0.81f, 0.86f, 1.0f),
                      D2D1::ColorF(0.46f, 0.49f, 0.55f, 1.0f));
    DrawSquircleBase(ctx, s, bg.get(), true);

    const float cx = s * 0.5f;
    const float cy = s * 0.5f;
    auto darkRing = Solid(ctx, 0.22f, 0.24f, 0.28f, 0.90f);
    ctx->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.29f, s * 0.29f), darkRing.get());

    auto gearBr = LinGrad(ctx, cx, cy - s * 0.3f, cx, cy + s * 0.3f,
                          D2D1::ColorF(0.96f, 0.97f, 0.99f, 1.0f),
                          D2D1::ColorF(0.72f, 0.75f, 0.80f, 1.0f));
    D2D1_MATRIX_3X2_F oldXf{};
    ctx->GetTransform(&oldXf);
    for (int i = 0; i < 8; ++i) {
        const float deg = static_cast<float>(i) * 45.0f;
        ctx->SetTransform(D2D1::Matrix3x2F::Rotation(deg, {cx, cy}) * oldXf);
        const float tw = s * 0.085f;
        ctx->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - tw * 0.5f, cy - s * 0.31f, cx + tw * 0.5f, cy - s * 0.16f),
                              tw * 0.3f, tw * 0.3f),
            gearBr.get());
    }
    ctx->SetTransform(oldXf);
    ctx->DrawEllipse(D2D1::Ellipse({cx, cy}, s * 0.17f, s * 0.17f), gearBr.get(), s * 0.08f);
    auto centerDot = Solid(ctx, 0.30f, 0.33f, 0.38f, 1.0f);
    ctx->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.08f, s * 0.08f), centerDot.get());
}

void DrawTrashIcon(ID2D1DeviceContext* ctx, ID2D1Factory* factory, float s, bool full) {
    // Tapered metallic mesh wastebasket inspired by macOS Trash
    const float topY = s * 0.22f;
    const float botY = s * 0.89f;
    const float topW = s * 0.56f;
    const float botW = s * 0.42f;
    const float cx = s * 0.5f;

    // Shadow
    auto sh = Solid(ctx, 0.0f, 0.0f, 0.0f, 0.22f);
    ctx->FillEllipse(D2D1::Ellipse({cx, botY + s * 0.02f}, botW * 0.56f, s * 0.045f), sh.get());

    if (full) {
        auto paper1 = Solid(ctx, 0.97f, 0.98f, 1.0f, 0.96f);
        auto paper2 = Solid(ctx, 0.88f, 0.91f, 0.96f, 0.96f);
        ctx->FillEllipse(D2D1::Ellipse({cx - s * 0.10f, topY - s * 0.03f}, s * 0.11f, s * 0.08f), paper2.get());
        ctx->FillEllipse(D2D1::Ellipse({cx + s * 0.08f, topY - s * 0.04f}, s * 0.12f, s * 0.09f), paper1.get());
        ctx->FillEllipse(D2D1::Ellipse({cx, topY - s * 0.01f}, s * 0.10f, s * 0.07f), paper1.get());
    }

    winrt::com_ptr<ID2D1PathGeometry> body;
    factory->CreatePathGeometry(body.put());
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (body && SUCCEEDED(body->Open(sink.put()))) {
        sink->BeginFigure({cx - topW * 0.5f, topY}, D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine({cx + topW * 0.5f, topY});
        sink->AddLine({cx + botW * 0.5f, botY});
        sink->AddBezier(D2D1::BezierSegment({cx + botW * 0.25f, botY + s * 0.04f},
                                            {cx - botW * 0.25f, botY + s * 0.04f},
                                            {cx - botW * 0.5f, botY}));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
    }

    auto bodyGrad = LinGrad(ctx, cx - topW * 0.5f, topY, cx + topW * 0.5f, topY,
                            D2D1::ColorF(0.76f, 0.80f, 0.86f, 0.88f),
                            D2D1::ColorF(0.54f, 0.58f, 0.65f, 0.90f));
    if (body) ctx->FillGeometry(body.get(), bodyGrad.get());

    // Mesh ribs
    auto rib = Solid(ctx, 1.0f, 1.0f, 1.0f, 0.35f);
    for (int i = -2; i <= 2; ++i) {
        const float t = static_cast<float>(i) * 0.18f;
        ctx->DrawLine({cx + topW * t, topY + s * 0.04f}, {cx + botW * t, botY - s * 0.01f},
                      rib.get(), std::max(1.0f, s * 0.015f));
    }

    // Top metallic rim
    auto rimGrad = LinGrad(ctx, cx - topW * 0.5f, topY, cx + topW * 0.5f, topY,
                           D2D1::ColorF(0.92f, 0.94f, 0.97f, 1.0f),
                           D2D1::ColorF(0.70f, 0.74f, 0.80f, 1.0f));
    ctx->FillEllipse(D2D1::Ellipse({cx, topY}, topW * 0.5f, s * 0.06f), rimGrad.get());
    auto innerRim = Solid(ctx, 0.34f, 0.38f, 0.44f, 0.80f);
    ctx->FillEllipse(D2D1::Ellipse({cx, topY}, topW * 0.42f, s * 0.04f), innerRim.get());
}

void DrawFolderIcon(ID2D1DeviceContext* ctx, ID2D1Factory* factory, float s, bool downloads) {
    // Classic macOS sky-blue folder
    const float left = s * 0.10f;
    const float right = s * 0.90f;
    const float top = s * 0.22f;
    const float bot = s * 0.84f;

    auto tabBr = Solid(ctx, 0.25f, 0.62f, 0.94f, 1.0f);
    ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(left, s * 0.18f, s * 0.46f, s * 0.36f),
                                                s * 0.06f, s * 0.06f),
                              tabBr.get());

    auto frontGrad = LinGrad(ctx, 0.0f, top + s * 0.08f, 0.0f, bot,
                             D2D1::ColorF(0.45f, 0.80f, 1.0f, 1.0f),
                             D2D1::ColorF(0.20f, 0.58f, 0.94f, 1.0f));
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(left, top + s * 0.08f, right, bot), s * 0.08f, s * 0.08f);
    ctx->FillRoundedRectangle(rr, frontGrad.get());

    if (downloads) {
        auto st = RoundStroke(factory);
        auto arrow = Solid(ctx, 0.08f, 0.32f, 0.62f, 0.72f);
        const float cx = s * 0.5f;
        const float sw = std::max(2.0f, s * 0.045f);
        ctx->DrawLine({cx, s * 0.44f}, {cx, s * 0.66f}, arrow.get(), sw, st.get());
        ctx->DrawLine({cx - s * 0.10f, s * 0.57f}, {cx, s * 0.67f}, arrow.get(), sw, st.get());
        ctx->DrawLine({cx + s * 0.10f, s * 0.57f}, {cx, s * 0.67f}, arrow.get(), sw, st.get());
    }
}

void DrawGenericBadge(ID2D1DeviceContext* ctx, ID2D1Factory* factory, MacIconKind kind, float s) {
    const float pad = s * 0.08f;
    D2D1_COLOR_F cTop = D2D1::ColorF(0.26f, 0.62f, 0.98f, 1.0f);
    D2D1_COLOR_F cBot = D2D1::ColorF(0.11f, 0.40f, 0.88f, 1.0f);

    if (kind == MacIconKind::ActivityMonitor) {
        cTop = D2D1::ColorF(0.18f, 0.20f, 0.24f, 1.0f);
        cBot = D2D1::ColorF(0.08f, 0.09f, 0.12f, 1.0f);
    } else if (kind == MacIconKind::Photos || kind == MacIconKind::Paint) {
        cTop = D2D1::ColorF(0.99f, 0.99f, 1.0f, 1.0f);
        cBot = D2D1::ColorF(0.91f, 0.93f, 0.97f, 1.0f);
    } else if (kind == MacIconKind::Clock || kind == MacIconKind::Camera) {
        cTop = D2D1::ColorF(0.24f, 0.26f, 0.30f, 1.0f);
        cBot = D2D1::ColorF(0.11f, 0.12f, 0.15f, 1.0f);
    } else if (kind == MacIconKind::Screenshot) {
        cTop = D2D1::ColorF(0.35f, 0.38f, 0.44f, 1.0f);
        cBot = D2D1::ColorF(0.20f, 0.22f, 0.27f, 1.0f);
    }

    auto bg = LinGrad(ctx, 0.0f, pad, 0.0f, s - pad, cTop, cBot);
    DrawSquircleBase(ctx, s, bg.get(), true);

    auto st = RoundStroke(factory);
    const float cx = s * 0.5f;
    const float cy = s * 0.5f;

    switch (kind) {
        case MacIconKind::ActivityMonitor: {
            auto pulse = Solid(ctx, 0.25f, 0.92f, 0.45f, 1.0f);
            const float sw = std::max(1.8f, s * 0.032f);
            ctx->DrawLine({s * 0.18f, cy}, {s * 0.34f, cy}, pulse.get(), sw, st.get());
            ctx->DrawLine({s * 0.34f, cy}, {s * 0.43f, s * 0.30f}, pulse.get(), sw, st.get());
            ctx->DrawLine({s * 0.43f, s * 0.30f}, {s * 0.54f, s * 0.70f}, pulse.get(), sw, st.get());
            ctx->DrawLine({s * 0.54f, s * 0.70f}, {s * 0.63f, cy}, pulse.get(), sw, st.get());
            ctx->DrawLine({s * 0.63f, cy}, {s * 0.82f, cy}, pulse.get(), sw, st.get());
            break;
        }
        case MacIconKind::Photos: {
            const D2D1_COLOR_F petals[6] = {
                D2D1::ColorF(1.0f, 0.35f, 0.32f, 0.85f), D2D1::ColorF(1.0f, 0.70f, 0.18f, 0.85f),
                D2D1::ColorF(0.32f, 0.84f, 0.44f, 0.85f), D2D1::ColorF(0.20f, 0.72f, 0.98f, 0.85f),
                D2D1::ColorF(0.58f, 0.42f, 0.98f, 0.85f), D2D1::ColorF(1.0f, 0.40f, 0.72f, 0.85f),
            };
            D2D1_MATRIX_3X2_F oldXf{};
            ctx->GetTransform(&oldXf);
            for (int i = 0; i < 6; ++i) {
                ctx->SetTransform(D2D1::Matrix3x2F::Rotation(static_cast<float>(i) * 60.0f, {cx, cy}) * oldXf);
                auto pbr = Solid(ctx, petals[i].r, petals[i].g, petals[i].b, petals[i].a);
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(cx - s * 0.08f, cy - s * 0.30f, cx + s * 0.08f, cy - s * 0.04f),
                                      s * 0.08f, s * 0.08f),
                    pbr.get());
            }
            ctx->SetTransform(oldXf);
            break;
        }
        case MacIconKind::AppStore: {
            auto w = Solid(ctx, 1.0f, 1.0f, 1.0f, 0.96f);
            const float sw = std::max(2.2f, s * 0.048f);
            ctx->DrawLine({cx, s * 0.25f}, {s * 0.30f, s * 0.72f}, w.get(), sw, st.get());
            ctx->DrawLine({cx, s * 0.25f}, {s * 0.70f, s * 0.72f}, w.get(), sw, st.get());
            ctx->DrawLine({s * 0.25f, s * 0.60f}, {s * 0.75f, s * 0.60f}, w.get(), sw, st.get());
            break;
        }
        case MacIconKind::Mail: {
            auto env = Solid(ctx, 1.0f, 1.0f, 1.0f, 0.96f);
            ctx->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.20f, s * 0.30f, s * 0.80f, s * 0.70f), s * 0.05f, s * 0.05f),
                env.get());
            auto flap = Solid(ctx, 0.16f, 0.48f, 0.90f, 0.90f);
            ctx->DrawLine({s * 0.22f, s * 0.32f}, {cx, s * 0.54f}, flap.get(), std::max(1.6f, s * 0.025f), st.get());
            ctx->DrawLine({s * 0.78f, s * 0.32f}, {cx, s * 0.54f}, flap.get(), std::max(1.6f, s * 0.025f), st.get());
            break;
        }
        case MacIconKind::Clock: {
            auto face = Solid(ctx, 0.98f, 0.98f, 1.0f, 0.96f);
            ctx->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.31f, s * 0.31f), face.get());
            auto hand = Solid(ctx, 0.12f, 0.13f, 0.16f, 1.0f);
            ctx->DrawLine({cx, cy}, {cx, cy - s * 0.19f}, hand.get(), std::max(1.8f, s * 0.03f), st.get());
            ctx->DrawLine({cx, cy}, {cx + s * 0.14f, cy + s * 0.08f}, hand.get(), std::max(1.8f, s * 0.03f), st.get());
            break;
        }
        case MacIconKind::Camera: {
            auto ring = Solid(ctx, 0.78f, 0.82f, 0.88f, 0.95f);
            auto lens = Solid(ctx, 0.10f, 0.38f, 0.72f, 1.0f);
            ctx->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.24f, s * 0.24f), ring.get());
            ctx->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.16f, s * 0.16f), lens.get());
            break;
        }
        case MacIconKind::Paint: {
            auto c1 = Solid(ctx, 0.98f, 0.36f, 0.34f, 0.92f);
            auto c2 = Solid(ctx, 0.22f, 0.68f, 0.98f, 0.92f);
            auto c3 = Solid(ctx, 1.0f, 0.76f, 0.16f, 0.92f);
            ctx->FillEllipse(D2D1::Ellipse({s * 0.38f, s * 0.42f}, s * 0.12f, s * 0.12f), c1.get());
            ctx->FillEllipse(D2D1::Ellipse({s * 0.62f, s * 0.42f}, s * 0.12f, s * 0.12f), c2.get());
            ctx->FillEllipse(D2D1::Ellipse({s * 0.50f, s * 0.62f}, s * 0.12f, s * 0.12f), c3.get());
            break;
        }
        case MacIconKind::Screenshot: {
            auto w = Solid(ctx, 0.96f, 0.97f, 1.0f, 0.94f);
            ctx->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.25f, s * 0.28f, s * 0.75f, s * 0.72f), s * 0.04f, s * 0.04f),
                w.get(), std::max(1.8f, s * 0.03f));
            break;
        }
        default:
            break;
    }
}

}  // namespace

MacIconKind IdentifyMacIcon(const std::wstring& pathOrKey, const std::wstring& name, DockItemKind kind,
                            bool recycleFull) {
    if (kind == DockItemKind::Launchpad) return MacIconKind::Launchpad;
    if (kind == DockItemKind::Settings) return MacIconKind::Settings;
    if (kind == DockItemKind::RecycleBin) return recycleFull ? MacIconKind::TrashFull : MacIconKind::TrashEmpty;

    const std::wstring t = NormalizeKey(pathOrKey);
    const std::wstring n = NormalizeKey(name);
    const std::wstring fn = FileNameLower(t);

    if (t.find(L"recyclebinfolder") != std::wstring::npos) {
        return recycleFull ? MacIconKind::TrashFull : MacIconKind::TrashEmpty;
    }
    if (fn == L"explorer.exe" || ContainsAny(t, {L"\\explorer.exe", L"microsoft.windows.explorer"}) ||
        n == L"文件资源管理器" || n == L"资源管理器") {
        return MacIconKind::Finder;
    }
    if (fn == L"msedge.exe" || ContainsAny(t, {L"\\msedge.exe", L"microsoft.microsoftedge"}) ||
        n == L"microsoft edge") {
        return MacIconKind::Safari;
    }
    if (fn == L"notepad.exe" || ContainsAny(t, {L"\\notepad.exe", L"windowsnotepad"}) || n == L"记事本") {
        return MacIconKind::Notes;
    }
    if (fn == L"wt.exe" || fn == L"cmd.exe" || fn == L"powershell.exe" || fn == L"pwsh.exe" ||
        fn == L"windowsterminal.exe" ||
        ContainsAny(t, {L"\\wt.exe", L"windowsterminal", L"\\powershell.exe", L"\\pwsh.exe", L"\\cmd.exe"}) ||
        n == L"终端" || n == L"windows 终端" || n == L"命令提示符") {
        return MacIconKind::Terminal;
    }
    if (fn == L"calc.exe" || fn == L"calculatorapp.exe" ||
        ContainsAny(t, {L"\\calc.exe", L"windowscalculator", L"calculatorapp"}) || n == L"计算器") {
        return MacIconKind::Calculator;
    }
    if (t.rfind(L"ms-settings:", 0) == 0 || fn == L"systemsettings.exe" || fn == L"control.exe" ||
        ContainsAny(t, {L"immersivecontrolpanel", L"systemsettings.exe", L"\\control.exe"}) ||
        n == L"设置" || n == L"控制面板") {
        return MacIconKind::Settings;
    }
    if (fn == L"taskmgr.exe" || ContainsAny(t, {L"\\taskmgr.exe", L"\\resmon.exe"}) || n == L"任务管理器") {
        return MacIconKind::ActivityMonitor;
    }
    if (fn == L"mspaint.exe" || ContainsAny(t, {L"\\mspaint.exe", L"microsoft.paint"}) || n == L"画图") {
        return MacIconKind::Paint;
    }
    if (ContainsAny(t, {L"microsoft.windows.photos", L"microsoft.photos"}) || n == L"照片") {
        return MacIconKind::Photos;
    }
    if (ContainsAny(t, {L"microsoft.windowsstore", L"winstore.app"}) || n == L"microsoft store") {
        return MacIconKind::AppStore;
    }
    if (ContainsAny(t, {L"windowscommunicationsapps", L"outlookforwindows"}) || n == L"邮件") {
        return MacIconKind::Mail;
    }
    if (ContainsAny(t, {L"microsoft.windowscamera"}) || n == L"相机") {
        return MacIconKind::Camera;
    }
    if (ContainsAny(t, {L"screenclippinghost", L"snippingtool", L"screensketch"}) || n == L"截图工具") {
        return MacIconKind::Screenshot;
    }
    if (ContainsAny(t, {L"windowsalarms"}) || n == L"时钟") {
        return MacIconKind::Clock;
    }

    if (t.size() >= 3 && t[1] == L':') {
        const DWORD attr = GetFileAttributesW(pathOrKey.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            return ContainsAny(t, {L"\\downloads"}) ? MacIconKind::DownloadsFolder : MacIconKind::Folder;
        }
    }
    return MacIconKind::None;
}

void DrawMacIcon(ID2D1DeviceContext* ctx, MacIconKind kind, float sizePx) {
    if (!ctx || kind == MacIconKind::None) return;
    winrt::com_ptr<ID2D1Factory> factory;
    ctx->GetFactory(factory.put());
    if (!factory) return;

    switch (kind) {
        case MacIconKind::Launchpad: DrawLaunchpadIcon(ctx, sizePx); break;
        case MacIconKind::Finder: DrawFinderIcon(ctx, factory.get(), sizePx); break;
        case MacIconKind::Safari: DrawSafariIcon(ctx, factory.get(), sizePx); break;
        case MacIconKind::Notes: DrawNotesIcon(ctx, factory.get(), sizePx); break;
        case MacIconKind::Terminal: DrawTerminalIcon(ctx, factory.get(), sizePx); break;
        case MacIconKind::Calculator: DrawCalculatorIcon(ctx, sizePx); break;
        case MacIconKind::Settings: DrawSettingsIcon(ctx, sizePx); break;
        case MacIconKind::TrashEmpty: DrawTrashIcon(ctx, factory.get(), sizePx, false); break;
        case MacIconKind::TrashFull: DrawTrashIcon(ctx, factory.get(), sizePx, true); break;
        case MacIconKind::Folder: DrawFolderIcon(ctx, factory.get(), sizePx, false); break;
        case MacIconKind::DownloadsFolder: DrawFolderIcon(ctx, factory.get(), sizePx, true); break;
        default: DrawGenericBadge(ctx, factory.get(), kind, sizePx); break;
    }
}

void DrawFramedWindowsIcon(ID2D1DeviceContext* ctx, ID2D1Bitmap1* srcBitmap, float sizePx) {
    if (!ctx || !srcBitmap) return;
    auto tileBg = LinGrad(ctx, 0.0f, sizePx * 0.08f, 0.0f, sizePx * 0.92f,
                          D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.92f),
                          D2D1::ColorF(0.86f, 0.89f, 0.94f, 0.92f));
    DrawSquircleBase(ctx, sizePx, tileBg.get(), true);

    const float pad = sizePx * 0.18f;
    const D2D1_RECT_F dest = D2D1::RectF(pad, pad, sizePx - pad, sizePx - pad);
    ctx->DrawBitmap(srcBitmap, dest, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
}

}  // namespace litedock
