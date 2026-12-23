/*
    SPDX-FileCopyrightText: 2010 Fredrik Höglund <fredrik@kde.org>
    SPDX-FileCopyrightText: 2011 Philipp Knechtges <philipp-dev@knechtges.com>
    SPDX-FileCopyrightText: 2018 Alex Nemeth <alex.nemeth329@gmail.com>
    SPDX-FileCopyrightText: 2026 Ryosuke Watanabe (lens and light, from Liquid Glass for GNOME Shell, MIT)

    This is KWin's blur effect with a glass lens in its last pass.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "liquidglass.h"
// KConfigSkeleton
#include "liquidglassconfig.h"

#include "core/output.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "opengl/glplatform.h"
#include "scene/backgroundeffectitem.h"
#include "scene/borderradius.h"
#include "scene/decorationitem.h"
#include "scene/scene.h"
#include "scene/surfaceitem.h"
#include "scene/windowitem.h"
#include "wayland/backgroundeffect_v1.h"
#include "wayland/display.h"
#include "wayland/surface.h"
#include "wayland_server.h"
#include "window.h"

#if KWIN_BUILD_X11
#include "utils/xcbutils.h"
#include "x11window.h"
#endif

#include <QMatrix4x4>
#include <QWindow>
#include <algorithm>
#include <cmath>

#include <KConfigGroup>
#include <KSharedConfig>

#include <KDecoration3/Decoration>

Q_LOGGING_CATEGORY(LIQUIDGLASS, "kwin_effect_liquidglass", QtWarningMsg)

namespace KWin
{

static const QByteArray s_blurAtomName = QByteArrayLiteral("_KDE_NET_WM_BLUR_BEHIND_REGION");

static QMatrix4x4 colorTransformMatrix(qreal saturation, qreal contrast)
{
    QMatrix4x4 saturationMatrix;
    QMatrix4x4 contrastMatrix;

    if (!qFuzzyCompare(saturation, 1.0)) {
        const qreal rval = (1.0 - saturation) * 0.2126;
        const qreal gval = (1.0 - saturation) * 0.7152;
        const qreal bval = (1.0 - saturation) * 0.0722;

        saturationMatrix = QMatrix4x4(rval + saturation, rval, rval, 0.0,
                                      gval, gval + saturation, gval, 0.0,
                                      bval, bval, bval + saturation, 0.0,
                                      0.0, 0.0, 0.0, 1.0);
    }

    if (!qFuzzyCompare(contrast, 1.0)) {
        const float transl = (1.0 - contrast) / 2.0;

        contrastMatrix = QMatrix4x4(contrast, 0.0, 0.0, 0.0,
                                    0.0, contrast, 0.0, 0.0,
                                    0.0, 0.0, contrast, 0.0,
                                    transl, transl, transl, 1.0);
    }

    return contrastMatrix * saturationMatrix;
}

LiquidGlassEffect::LiquidGlassEffect()
{
    LiquidGlassConfig::instance(effects->config());

    m_glassPass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                           QStringLiteral(":/effects/liquidglass/shaders/glass.vert"),
                                                                           QStringLiteral(":/effects/liquidglass/shaders/glass.frag"));
    if (!m_glassPass.shader) {
        qCWarning(LIQUIDGLASS) << "Failed to load glass pass shader";
        return;
    } else {
        m_glassPass.mvpMatrixLocation = m_glassPass.shader->uniformLocation("modelViewProjectionMatrix");
        m_glassPass.colorMatrixLocation = m_glassPass.shader->uniformLocation("colorMatrix");
        m_glassPass.offsetLocation = m_glassPass.shader->uniformLocation("offset");
        m_glassPass.halfpixelLocation = m_glassPass.shader->uniformLocation("halfpixel");
        m_glassPass.opacityLocation = m_glassPass.shader->uniformLocation("opacity");
        m_glassPass.boxLocation = m_glassPass.shader->uniformLocation("box");
        m_glassPass.cornerRadiusLocation = m_glassPass.shader->uniformLocation("cornerRadius");
        m_glassPass.clipToBoxLocation = m_glassPass.shader->uniformLocation("clipToBox");
        m_glassPass.bandLocation = m_glassPass.shader->uniformLocation("band");
        m_glassPass.displacementLocation = m_glassPass.shader->uniformLocation("displacement");
        m_glassPass.pixelToUvLocation = m_glassPass.shader->uniformLocation("pixelToUv");
        m_glassPass.profileLocation = m_glassPass.shader->uniformLocation("profile");
        m_glassPass.lightDirLocation = m_glassPass.shader->uniformLocation("lightDir");
        m_glassPass.rimWidthLocation = m_glassPass.shader->uniformLocation("rimWidth");
        m_glassPass.rimIntensityLocation = m_glassPass.shader->uniformLocation("rimIntensity");
        m_glassPass.shadowIntensityLocation = m_glassPass.shader->uniformLocation("shadowIntensity");
    }

    m_downsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                                QStringLiteral(":/effects/liquidglass/shaders/vertex.vert"),
                                                                                QStringLiteral(":/effects/liquidglass/shaders/downsample.frag"));
    if (!m_downsamplePass.shader) {
        qCWarning(LIQUIDGLASS) << "Failed to load downsampling pass shader";
        return;
    } else {
        m_downsamplePass.mvpMatrixLocation = m_downsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_downsamplePass.offsetLocation = m_downsamplePass.shader->uniformLocation("offset");
        m_downsamplePass.halfpixelLocation = m_downsamplePass.shader->uniformLocation("halfpixel");
    }

    m_upsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                              QStringLiteral(":/effects/liquidglass/shaders/vertex.vert"),
                                                                              QStringLiteral(":/effects/liquidglass/shaders/upsample.frag"));
    if (!m_upsamplePass.shader) {
        qCWarning(LIQUIDGLASS) << "Failed to load upsampling pass shader";
        return;
    } else {
        m_upsamplePass.mvpMatrixLocation = m_upsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_upsamplePass.offsetLocation = m_upsamplePass.shader->uniformLocation("offset");
        m_upsamplePass.halfpixelLocation = m_upsamplePass.shader->uniformLocation("halfpixel");
    }

    initBlurStrengthValues();
    reconfigure(ReconfigureAll);

#if KWIN_BUILD_X11
    if (effects->xcbConnection()) {
        net_wm_blur_region = effects->announceSupportProperty(s_blurAtomName, this);
    }
#endif

    waylandServer()->backgroundEffectManager()->addBlurCapability();

    connect(effects, &EffectsHandler::windowAdded, this, &LiquidGlassEffect::slotWindowAdded);
    connect(effects, &EffectsHandler::windowDeleted, this, &LiquidGlassEffect::slotWindowDeleted);
    connect(effects, &EffectsHandler::viewRemoved, this, &LiquidGlassEffect::slotViewRemoved);
#if KWIN_BUILD_X11
    connect(effects, &EffectsHandler::propertyNotify, this, &LiquidGlassEffect::slotPropertyNotify);
    connect(effects, &EffectsHandler::xcbConnectionChanged, this, [this]() {
        net_wm_blur_region = effects->announceSupportProperty(s_blurAtomName, this);
    });
#endif

    // Fetch the blur regions for all windows
    const auto stackingOrder = effects->stackingOrder();
    for (EffectWindow *window : stackingOrder) {
        slotWindowAdded(window);
    }

    m_valid = true;
}

LiquidGlassEffect::~LiquidGlassEffect()
{
    waylandServer()->backgroundEffectManager()->removeBlurCapability();
}

// The lens, from the edge inwards: the slope of the surface and how far it moves the picture, in
// logical pixels. It depends on the distance to the edge alone, so it is worked out once here and
// not for every pixel of every frame. The numbers are the defaults of Liquid Glass for GNOME Shell.
std::array<QVector2D, s_lensSteps + 1> LiquidGlassEffect::lensProfile(float strength)
{
    constexpr float height = 88.0;
    constexpr float roundness = 3.6;
    constexpr float refractiveIndex = 2.4;
    constexpr float displacement = 10.5;
    constexpr float falloff = 2.4;
    constexpr float step = 0.8;

    // A superellipse dome that fades out over a pixel on both sides of the edge.
    const auto surface = [](float depth) {
        const float inward = 1.0f - std::clamp(depth / s_lensBand, 0.0f, 1.0f);
        const float dome = height * std::pow(1.0f - std::pow(inward, roundness), 1.0f / roundness);
        const float fade = std::clamp((depth + 1.0f) / 2.0f, 0.0f, 1.0f);
        return dome * fade * fade * (3.0f - 2.0f * fade);
    };

    std::array<QVector2D, s_lensSteps + 1> profile;
    for (int i = 0; i <= s_lensSteps; ++i) {
        const float t = float(i) / s_lensSteps;
        const float depth = t * s_lensBand;
        const float slope = std::max(0.0f, (surface(depth + step) - surface(depth - step)) / (2.0f * step));

        // Snell's law for a ray that goes straight into the screen.
        const float incoming = std::atan(slope);
        const float bend = incoming - std::asin(std::sin(incoming) / refractiveIndex);
        const float moved = std::tan(bend) * displacement * std::pow(1.0f - t, falloff);
        profile[i] = QVector2D(slope, moved * strength);
    }
    return profile;
}

// Panels and popups give a region, not a radius. This finds the rounded box in it.
GlassShape LiquidGlassEffect::shapeOf(const RegionF &region)
{
    GlassShape shape;
    const RectF bounds = region.boundingRect();
    shape.box = bounds;
    if (bounds.isEmpty()) {
        return shape;
    }

    // What each corner lacks: left and right, top and bottom. The region is a list of rows.
    qreal area = 0;
    qreal missing[2][2] = {};
    const auto rects = region.rects();
    for (auto rect = rects.begin(); rect != rects.end();) {
        const qreal top = rect->top();
        const qreal height = rect->height();
        qreal left = rect->left();
        qreal right = rect->right();
        for (; rect != rects.end() && rect->top() == top; ++rect) {
            area += rect->width() * rect->height();
            left = std::min(left, rect->left());
            right = std::max(right, rect->right());
        }
        const int half = top + height / 2.0 > bounds.center().y() ? 1 : 0;
        missing[half][0] += (left - bounds.left()) * height;
        missing[half][1] += (bounds.right() - right) * height;
    }

    const qreal most = std::min(bounds.width(), bounds.height()) / 2.0;
    const auto radius = [most](qreal missing) {
        return std::min(std::sqrt(missing / (1.0 - M_PI / 4.0)), most);
    };
    const qreal radii[4] = {radius(missing[0][0]), radius(missing[0][1]), radius(missing[1][1]), radius(missing[1][0])};
    shape.radius = BorderRadius(radii[0], radii[1], radii[2], radii[3]);

    // Two separate pieces, or a frame round something solid, are not one piece of glass.
    qreal expected = bounds.width() * bounds.height();
    for (const qreal r : radii) {
        expected -= (1.0 - M_PI / 4.0) * r * r;
    }
    shape.flat = area < expected * 0.95;
    return shape;
}

// The glass of a window, relative to the window.
GlassShape LiquidGlassEffect::glassShape(const EffectWindow *w, const GlassWindow &window) const
{
    GlassShape shape = window.shape;
    const RectF frame = w->frameGeometry();
    if (const BorderRadius radius = w->window()->borderRadius(); !radius.isNull() || w->decoration()) {
        shape = GlassShape{
            .box = RectF(0, 0, frame.width(), frame.height()),
            .radius = radius,
            .flat = false,
        };
    }
    if (shape.flat || !w->screen()) {
        return shape;
    }

    // Glass that touches the side of the screen goes on behind it: no lens or light there.
    const RectF screen = w->screen()->geometryF();
    const RectF box = shape.box.translated(frame.topLeft());
    const bool left = box.left() <= screen.left();
    const bool top = box.top() <= screen.top();
    const bool right = box.right() >= screen.right();
    const bool bottom = box.bottom() >= screen.bottom();
    if (left && top && right && bottom) {
        shape.flat = true;
    } else if (left || top || right || bottom) {
        constexpr qreal beyond = 4 * s_lensBand;
        shape.box.adjust(left ? -beyond : 0, top ? -beyond : 0, right ? beyond : 0, bottom ? beyond : 0);
        shape.radius = BorderRadius(left || top ? 0 : shape.radius.topLeft(),
                                    right || top ? 0 : shape.radius.topRight(),
                                    right || bottom ? 0 : shape.radius.bottomRight(),
                                    left || bottom ? 0 : shape.radius.bottomLeft());
    }
    return shape;
}

void LiquidGlassEffect::initBlurStrengthValues()
{
    // This function creates an array of blur strength values that are evenly distributed

    // The range of the slider on the blur settings UI
    int numOfBlurSteps = 15;
    int remainingSteps = numOfBlurSteps;

    /*
     * Explanation for these numbers:
     *
     * The texture blur amount depends on the downsampling iterations and the offset value.
     * By changing the offset we can alter the blur amount without relying on further downsampling.
     * But there is a minimum and maximum value of offset per downsample iteration before we
     * get artifacts.
     *
     * The minOffset variable is the minimum offset value for an iteration before we
     * get blocky artifacts because of the downsampling.
     *
     * The maxOffset value is the maximum offset value for an iteration before we
     * get diagonal line artifacts because of the nature of the dual kawase blur algorithm.
     *
     * The expandSize value is the minimum value for an iteration before we reach the end
     * of a texture in the shader and sample outside of the area that was copied into the
     * texture from the screen.
     */

    // {minOffset, maxOffset, expandSize}
    blurOffsets.append({1.0, 2.0, 10}); // Down sample size / 2
    blurOffsets.append({2.0, 3.0, 20}); // Down sample size / 4
    blurOffsets.append({2.0, 5.0, 50}); // Down sample size / 8
    blurOffsets.append({3.0, 8.0, 150}); // Down sample size / 16
    // blurOffsets.append({5.0, 10.0, 400}); // Down sample size / 32
    // blurOffsets.append({7.0, ?.0});       // Down sample size / 64

    float offsetSum = 0;

    for (int i = 0; i < blurOffsets.size(); i++) {
        offsetSum += blurOffsets[i].maxOffset - blurOffsets[i].minOffset;
    }

    for (int i = 0; i < blurOffsets.size(); i++) {
        int iterationNumber = std::ceil((blurOffsets[i].maxOffset - blurOffsets[i].minOffset) / offsetSum * numOfBlurSteps);
        remainingSteps -= iterationNumber;

        if (remainingSteps < 0) {
            iterationNumber += remainingSteps;
        }

        float offsetDifference = blurOffsets[i].maxOffset - blurOffsets[i].minOffset;

        for (int j = 1; j <= iterationNumber; j++) {
            // {iteration, offset}
            blurStrengthValues.append({i + 1, blurOffsets[i].minOffset + (offsetDifference / iterationNumber) * j});
        }
    }
}

