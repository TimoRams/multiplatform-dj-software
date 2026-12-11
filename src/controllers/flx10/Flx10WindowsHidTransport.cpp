#include "Flx10WindowsHidTransport.h"
#include "Flx10ControllerIdentity.h"
#include "Flx10HidReport.h"
#include "Flx10Protocol.h"

#include <QStringList>
#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}
#include <mmsystem.h>

#include <cstddef>
#include <vector>

using namespace flx10_protocol;

namespace {
QStringList displayPaths()
{
    GUID guid{};
    HidD_GetHidGuid(&guid);
    const auto devices = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE)
        return {};
    QStringList paths;
    for (DWORD i = 0;; ++i) {
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        if (!SetupDiEnumDeviceInterfaces(devices, nullptr, &guid, i, &iface))
            break;
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(devices, &iface, nullptr, 0, &needed, nullptr);
        if (needed < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            continue;
        std::vector<std::byte> bytes(needed);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(bytes.data());
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(devices, &iface, detail, needed, nullptr, nullptr))
            continue;
        const auto path = QString::fromWCharArray(detail->DevicePath);
        if (path.contains(QStringLiteral("vid_2b73&pid_0041&mi_05"), Qt::CaseInsensitive))
            paths.append(path);
    }
    SetupDiDestroyDeviceInfoList(devices);
    paths.sort(Qt::CaseInsensitive);
    return paths;
}
} // namespace

struct Flx10WindowsHidTransport::Impl {
    HANDLE device = INVALID_HANDLE_VALUE;
    HANDLE event = nullptr;
    ~Impl() {
        if (device != INVALID_HANDLE_VALUE) CloseHandle(device);
        if (event) CloseHandle(event);
    }
};

Flx10WindowsHidTransport::Flx10WindowsHidTransport() : m_impl(std::make_unique<Impl>()) {}
Flx10WindowsHidTransport::~Flx10WindowsHidTransport() = default;

QString Flx10WindowsHidTransport::deviceSignature()
{
    return displayPaths().join(QLatin1Char(','));
}

bool Flx10WindowsHidTransport::hasAudioOutput()
{
    for (UINT i = 0, count = waveOutGetNumDevs(); i < count; ++i) {
        WAVEOUTCAPSW caps{};
        if (waveOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR
            && flx10::looksLikeControllerName(QString::fromWCharArray(caps.szPname)))
            return true;
    }
    return false;
}

bool Flx10WindowsHidTransport::open(QString& error, flx10::ConnectionFailure& failure)
{
    const auto paths = displayPaths();
    if (paths.size() != 1) {
        failure = paths.isEmpty() ? flx10::ConnectionFailure::Absent : flx10::ConnectionFailure::Ambiguous;
        error = paths.isEmpty() ? QStringLiteral("DDJ-FLX10: Windows HID display interface 5 not found.")
                                : QStringLiteral("DDJ-FLX10: Multiple HID display endpoints found. Connect one controller.");
        return false;
    }

    m_impl->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_impl->event) {
        const auto code = GetLastError();
        failure = flx10::ConnectionFailure::Transient;
        error = QStringLiteral("DDJ-FLX10: Windows could not create a HID I/O event (%1).").arg(code);
        return false;
    }
    m_impl->device = CreateFileW(reinterpret_cast<LPCWSTR>(paths.first().utf16()), GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OVERLAPPED, nullptr);
    if (m_impl->device == INVALID_HANDLE_VALUE) {
        const auto code = GetLastError();
        failure = code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION
            ? flx10::ConnectionFailure::Denied : flx10::ConnectionFailure::Transient;
        error = QStringLiteral("DDJ-FLX10: Windows could not open the HID display (%1).").arg(code);
        return false;
    }
    HIDD_ATTRIBUTES attributes{};
    attributes.Size = sizeof(attributes);
    PHIDP_PREPARSED_DATA parsed = nullptr;
    if (HidD_GetAttributes(m_impl->device, &attributes)
        && attributes.VendorID == kVid && attributes.ProductID == kPid
        && HidD_GetPreparsedData(m_impl->device, &parsed)) {
        HIDP_CAPS caps{};
        std::array<char, kHidPacketSize + 1> report{};
        const bool compatible = HidP_GetCaps(parsed, &caps) == HIDP_STATUS_SUCCESS
            && caps.OutputReportByteLength == report.size()
            && HidP_InitializeReportForID(HidP_Output, 0, parsed, report.data(), report.size()) == HIDP_STATUS_SUCCESS;
        HidD_FreePreparsedData(parsed);
        if (compatible)
            return true;
    }
    failure = flx10::ConnectionFailure::Denied;
    error = QStringLiteral("DDJ-FLX10: Unexpected Windows HID output report layout.");
    return false;
}

int Flx10WindowsHidTransport::write(const QByteArray& packet, int& transferred)
{
    transferred = 0;
    const auto report = windowsScreenReport(packet);
    if (!report)
        return ERROR_INVALID_DATA;

    ResetEvent(m_impl->event);
    OVERLAPPED operation{};
    operation.hEvent = m_impl->event;
    DWORD written = 0;
    if (!WriteFile(m_impl->device, report->data(), report->size(), &written, &operation)) {
        const auto startError = GetLastError();
        if (startError != ERROR_IO_PENDING)
            return static_cast<int>(startError);
        if (!GetOverlappedResultEx(m_impl->device, &operation, &written, kHidTransferTimeoutMs, FALSE)) {
            const auto finishError = GetLastError();
            if (finishError == WAIT_TIMEOUT) {
                CancelIoEx(m_impl->device, &operation);
                GetOverlappedResult(m_impl->device, &operation, &written, TRUE);
            }
            return static_cast<int>(finishError);
        }
    }
    transferred = written > 0 ? static_cast<int>(written - 1) : 0;
    return 0;
}
