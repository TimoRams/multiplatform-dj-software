#include "DDJFLX10Controller.h"
#include <QDateTime>

#if defined(BROCKDJ_HAS_LIBUSB) && defined(Q_OS_LINUX)
#include <libusb-1.0/libusb.h>
#elif defined(Q_OS_MACOS)
#include "Flx10MacHidTransport.h"
#include <IOKit/IOReturn.h>
#elif defined(BROCKDJ_FLX10_HAS_WIN_HID)
#include "Flx10WindowsHidTransport.h"
#include <windows.h>
#endif

#include <QDebug>
#if defined(BROCKDJ_FLX10_HAS_WIN_HID)
#include <QOperatingSystemVersion>
#endif
#include <QThread>
#include <QStringList>

#include <algorithm>
#include <chrono>

#include "Flx10Protocol.h"

using namespace flx10_protocol;

namespace {
#if defined(BROCKDJ_FLX10_HAS_HID)
bool transferTimedOut(int result)
{
#if defined(Q_OS_MACOS)
    return result == kIOReturnTimeout;
#elif defined(BROCKDJ_FLX10_HAS_WIN_HID)
    return result == WAIT_TIMEOUT;
#else
    return result == LIBUSB_ERROR_TIMEOUT;
#endif
}

bool transientTransfer(int result, int transferred, qsizetype expected)
{
#if defined(Q_OS_MACOS)
    return result == kIOReturnTimeout || result == kIOReturnBusy
        || result == kIOReturnUnderrun || result == kIOReturnOverrun
        || (result == 0 && transferred != expected);
#elif defined(BROCKDJ_FLX10_HAS_WIN_HID)
    return result == WAIT_TIMEOUT || result == ERROR_BUSY || result == ERROR_RETRY
        || (result == 0 && transferred != expected);
#else
    return result == LIBUSB_ERROR_TIMEOUT || result == LIBUSB_ERROR_INTERRUPTED
        || result == LIBUSB_ERROR_BUSY || result == LIBUSB_ERROR_IO
        || result == LIBUSB_ERROR_PIPE || (result == 0 && transferred != expected);
#endif
}
#endif
}

QString DDJFLX10Controller::deviceSignature()
{
#if defined(Q_OS_MACOS)
    return Flx10MacHidTransport::deviceSignature();
#elif defined(BROCKDJ_FLX10_HAS_WIN_HID)
    return Flx10WindowsHidTransport::deviceSignature();
#elif defined(BROCKDJ_HAS_LIBUSB) && defined(Q_OS_LINUX)
    libusb_context* context = nullptr;
    if (libusb_init(&context) != 0) return {};
    libusb_device** devices = nullptr;
    const auto count = libusb_get_device_list(context, &devices);
    QStringList identities;
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device_descriptor descriptor {};
        if (libusb_get_device_descriptor(devices[i], &descriptor) == 0
            && descriptor.idVendor == kVid && descriptor.idProduct == kPid)
            identities.append(QString::number(libusb_get_bus_number(devices[i])) + ":"
                              + QString::number(libusb_get_device_address(devices[i])));
    }
    if (devices) libusb_free_device_list(devices, 1);
    libusb_exit(context);
    identities.sort();
    return identities.join(QLatin1Char(','));
#else
    return {};
#endif
}

