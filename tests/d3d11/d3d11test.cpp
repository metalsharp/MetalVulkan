// D3D11 functional tests of DXVK on MoltenVK: d3d11test.exe [test...], all of them without arguments.
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <cstdio>
#include <cstring>

#define HR(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("  %s:%d: %s: 0x%08lx\n", __FILE__, __LINE__, #x, (unsigned long)hr_); return false; } } while (0)

static ID3D11Device *device;
static ID3D11DeviceContext *context;

static ID3D11Buffer *buffer(UINT size, D3D11_USAGE usage, UINT bind, UINT cpu, UINT misc, const void *data = nullptr)
{
    D3D11_BUFFER_DESC desc = { size, usage, bind, cpu, misc, 0 };
    D3D11_SUBRESOURCE_DATA init = { data };
    ID3D11Buffer *b = nullptr;
    device->CreateBuffer(&desc, data ? &init : nullptr, &b);
    return b;
}

// A deferred context's copy into a staging texture: Map after ExecuteCommandList waits for it.
static bool test_deferred_map()
{
    enum { SIZE = 1024, RUNS = 100 };
    D3D11_TEXTURE2D_DESC desc = { SIZE, SIZE, 1, 1, DXGI_FORMAT_R32_UINT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET };
    ID3D11Texture2D *source, *staging;
    ID3D11RenderTargetView *view;
    ID3D11DeviceContext *deferred;
    HR(device->CreateTexture2D(&desc, nullptr, &source));
    HR(device->CreateRenderTargetView(source, nullptr, &view));
    desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HR(device->CreateTexture2D(&desc, nullptr, &staging));
    HR(device->CreateDeferredContext(0, &deferred));
    int stale = 0;
    for (int i = 1; i <= RUNS; i++) {
        FLOAT color[4] = { (FLOAT)i };
        ID3D11CommandList *list;
        deferred->ClearRenderTargetView(view, color);
        deferred->CopyResource(staging, source);
        HR(deferred->FinishCommandList(FALSE, &list));
        context->ExecuteCommandList(list, FALSE);
        list->Release();
        D3D11_MAPPED_SUBRESOURCE map;
        HR(context->Map(staging, 0, D3D11_MAP_READ, 0, &map));
        const UINT *last = (const UINT *)((const char *)map.pData + map.RowPitch * (SIZE - 1));
        if (*(const UINT *)map.pData != (UINT)i || last[SIZE - 1] != (UINT)i)
            stale++;
        context->Unmap(staging, 0);
    }
    deferred->Release(); staging->Release(); view->Release(); source->Release();
    if (stale)
        printf("  %d of %d maps read what was there before the command list\n", stale, RUNS);
    return !stale;
}

// A present with dirty rects, which a discarding swap chain refuses, keeps no image: the ones after it are shown.
static bool test_refused_present()
{
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA; wc.lpszClassName = "d3d11test";
    RegisterClassA(&wc);
    HWND window = CreateWindowExA(WS_EX_NOACTIVATE, "d3d11test", "MetalVulkan D3D11 test", WS_POPUP, 60, 60, 160, 120, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    IDXGIDevice *dxgi; IDXGIAdapter *adapter; IDXGIFactory2 *factory; IDXGISwapChain1 *chain;
    HR(device->QueryInterface(IID_PPV_ARGS(&dxgi)));
    HR(dxgi->GetAdapter(&adapter));
    HR(adapter->GetParent(IID_PPV_ARGS(&factory)));
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = 160; desc.Height = 120; desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = 2; desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    HR(factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &chain));
    HR(chain->Present(0, 0));
    RECT rect = { 0, 0, 16, 16 };
    DXGI_PRESENT_PARAMETERS dirty = { 1, &rect };
    bool ok = true;
    for (int i = 0; i < 8 && ok; i++) {
        HRESULT hr = chain->Present1(0, 0, &dirty);
        if (hr != DXGI_ERROR_INVALID_CALL) { printf("  present %d with dirty rects: 0x%08lx\n", i, (unsigned long)hr); ok = false; }
        ULONGLONG start = GetTickCount64();
        hr = chain->Present(0, 0);
        if (hr != S_OK || GetTickCount64() - start > 1000) {
            printf("  present %d after a refused one: 0x%08lx in %llu ms\n", i, (unsigned long)hr, GetTickCount64() - start);
            ok = false;
        }
    }
    chain->Release(); factory->Release(); adapter->Release(); dxgi->Release();
    DestroyWindow(window);
    return ok;
}