void LiquidGlassEffect::reconfigure(ReconfigureFlags)
{
    LiquidGlassConfig::self()->read();

    const int blurStrength = std::clamp(LiquidGlassConfig::blurStrength(), 1, int(blurStrengthValues.size())) - 1;
    m_iterationCount = blurStrengthValues[blurStrength].iteration;
    m_offset = blurStrengthValues[blurStrength].offset;
    m_colorMatrix = colorTransformMatrix(LiquidGlassConfig::saturation() / 100.0, 1.0);
    m_rimIntensity = LiquidGlassConfig::rimLight() / 100.0;
    m_lens = lensProfile(LiquidGlassConfig::refraction() / 100.0);

    // What is behind the lens shows up elsewhere, so a change there repaints that much further.
    float reach = 0;
    for (const QVector2D &step : m_lens) {
        reach = std::max(reach, step.y());
    }
    m_expandSize = blurOffsets[m_iterationCount - 1].expandSize + std::ceil(reach);
    for (auto &[window, data] : m_windows) {
        data.blurItem->setPixelsToExpandRepaintsBelowOpaqueRegions(m_expandSize);
    }

    // Update all windows for the blur to take effect
    effects->addRepaintFull();
}

void LiquidGlassEffect::updateBlurRegion(EffectWindow *w)
{
    std::optional<RegionF> content;
    std::optional<RegionF> frame;

#if KWIN_BUILD_X11
    if (net_wm_blur_region != XCB_ATOM_NONE) {
        if (const auto x11Window = qobject_cast<X11Window *>(w->window())) {
            Xcb::Property wmBlurRegionProperty(false, x11Window->window(), net_wm_blur_region, XCB_ATOM_CARDINAL, 0, 32768);
            if (const auto cardinals = wmBlurRegionProperty.array<uint32_t>()) {
                if (cardinals->size() == 0 || cardinals->size() == 1) {
                    // It means blur background behind whole window.
                    content = RegionF();
                } else if (cardinals->size() % 4 == 0) {
                    RegionF region;
                    for (uint i = 0; i < cardinals->size();) {
                        const int x = (*cardinals)[i++];
                        const int y = (*cardinals)[i++];
                        const int w = (*cardinals)[i++];
                        const int h = (*cardinals)[i++];
                        region += Xcb::fromXNative(Rect(x, y, w, h));
                    }
                    content = region;
                }
            }
        }
    }
#endif

    if (SurfaceInterface *surface = w->surface()) {
        if (!surface->blurRegion().isEmpty()) {
            content = surface->blurRegion();
        }
    }

    if (auto internal = w->internalWindow()) {
        const auto property = internal->property("kwin_blur");
        if (property.isValid()) {
            content = property.value<RegionF>();
        }
    }

    if (w->decorationHasAlpha() && decorationSupportsBlurBehind(w)) {
        frame = decorationBlurRegion(w);
    }

    if (content.has_value() || frame.has_value()) {
        GlassWindow &data = m_windows[w];
        data.content = content;
        data.frame = frame;
        if (!data.blurItem) {
            data.blurItem = std::make_unique<BackgroundEffectItem>(w->windowItem());
        }
        data.blurItem->setPixelsToExpandRepaintsBelowOpaqueRegions(m_expandSize);
        const RegionF region = blurRegion(w);
        data.blurItem->setEffectBoundingRect(region.boundingRect());
        data.shape = shapeOf(region);
    } else {
        if (auto it = m_windows.find(w); it != m_windows.end()) {
            effects->makeOpenGLContextCurrent();
            m_windows.erase(it);
        }
    }
}

