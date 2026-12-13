#include "waveform/render/StemWaveformAnimator.h"
#include "waveform/render/StemWaveformTextureNode.h"

#include <QGuiApplication>
#include <QPainter>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGGeometryNode>
#include <QTest>
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
#include <QVulkanInstance>
#endif

#include <iostream>

namespace {
bool require(bool condition, const char* message)
{
    if (!condition)
        std::cerr << "FAIL: " << message << '\n';
    return condition;
}

class WaveformProbe final : public QQuickItem {
public:
    explicit WaveformProbe(QQuickItem* parent) : QQuickItem(parent)
    {
        setFlag(ItemHasContents);
        setSize({512, 128});
        data = std::make_shared<brockdj::stems::StemTrackData>(1, 76800, 2 * visibleSamples);
        for (std::int64_t sample = 0; sample < data->length(); ++sample)
            data->accumulateEnvelope(sample, sample < visibleSamples / 2
                ? std::array<float, 4> {1, 0, 0, 0} : std::array<float, 4> {0, 0, 0, 1});
        data->markFinal(0, visibleSamples);
        animator = new StemWaveformAnimator(this, [this] {
            overlay = animator->frame();
            update();
        }, [this] { return timeMilliseconds; });
        target({1, 1, 1, 1});
    }

    void target(const std::array<float, 4>& gains)
    {
        auto next = std::make_shared<brockdj::stems::StemWaveformOverlay>();
        next->data = data;
        next->gains = gains;
        next->envelopeEpoch = data->playbackEnvelopeEpoch();
        next->revision = brockdj::stems::stemWaveformOverlayRevision(1, gains, next->envelopeEpoch);
        animator->setTarget(next);
    }

