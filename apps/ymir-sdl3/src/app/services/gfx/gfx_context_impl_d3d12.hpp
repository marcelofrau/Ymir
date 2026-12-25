#pragma once

#include "gfx_context.hpp"

// -----------------------------------------------------------------------------
// Forward declarations

struct ID3D12Device;
struct ID3D12Resource;
struct ID3D12Fence;

// -----------------------------------------------------------------------------
// Implementation

namespace app::gfx {

struct Direct3D12GraphicsContextSpec;

class Direct3D12GraphicsContext final : public IGraphicsContext {
    struct Impl;

public:
    static constexpr Backend kBackend = Backend::Direct3D12;

    Direct3D12GraphicsContext(const Direct3D12GraphicsContextSpec &spec);
    ~Direct3D12GraphicsContext();

    /// @brief Creates a Direct3D 12 graphics context.
    /// @param[in] spec the backend specifications
    /// @return the graphics context instance or an error message
    static util::ObjectResult<Direct3D12GraphicsContext> Create(const Direct3D12GraphicsContextSpec &spec);

    util::VoidResult<> Initialize() override;
    void Shutdown() override;
    bool IsInitialized() const override;

    util::VoidResult<> ResizeFramebuffer(uint32 width, uint32 height) override;

    void ClearScreen(gfx::ColorRGBA color) override;

    bool ImGuiInit() override;
    void ImGuiShutdown() override;
    void ImGuiNewFrame() override;
    void ImGuiRenderFrame() override;

    util::ValueResult<TextureID> CreateTexture(const Texture2DSpec &spec) override;
    void DestroyTexture(TextureID id) override;
    bool IsTextureValid(TextureID id) const override;
    ImTextureID GetImGuiTextureID(TextureID id) const override;
    util::VoidResult<> ResizeTexture(TextureID id, uint32 width, uint32 height) override;
    util::VoidResult<> UpdateTexture(TextureID id, const IRect *rect,
                                     const std::function<void(void *data, size_t pitch)> &fnUpdate) override;
    util::VoidResult<> RenderToTexture(TextureID src, TextureID dst, const FRect &srcRect,
                                       const FRect &dstRect) override;
    util::VoidResult<> DrawTextureRotated(TextureID id, const FRect &srcRect, const FRect &dstRect, double rotAngle,
                                          const FPoint2D *pivot = nullptr) override;

    std::optional<DisplayTextureSpec> AcquireCurrentDisplayOutputTexture() override;
    void ReleaseCurrentDisplayOutputTexture() override;
    void ResetDisplayOutputTextures() override;
    util::ValueResult<size_t> DownloadDisplayOutputTexture(void *buffer, size_t size) override;

    util::VoidResult<> SetPresentMode(PresentMode mode) override;
    util::ValueResult<PresentResult> Present() override;

    /// @brief Retrieves a pointer to the `ID3D12Device` managed by this graphics context.
    /// @return a pointer to the context's Direct3D 12 device instance
    ID3D12Device *GetDevice() const;

    /// @brief Retrieves a pointer to the next free display output texture, or `nullptr` if no slots are available.
    /// @param[in] fence the compute fence to wait for
    /// @param[in] fenceValue the fence value to wait for
    /// @param[in] width the display width
    /// @param[in] height the display height
    /// @return a pointer to the next free display output frame, or `nullptr` if no frame is available
    ID3D12Resource *GetNextDisplayOutputTexture(ID3D12Fence *fence, uint64 fenceValue, uint32 width, uint32 height);

#if YMIR_PLATFORM_UWP
    /// @brief Per-frame display filter and CRT post-process settings applied only on the final backbuffer blit.
    struct DisplayPostProcessParams {
        bool overrideSampler = false;
        bool useNearestSampler = false;
        bool crtEnabled = false;
        bool sharpFilterInShader = false;
        float sourceWidth = 320.0f;
        float sourceHeight = 224.0f;
        float scanlineStrength = 0.0f;
        float curvature = 0.0f;
        float maskStrength = 0.0f;
        int maskType = 0; // 0 = Off, 1 = Aperture Grille, 2 = Slot Mask
        float vignetteStrength = 0.0f;
    };

    /// @brief Configures the sampler override and optional single-pass CRT shader for the final display blit.
    void SetDisplayPostProcess(const DisplayPostProcessParams &params);
#endif

private:
    std::unique_ptr<Impl> m_impl;

    bool m_imguiInitialized = false;
};

} // namespace app::gfx