void LiquidGlassEffect::slotWindowAdded(EffectWindow *w)
{
    SurfaceInterface *surf = w->surface();

    if (surf) {
        windowBlurChangedConnections[w] = connect(surf, &SurfaceInterface::blurChanged, this, [this, w]() {
            if (w) {
                updateBlurRegion(w);
            }
        });
    }
    if (auto internal = w->internalWindow()) {
        internal->installEventFilter(this);
    }

    setupDecorationConnections(w);
    connect(w, &EffectWindow::windowDecorationChanged, this, [this, w]() {
        setupDecorationConnections(w);
        updateBlurRegion(w);
    });

    updateBlurRegion(w);
}

void LiquidGlassEffect::slotWindowDeleted(EffectWindow *w)
{
    if (auto it = m_windows.find(w); it != m_windows.end()) {
        effects->makeOpenGLContextCurrent();
        m_windows.erase(it);
    }
    if (auto it = windowBlurChangedConnections.find(w); it != windowBlurChangedConnections.end()) {
        disconnect(*it);
        windowBlurChangedConnections.erase(it);
    }
}

void LiquidGlassEffect::slotViewRemoved(KWin::RenderView *view)
{
    for (auto &[window, data] : m_windows) {
        if (auto it = data.render.find(view); it != data.render.end()) {
            effects->makeOpenGLContextCurrent();
            data.render.erase(it);
        }
    }
}

