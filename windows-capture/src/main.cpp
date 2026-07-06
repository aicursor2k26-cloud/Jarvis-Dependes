// Milestone 1: локальный тест захвата экрана.
// Захватывает центральные 256x256 пикселей рабочего стола через
// DXGI Desktop Duplication API и сразу рисует их в окне 256x256.
// Сеть/iPhone здесь ещё не участвуют - это проверка самого захвата.

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <cstdio>
#include <string>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace {

const int kCaptureSize = 256;
HWND g_hwnd = nullptr;

struct Capture {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIOutputDuplication* duplication = nullptr;
    IDXGISwapChain* swapChain = nullptr;
    RECT sourceBox{}; // область в координатах рабочего стола, которую вырезаем

    ~Capture() {
        if (duplication) duplication->Release();
        if (swapChain) swapChain->Release();
        if (context) context->Release();
        if (device) device->Release();
    }
};

bool InitCapture(Capture& cap, HWND hwnd) {
    HRESULT hr;

    D3D_FEATURE_LEVEL featureLevel;
    hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        nullptr, 0, D3D11_SDK_VERSION,
        &cap.device, &featureLevel, &cap.context);
    if (FAILED(hr)) { fprintf(stderr, "D3D11CreateDevice failed: 0x%08lx\n", hr); return false; }

    IDXGIDevice* dxgiDevice = nullptr;
    cap.device->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
    IDXGIAdapter* adapter = nullptr;
    dxgiDevice->GetAdapter(&adapter);
    dxgiDevice->Release();

    IDXGIOutput* output = nullptr;
    hr = adapter->EnumOutputs(0, &output);
    if (FAILED(hr)) { fprintf(stderr, "EnumOutputs failed: 0x%08lx\n", hr); return false; }

    DXGI_OUTPUT_DESC outputDesc;
    output->GetDesc(&outputDesc);
    RECT desktop = outputDesc.DesktopCoordinates;
    LONG cx = (desktop.left + desktop.right) / 2;
    LONG cy = (desktop.top + desktop.bottom) / 2;
    cap.sourceBox = { cx - kCaptureSize / 2, cy - kCaptureSize / 2,
                       cx + kCaptureSize / 2, cy + kCaptureSize / 2 };

    IDXGIOutput1* output1 = nullptr;
    output->QueryInterface(IID_PPV_ARGS(&output1));
    output->Release();
    hr = output1->DuplicateOutput(cap.device, &cap.duplication);
    output1->Release();
    if (FAILED(hr)) {
        fprintf(stderr, "DuplicateOutput failed: 0x%08lx (запусти без второго GPU/RDP, "
                        "и не из-под администратора при обычном пользователе)\n", hr);
        return false;
    }

    IDXGIFactory* factory = nullptr;
    adapter->GetParent(IID_PPV_ARGS(&factory));
    adapter->Release();

    DXGI_SWAP_CHAIN_DESC scDesc{};
    scDesc.BufferDesc.Width = kCaptureSize;
    scDesc.BufferDesc.Height = kCaptureSize;
    scDesc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.BufferDesc.RefreshRate = { 0, 1 };
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.OutputWindow = hwnd;
    scDesc.Windowed = TRUE;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    // GDI_COMPATIBLE нужен, чтобы рисовать текст (fps/latency) поверх кадра через GetDC.
    // Требует "старую" модель DISCARD - с современной FLIP-моделью GDI-интероп не работает.
    scDesc.Flags = DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE;

    hr = factory->CreateSwapChain(cap.device, &scDesc, &cap.swapChain);
    factory->Release();
    if (FAILED(hr)) { fprintf(stderr, "CreateSwapChain failed: 0x%08lx\n", hr); return false; }

    return true;
}

void DrawOverlay(ID3D11Texture2D* backBuffer, const wchar_t* text) {
    IDXGISurface1* surface1 = nullptr;
    if (FAILED(backBuffer->QueryInterface(IID_PPV_ARGS(&surface1)))) return;

    HDC hdc;
    if (SUCCEEDED(surface1->GetDC(FALSE, &hdc))) {
        RECT bgRect{ 0, 0, kCaptureSize, 18 };
        HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(hdc, &bgRect, brush);
        DeleteObject(brush);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 255, 0));
        TextOutW(hdc, 4, 2, text, (int)wcslen(text));

        surface1->ReleaseDC(nullptr);
    }
    surface1->Release();
}

