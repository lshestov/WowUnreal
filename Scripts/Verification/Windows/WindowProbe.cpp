#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
void Require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void Check(HRESULT result, const char* operation)
{
    if (FAILED(result)) {
        char message[160];
        std::snprintf(message, sizeof(message), "%s failed with HRESULT 0x%08lx", operation, static_cast<unsigned long>(result));
        throw std::runtime_error(message);
    }
}

int64_t Qpc()
{
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}

int64_t Frequency()
{
    LARGE_INTEGER value{};
    Require(QueryPerformanceFrequency(&value) != 0, "QueryPerformanceFrequency failed");
    return value.QuadPart;
}

std::string Utf8(const wchar_t* text)
{
    const auto length = static_cast<int>(wcslen(text));
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    if (size) WideCharToMultiByte(CP_UTF8, 0, text, length, result.data(), size, nullptr, nullptr);
    return result;
}

std::string QuoteCsv(const wchar_t* text)
{
    std::string result = "\"";
    for (char ch : Utf8(text)) {
        if (ch == '"') result += '"';
        result += ch;
    }
    return result + '"';
}

MONITORINFOEXW MonitorInfo(HMONITOR monitor)
{
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    Require(GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO*>(&info)) != 0, "GetMonitorInfo failed");
    return info;
}

void Displays()
{
    UINT32 pathCount = 0, modeCount = 0;
    UINT32 flags = QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE | QDC_VIRTUAL_REFRESH_RATE_AWARE;
    LONG status = ERROR_INSUFFICIENT_BUFFER;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    for (int attempt = 0; attempt < 4 && status == ERROR_INSUFFICIENT_BUFFER; ++attempt) {
        status = GetDisplayConfigBufferSizes(flags, &pathCount, &modeCount);
        if (status == ERROR_INVALID_PARAMETER && flags != QDC_ONLY_ACTIVE_PATHS) {
            flags = QDC_ONLY_ACTIVE_PATHS;
            status = ERROR_INSUFFICIENT_BUFFER;
            continue;
        }
        Require(status == ERROR_SUCCESS, "GetDisplayConfigBufferSizes failed");
        paths.resize(pathCount);
        modes.resize(modeCount);
        status = QueryDisplayConfig(flags, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
        if (status == ERROR_INVALID_PARAMETER && flags != QDC_ONLY_ACTIVE_PATHS) {
            flags = QDC_ONLY_ACTIVE_PATHS;
            status = ERROR_INSUFFICIENT_BUFFER;
        }
    }
    if (status != ERROR_SUCCESS) {
        std::fprintf(stderr, "QueryDisplayConfig status=%ld\n", status);
        throw std::runtime_error("QueryDisplayConfig is unavailable in this session");
    }
    Require(pathCount != 0, "No active display paths");
    std::puts("Display,Monitor,Width,Height,GdiHz,PathRefreshNum,PathRefreshDen,SignalRefreshNum,SignalRefreshDen,Connection,ScanlineOrdering,DynamicRefreshAware");
    for (UINT32 i = 0; i < pathCount; ++i) {
        const auto& path = paths[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), path.sourceInfo.adapterId, path.sourceInfo.id};
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), path.targetInfo.adapterId, path.targetInfo.id};
        Require(DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS, "Cannot find the active GDI display name");
        DisplayConfigGetDeviceInfo(&target.header);
        DEVMODEW current{};
        current.dmSize = sizeof(current);
        Require(EnumDisplaySettingsW(source.viewGdiDeviceName, ENUM_CURRENT_SETTINGS, &current) != 0, "Cannot read the active GDI mode");
        const UINT32 targetMode = path.flags & DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE
            ? path.targetInfo.targetModeInfoIdx : path.targetInfo.modeInfoIdx;
        DISPLAYCONFIG_RATIONAL signal{};
        if (targetMode < modeCount && modes[targetMode].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) {
            signal = modes[targetMode].targetMode.targetVideoSignalInfo.vSyncFreq;
        }
        std::printf("%s,%s,%lu,%lu,%lu,%u,%u,%u,%u,%d,%d,%d\n",
            QuoteCsv(source.viewGdiDeviceName).c_str(), QuoteCsv(target.monitorFriendlyDeviceName).c_str(),
            current.dmPelsWidth, current.dmPelsHeight, current.dmDisplayFrequency,
            path.targetInfo.refreshRate.Numerator, path.targetInfo.refreshRate.Denominator,
            signal.Numerator, signal.Denominator, path.targetInfo.outputTechnology,
            path.targetInfo.scanLineOrdering, (flags & QDC_VIRTUAL_REFRESH_RATE_AWARE) != 0);
    }
}