#if KWIN_BUILD_X11
void LiquidGlassEffect::slotPropertyNotify(EffectWindow *w, long atom)
{
    if (w && atom == net_wm_blur_region && net_wm_blur_region != XCB_ATOM_NONE) {
        updateBlurRegion(w);
    }
}
#endif

void LiquidGlassEffect::setupDecorationConnections(EffectWindow *w)
{
    if (!w->decoration()) {
        return;
    }

    connect(w->decoration(), &KDecoration3::Decoration::blurRegionChanged, this, [this, w]() {
        updateBlurRegion(w);
    });
}

bool LiquidGlassEffect::eventFilter(QObject *watched, QEvent *event)
{
    auto internal = qobject_cast<QWindow *>(watched);
    if (internal && event->type() == QEvent::DynamicPropertyChange) {
        QDynamicPropertyChangeEvent *pe = static_cast<QDynamicPropertyChangeEvent *>(event);
        if (pe->propertyName() == "kwin_blur") {
            if (auto w = effects->findWindow(internal)) {
                updateBlurRegion(w);
            }
        }
    }
    return false;
}

bool LiquidGlassEffect::supported()
{
    if (!effects->isOpenGLCompositing()) {
        return false;
    }
    // For tests on a computer without a graphics card.
    if (qEnvironmentVariableIntValue("KWIN_LIQUIDGLASS_FORCE")) {
        return true;
    }

    // The same as KWin's blur effect, which is off by default on these.
    const auto context = effects->openglContext();
    if (!context || context->isSoftwareRenderer()) {
        return false;
    }
    GLPlatform *gl = context->glPlatform();
    if (gl->isIntel() && gl->chipClass() < SandyBridge) {
        return false;
    }
    if (gl->isPanfrost() && gl->chipClass() <= MaliT8XX) {
        return false;
    }
    return !gl->isLima() && !gl->isVideoCore4() && !gl->isVideoCore3D();
}