// NVAPI's D3D11 calls (nvapi64.dll beside the program, and an NVIDIA GPU shown by dxgi.customVendorId, else skipped).
typedef void *(__cdecl *QueryInterface_t)(unsigned int);
typedef int (__cdecl *MultiDraw_t)(ID3D11DeviceContext *, unsigned int, ID3D11Buffer *, unsigned int, unsigned int);
typedef int (__cdecl *CreateDevice_t)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **,
                                      D3D_FEATURE_LEVEL *, ID3D11DeviceContext **, int *);
typedef int (__cdecl *CreateDeviceAndSwapChain_t)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
                                                  const DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **, ID3D11Device **, D3D_FEATURE_LEVEL *,
                                                  ID3D11DeviceContext **, int *);

static bool test_nvapi()
{
    HMODULE nvapi = LoadLibraryA("nvapi64.dll");
    auto query = nvapi ? (QueryInterface_t)(void *)GetProcAddress(nvapi, "nvapi_QueryInterface") : nullptr;
    if (!query) { printf("  no nvapi64.dll: skipped\n"); return true; }
    auto draw = (MultiDraw_t)query(0xd4e26bbf), draw_indexed = (MultiDraw_t)query(0x59e890f9);
    auto create = (CreateDevice_t)query(0x6a16d3a0);
    auto create_chain = (CreateDeviceAndSwapChain_t)query(0xbb939ee5);
    if (!draw || !draw_indexed || !create || !create_chain) { printf("  not all of the functions are there\n"); return false; }

    ID3D11Device *made = nullptr; ID3D11DeviceContext *made_context = nullptr; D3D_FEATURE_LEVEL level = {}; int nv_level = -1;
    int status = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &made, &level, &made_context, &nv_level);
    if (status || !made || !made_context || level < D3D_FEATURE_LEVEL_11_0 || nv_level != 3) {
        printf("  CreateDevice: %d, device %p, context %p, level 0x%x, NVAPI's level %d\n", status, made, made_context, level, nv_level);
        return false;
    }
    made_context->Release(); made->Release();
    made = nullptr;
    status = create_chain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, nullptr, nullptr, &made, nullptr, nullptr, nullptr);
    if (status || !made) { printf("  CreateDeviceAndSwapChain without a swap chain: %d\n", status); return false; }
    made->Release();

    // Eight draws of one pixel column each, told apart by their first instance
    static const char hlsl[] =
        "float4 vs(uint v : SV_VertexID, float i : I) : SV_Position { float x = (i + (v & 1)) / 4 - 1; return float4(x, v & 2 ? 1 : -1, 0, 1); }\n"
        "uint ps(float4 p : SV_Position) : SV_Target { return (uint)p.x + 1; }\n";
    ID3DBlob *vs_code, *ps_code;
    HR(D3DCompile(hlsl, sizeof(hlsl) - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs_code, nullptr));
    HR(D3DCompile(hlsl, sizeof(hlsl) - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps_code, nullptr));
    ID3D11VertexShader *vs; ID3D11PixelShader *ps; ID3D11InputLayout *layout;
    HR(device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), nullptr, &vs));
    HR(device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(), nullptr, &ps));
    D3D11_INPUT_ELEMENT_DESC element = { "I", 0, DXGI_FORMAT_R32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 };
    HR(device->CreateInputLayout(&element, 1, vs_code->GetBufferPointer(), vs_code->GetBufferSize(), &layout));
    float instances[8]; UINT indices[4] = { 0, 1, 2, 3 }, args[8][8] = {}, args_indexed[8][8] = {};
    for (UINT i = 0; i < 8; i++) {
        instances[i] = (float)i;
        args[i][0] = args_indexed[i][0] = 4; args[i][1] = args_indexed[i][1] = 1;
        args[i][3] = args_indexed[i][4] = i;
    }
    ID3D11Buffer *instance_buffer = buffer(sizeof(instances), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, instances);
    ID3D11Buffer *index_buffer = buffer(sizeof(indices), D3D11_USAGE_DEFAULT, D3D11_BIND_INDEX_BUFFER, 0, 0, indices);
    ID3D11Buffer *arg_buffer = buffer(sizeof(args), D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, args);
    ID3D11Buffer *indexed_buffer = buffer(sizeof(args), D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, args_indexed);
    D3D11_TEXTURE2D_DESC desc = { 8, 8, 1, 1, DXGI_FORMAT_R32_UINT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET };
    ID3D11Texture2D *target, *staging; ID3D11RenderTargetView *view;
    HR(device->CreateTexture2D(&desc, nullptr, &target));
    HR(device->CreateRenderTargetView(target, nullptr, &view));
    desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HR(device->CreateTexture2D(&desc, nullptr, &staging));
    UINT stride = 4, offset = 0;
    D3D11_VIEWPORT viewport = { 0, 0, 8, 8, 0, 1 };
    D3D11_RASTERIZER_DESC raster = { D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE };
    ID3D11RasterizerState *raster_state;
    HR(device->CreateRasterizerState(&raster, &raster_state));
    bool ok = true;
    for (int indexed = 0; indexed < 2; indexed++) {
        FLOAT zero[4] = {};
        context->ClearRenderTargetView(view, zero);
        context->OMSetRenderTargets(1, &view, nullptr);
        context->RSSetViewports(1, &viewport);
        context->RSSetState(raster_state);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->IASetInputLayout(layout);
        context->IASetVertexBuffers(0, 1, &instance_buffer, &stride, &offset);
        context->IASetIndexBuffer(index_buffer, DXGI_FORMAT_R32_UINT, 0);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        // All but the first and the last
        status = (indexed ? draw_indexed : draw)(context, 6, indexed ? indexed_buffer : arg_buffer, 32, 32);
        if (status) { printf("  multi draw: %d\n", status); ok = false; }
        context->CopyResource(staging, target);
        D3D11_MAPPED_SUBRESOURCE map;
        HR(context->Map(staging, 0, D3D11_MAP_READ, 0, &map));
        for (UINT y = 0; y < 8; y++) for (UINT x = 0; x < 8; x++) {
            UINT got = ((const UINT *)((const char *)map.pData + y * map.RowPitch))[x], want = x == 0 || x == 7 ? 0 : x + 1;
            if (got != want && ok) { printf("  %s draws: pixel %u,%u is %u, not %u\n", indexed ? "indexed" : "plain", x, y, got, want); ok = false; }
        }
        context->Unmap(staging, 0);
    }
    if (!draw(nullptr, 1, arg_buffer, 0, 16) || !draw(context, 1, nullptr, 0, 16) || !draw(context, 2, arg_buffer, 2, 16)) {
        printf("  invalid arguments are taken\n"); ok = false;
    }
    return ok;
}

static const struct { const char *name; bool (*run)(); } tests[] = {
    { "deferred_map", test_deferred_map },
    { "refused_present", test_refused_present },
    { "nvapi", test_nvapi },
};

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) { printf("D3D11CreateDevice: 0x%08lx\n", (unsigned long)hr); return 1; }
    int failed = 0;
    for (auto &test : tests) {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; i++) wanted |= !strcmp(argv[i], test.name);
        if (!wanted) continue;
        bool ok = test.run();
        printf("%s %s\n", ok ? "PASS" : "FAIL", test.name);
        failed += !ok;
    }
    return failed ? 1 : 0;
}