void SupportedModes()
{
    std::puts("Display,Width,Height,GdiHz");
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD adapter = 0; EnumDisplayDevicesW(nullptr, adapter, &device, 0); ++adapter) {
        if (!(device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        for (DWORD index = 0; EnumDisplaySettingsW(device.DeviceName, index, &mode); ++index) {
            std::printf("%s,%lu,%lu,%lu\n", QuoteCsv(device.DeviceName).c_str(),
                mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency);
        }
    }
}

void Adapters()
{
    ComPtr<IDXGIFactory1> factory;
    Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
    std::puts("Adapter,VendorId,DeviceId,DedicatedVideoBytes,Software");
    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter1> adapter;
        const HRESULT result = factory->EnumAdapters1(index, &adapter);
        if (result == DXGI_ERROR_NOT_FOUND) return;
        Check(result, "EnumAdapters1");
        DXGI_ADAPTER_DESC1 desc{};
        Check(adapter->GetDesc1(&desc), "GetDesc1");
        std::printf("%s,%04x,%04x,%zu,%d\n", QuoteCsv(desc.Description).c_str(), desc.VendorId, desc.DeviceId,
            desc.DedicatedVideoMemory, (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0);
    }
}

POINT VisibleClientCenter(HWND window, DWORD pid)
{
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    Require(owner == pid && IsWindowVisible(window) && !IsIconic(window),
        "Expected the disposable client window to stay visible");
    RECT rect{};
    Require(GetClientRect(window, &rect) && rect.right > 200 && rect.bottom > 200, "Client rect is unavailable");
    POINT center{rect.right / 2, rect.bottom / 2};
    Require(ClientToScreen(window, &center) && GetAncestor(WindowFromPoint(center), GA_ROOT) == window,
        "The response marker is covered or outside the client window");
    return center;
}

enum class Color { None, Red, Green };

struct Frame
{
    Color color = Color::None;
    int64_t present = 0;
    UINT accumulated = 0;
};

class DesktopSampler
{
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIOutputDuplication> duplication;
    ComPtr<ID3D11Texture2D> staging;
    D3D11_BOX region{};

public:
    DesktopSampler(HMONITOR monitor, POINT center)
    {
        ComPtr<IDXGIFactory1> factory;
        Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        for (UINT a = 0; !duplication; ++a) {
            ComPtr<IDXGIAdapter1> adapter;
            const HRESULT result = factory->EnumAdapters1(a, &adapter);
            if (result == DXGI_ERROR_NOT_FOUND) break;
            Check(result, "EnumAdapters1");
            for (UINT o = 0; !duplication; ++o) {
                ComPtr<IDXGIOutput> output;
                const HRESULT outputResult = adapter->EnumOutputs(o, &output);
                if (outputResult == DXGI_ERROR_NOT_FOUND) break;
                Check(outputResult, "EnumOutputs");
                DXGI_OUTPUT_DESC desc{};
                Check(output->GetDesc(&desc), "GetDesc");
                if (desc.Monitor != monitor || !desc.AttachedToDesktop) continue;
                Require(desc.Rotation == DXGI_MODE_ROTATION_IDENTITY, "Use an unrotated output for this sample");
                const RECT& rect = desc.DesktopCoordinates;
                Require(center.x >= rect.left + 1 && center.x < rect.right - 1 &&
                    center.y >= rect.top + 1 && center.y < rect.bottom - 1, "The marker is outside the monitored output");
                const UINT x = center.x - rect.left, y = center.y - rect.top;
                region = {x - 1, y - 1, 0, x + 2, y + 2, 1};
                ComPtr<ID3D11Device> device;
                Check(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                    nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "D3D11CreateDevice");
                ComPtr<IDXGIOutput1> output1;
                Check(output.As(&output1), "IDXGIOutput1");
                Check(output1->DuplicateOutput(device.Get(), &duplication), "DuplicateOutput");
                D3D11_TEXTURE2D_DESC sample{};
                sample.Width = 3;
                sample.Height = 3;
                sample.MipLevels = sample.ArraySize = sample.SampleDesc.Count = 1;
                sample.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                sample.Usage = D3D11_USAGE_STAGING;
                sample.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                Check(device->CreateTexture2D(&sample, nullptr, &staging), "CreateTexture2D");
            }
        }
        Require(duplication != nullptr, "No DXGI Desktop Duplication output matches the game window");
    }

    Frame Read()
    {
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        const HRESULT result = duplication->AcquireNextFrame(20, &info, &resource);
        if (result == DXGI_ERROR_WAIT_TIMEOUT) return {};
        Check(result, "AcquireNextFrame");
        struct Release
        {
            IDXGIOutputDuplication* output;
            ~Release() { output->ReleaseFrame(); }
        } release{duplication.Get()};
        if (!info.LastPresentTime.QuadPart || info.ProtectedContentMaskedOut) return {};
        ComPtr<ID3D11Texture2D> texture;
        Check(resource.As(&texture), "ID3D11Texture2D");
        resource.Reset();
        context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture.Get(), 0, &region);
        D3D11_MAPPED_SUBRESOURCE map{};
        Check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "Map marker pixels");
        int red = 0, green = 0;
        for (int y = 0; y < 3; ++y) {
            const auto* row = static_cast<const uint8_t*>(map.pData) + y * map.RowPitch;
            for (int x = 0; x < 3; ++x) {
                const auto* p = row + x * 4;
                if (p[2] >= 180 && p[1] < 65 && p[0] < 65) ++red;
                if (p[1] >= 180 && p[2] < 65 && p[0] < 65) ++green;
            }
        }
        context->Unmap(staging.Get(), 0);
        return {red == 9 ? Color::Red : green == 9 ? Color::Green : Color::None,
            info.LastPresentTime.QuadPart, info.AccumulatedFrames};
    }
};