bool LiquidGlassEffect::decorationSupportsBlurBehind(const EffectWindow *w) const
{
    return w->decoration() && !w->decoration()->blurRegion().isNull();
}

RegionF LiquidGlassEffect::decorationBlurRegion(const EffectWindow *w) const
{
    if (!decorationSupportsBlurBehind(w)) {
        return RegionF();
    }

    RegionF decorationRegion = RegionF(w->decoration()->rect()) - w->contentsRect();
    //! we return only blurred regions that belong to decoration region
    return decorationRegion.intersected(RegionF(w->decoration()->blurRegion()));
}

RegionF LiquidGlassEffect::blurRegion(EffectWindow *w) const
{
    RegionF region;

    if (auto it = m_windows.find(w); it != m_windows.end()) {
        const std::optional<RegionF> &content = it->second.content;
        const std::optional<RegionF> &frame = it->second.frame;
        if (content.has_value()) {
            if (content->isEmpty()) {
                // An empty region means that the blur effect should be enabled
                // for the whole window.
                region = w->contentsRect();
            } else if (w->decoration()) {
                region = content->translated(w->contentsRect().topLeft()) & w->contentsRect();
            } else {
                region = *content & w->contentsRect();
            }
            if (frame.has_value()) {
                region += frame.value();
            }
        } else if (frame.has_value()) {
            region = frame.value();
        }
    }

    return region;
}