// Возвращает: было ли получено НОВОЕ изображение экрана (для честной метрики fps/latency),
// и текущую задержку в мс (время между реальным обновлением экрана системой и этим кадром).
bool CaptureFrame(Capture& cap, double& outLatencyMs, const wchar_t* overlayText) {
    IDXGIResource* desktopResource = nullptr;
    DXGI_OUTDUPL_FRAME_INFO frameInfo{};

    HRESULT hr = cap.duplication->AcquireNextFrame(500, &frameInfo, &desktopResource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return false;
    if (FAILED(hr)) {
        fprintf(stderr, "AcquireNextFrame failed: 0x%08lx\n", hr);
        return false;
    }

    ID3D11Texture2D* desktopTex = nullptr;
    desktopResource->QueryInterface(IID_PPV_ARGS(&desktopTex));
    desktopResource->Release();

    ID3D11Texture2D* backBuffer = nullptr;
    cap.swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));

    D3D11_BOX box{};
    box.left = (UINT)cap.sourceBox.left;
    box.top = (UINT)cap.sourceBox.top;
    box.front = 0;
    box.right = (UINT)cap.sourceBox.right;
    box.bottom = (UINT)cap.sourceBox.bottom;
    box.back = 1;

    cap.context->CopySubresourceRegion(backBuffer, 0, 0, 0, 0, desktopTex, 0, &box);
    desktopTex->Release();

    bool isNewFrame = frameInfo.LastPresentTime.QuadPart != 0;
    if (isNewFrame) {
        LARGE_INTEGER freq, now;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&now);
        double deltaTicks = (double)(now.QuadPart - frameInfo.LastPresentTime.QuadPart);
        outLatencyMs = deltaTicks * 1000.0 / (double)freq.QuadPart;
    }

    DrawOverlay(backBuffer, overlayText);
    backBuffer->Release();

    cap.swapChain->Present(0, 0);
    cap.duplication->ReleaseFrame();
    return isNewFrame;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

HWND CreateCaptureWindow(HINSTANCE hInstance) {
    WNDCLASS wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"CaptureTestWindow";
    RegisterClass(&wc);

    RECT rect{ 0, 0, kCaptureSize, kCaptureSize };
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX, FALSE);

    return CreateWindowEx(
        0, wc.lpszClassName, L"Capture Test",
        (WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX),
        CW_USEDEFAULT, CW_USEDEFAULT,
        rect.right - rect.left, rect.bottom - rect.top,
        nullptr, nullptr, hInstance, nullptr);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    g_hwnd = CreateCaptureWindow(hInstance);
    if (!g_hwnd) return 1;
    ShowWindow(g_hwnd, SW_SHOW);

    Capture cap;
    if (!InitCapture(cap, g_hwnd)) {
        MessageBoxA(g_hwnd, "Не удалось инициализировать Desktop Duplication API. Смотри консоль.", "Ошибка", MB_OK);
        return 1;
    }

    int frameCount = 0;
    double lastLatencyMs = 0;
    wchar_t overlayText[128] = L"FPS: -- | Latency: -- ms";
    LARGE_INTEGER freq, fpsWindowStart;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&fpsWindowStart);

    MSG msg{};
    bool running = true;
    while (running) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (!running) break;

        double latencyMs = 0;
        bool isNew = CaptureFrame(cap, latencyMs, overlayText);
        if (isNew) {
            lastLatencyMs = latencyMs;
            frameCount++;
        }

        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        double elapsedSec = (double)(now.QuadPart - fpsWindowStart.QuadPart) / freq.QuadPart;
        if (elapsedSec >= 1.0) {
            swprintf(overlayText, 128, L"FPS: %.1f | Latency: %.1f ms",
                      frameCount / elapsedSec, lastLatencyMs);
            frameCount = 0;
            fpsWindowStart = now;
        }
    }

    return 0;
}