void Samples(DWORD pid, int trials, const wchar_t* destination, bool requireForeground)
{
    struct Client { DWORD pid; HWND window; } requested{pid, nullptr};
    EnumWindows([](HWND candidate, LPARAM opaque) -> BOOL {
        auto& client = *reinterpret_cast<Client*>(opaque);
        DWORD owner = 0;
        GetWindowThreadProcessId(candidate, &owner);
        RECT rect{};
        if (owner == client.pid && IsWindowVisible(candidate) && GetClientRect(candidate, &rect)
            && rect.right == 1280 && rect.bottom == 900 && !IsIconic(candidate))
        {
            client.window = candidate;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&requested));
    const HWND window = requested.window;
    Require(window != nullptr, "Expected a visible 1280x900 client of this PID");
    struct RestoreZOrder
    {
        HWND lowered = nullptr;
        ~RestoreZOrder()
        {
            if (lowered && IsWindow(lowered))
                SetWindowPos(lowered, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    } restore;
    if (requireForeground)
    {
        std::fprintf(stderr, "Waiting up to 15 seconds for the disposable client to be foreground.\n");
        const int64_t deadline = Qpc() + 15 * Frequency();
        while (IsWindow(window) && GetForegroundWindow() != window && Qpc() < deadline) Sleep(50);
        Require(GetForegroundWindow() == window, "Fixture did not become foreground for matched latency");
    }
    else if (GetForegroundWindow() != window && !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST))
    {
        // Raise only the disposable client, without requesting activation or focus.
        Require(SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE, "Cannot display the test marker");
        restore.lowered = window;
        Sleep(400);
    }
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
    const POINT center = VisibleClientCenter(window, pid);
    const auto monitorInfo = MonitorInfo(monitor);
    const auto checkStillVisible = [&] {
        const POINT now = VisibleClientCenter(window, pid);
        Require(now.x == center.x && now.y == center.y, "The client window moved during measurement");
        Require(!requireForeground || GetForegroundWindow() == window, "Fixture left the foreground during matched latency");
    };
    std::fprintf(stderr, "Foreground client at start: %i\n", int(GetForegroundWindow() == window));
    DesktopSampler sampler(monitor, center);
    const int64_t frequency = Frequency();
    Frame lastKnown;
    const int64_t readyDeadline = Qpc() + 5 * frequency;
    do {
        checkStillVisible();
        lastKnown = sampler.Read();
    } while (lastKnown.color == Color::None && Qpc() < readyDeadline);
    Require(lastKnown.color == Color::Red, "Cannot see the red game marker in the client center");

    std::ofstream output(destination);
    Require(output.good(), "Cannot open the result CSV");
    output << "PID,Display,Trial,QpcFrequency,InputBeforeQpc,InputAfterQpc,DesktopUpdateQpc,SampleQpc,"
        "AccumulatedSinceInput,Color,Status,LastOldDesktopQpc,UpdatesBetweenColors,UnknownUpdatesBetweenColors,Foreground\n";
    std::mt19937 random(5002);
    std::uniform_int_distribution<int> interval(105, 235);
    const LPARAM key = LPARAM(1) | (LPARAM(MapVirtualKeyW(VK_F9, MAPVK_VK_TO_VSC)) << 16);
    for (int trial = 1; trial <= trials; ++trial) {
        const auto color = lastKnown.color;
        UINT updatesBetweenColors = 0, unknownUpdates = 0;
        const auto recordFrame = [&](const Frame& frame) {
            if (frame.present <= lastKnown.present) return;
            if (frame.color == color) {
                lastKnown = frame;
                updatesBetweenColors = 0;
                unknownUpdates = 0;
            } else {
                updatesBetweenColors += frame.accumulated;
                if (frame.color == Color::None) unknownUpdates += frame.accumulated;
            }
        };
        const int64_t idleUntil = Qpc() + frequency * interval(random) / 1000;
        do {
            checkStillVisible();
            const Frame idle = sampler.Read();
            Require(idle.color == Color::None || idle.color == color, "The marker changed outside an input trial");
            recordFrame(idle);
        } while (Qpc() < idleUntil);

        checkStillVisible();
        const int64_t before = Qpc();
        const BOOL sent = PostMessageW(window, WM_KEYDOWN, VK_F9, key);
        const int64_t after = Qpc();
        const bool foreground = GetForegroundWindow() == window;
        Require(sent != 0 && PostMessageW(window, WM_KEYUP, VK_F9, key | 0xc0000000) != 0, "Could not post a complete F9 key press");
        const auto expected = color == Color::Red ? Color::Green : Color::Red;
        Frame firstResponse;
        do {
            checkStillVisible();
            const Frame frame = sampler.Read();
            Require(frame.color != expected || frame.present >= before, "The new color appeared before its key message");
            recordFrame(frame);
            if (frame.color == expected && frame.present >= before) firstResponse = frame;
        } while (firstResponse.color == Color::None && Qpc() < before + 2 * frequency);
        const char* status = firstResponse.color == Color::None ? "timeout" :
            updatesBetweenColors == 1 && unknownUpdates == 0 ? "single-frame" : "bounded";
        output << pid << ',' << QuoteCsv(monitorInfo.szDevice) << ',' << trial << ',' << frequency << ',' << before << ',' << after
            << ',' << firstResponse.present << ',' << Qpc() << ',' << firstResponse.accumulated << ','
            << (expected == Color::Red ? "red" : "green") << ',' << status << ',' << lastKnown.present << ','
            << updatesBetweenColors << ',' << unknownUpdates << ',' << foreground << '\n';
        output.flush();
        Require(firstResponse.color != Color::None, "Timed out waiting for the rendered response to F9");
        lastKnown = firstResponse;
    }
    checkStillVisible();
    std::fprintf(stderr, "Foreground client at end: %i\n", int(GetForegroundWindow() == window));
    const LPARAM quitKey = LPARAM(1) | (LPARAM(MapVirtualKeyW(VK_F10, MAPVK_VK_TO_VSC)) << 16);
    Require(PostMessageW(window, WM_KEYDOWN, VK_F10, quitKey) != 0 &&
        PostMessageW(window, WM_KEYUP, VK_F10, quitKey | 0xc0000000) != 0, "Could not request clean exit from the client fixture");
}
}

int wmain(int argc, wchar_t** argv)
{
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (argc == 2 && std::wstring(argv[1]) == L"--displays") Displays();
        else if (argc == 2 && std::wstring(argv[1]) == L"--modes") SupportedModes();
        else if (argc == 2 && std::wstring(argv[1]) == L"--adapters") Adapters();
        else if (argc == 5 && (std::wstring(argv[1]) == L"--measure" || std::wstring(argv[1]) == L"--measure-paired")) {
            const auto pid = std::stoul(argv[2]);
            const auto trials = std::stoi(argv[3]);
            Require(pid > 0 && pid <= std::numeric_limits<DWORD>::max() && trials >= 1 && trials <= 500,
                "Specify a valid client PID and between 1 and 500 trials");
            Samples(static_cast<DWORD>(pid), trials, argv[4], std::wstring(argv[1]) == L"--measure-paired");
        } else {
            std::fputs("Usage: WindowProbe --displays | --modes | --adapters | --measure PID TRIALS CSV | --measure-paired PID TRIALS CSV\n", stderr);
            return 2;
        }
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
