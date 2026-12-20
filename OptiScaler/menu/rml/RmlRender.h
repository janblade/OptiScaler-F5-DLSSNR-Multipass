#pragma once

#include <imgui/imgui.h>

#include <RmlUi/Core/RenderInterface.h>

#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

// Draws RmlUi into an ImGui draw list, so it works wherever the menu does (D3D11, D3D12, Vulkan) with no GPU code of
// its own. Textures are ImGui "user textures": the menu's renderer makes and frees them with its own frame rules.
class RmlRender final : public Rml::RenderInterface
{
  public:
    // Display colour for the menu's target (HDR); both in and out are straight RGBA. `mode` changes when the mapping
    // does.
    using MapColour = std::function<ImU32(ImU32)>;

    // Reads a theme image; false when the file may not be read
    using ReadFile = std::function<bool(const std::string& path, std::string& data)>;

    static constexpr int kMaxTextures = 48;    // in use
    static constexpr int kMaxAllTextures = 96; // with those waiting to be freed; the menus' descriptor heaps hold these
    static constexpr unsigned kMaxImageSide = 2048;
    static constexpr size_t kMaxImageBytes = 32u << 20; // all coloured images together, decoded

    explicit RmlRender(ReadFile readFile);
    ~RmlRender() override;

    // What a document drew, kept to be drawn again somewhere else (the full menu's stamps). Positions are relative to
    // the document's corner, colours are already mapped. It names textures by pointer: it is only good while Valid().
    struct Capture
    {
        struct Piece
        {
            ImTextureRef texture;
            unsigned long long serial = 0; // of the texture, to see that RmlUi has not released it since
            bool textured = false;         // else the font atlas' white pixel, found again when it is drawn
            bool clipped = false;
            ImVec4 clip {}; // min x, min y, max x, max y
            int firstIndex = 0, indexCount = 0, firstVertex = 0, vertexCount = 0;
        };

        std::vector<ImDrawVert> vertices;
        std::vector<ImDrawIdx> indices; // relative to the piece's first vertex
        std::vector<Piece> pieces;
        // A picture failed to load while this was drawn: it may be missing something it will have later. Valid() says
        // no after two seconds, so that the stamp is made again instead of being kept without it for good.
        bool incomplete = false;
        int frame = 0; // the ImGui frame it was made in
    };

    // Before Rml::Context::Render. A second context drawn in the same frame calls it again.
    void Begin(ImDrawList* list, ImVec2 origin, int mode, const MapColour& map);
    // Same, but keeps what is drawn in `into` instead of drawing it
    void BeginCapture(Capture& into, int mode, const MapColour& map);
    void End();

    // Draws a capture at `at`, its colours' alpha times `alpha`
    static void Replay(ImDrawList* list, const Capture& capture, ImVec2 at, float alpha);

    // False when a texture the capture draws has been released (a new size of letters, a theme loaded again)
    bool Valid(const Capture& capture) const;

    // Textures in use, and with those waiting to be freed
    int TexturesInUse() const;
    int TexturesTotal() const { return static_cast<int>(_textures.size()); }

    // The ImGui context is about to be destroyed: textures are made again in the next one
    void OnImGuiContextLost();

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& size, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i size) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override { _scissor = enable; }
    void SetScissorRegion(Rml::Rectanglei region) override { _region = region; }
    void SetTransform(const Rml::Matrix4f* transform) override;

  private:
    struct Texture;

    Rml::TextureHandle Add(std::vector<ImU32>&& straight, int width, int height);
    void Upload(Texture& texture);
    void Start(int mode, const MapColour& map);

    ReadFile _readFile;
    unsigned _failedLoads = 0,
             _failedAtStart = 0; // pictures that could not be loaded, and the count when a capture began
    std::vector<std::unique_ptr<Texture>> _textures;
    ImGuiContext* _context = nullptr;
    ImDrawList* _list = nullptr;
    Capture* _capture = nullptr;
    int _upkeepFrame = -1;                        // the ImGui frame the textures were last looked after in
    std::unordered_set<unsigned long long> _live; // serials of the textures RmlUi has not released
    unsigned long long _serial = 0;
    ImVec2 _origin {};
    MapColour _map;
    int _mode = 0;
    bool _scissor = false;
    Rml::Rectanglei _region {};
    bool _transformed = false;
    Rml::Matrix4f _transform;
};