bool DDJFLX10Controller::initialiseUsb()
{
#if defined(BROCKDJ_HAS_LIBUSB) && defined(Q_OS_LINUX)
    const int initResult = libusb_init(&m_usbContext);
    if (initResult != 0) {
        setStatus(QStringLiteral("DDJ-FLX10: libusb init failed (%1)").arg(initResult));
        return false;
    }

    libusb_device** devices = nullptr;
    const ssize_t deviceCount = libusb_get_device_list(m_usbContext, &devices);
    libusb_device* flx10Device = nullptr;
    int matchingDevices = 0;
    for (ssize_t i = 0; i < deviceCount; ++i) {
        libusb_device_descriptor descriptor {};
        if (libusb_get_device_descriptor(devices[i], &descriptor) != 0)
            continue;
        if (descriptor.idVendor == kVid && descriptor.idProduct == kPid) {
            flx10Device = devices[i];
            ++matchingDevices;
        }
    }

    if (!flx10Device) {
        m_connectionFailure = flx10::ConnectionFailure::Absent;
        setStatus(QStringLiteral("DDJ-FLX10: USB device 2B73:0041 not found"));
        if (devices)
            libusb_free_device_list(devices, 1);
        libusb_exit(m_usbContext);
        m_usbContext = nullptr;
        return false;
    }

    if (matchingDevices > 1) {
        m_connectionFailure = flx10::ConnectionFailure::Ambiguous;
        setStatus(QStringLiteral("DDJ-FLX10: multiple devices found; connect one controller and Retry"));
        libusb_free_device_list(devices, 1); libusb_exit(m_usbContext); m_usbContext = nullptr;
        return false;
    }

    const int openResult = libusb_open(flx10Device, &m_handle);
    libusb_free_device_list(devices, 1);
    if (openResult != 0 || !m_handle) {
        m_connectionFailure = flx10::ConnectionFailure::Denied;
        setStatus(QStringLiteral("DDJ-FLX10: USB device found, but access was denied (%1). Install the BrockDJ udev rule, then reconnect the controller.")
                      .arg(openResult));
        libusb_exit(m_usbContext);
        m_usbContext = nullptr;
        return false;
    }

    // Setting the already active configuration resets endpoints and can
    // disrupt the kernel MIDI interface used to activate the displays.
    libusb_set_auto_detach_kernel_driver(m_handle, 1);
    return true;
#elif defined(BROCKDJ_FLX10_HAS_WIN_HID)
    m_nativeHid = std::make_unique<Flx10WindowsHidTransport>();
    QString error;
    if (!m_nativeHid->open(error, m_connectionFailure)) {
        m_nativeHid.reset();
        setStatus(error);
        return false;
    }
    if (!m_windowsDisplayOnly && !Flx10WindowsHidTransport::hasAudioOutput()) {
        m_nativeHid.reset();
        m_connectionFailure = flx10::ConnectionFailure::Incompatible;
        if (QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11)
            setStatus(tr("DDJ-FLX10: Windows reports no FLX10 audio output. Enable No Audio Driver Bypass to use the jog displays."));
        else
            setStatus(tr("DDJ-FLX10: Windows reports no FLX10 audio output. Check the controller audio driver."));
        return false;
    }
    return true;
#elif defined(Q_OS_MACOS)
    m_nativeHid = std::make_unique<Flx10MacHidTransport>();
    QString error;
    if (!m_nativeHid->open(error, &m_connectionFailure)) {
        m_nativeHid.reset();
        setStatus(error);
        return false;
    }
    return true;
#else
    return false;
#endif
}
bool DDJFLX10Controller::sendVendorUnlock()
{
#if defined(BROCKDJ_HAS_LIBUSB) && defined(Q_OS_LINUX)
    if (!m_handle)
        return false;

    bool anyOk = false;
    for (const auto& command : kVendorUnlockCommands) {
        const int result = libusb_control_transfer(m_handle,
                                                   0x40,
                                                   3,
                                                   command.value,
                                                   command.index,
                                                   nullptr,
                                                   0,
                                                   500);
        anyOk = anyOk || result >= 0;
        if (result < 0)
            qWarning() << "[DDJ-FLX10] USB display activation command failed"
                       << Qt::hex << command.index << Qt::dec << libusb_error_name(result);
        QThread::msleep(5);
    }
    QThread::msleep(250);
    return anyOk;
#else
    return false;
#endif
}
bool DDJFLX10Controller::claimScreenInterface()
{
#if defined(BROCKDJ_HAS_LIBUSB) && defined(Q_OS_LINUX)
    if (!m_handle)
        return false;

    const int claimResult = libusb_claim_interface(m_handle, kScreenInterface);
    if (claimResult != 0) {
        qWarning() << "[DDJ-FLX10] claim interface failed" << claimResult;
        return false;
    }
    m_interfaceClaimed = true;

    libusb_device* device = libusb_get_device(m_handle);
    libusb_config_descriptor* config = nullptr;
    if (libusb_get_active_config_descriptor(device, &config) != 0 || config == nullptr)
        return false;

    bool found = false;
    for (int i = 0; i < config->bNumInterfaces && !found; ++i) {
        const libusb_interface& usbInterface = config->interface[i];
        for (int j = 0; j < usbInterface.num_altsetting && !found; ++j) {
            const libusb_interface_descriptor& descriptor = usbInterface.altsetting[j];
            if (descriptor.bInterfaceNumber != kScreenInterface)
                continue;

            for (int e = 0; e < descriptor.bNumEndpoints; ++e) {
                const libusb_endpoint_descriptor& endpoint = descriptor.endpoint[e];
                if ((endpoint.bEndpointAddress & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_OUT) {
                    m_outEndpoint = endpoint.bEndpointAddress;
                    found = true;
                    break;
                }
            }
        }
    }

    libusb_free_config_descriptor(config);
    if (!found)
        qWarning() << "[DDJ-FLX10] no HID OUT endpoint found";
    return found;
#elif defined(Q_OS_MACOS) || defined(BROCKDJ_FLX10_HAS_WIN_HID)
    // initialiseUsb has already validated and opened only HID interface 5.
    return m_nativeHid != nullptr;
#else
    return false;
#endif
}
bool DDJFLX10Controller::writePacket(const QByteArray& packetBytes, const QByteArray* cueBasis,
                                      std::uint64_t loadEpoch)
{
#if defined(BROCKDJ_FLX10_HAS_HID)
#if defined(Q_OS_MACOS) || defined(BROCKDJ_FLX10_HAS_WIN_HID)
    if (!m_nativeHid || packetBytes.size() != kHidPacketSize)
        return false;
#else
    if (!m_handle || !m_outEndpoint || packetBytes.size() != kHidPacketSize)
        return false;
#endif

    std::lock_guard lock(m_hidWriteMutex);
    if (!m_hidWriterRunning || m_hidWriterStopping
        || !m_hidWriteHealthy.load(std::memory_order_acquire)) {
        return false;
    }

    // 0x27 is mutable state, not an ordered upload. Keep one latest packet per
    // deck in priority slots so a new scratch cursor never waits behind cover,
    // beatgrid or full-waveform packets already in the static FIFO.
    if (packetBytes.at(1) == char(0x27)) {
        const int deck = static_cast<unsigned char>(packetBytes[0]) >> 4;
        if (deck < 1 || deck > 4
            || (cueBasis && (!m_hidLoadFences[deck].allows(loadEpoch)
                            || m_deliveredCueReports[deck] != *cueBasis)))
            return false;
        const auto sequence = m_displaySnapshotsPublished.fetch_add(
            1, std::memory_order_relaxed) + 1;
        if (m_latestHidDisplayPackets.publish(packetBytes, sequence))
            m_displayFramesCoalesced.fetch_add(1, std::memory_order_relaxed);
        const auto depth = static_cast<std::uint64_t>(
            m_hidWriteQueue.size() + m_latestHidDisplayPackets.size());
        auto maximum = m_maximumDisplayQueueDepth.load(std::memory_order_relaxed);
        while (depth > maximum
               && !m_maximumDisplayQueueDepth.compare_exchange_weak(
                   maximum, depth, std::memory_order_relaxed)) {}
        m_hidWriteCondition.notify_one();
        return true;
    }

    if (m_hidWriteQueue.size() >= kHidWriteQueueCapacity
        || (packetBytes[1] == char(0x36) && m_hidWriteQueue.size() >= kWaveformWindowBacklogLimit))
        return false;

    m_hidWriteQueue.push_back({packetBytes});
    m_hidWriteCondition.notify_one();
    return true;
#else
    Q_UNUSED(packetBytes)
    Q_UNUSED(cueBasis)
    Q_UNUSED(loadEpoch)
    return false;
#endif
}

bool DDJFLX10Controller::writePackets(std::span<const QByteArray> packets,
                                       std::optional<std::uint64_t> enableLiveEpoch)
{
#if defined(BROCKDJ_FLX10_HAS_HID)
    if (packets.empty() || !std::ranges::all_of(packets, [](const auto& packet) {
            return packet.size() == kHidPacketSize;
        }))
        return false;
    std::lock_guard lock(m_hidWriteMutex);
    if (!m_hidWriterRunning || m_hidWriterStopping
        || !m_hidWriteHealthy.load(std::memory_order_acquire)
        || m_hidWriteQueue.size() + packets.size() > kHidWriteQueueCapacity)
        return false;
    if (packets.front()[1] == char(0x2f)
        && std::ranges::any_of(m_hidWriteQueue, [&](const auto& queued) {
            return queued.bytes[0] == packets.front()[0] && queued.bytes[1] == char(0x2f);
        }))
        return false;
    const auto batch = ++m_nextHidBatch;
    for (const auto& packet : packets)
        m_hidWriteQueue.push_back({packet, batch, {}});
    m_hidWriteQueue.back().enableLiveEpoch = enableLiveEpoch;
    m_hidWriteCondition.notify_one();
    return true;
#else
    Q_UNUSED(packets)
    Q_UNUSED(enableLiveEpoch)
    return false;
#endif
}

#if defined(BROCKDJ_FLX10_HAS_HID)

void DDJFLX10Controller::startHidWriter()
{
    stopHidWriter();
    {
        std::lock_guard lock(m_hidWriteMutex);
        m_hidWriteQueue.clear();
        m_activeHidBatch = 0;
        m_hidLoadFences = {};
        m_latestHidDisplayPackets.clear();
        m_lastPadReports = {};
        m_deliveredCueReports = {};
        m_deliveredLiveReports = {};
        m_liveReportSentMs = {};
        m_hidWriterStopping = false;
        m_hidWriterRunning = true;
        m_hidWriteHealthy.store(true, std::memory_order_release);
        m_hidWriteFailurePending.store(false, std::memory_order_release);
        m_firstHidReportPending.store(false, std::memory_order_release);
        m_hidWriteError.store(0, std::memory_order_release);
        m_hidWriteTransferred.store(0, std::memory_order_release);
        m_displaySnapshotsPublished.store(0, std::memory_order_relaxed);
        m_displayFramesSent.store(0, std::memory_order_relaxed);
        m_displayFramesCoalesced.store(0, std::memory_order_relaxed);
        m_displayWriteFailures.store(0, std::memory_order_relaxed);
        m_displayWriteTimeouts.store(0, std::memory_order_relaxed);
        m_maximumDisplayQueueDepth.store(0, std::memory_order_relaxed);
        m_lastDisplaySequence.store(0, std::memory_order_relaxed);
        m_worstDisplayWriteUsec.store(0, std::memory_order_relaxed);
        m_hidDiagnosticsEnabled = qEnvironmentVariableIsSet("BROCKDJ_FLX10_DIAGNOSTICS");
    }
    m_hidWriter = std::thread([this] { hidWriterLoop(); });
}

void DDJFLX10Controller::stopHidWriter() noexcept
{
    {
        std::lock_guard lock(m_hidWriteMutex);
        m_hidWriterStopping = true;
        m_hidWriteQueue.clear();
        m_latestHidDisplayPackets.clear();
    }
    m_hidWriteCondition.notify_all();
    if (m_hidWriter.joinable())
        m_hidWriter.join();
    {
        std::lock_guard lock(m_hidWriteMutex);
        m_hidWriterRunning = false;
        m_hidWriterStopping = false;
    }
    if (m_hidDiagnosticsEnabled
        && m_displaySnapshotsPublished.load(std::memory_order_relaxed) > 0) {
        qInfo() << "[DDJ-FLX10 diagnostics] display snapshots="
                << m_displaySnapshotsPublished.load(std::memory_order_relaxed)
                << "sent=" << m_displayFramesSent.load(std::memory_order_relaxed)
                << "coalesced=" << m_displayFramesCoalesced.load(std::memory_order_relaxed)
                << "writeFailures=" << m_displayWriteFailures.load(std::memory_order_relaxed)
                << "timeouts=" << m_displayWriteTimeouts.load(std::memory_order_relaxed)
                << "maxQueueDepth=" << m_maximumDisplayQueueDepth.load(std::memory_order_relaxed)
                << "lastSequence=" << m_lastDisplaySequence.load(std::memory_order_relaxed)
                << "worstWriteUsec=" << m_worstDisplayWriteUsec.load(std::memory_order_relaxed)
                // The two numbers that say whether the state stream actually
                // kept its cadence. lateTicks counts wake-ups that missed their
                // slot by a whole period; on a healthy run it stays near zero
                // however busy the UI gets, because the producer no longer
                // shares a thread with it.
                << "displayTicks=" << m_displayTicks.load(std::memory_order_relaxed)
                << "lateTicks=" << m_displayTicksLate.load(std::memory_order_relaxed);
    }
}

void DDJFLX10Controller::discardQueuedDeckPackets(int deck)
{
    const char targetDeck = static_cast<char>(deckByte(deck));
    std::lock_guard lock(m_hidWriteMutex);
    m_hidLoadFences[deck].begin(m_waveformRequestEpoch[deck]);
    std::erase_if(m_hidWriteQueue, [this, targetDeck](const QueuedHidReport& queued) {
        return queued.bytes[0] == targetDeck && (queued.batch == 0 || queued.batch != m_activeHidBatch);
    });
    m_latestHidDisplayPackets.clearDeck(deck);
}

void DDJFLX10Controller::discardQueuedDeckWaveformWindows(int deck)
{
    std::lock_guard lock(m_hidWriteMutex);
    discardQueuedWaveformWindows(m_hidWriteQueue, deck);
}

void DDJFLX10Controller::hidWriterLoop()
{
#if defined(Q_OS_MACOS)
    m_nativeHid->beginWrites();
    struct ScheduleGuard {
        Flx10MacHidTransport* transport;
        ~ScheduleGuard() { transport->endWrites(); }
    } scheduleGuard {m_nativeHid.get()};
#endif
    int consecutiveDroppedPackets = 0;
    bool deliveredFirstReport = false;
    HidPacketFairness fairness;
    std::array<PadReports, 5> pendingPadReports;
    std::array<int, 5> pendingGridEntries {};
    while (true) {
        QByteArray packetBytes;
        std::uint64_t displaySequence = 0;
        std::optional<std::uint64_t> enableLiveEpoch;
        {
            std::unique_lock lock(m_hidWriteMutex);
            m_hidWriteCondition.wait(lock, [this] {
                return m_hidWriterStopping || !m_latestHidDisplayPackets.empty()
                    || !m_hidWriteQueue.empty();
            });
            if (m_hidWriterStopping)
                return;
            if (fairness.takeDisplay(!m_latestHidDisplayPackets.empty(),
                                     !m_hidWriteQueue.empty())) {
                auto display = m_latestHidDisplayPackets.takeNext();
                packetBytes = std::move(display->bytes);
                displaySequence = display->sequence;
            } else {
                auto queued = std::move(m_hidWriteQueue.front());
                m_hidWriteQueue.pop_front();
                m_activeHidBatch = queued.batch;
                packetBytes = std::move(queued.bytes);
                enableLiveEpoch = queued.enableLiveEpoch;
            }
        }

        const auto writeStarted = std::chrono::steady_clock::now();
        int result = 0;
        int transferred = 0;
        for (int attempt = 0; attempt <= kHidTransientRetries; ++attempt) {
            transferred = 0;
#if defined(Q_OS_MACOS) || defined(BROCKDJ_FLX10_HAS_WIN_HID)
            result = m_nativeHid->write(packetBytes, transferred);
#else
            result = libusb_interrupt_transfer(
                m_handle, m_outEndpoint,
                reinterpret_cast<unsigned char*>(packetBytes.data()), packetBytes.size(),
                &transferred, kHidTransferTimeoutMs);
#endif
            if (result == 0 && transferred == packetBytes.size())
                break;

            const bool transient = transientTransfer(result, transferred, packetBytes.size());
            if (!transient || attempt == kHidTransientRetries)
                break;

            // Ordered initialization and cover segments are not expendable.
            // Keep their bounded retry even while newer status is pending.
#if defined(BROCKDJ_HAS_LIBUSB) && defined(Q_OS_LINUX)
            if (result == LIBUSB_ERROR_PIPE)
                libusb_clear_halt(m_handle, m_outEndpoint);
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(2 << attempt));
        }

        if (displaySequence != 0) {
            const auto elapsedUsec = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - writeStarted).count());
            auto worst = m_worstDisplayWriteUsec.load(std::memory_order_relaxed);
            while (elapsedUsec > worst
                   && !m_worstDisplayWriteUsec.compare_exchange_weak(
                       worst, elapsedUsec, std::memory_order_relaxed)) {}
        }

        if (result == 0 && transferred == packetBytes.size()) {
            if (!deliveredFirstReport) {
                deliveredFirstReport = true;
                m_firstHidReportPending.store(true, std::memory_order_release);
            }
            consecutiveDroppedPackets = 0;
            const int reportDeck = static_cast<unsigned char>(packetBytes[0]) >> 4;
            if (reportDeck >= 1 && reportDeck <= 4) {
                if (enableLiveEpoch) {
                    std::lock_guard lock(m_hidWriteMutex);
                    m_hidLoadFences[reportDeck].delivered(*enableLiveEpoch);
                }
                if (packetBytes[1] == char(0x30)) {
                    std::lock_guard lock(m_hidWriteMutex);
                    m_deliveredCueReports[reportDeck] = packetBytes;
                    m_latestHidDisplayPackets.clearDeck(reportDeck);
                } else if (displaySequence != 0) {
                    std::lock_guard lock(m_hidWriteMutex);
                    m_deliveredLiveReports[reportDeck] = packetBytes;
                    m_liveReportSentMs[reportDeck] = QDateTime::currentMSecsSinceEpoch();
                }
            }
            if (packetBytes[1] == char(0x2f)) {
                const int deck = static_cast<unsigned char>(packetBytes[0]) >> 4;
                const auto le16 = [&](int offset) {
                    return static_cast<unsigned char>(packetBytes[offset])
                        | (static_cast<unsigned char>(packetBytes[offset + 1]) << 8);
                };
                if (deck >= 1 && deck <= 4) {
                    const int fragment = le16(2);
                    if (fragment == 1)
                        pendingGridEntries[deck] = le16(6);
                    if (fragment == le16(4))
                        m_deliveredGridEntries[deck].store(pendingGridEntries[deck], std::memory_order_release);
                }
            }
            if (packetBytes[1] == char(0x39)) {
                const int deck = static_cast<unsigned char>(packetBytes[0]) >> 4;
                const int fragment = static_cast<unsigned char>(packetBytes[2]) - 1;
                if (deck >= 1 && deck <= 4 && fragment >= 0 && fragment < kXx39Fragments) {
                    auto& reports = pendingPadReports[deck];
                    reports[fragment] = packetBytes;
                    if (fragment == kXx39Fragments - 1) {
                        std::lock_guard lock(m_hidWriteMutex);
                        m_lastPadReports[deck] = reports;
                    }
                }
            }
            if (packetBytes.at(1) == char(0x30)
                || (packetBytes.at(1) == char(0x33)
                    && packetBytes.at(2) == packetBytes.at(4))) {
                qInfo() << "[DDJ-FLX10] HID delivered"
                        << (packetBytes.at(1) == char(0x30) ? "track-load report" : "complete cover")
                        << "deck byte" << static_cast<unsigned char>(packetBytes.at(0));
            }
            if (displaySequence != 0) {
                m_displayFramesSent.fetch_add(1, std::memory_order_relaxed);
                m_lastDisplaySequence.store(displaySequence, std::memory_order_relaxed);
            }
            continue;
        }

        if (displaySequence != 0) {
            m_displayWriteFailures.fetch_add(1, std::memory_order_relaxed);
            if (transferTimedOut(result))
                m_displayWriteTimeouts.fetch_add(1, std::memory_order_relaxed);
        }

        const bool transient = transientTransfer(result, transferred, packetBytes.size());
        const bool repeatable = !enableLiveEpoch && (displaySequence != 0
            || (packetBytes.at(1) == char(0x36) && m_activeHidBatch == 0));
        // Do not advertise a healthy connection forever when a driver accepts
        // the open but every report times out. Let the normal hotplug retry it.
        if (transient && repeatable && ++consecutiveDroppedPackets < 32) {
            m_hidStateRefreshPending.store(true, std::memory_order_release);
            if (consecutiveDroppedPackets == 1
                || (consecutiveDroppedPackets & (consecutiveDroppedPackets - 1)) == 0) {
                qWarning() << "[DDJ-FLX10] transient HID transfer dropped after retries"
                           << result << transferred << "consecutive" << consecutiveDroppedPackets;
            }
            continue;
        }

        qWarning() << "[DDJ-FLX10] HID report failed" << packetBytes.left(2).toHex()
                   << result << transferred;
        m_hidWriteError.store(result, std::memory_order_release);
        m_hidWriteTransferred.store(transferred, std::memory_order_release);
        m_hidWriteHealthy.store(false, std::memory_order_release);
        m_hidWriteFailurePending.store(true, std::memory_order_release);
        std::lock_guard lock(m_hidWriteMutex);
        m_hidWriteQueue.clear();
        m_latestHidDisplayPackets.clear();
        return;
    }
}

