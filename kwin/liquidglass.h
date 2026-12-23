/*
    SPDX-FileCopyrightText: 2010 Fredrik Höglund <fredrik@kde.org>
    SPDX-FileCopyrightText: 2018 Alex Nemeth <alex.nemeth329@gmail.com>
    SPDX-FileCopyrightText: 2026 Ryosuke Watanabe (lens and light, from Liquid Glass for GNOME Shell, MIT)

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "effect/effect.h"
#include "opengl/glutils.h"
#include "scene/borderradius.h"
#include "scene/item.h"

#include <QList>
#include <QMatrix4x4>
#include <QVector2D>
#include <QVector3D>

#include <array>
#include <unordered_map>

namespace KWin
{

class BackgroundEffectItem;

/// Width of the lens along the edge, in logical pixels.
inline constexpr float s_lensBand = 22.0;
/// Has to be PROFILE_STEPS in glass.frag.
inline constexpr int s_lensSteps = 32;
inline constexpr float s_rimWidth = 2.3;
inline constexpr float s_shadowIntensity = 0.65;
/// From the top left.
inline const QVector3D s_lightDir = QVector3D(-0.643, -0.766, 0.38).normalized();

/// The outline that the lens and the light follow, relative to the window.
struct GlassShape
{
    RectF box;
    BorderRadius radius;
    /// Blur only.
    bool flat = true;
};

struct GlassRenderData
{
    /// Temporary render targets needed for the Dual Kawase algorithm, the first texture
    /// contains not blurred background behind the window, it's cached.
    std::vector<std::unique_ptr<GLTexture>> textures;
    std::vector<std::unique_ptr<GLFramebuffer>> framebuffers;
};

struct GlassWindow
{
    /// The region that should be blurred behind the window
    std::optional<RegionF> content;

    /// The region that should be blurred behind the frame
    std::optional<RegionF> frame;

    /// The rounded box in those regions, found again only when they change.
    GlassShape shape;

    /**
     * The render data per render view, as they can have different
     *  color spaces and even different windows on them
     */
    std::unordered_map<RenderView *, GlassRenderData> render;

    std::unique_ptr<BackgroundEffectItem> blurItem;
};

class LiquidGlassEffect : public KWin::Effect
{
    Q_OBJECT

public:
    LiquidGlassEffect();
    ~LiquidGlassEffect() override;

    static bool supported();

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(ScreenPrePaintData &data) override;
    bool drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data) override;

    bool provides(Feature feature) override;
    bool isActive() const override;

    int requestedEffectChainPosition() const override
    {
        return 20;
    }

    bool eventFilter(QObject *watched, QEvent *event) override;

    bool blocksDirectScanout() const override;

public Q_SLOTS:
    void slotWindowAdded(KWin::EffectWindow *w);
    void slotWindowDeleted(KWin::EffectWindow *w);
    void slotViewRemoved(KWin::RenderView *view);
#if KWIN_BUILD_X11
    void slotPropertyNotify(KWin::EffectWindow *w, long atom);
#endif
    void setupDecorationConnections(EffectWindow *w);

private:
    void initBlurStrengthValues();
    RegionF blurRegion(EffectWindow *w) const;
    RegionF decorationBlurRegion(const EffectWindow *w) const;
    bool decorationSupportsBlurBehind(const EffectWindow *w) const;
    bool shouldBlur(const EffectWindow *w, int mask, const WindowPaintData &data) const;
    void updateBlurRegion(EffectWindow *w);
    void blur(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data);
    static std::array<QVector2D, s_lensSteps + 1> lensProfile(float strength);
    static GlassShape shapeOf(const RegionF &region);
    GlassShape glassShape(const EffectWindow *w, const GlassWindow &window) const;

private:
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int colorMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
        int opacityLocation;
        int boxLocation;
        int cornerRadiusLocation;
        int clipToBoxLocation;
        int bandLocation;
        int displacementLocation;
        int pixelToUvLocation;
        int profileLocation;
        int lightDirLocation;
        int rimWidthLocation;
        int rimIntensityLocation;
        int shadowIntensityLocation;
    } m_glassPass;

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
    } m_downsamplePass;

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
    } m_upsamplePass;

    bool m_valid = false;
#if KWIN_BUILD_X11
    long net_wm_blur_region = 0;
#endif
    RenderView *m_currentView = nullptr;

    QMatrix4x4 m_colorMatrix;
    size_t m_iterationCount; // number of times the texture will be downsized to half size
    int m_offset;
    int m_expandSize;
    float m_rimIntensity;
    std::array<QVector2D, s_lensSteps + 1> m_lens;

    struct OffsetStruct
    {
        float minOffset;
        float maxOffset;
        int expandSize;
    };

    QList<OffsetStruct> blurOffsets;

    struct BlurValuesStruct
    {
        int iteration;
        float offset;
    };

    QList<BlurValuesStruct> blurStrengthValues;

    QMap<EffectWindow *, QMetaObject::Connection> windowBlurChangedConnections;
    std::unordered_map<EffectWindow *, GlassWindow> m_windows;
};

inline bool LiquidGlassEffect::provides(Effect::Feature feature)
{
    if (feature == Blur) {
        return true;
    }
    return KWin::Effect::provides(feature);
}

} // namespace KWin
