#include "VRPassiveHUD.h"
#include "../SceneHUD.h"
#include "RE/B/BSOpenVR.h"
#include <Windows.h>

#include <cstddef>
#include <climits>
#include <cmath>
#include <string_view>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace Thread::Interface::UI::VRPassiveHUD
{
    namespace Helper
    {
        struct Frame;
        struct PanelHandle { uint32_t width, height; ID3D11RenderTargetView* rtv; };
        static_assert(sizeof(PanelHandle) == 16 && offsetof(PanelHandle, rtv) == 8);
        constexpr uint32_t kClientFlag_HUDMode = 1u << 1;
        // Only the unchanged prefix of ImGuiVRHelper's public interface v1 is used.
        struct Interface
        {
            virtual uint32_t GetBuildNumber() = 0;
            virtual uint32_t RegisterClient(const char*, const char*, void (*)(const Frame*, void*), void*, uint32_t) = 0;
            virtual void UnregisterClient(uint32_t) = 0;
            virtual bool GetPanel(uint32_t, PanelHandle*) = 0;
            virtual bool GetPointer(uint32_t, float*, float*, uint32_t*) = 0;
        };
        Interface* GetImGuiVRHelperInterface001()
        {
            struct Message { void* (*getAPI)(uint32_t) = nullptr; } message;
            SKSE::GetMessagingInterface()->Dispatch(0xEACB2BFAu, &message, sizeof(Message*), "ImGuiVRHelper");
            return message.getAPI ? static_cast<Interface*>(message.getAPI(1)) : nullptr;
        }
    }
    namespace
    {
        using Microsoft::WRL::ComPtr;

        struct VRPanelInput {
            struct Sample {
                bool pcValid{}, pcDown{}, pointerValid{}, axisValid{};
                float pcX{}, pcY{}, pointerX{}, pointerY{}, trigger{};
                std::uint32_t device = ~0u;
            };
            struct Result { bool valid{}, down{}; float x{}, y{}; };
            enum Owner { None, Desktop, Wand } owner = None;
            std::uint32_t device = ~0u;
            bool armed{}, triggerDown{}, pcArmed{};
            void Reset() { *this = {}; }
            Result Update(const Sample& s) {
                const bool axis = s.axisValid && std::isfinite(s.trigger) && s.trigger >= 0 && s.trigger <= 1;
                if (!axis || device != s.device) armed = triggerDown = false;
                device = s.device;
                if (axis) {
                    if (!armed) armed = s.trigger <= 0.25f;
                    else if (s.trigger >= 0.75f) triggerDown = true;
                    else if (s.trigger <= 0.25f) triggerDown = false;
                }
                if (!s.pcDown) pcArmed = true;
                const bool captured = owner != None;
                if (!captured) {
                    if (s.pcValid && s.pcDown && pcArmed) owner = Desktop;
                    else if (s.pointerValid && axis && triggerDown) owner = Wand;
                }
                const bool pc = owner == Desktop || (owner == None && !s.pointerValid);
                const bool valid = pc ? s.pcValid : s.pointerValid && (!captured || axis);
                const bool down = owner != None && valid && (pc ? s.pcDown : triggerDown);
                if (owner != None && !down) {
                    owner = None;
                    if (!valid) { if (pc) pcArmed = false; else armed = triggerDown = false; }
                }
                return {valid, down, pc ? s.pcX : s.pointerX, pc ? s.pcY : s.pointerY};
            }
        };

        Helper::Interface* helper{};
        std::uint32_t client{};
        enum class RenderFailure : std::uint8_t
        {
            None,
            MissingHelper,
            ClientRegistration,
            MissingPanel,
            D3DInitialization,
            ImGuiContext,
            Draw,
        };
        RenderFailure lastRenderFailure{ RenderFailure::None };
        std::string_view lastD3DInitFailureStage{};
        HRESULT lastD3DInitFailureResult{ S_OK };

        void ReportRenderFailure(RenderFailure a_failure, const char* a_message)
        {
            if (lastRenderFailure != a_failure) {
                logger::warn("[SLP_VR_HUD] Passive renderer unavailable: {}", a_message);
                lastRenderFailure = a_failure;
            }
        }

        bool ReportD3DInitFailure(std::string_view a_stage, HRESULT a_result)
        {
            if (lastD3DInitFailureStage == a_stage && lastD3DInitFailureResult == a_result)
                return false;
            logger::error("[SLP_VR_HUD] D3D11 initialization failed at {}: HRESULT=0x{:08X}",
                a_stage, static_cast<std::uint32_t>(a_result));
            lastD3DInitFailureStage = a_stage;
            lastD3DInitFailureResult = a_result;
            return true;
        }

        void OnHelperFrame(const Helper::Frame*, void*) {}
        ImGuiMCP::ImGuiContext* context{};
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext1> immediate;
        ComPtr<ID3DDeviceContextState> hudState;
        ComPtr<ID3D11VertexShader> vertexShader;
        ComPtr<ID3D11PixelShader> pixelShader;
        ComPtr<ID3D11InputLayout> layout;
        ComPtr<ID3D11Buffer> geometry, projection;
        ComPtr<ID3D11BlendState> blend;
        ComPtr<ID3D11RasterizerState> rasterizer;
        ComPtr<ID3D11DepthStencilState> depth;
        ComPtr<ID3D11SamplerState> sampler;
        int geometryCapacity{};
        VRPanelInput panelInput;
        ImGuiMCP::ImGuiContext* hookedContext{};
        bool panelInputHookFailureLogged{};

        void PanelInputHook(ImGuiMCP::ImGuiContext*, ImGuiMCP::ImGuiContextHook*)
        {
            if (!SceneHUD::GetSingleton().IsFocused() || !SceneHUD::GetSingleton().ShouldRender() || !helper || !client) {
                panelInput.Reset();
                return;
            }
            auto* io = ImGuiMCP::GetIO();
            VRPanelInput::Sample s;
            POINT cursor{};
            const auto window = GetForegroundWindow();
            DWORD process{};
            if (window) GetWindowThreadProcessId(window, &process);
            s.pcValid = process == GetCurrentProcessId() && GetCursorPos(&cursor) && ScreenToClient(window, &cursor);
            s.pcX = static_cast<float>(cursor.x); s.pcY = static_cast<float>(cursor.y);
            s.pcDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            float u{}, v{};
            s.pointerValid = helper->GetPointer(client, &u, &v, &s.device) && std::isfinite(u) && std::isfinite(v);
            s.pointerX = u * io->DisplaySize.x; s.pointerY = v * io->DisplaySize.y;
            const auto deviceIndex = panelInput.owner == VRPanelInput::Wand ? panelInput.device : s.device;
            auto* vrSystem = RE::BSOpenVR::GetIVRSystem();
            vr::VRControllerState_t state{};
            if (vrSystem && deviceIndex != vr::k_unTrackedDeviceIndexInvalid && vrSystem->IsTrackedDeviceConnected(deviceIndex)) {
                vr::ETrackedPropertyError error = vr::TrackedProp_Success;
                constexpr int axis = static_cast<int>(vr::k_EButton_SteamVR_Trigger) - static_cast<int>(vr::k_EButton_Axis0);
                const auto type = vrSystem->GetInt32TrackedDeviceProperty(deviceIndex,
                    static_cast<vr::ETrackedDeviceProperty>(static_cast<int>(vr::Prop_Axis0Type_Int32) + axis), &error);
                s.axisValid = error == vr::TrackedProp_Success && type == vr::k_eControllerAxis_Trigger &&
                    vrSystem->GetControllerState(deviceIndex, &state, sizeof(state));
                if (s.axisValid) s.trigger = state.rAxis[axis].x;
            }
            if (panelInput.owner == VRPanelInput::Wand) {
                s.pointerValid = s.pointerValid && s.device == deviceIndex;
                s.device = deviceIndex;
            }
            const auto result = panelInput.Update(s);
            // The official SDK omits legacy key arrays in IO. PlatformIO is obtained by API,
            // so the queue address does not depend on that optional IO storage.
            auto* platform = ImGuiMCP::GetPlatformIO();
            const auto ioBytes = reinterpret_cast<const char*>(platform) - reinterpret_cast<const char*>(io);
            if (ioBytes != 3024 && ioBytes != 14616) return;
            constexpr auto queueOffset = offsetof(ImGuiMCP::ImGuiContext, InputEventsQueue) - offsetof(ImGuiMCP::ImGuiContext, PlatformIO);
            auto& queue = *reinterpret_cast<ImGuiMCP::ImVector_ImGuiInputEvent*>(reinterpret_cast<char*>(platform) + queueOffset);
            if (queue.Size < 0 || queue.Size > queue.Capacity || queue.Size > 65536 || (queue.Size && !queue.Data)) return;
            int kept = 0;
            for (int i = 0; i < queue.Size; ++i) {
                const auto& event = queue.Data[i];
                if (event.Type == ImGuiMCP::ImGuiInputEventType_MousePos ||
                    (event.Type == ImGuiMCP::ImGuiInputEventType_MouseButton && event.MouseButton.Button == 0)) continue;
                queue.Data[kept++] = event;
            }
            queue.Size = kept;
            const float x = result.valid ? result.x : -FLT_MAX, y = result.valid ? result.y : -FLT_MAX;
            io->ConfigFlags &= ~ImGuiMCP::ImGuiConfigFlags_NoMouse;
            io->MousePos = {x, y};
            ImGuiMCP::ImGuiIOManager::AddMousePosEvent(io, x, y);
            ImGuiMCP::ImGuiIOManager::AddMouseButtonEvent(io, 0, result.down);
        }
        void RegisterPanelInputHook(ImGuiMCP::ImGuiContext* host)
        {
            if (hookedContext == host) return;
            using AddHook = ImGuiMCP::ImGuiID (*)(ImGuiMCP::ImGuiContext*, const ImGuiMCP::ImGuiContextHook*);
            auto add = GetMenuFrameworkFunction<AddHook>("igAddContextHook");
            if (!add || std::strcmp(ImGuiMCP::GetVersion(), "1.90.8") != 0) {
                if (!panelInputHookFailureLogged) {
                    logger::error("VR panel input hook unavailable or ImGui layout version unsupported");
                    panelInputHookFailureLogged = true;
                }
                return;
            }
            ImGuiMCP::ImGuiContextHook hook{};
            hook.Type = ImGuiMCP::ImGuiContextHookType_NewFramePre;
            hook.Callback = PanelInputHook;
            if (add(host, &hook)) {
                hookedContext = host;
                panelInputHookFailureLogged = false;
            } else if (!panelInputHookFailureLogged) {
                logger::error("Failed to register VR panel input hook");
                panelInputHookFailureLogged = true;
            }
        }

        bool Initialize(ID3D11RenderTargetView* target)
        {
            if (hudState)
                return true;
            if (!target) {
                ReportD3DInitFailure("RenderTarget", E_POINTER);
                return false;
            }
            target->GetDevice(device.ReleaseAndGetAddressOf());
            if (!device) {
                ReportD3DInitFailure("GetDevice", E_FAIL);
                return false;
            }
            ComPtr<ID3D11Device1> modern;
            ComPtr<ID3D11DeviceContext> base;
            device->GetImmediateContext(&base);
            HRESULT result = device.As(&modern);
            if (FAILED(result)) {
                ReportD3DInitFailure("QueryID3D11Device1", result);
                return false;
            }
            result = base.As(&immediate);
            if (FAILED(result)) {
                ReportD3DInitFailure("QueryID3D11DeviceContext1", result);
                return false;
            }
            D3D_FEATURE_LEVEL selected{};
            const D3D_FEATURE_LEVEL levels[]{ D3D_FEATURE_LEVEL_11_0 };
            const UINT contextFlags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
                : 0;
            result = modern->CreateDeviceContextState(contextFlags, levels, 1, D3D11_SDK_VERSION,
                __uuidof(ID3D11Device), &selected, hudState.ReleaseAndGetAddressOf());
            if (FAILED(result)) {
                ReportD3DInitFailure("CreateDeviceContextState", result);
                return false;
            }

            constexpr char shader[] = R"(
                cbuffer Projection : register(b0) { float4x4 projectionMatrix; };
                struct Vertex { float2 pos : POSITION; float2 uv : TEXCOORD0; float4 col : COLOR0; };
                struct Pixel { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; float4 col : COLOR0; };
                Pixel VS(Vertex v) { Pixel p; p.pos=mul(projectionMatrix,float4(v.pos,0,1)); p.uv=v.uv; p.col=v.col; return p; }
                Texture2D texture0 : register(t0); SamplerState sampler0 : register(s0);
                float4 PS(Pixel p) : SV_Target { return p.col*texture0.Sample(sampler0,p.uv); }
            )";
            ComPtr<ID3DBlob> vs, ps, errors;
            auto compile = [&](const char* entry, const char* profile, ID3DBlob** output) {
                return D3DCompile(shader, sizeof(shader) - 1, nullptr, nullptr, nullptr, entry,
                    profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, output, errors.ReleaseAndGetAddressOf());
            };
            result = compile("VS", "vs_4_0", &vs);
            if (FAILED(result)) {
                if (ReportD3DInitFailure("CompileVertexShader", result) && errors && errors->GetBufferPointer())
                    logger::error("[SLP_VR_HUD] Vertex shader compiler output: {}",
                        static_cast<const char*>(errors->GetBufferPointer()));
                return false;
            }
            result = compile("PS", "ps_4_0", &ps);
            if (FAILED(result)) {
                if (ReportD3DInitFailure("CompilePixelShader", result) && errors && errors->GetBufferPointer())
                    logger::error("[SLP_VR_HUD] Pixel shader compiler output: {}",
                        static_cast<const char*>(errors->GetBufferPointer()));
                return false;
            }
            const D3D11_INPUT_ELEMENT_DESC elements[]{
                { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 }
            };
            const CD3D11_BUFFER_DESC buffer{64, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE};
            CD3D11_BLEND_DESC blending{D3D11_DEFAULT};
            blending.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA,
                D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
                D3D11_COLOR_WRITE_ENABLE_ALL};
            CD3D11_RASTERIZER_DESC raster{D3D11_DEFAULT};
            raster.CullMode = D3D11_CULL_NONE;
            raster.ScissorEnable = true;
            const D3D11_DEPTH_STENCIL_DESC z{FALSE, D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_ALWAYS};
            D3D11_SAMPLER_DESC sampling{};
            sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sampling.AddressU = sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sampling.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
            sampling.MaxLOD = D3D11_FLOAT32_MAX;
            const auto create = [&](HRESULT a_result, std::string_view a_stage) {
                if (FAILED(a_result))
                    ReportD3DInitFailure(a_stage, a_result);
                return SUCCEEDED(a_result);
            };
            if (!create(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertexShader), "CreateVertexShader") ||
                !create(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixelShader), "CreatePixelShader") ||
                !create(device->CreateInputLayout(elements, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &layout), "CreateInputLayout") ||
                !create(device->CreateBuffer(&buffer, nullptr, &projection), "CreateProjectionBuffer") ||
                !create(device->CreateBlendState(&blending, &blend), "CreateBlendState") ||
                !create(device->CreateRasterizerState(&raster, &rasterizer), "CreateRasterizerState") ||
                !create(device->CreateDepthStencilState(&z, &depth), "CreateDepthStencilState") ||
                !create(device->CreateSamplerState(&sampling, &sampler), "CreateSamplerState"))
                return false;
            lastD3DInitFailureStage = {};
            lastD3DInitFailureResult = S_OK;
            return true;
        }

        bool GrowBuffer(int required)
        {
            if (geometry && geometryCapacity >= required)
                return true;
            const CD3D11_BUFFER_DESC desc{static_cast<UINT>(required + 65536), D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER,
                D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE};
            if (FAILED(device->CreateBuffer(&desc, nullptr, geometry.ReleaseAndGetAddressOf())))
                return false;
            geometryCapacity = static_cast<int>(desc.ByteWidth);
            return true;
        }

        bool Draw(const Helper::PanelHandle& panel, ImGuiMCP::ImDrawData* data)
        {
            if (!data || data->TotalVtxCount == 0)
                return true;
            if (data->TotalVtxCount < 0 || data->TotalIdxCount < 0)
                return false;
            const auto vertexBytes = data->TotalVtxCount * sizeof(ImGuiMCP::ImDrawVert);
            const auto requiredBytes = vertexBytes + data->TotalIdxCount * sizeof(ImGuiMCP::ImDrawIdx);
            if (requiredBytes > INT_MAX - 65536 || !GrowBuffer(static_cast<int>(requiredBytes)))
                return false;
            D3D11_MAPPED_SUBRESOURCE vm{}, pm{};
            if (FAILED(immediate->Map(geometry.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &vm)))
                return false;
            auto* v = static_cast<ImGuiMCP::ImDrawVert*>(vm.pData);
            auto* i = reinterpret_cast<ImGuiMCP::ImDrawIdx*>(static_cast<char*>(vm.pData) + vertexBytes);
            for (int n = 0; n < data->CmdListsCount; ++n) {
                const auto* list = data->CmdLists.Data[n];
                std::memcpy(v, list->VtxBuffer.Data, static_cast<size_t>(list->VtxBuffer.Size) * sizeof(*v));
                std::memcpy(i, list->IdxBuffer.Data, static_cast<size_t>(list->IdxBuffer.Size) * sizeof(*i));
                v += list->VtxBuffer.Size;
                i += list->IdxBuffer.Size;
            }
            immediate->Unmap(geometry.Get(), 0);
            if (FAILED(immediate->Map(projection.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &pm)))
                return false;
            const float l = data->DisplayPos.x, t = data->DisplayPos.y;
            const float w = data->DisplaySize.x, h = data->DisplaySize.y;
            const float matrix[4][4]{ { 2 / w, 0, 0, 0 }, { 0, -2 / h, 0, 0 }, { 0, 0, 0.5f, 0 }, { -1 - 2 * l / w, 1 + 2 * t / h, 0.5f, 1 } };
            std::memcpy(pm.pData, matrix, sizeof(matrix));
            immediate->Unmap(projection.Get(), 0);

            ComPtr<ID3DDeviceContextState> previous;
            immediate->SwapDeviceContextState(hudState.Get(), &previous);
            immediate->OMSetRenderTargets(1, &panel.rtv, nullptr);
            const D3D11_VIEWPORT viewport{ 0, 0, static_cast<float>(panel.width), static_cast<float>(panel.height), 0, 1 };
            immediate->RSSetViewports(1, &viewport);
            immediate->RSSetState(rasterizer.Get());
            immediate->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
            immediate->OMSetDepthStencilState(depth.Get(), 0);
            immediate->IASetInputLayout(layout.Get());
            const UINT stride = sizeof(ImGuiMCP::ImDrawVert), offset = 0;
            immediate->IASetVertexBuffers(0, 1, geometry.GetAddressOf(), &stride, &offset);
            immediate->IASetIndexBuffer(geometry.Get(), sizeof(ImGuiMCP::ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, static_cast<UINT>(vertexBytes));
            immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            immediate->VSSetShader(vertexShader.Get(), nullptr, 0);
            immediate->VSSetConstantBuffers(0, 1, projection.GetAddressOf());
            immediate->PSSetShader(pixelShader.Get(), nullptr, 0);
            immediate->PSSetSamplers(0, 1, sampler.GetAddressOf());
            int vertexOffset = 0;
            UINT indexOffset = 0;
            const float sx = static_cast<float>(panel.width) / w, sy = static_cast<float>(panel.height) / h;
            for (int n = 0; n < data->CmdListsCount; ++n) {
                const auto* list = data->CmdLists.Data[n];
                for (int c = 0; c < list->CmdBuffer.Size; ++c) {
                    const auto& cmd = list->CmdBuffer.Data[c];
                    if (cmd.UserCallback)
                        continue;
                    const D3D11_RECT clip{
                        static_cast<LONG>(std::max(0.f, (cmd.ClipRect.x - l) * sx)),
                        static_cast<LONG>(std::max(0.f, (cmd.ClipRect.y - t) * sy)),
                        static_cast<LONG>(std::min(static_cast<float>(panel.width), (cmd.ClipRect.z - l) * sx)),
                        static_cast<LONG>(std::min(static_cast<float>(panel.height), (cmd.ClipRect.w - t) * sy))
                    };
                    if (clip.right <= clip.left || clip.bottom <= clip.top)
                        continue;
                    immediate->RSSetScissorRects(1, &clip);
                    auto* texture = static_cast<ID3D11ShaderResourceView*>(cmd.TextureId);
                    immediate->PSSetShaderResources(0, 1, &texture);
                    immediate->DrawIndexed(cmd.ElemCount, indexOffset + cmd.IdxOffset, vertexOffset + static_cast<INT>(cmd.VtxOffset));
                }
                vertexOffset += list->VtxBuffer.Size;
                indexOffset += static_cast<UINT>(list->IdxBuffer.Size);
            }
            immediate->SwapDeviceContextState(previous.Get(), nullptr);
            return true;
        }
    }

    bool Render(void (*draw)(), bool visible)
    {
        if (!REL::Module::IsVR())
            return false;
        if (!helper)
            helper = Helper::GetImGuiVRHelperInterface001();
        if (!helper) {
            ReportRenderFailure(RenderFailure::MissingHelper, "ImGuiVRHelper API is unavailable");
            return false;
        }
        if (!client) {
            client = helper->RegisterClient("SexLab PPlus Passive HUD", "minimal-hud", OnHelperFrame, nullptr, Helper::kClientFlag_HUDMode);
            if (!client) {
                ReportRenderFailure(RenderFailure::ClientRegistration, "ImGuiVRHelper client registration failed");
                return false;
            }
            logger::info("[SLP_VR_HUD] Passive HUD registered with ImGui VR Helper");
        }
        auto* host = ImGuiMCP::GetCurrentContext();
        if (host)
            RegisterPanelInputHook(host);
        Helper::PanelHandle panel{};
        if (!helper->GetPanel(client, &panel) || !panel.rtv || !panel.width || !panel.height) {
            ReportRenderFailure(RenderFailure::MissingPanel, "ImGuiVRHelper did not provide a valid render panel");
            return false;
        }
        if (!Initialize(panel.rtv)) {
            hudState.Reset();
            ReportRenderFailure(RenderFailure::D3DInitialization, "D3D11 panel initialization failed");
            return false;
        }
        const float clear[4]{};
        immediate->ClearRenderTargetView(panel.rtv, clear);
        if (!visible) {
            lastRenderFailure = RenderFailure::None;
            return true;
        }
        if (!host) {
            ReportRenderFailure(RenderFailure::ImGuiContext, "SKSEMenuFramework has no active ImGui context");
            return false;
        }
        auto* hostIO = ImGuiMCP::GetIO();
        if (!hostIO || !hostIO->Fonts) {
            ReportRenderFailure(RenderFailure::ImGuiContext, "SKSEMenuFramework ImGui fonts are unavailable");
            return false;
        }
        if (!context && !(context = ImGuiMCP::CreateContext(hostIO->Fonts))) {
            ImGuiMCP::SetCurrentContext(host);
            ReportRenderFailure(RenderFailure::ImGuiContext, "ImGui context creation failed");
            return false;
        }
        ImGuiMCP::SetCurrentContext(context);
        auto* io = ImGuiMCP::GetIO();
        io->Fonts = hostIO->Fonts;
        io->FontDefault = hostIO->FontDefault;
        io->DisplaySize = hostIO->DisplaySize;
        io->DisplayFramebufferScale = { 1, 1 };
        io->DeltaTime = hostIO->DeltaTime;
        io->IniFilename = nullptr;
        ImGuiMCP::NewFrame();
        draw();
        ImGuiMCP::Render();
        const bool result = Draw(panel, ImGuiMCP::GetDrawData());
        ImGuiMCP::SetCurrentContext(host);
        hostIO->Fonts->Locked = true;
        if (result)
            lastRenderFailure = RenderFailure::None;
        else
            ReportRenderFailure(RenderFailure::Draw, "D3D11 panel draw failed");
        return result;
    }
}