    int vertexCount = 0;
    bool offscreenProgressPreservesTile = false;
    void advanceTime(double milliseconds) { timeMilliseconds += milliseconds; }

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override
    {
        auto* node = static_cast<waveform_render::StemWaveformTextureNode*>(oldNode);
        if (!node) {
            node = new waveform_render::StemWaveformTextureNode(true);
            QImage image(516, 128, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            painter.fillRect(QRect(0, 20, 516, 88), QColor(235, 75, 40));
            painter.end();
            node->setTexture(window()->createTextureFromImage(image));
            node->setSourceRect({2, 0, 512, 128});
            node->configure({0, 0, 512, 0, 512}, 1, 1200);
            node->setRect(boundingRect());
            if (!data->complete())
                verifyOffscreenProgress(node->texture());
        }
        node->setStems(overlay, QColor(16, 17, 20));
        auto* geometry = static_cast<QSGGeometryNode*>(node->firstChild())->geometry();
        vertexCount = geometry->vertexCount();
        return node;
    }

private:
    void verifyOffscreenProgress(QSGTexture* texture)
    {
        waveform_render::StemWaveformTextureNode tile(true);
        tile.setOwnsTexture(false);
        tile.setTexture(texture);
        tile.setSourceRect({2, 0, 512, 128});
        tile.configure({0, 0, 512, 0, 512}, 1, 1200);
        tile.setRect(boundingRect());
        auto muted = std::make_shared<brockdj::stems::StemWaveformOverlay>(*overlay);
        muted->gains[0] = 0.0f;
        const QColor background(16, 17, 20);
        tile.setStems(muted, background);
        const auto* geometry = static_cast<QSGGeometryNode*>(tile.firstChild())->geometry();
        const auto vertices = [geometry] {
            return QByteArray(static_cast<const char*>(geometry->vertexData()),
                              geometry->vertexCount() * geometry->sizeOfVertex());
        };
        const auto before = vertices();
        data->markFinal(visibleSamples, data->length());
        muted->envelopeEpoch = data->playbackEnvelopeEpoch();
        tile.setStems(muted, background);
        offscreenProgressPreservesTile = geometry->vertexCount() == 512 * 6
            && vertices() == before && tile.texture() == texture;
    }

    static constexpr std::int64_t visibleSamples = 512 * 64;
    std::shared_ptr<brockdj::stems::StemTrackData> data;
    StemWaveformAnimator* animator = nullptr;
    std::shared_ptr<const brockdj::stems::StemWaveformOverlay> overlay;
    double timeMilliseconds = 0.0;
};

struct Pixels {
    int coloured = 0;
    int grey = 0;
};

Pixels classify(const QImage& image, int begin, int end)
{
    Pixels result;
    for (int y = 4; y < image.height() - 4; ++y)
        for (int x = begin; x < std::min(end, image.width()); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (c.red() > 150 && c.red() - c.blue() > 80)
                ++result.coloured;
            if (c.red() > 45 && c.red() < 110 && std::abs(c.red() - c.blue()) < 20)
                ++result.grey;
        }
    return result;
}

}

int main(int argc, char** argv)
{
#if defined(__linux__)
    if (qEnvironmentVariable("QT_QPA_PLATFORM").isEmpty()
        && qEnvironmentVariable("DISPLAY").isEmpty()
        && qEnvironmentVariable("WAYLAND_DISPLAY").isEmpty()) {
        std::cout << "GPU shader test requires a display; run under xvfb-run on headless Linux\n";
        return 77;
    }
#endif
    qputenv("QSG_RENDER_LOOP", "basic");
    QGuiApplication app(argc, argv);
    if (qEnvironmentVariable("QT_QUICK_BACKEND") == "software"
        || QGuiApplication::platformName() == "offscreen"
        || QGuiApplication::platformName() == "minimal") {
        std::cout << "GPU shader test requires an RHI backend\n";
        return 77;
    }
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
    QVulkanInstance vulkan;
#else
    if (qEnvironmentVariable("QSG_RHI_BACKEND") == "vulkan") {
        std::cout << "Vulkan test requires Vulkan SDK headers\n";
        return 77;
    }
#endif
    QQuickWindow window;
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
    if (qEnvironmentVariable("QSG_RHI_BACKEND") == "vulkan") {
        if (!vulkan.create()) {
            std::cout << "Vulkan renderer is unavailable\n";
            return 77;
        }
        window.setVulkanInstance(&vulkan);
    }
#endif
    window.setColor(QColor(16, 17, 20));
    window.resize(512, 128);
    auto* probe = new WaveformProbe(window.contentItem());
    window.show();
    QTest::qWait(100);
    const QImage full = window.grabWindow();
    if (window.rendererInterface()->graphicsApi() == QSGRendererInterface::Software) {
        std::cout << "GPU shader test requires an RHI backend\n";
        return 77;
    }
    bool ok = require(!full.isNull(), "GPU waveform capture is available");
    if (full.isNull())
        return 1;
    const int split = full.width() / 2;
    const auto fullLeft = classify(full, 8, split - 8);
    const auto fullRight = classify(full, split + 8, full.width() - 8);
    ok &= require(fullLeft.coloured > 1000 && fullRight.coloured > 1000,
                  "unity gains preserve the full coloured mix");
    ok &= require(probe->vertexCount == 6, "untouched waveform tiles use one quad");
    probe->target({0, 1, 1, 1});
    probe->advanceTime(40);
    QTest::qWait(40);
    const QImage intermediate = window.grabWindow();
    const auto middle = classify(intermediate, 8, split - 8);
    ok &= require(middle.coloured > 0 && middle.coloured < fullLeft.coloured && middle.grey > 0,
                  "the first transition frames contract colour and smoothly reveal grey");
    probe->advanceTime(200);
    QTest::qWait(200);
    const QImage muted = window.grabWindow();
    const auto mutedLeft = classify(muted, 8, split - 8);
    const auto mutedRight = classify(muted, split + 8, full.width() - 8);
    ok &= require(mutedLeft.coloured == 0 && mutedLeft.grey > 1000
                      && mutedRight.coloured == fullRight.coloured,
                  "only muted vocals become grey; unmuted drums keep their colour");
    ok &= require(probe->offscreenProgressPreservesTile,
                  "offscreen stem progress preserves visible energy and texture");
    for (int toggle = 0; toggle < 40; ++toggle) {
        probe->target(toggle % 2 == 0 ? std::array<float, 4> {1, 1, 1, 1}
                                      : std::array<float, 4> {0, 1, 1, 1});
        probe->advanceTime(12);
        QTest::qWait(12);
    }
    probe->target({1, 1, 1, 1});
    probe->advanceTime(220);
    QTest::qWait(220);
    const QImage restored = window.grabWindow();
    // Metal can return equivalent RGBA8888 and ARGB32 grabs. Compare all
    // pixels in a common layout, with no tolerance for visual differences.
    ok &= require(restored.convertToFormat(QImage::Format_ARGB32_Premultiplied)
                      == full.convertToFormat(QImage::Format_ARGB32_Premultiplied),
                  "rapid toggles finish at the exact latest target without visual residue");
    if (ok)
        std::cout << "stem waveform GPU animation passed: 40 rapid toggles and offscreen progress\n";
    return ok ? 0 : 1;
}
