#include "DualScreenController.h"

#include "ApplicationLifecycle.h"
#include "deck/DjEngine.h"
#include "SettingsManager.h"

#include <QCoreApplication>
#include <QDebug>
#include <QEvent>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QVariantMap>

namespace {
constexpr auto kSettingKey = "dualScreen";
}

DualScreenController::DualScreenController(QQmlEngine* engine, QUrl mainUrl, SettingsManager* settings,
                                           QObject* parent)
    : QObject(parent)
    , m_engine(engine)
    , m_url(std::move(mainUrl))
    , m_settings(settings)
{
    m_enabled = m_settings && m_settings->getInstanceState(QString::fromLatin1(kSettingKey), QStringLiteral("0"))
                    == QLatin1String("1");
}

DualScreenController::~DualScreenController()
{
    shutdown();
}

void DualScreenController::setDecks(DjEngine* first, DjEngine* second)
{
    const bool was = available();
    m_first = first;
    m_second = second;
    if (was != available())
        emit availableChanged();
    if (m_enabled)
        openWindow();
}

void DualScreenController::primaryReady(QObject* primaryWindow)
{
    if (m_primary)
        m_primary->removeEventFilter(this);
    m_primary = qobject_cast<QWindow*>(primaryWindow);
    if (m_primary)
        m_primary->installEventFilter(this);
    m_primaryReady = true;
    if (m_enabled)
        openWindow();
}

void DualScreenController::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    persist();
    emit enabledChanged();
    if (m_enabled)
        openWindow();
    else
        closeWindow();
}

void DualScreenController::persist() const
{
    if (m_settings && !m_shuttingDown)
        m_settings->setInstanceState(QString::fromLatin1(kSettingKey),
                                     m_enabled ? QStringLiteral("1") : QStringLiteral("0"));
}

void DualScreenController::openWindow()
{
    // Creating the window runs QML that could ask for a window again: never nest.
    if (m_window || m_opening || m_shuttingDown || !m_engine || !available() || !m_primaryReady)
        return;
    m_opening = true;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{m_opening};

    auto* context = new QQmlContext(m_engine->rootContext(), this);
    // The second window sees deck B as its only player: every component that talks to "deckA"
    // (waveform, transport, library loading) drives the second player there.
    context->setContextProperty(QStringLiteral("deckA"), m_second);
    context->setContextProperty(QStringLiteral("deckB"), m_first);

    auto* component = new QQmlComponent(m_engine, m_url, QQmlComponent::PreferSynchronous, this);
    // The role must be known before anything else: initial properties are applied in no
    // particular order, so the start flags follow once the window exists.
    const QVariantMap initial{{QStringLiteral("windowRole"), 2}};
    QObject* object = component->createWithInitialProperties(initial, context);
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning() << "[dual-screen] Could not open the second window:" << component->errorString();
        delete object;
        delete component;
        delete context;
        m_enabled = false;
        persist();
        emit enabledChanged();
        return;
    }
    // Context and component must outlive the window.
    connect(window, &QObject::destroyed, context, &QObject::deleteLater);
    connect(window, &QObject::destroyed, component, &QObject::deleteLater);
    static_cast<QObject*>(window)->setParent(this);
    m_window = window;
    // The program is already up: the second window starts in the "ready" state.
    window->installEventFilter(this);
    window->setProperty("startupLibraryReady", true);
    window->setProperty("startupReady", true);

    // On a second monitor the window opens there; with one monitor it opens next to the first.
    if (m_primary) {
        QScreen* other = nullptr;
        for (QScreen* screen : QGuiApplication::screens()) {
            if (screen != m_primary->screen()) {
                other = screen;
                break;
            }
        }
        if (other) {
            window->setScreen(other);
            const QRect area = other->availableGeometry();
            window->setPosition(area.x() + (area.width() - window->width()) / 2,
                                area.y() + (area.height() - window->height()) / 2);
        } else {
            window->setPosition(m_primary->x() + 48, m_primary->y() + 48);
        }
    }
    window->show();
}

bool DualScreenController::eventFilter(QObject* watched, QEvent* event)
{
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::TouchBegin:
    case QEvent::TabletPress:
    case QEvent::Wheel:
        if (m_enabled && m_window)
            QMetaObject::invokeMethod(watched, "claimScreen");
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

void DualScreenController::closeWindow()
{
    QQuickWindow* window = m_window;
    m_window = nullptr;
    if (!window)
        return;
    window->removeEventFilter(this);
    ApplicationLifecycle::stopQuickWindowRendering(window);
    window->deleteLater();
}

void DualScreenController::shutdown()
{
    if (m_shuttingDown)
        return;
    m_shuttingDown = true;
    QQuickWindow* window = m_window;
    closeWindow();
    if (window)
        QCoreApplication::sendPostedEvents(window, QEvent::DeferredDelete);
}