void DDJFLX10Controller::reportHidWriteFailure()
{
    if (!m_hidWriteFailurePending.exchange(false, std::memory_order_acq_rel))
        return;

    const int result = m_hidWriteError.load(std::memory_order_acquire);
    const int transferred = m_hidWriteTransferred.load(std::memory_order_acquire);
    qWarning() << "[DDJ-FLX10] HID writer stopped after transfer failure" << result << transferred;
    m_connectionFailure = flx10::ConnectionFailure::Transient;
    stop(false);
#if defined(Q_OS_MACOS)
    setStatus(QStringLiteral("DDJ-FLX10: macOS HID output stopped (0x%1, %2 bytes). Reconnect, close other DJ apps and Refresh; verify the vendor driver is active. Driver-hidden HID or firmware requiring additional activation is unsupported. Audio/MIDI were not detached.")
                  .arg(static_cast<quint32>(result), 8, 16, QLatin1Char('0'))
                  .arg(transferred));
#elif defined(BROCKDJ_FLX10_HAS_WIN_HID)
    setStatus(tr("DDJ-FLX10: Windows HID display transfer failed (%1, %2 bytes). Reconnect the controller or use Retry.")
                  .arg(result).arg(transferred));
#else
    setStatus(QStringLiteral("DDJ-FLX10: display transfer failed (%1, %2 bytes). Reconnect the controller or use Refresh.")
                  .arg(QString::fromLatin1(libusb_error_name(result)))
                  .arg(transferred));
#endif
}

#endif