void LiquidGlassEffect::prePaintScreen(ScreenPrePaintData &data)
{
    m_currentView = data.view;

    effects->prePaintScreen(data);
}

bool LiquidGlassEffect::shouldBlur(const EffectWindow *w, int mask, const WindowPaintData &data) const
{
    if (effects->activeFullScreenEffect() && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    if (w->isDesktop()) {
        return false;
    }

    bool scaled = !qFuzzyCompare(data.xScale(), 1.0) && !qFuzzyCompare(data.yScale(), 1.0);
    bool translated = data.xTranslation() || data.yTranslation();

    if ((scaled || (translated || (mask & PAINT_WINDOW_TRANSFORMED))) && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    return true;
}

bool LiquidGlassEffect::drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data)
{
    blur(renderTarget, viewport, w, mask, deviceRegion, data);

    // Draw the window over the blurred area
    return effects->drawWindow(renderTarget, viewport, w, mask, deviceRegion, data);
}

void LiquidGlassEffect::blur(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }

    GlassWindow &blurInfo = it->second;
    GlassRenderData &renderInfo = blurInfo.render[m_currentView];
    if (!shouldBlur(w, mask, data)) {
        return;
    }

    // Compute the effective blur shape. Note that if the window is transformed, so will be the blur shape.
    RegionF blurShape = blurRegion(w);
    if (data.xScale() != 1 || data.yScale() != 1) {
        blurShape.scale(data.xScale(), data.yScale());
    }
    if (data.xTranslation() || data.yTranslation()) {
        blurShape.translate(data.xTranslation(), data.yTranslation());
    }

    blurShape.translate(w->pos());

    const Rect backgroundRect = blurShape.boundingRect().rounded();
    const Rect scaledBackgroundRect = backgroundRect.scaled(viewport.scale()).rounded();
    const Rect deviceBackgroundRect = viewport.mapToDeviceCoordinates(backgroundRect).rounded();
    const auto opacity = w->opacity() * data.opacity();

    // Get the effective shape that will be actually blurred. It's possible that all of it will be clipped.
    QList<RectF> effectiveShape;
    effectiveShape.reserve(blurShape.rects().size());
    if (deviceRegion != Region::infinite()) {
        for (const Rect &clipRect : deviceRegion.rects()) {
            const RectF deviceClipRect = clipRect.translated(-deviceBackgroundRect.topLeft());
            for (const RectF &shapeRect : blurShape.rects()) {
                const RectF deviceShapeRect = shapeRect.translated(-backgroundRect.topLeft()).scaled(viewport.scale()).rounded();
                if (const RectF intersected = deviceClipRect.intersected(deviceShapeRect); !intersected.isEmpty()) {
                    effectiveShape.append(intersected);
                }
            }
        }
    } else {
        for (const RectF &rect : blurShape.rects()) {
            effectiveShape.append(rect.translated(-backgroundRect.topLeft()).scaled(viewport.scale()).rounded());
        }
    }
    if (effectiveShape.isEmpty()) {
        return;
    }

    // Maybe reallocate offscreen render targets. Keep in mind that the first one contains
    // original background behind the window, it's not blurred.
    GLenum textureFormat = GL_RGBA8;
    if (renderTarget.texture()) {
        textureFormat = renderTarget.texture()->internalFormat();
    }

    if (renderInfo.framebuffers.size() != (m_iterationCount + 1) || renderInfo.textures[0]->size() != backgroundRect.size() || renderInfo.textures[0]->internalFormat() != textureFormat) {
        renderInfo.framebuffers.clear();
        renderInfo.textures.clear();

        glClearColor(0, 0, 0, 0);
        for (size_t i = 0; i <= m_iterationCount; ++i) {
            auto texture = GLTexture::allocate(textureFormat, backgroundRect.size() / (1 << i));
            if (!texture) {
                qCWarning(LIQUIDGLASS) << "Failed to allocate an offscreen texture";
                return;
            }
            texture->setFilter(GL_LINEAR);
            texture->setWrapMode(GL_CLAMP_TO_EDGE);

            auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
            if (!framebuffer->valid()) {
                qCWarning(LIQUIDGLASS) << "Failed to create an offscreen framebuffer";
                return;
            }
            EglContext::currentContext()->pushFramebuffer(framebuffer.get());
            glClear(GL_COLOR_BUFFER_BIT);
            EglContext::currentContext()->popFramebuffer();
            renderInfo.textures.push_back(std::move(texture));
            renderInfo.framebuffers.push_back(std::move(framebuffer));
        }
    }

    // Fetch the pixels behind the shape that is going to be blurred.
    const Region dirtyRegion = viewport.mapFromDeviceCoordinatesContained(deviceRegion) & backgroundRect;
    for (const Rect &dirtyRect : dirtyRegion.rects()) {
        renderInfo.framebuffers[0]->blitFromRenderTarget(renderTarget, viewport, dirtyRect, dirtyRect.translated(-backgroundRect.topLeft()));
    }

    // Upload the geometry: the first 6 vertices are used when downsampling and upsampling offscreen,
    // the remaining vertices are used when rendering on the screen.
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setAttribLayout(std::span(GLVertexBuffer::GLVertex2DLayout), sizeof(GLVertex2D));

    const int vertexCount = effectiveShape.size() * 6;
    if (auto result = vbo->map<GLVertex2D>(6 + vertexCount)) {
        auto map = *result;

        size_t vboIndex = 0;

        // The geometry that will be blurred offscreen, in logical pixels.
        {
            const RectF localRect = RectF(0, 0, backgroundRect.width(), backgroundRect.height());

            const float x0 = localRect.left();
            const float y0 = localRect.top();
            const float x1 = localRect.right();
            const float y1 = localRect.bottom();

            const float u0 = x0 / backgroundRect.width();
            const float v0 = 1.0f - y0 / backgroundRect.height();
            const float u1 = x1 / backgroundRect.width();
            const float v1 = 1.0f - y1 / backgroundRect.height();

            // first triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y1),
                .texcoord = QVector2D(u0, v1),
            };

            // second triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y0),
                .texcoord = QVector2D(u1, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
        }

        // The geometry that will be painted on screen, in device pixels.
        for (const RectF &rect : effectiveShape) {
            const float x0 = rect.left();
            const float y0 = rect.top();
            const float x1 = rect.right();
            const float y1 = rect.bottom();

            const float u0 = x0 / scaledBackgroundRect.width();
            const float v0 = 1.0f - y0 / scaledBackgroundRect.height();
            const float u1 = x1 / scaledBackgroundRect.width();
            const float v1 = 1.0f - y1 / scaledBackgroundRect.height();

            // first triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y1),
                .texcoord = QVector2D(u0, v1),
            };

            // second triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y0),
                .texcoord = QVector2D(u1, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
        }

        vbo->unmap();
    } else {
        qCWarning(LIQUIDGLASS) << "Failed to map vertex buffer";
        return;
    }

    vbo->bindArrays();

    // The downsample pass of the dual Kawase algorithm: the background will be scaled down 50% every iteration.
    {
        ShaderManager::instance()->pushShader(m_downsamplePass.shader.get());

        QMatrix4x4 projectionMatrix;
        projectionMatrix.ortho(QRectF(0.0, 0.0, backgroundRect.width(), backgroundRect.height()));

        m_downsamplePass.shader->setUniform(m_downsamplePass.mvpMatrixLocation, projectionMatrix);
        m_downsamplePass.shader->setUniform(m_downsamplePass.offsetLocation, float(m_offset));

        for (size_t i = 1; i < renderInfo.framebuffers.size(); ++i) {
            const auto &read = renderInfo.framebuffers[i - 1];
            const auto &draw = renderInfo.framebuffers[i];

            const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                      0.5 / read->colorAttachment()->height());
            m_downsamplePass.shader->setUniform(m_downsamplePass.halfpixelLocation, halfpixel);

            read->colorAttachment()->bind();

            GLFramebuffer::pushFramebuffer(draw.get());
            vbo->draw(GL_TRIANGLES, 0, 6);
        }

        ShaderManager::instance()->popShader();
    }

    // The upsample pass of the dual Kawase algorithm: the background will be scaled up 200% every iteration.
    {
        ShaderManager::instance()->pushShader(m_upsamplePass.shader.get());

        QMatrix4x4 projectionMatrix;
        projectionMatrix.ortho(QRectF(0.0, 0.0, backgroundRect.width(), backgroundRect.height()));

        m_upsamplePass.shader->setUniform(m_upsamplePass.mvpMatrixLocation, projectionMatrix);
        m_upsamplePass.shader->setUniform(m_upsamplePass.offsetLocation, float(m_offset));

        for (size_t i = renderInfo.framebuffers.size() - 1; i > 1; --i) {
            GLFramebuffer::popFramebuffer();
            const auto &read = renderInfo.framebuffers[i];

            const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                      0.5 / read->colorAttachment()->height());
            m_upsamplePass.shader->setUniform(m_upsamplePass.halfpixelLocation, halfpixel);

            read->colorAttachment()->bind();

            vbo->draw(GL_TRIANGLES, 0, 6);
        }

        ShaderManager::instance()->popShader();
    }

    {
        const auto &read = renderInfo.framebuffers[1];
        const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                  0.5 / read->colorAttachment()->height());

        const qreal scale = viewport.scale();
        const float modulation = opacity * opacity;
        const BorderRadius windowRadius = w->window()->borderRadius();
        const bool clipToBox = !windowRadius.isNull();
        const GlassShape shape = glassShape(w, blurInfo);

        const RectF box = RectF{
            w->pos().x() + shape.box.x() * data.xScale() + data.xTranslation(),
            w->pos().y() + shape.box.y() * data.yScale() + data.yTranslation(),
            shape.box.width() * data.xScale(),
            shape.box.height() * data.yScale(),
        }
                              .scaled(scale)
                              .rounded()
                              .translated(-scaledBackgroundRect.topLeft());
        // A window that is smaller than two lenses gets a smaller one of the same form.
        const float lensScale = std::min(1.0, std::min(box.width(), box.height()) * 0.5 / (s_lensBand * scale));

        QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
        projectionMatrix.translate(scaledBackgroundRect.x(), scaledBackgroundRect.y());

        GLFramebuffer::popFramebuffer();
        ShaderManager::instance()->pushShader(m_glassPass.shader.get());

        GLShader *shader = m_glassPass.shader.get();
        shader->setUniform(m_glassPass.mvpMatrixLocation, projectionMatrix);
        shader->setUniform(m_glassPass.colorMatrixLocation, m_colorMatrix);
        shader->setUniform(m_glassPass.halfpixelLocation, halfpixel);
        shader->setUniform(m_glassPass.offsetLocation, float(m_offset));
        shader->setUniform(m_glassPass.opacityLocation, modulation);
        shader->setUniform(m_glassPass.boxLocation, QVector4D(box.horizontalCenter(), box.verticalCenter(), box.width() * 0.5, box.height() * 0.5));
        shader->setUniform(m_glassPass.cornerRadiusLocation, shape.radius.scaled(scale).toVector());
        shader->setUniform(m_glassPass.clipToBoxLocation, int(clipToBox));
        shader->setUniform(m_glassPass.bandLocation, shape.flat ? 0.0f : float(s_lensBand * scale * lensScale));
        shader->setUniform(m_glassPass.displacementLocation, float(scale * lensScale));
        // The texture is upside down.
        shader->setUniform(m_glassPass.pixelToUvLocation, QVector2D(1.0 / scaledBackgroundRect.width(), -1.0 / scaledBackgroundRect.height()));
        shader->setUniform(m_glassPass.lightDirLocation, s_lightDir);
        shader->setUniform(m_glassPass.rimWidthLocation, float(s_rimWidth * scale));
        shader->setUniform(m_glassPass.rimIntensityLocation, m_rimIntensity);
        shader->setUniform(m_glassPass.shadowIntensityLocation, s_shadowIntensity * std::min(m_rimIntensity, 1.0f));
        glUniform2fv(m_glassPass.profileLocation, m_lens.size(), reinterpret_cast<const GLfloat *>(m_lens.data()));

        read->colorAttachment()->bind();

        const bool blend = clipToBox || modulation < 1.0;
        if (blend) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        }

        vbo->draw(GL_TRIANGLES, 6, vertexCount);

        if (blend) {
            glDisable(GL_BLEND);
        }

        ShaderManager::instance()->popShader();
    }

    vbo->unbindArrays();
}

bool LiquidGlassEffect::isActive() const
{
    return m_valid && !effects->isScreenLocked();
}

bool LiquidGlassEffect::blocksDirectScanout() const
{
    return false;
}

} // namespace KWin

#include "moc_liquidglass.cpp"
