#include "RmlRender.h"
#include "RmlColour.h"

#include <imgui/imgui_internal.h>

#include <RmlUi/Core.h>
#include <plutovg.h>

// How much memory the picture decoder may ask for at once (set in svg_no_files.c, where the decoder's allocations go)
extern "C" size_t optiscaler_stb_limit;

#include <algorithm>
#include <cstring>

struct RmlRender::Texture
{
    ImTextureData data;
    std::vector<ImU32> pixels; // straight, before the display mapping
    bool glyphs = false;       // white only: the vertex colour carries the colour
    bool registered = false;
    bool retired = false;
    unsigned long long serial = 0;
};

namespace
{
constexpr size_t kStbLimitDefault = 64u << 20;

// Frames drawn after the last use before a texture is freed: more than any game or frame generation has in flight
constexpr int kFreeAfter = 16;

struct Geometry
{
    Rml::Span<const Rml::Vertex> vertices;
    Rml::Span<const int> indices;
};
} // namespace

RmlRender::RmlRender(ReadFile readFile) : _readFile(std::move(readFile)) {}

RmlRender::~RmlRender() { OnImGuiContextLost(); }

void RmlRender::Upload(Texture& texture)
{
    const size_t count = texture.pixels.size();
    auto* out = reinterpret_cast<ImU32*>(texture.data.GetPixels());

    if (texture.glyphs || !_map)
        std::memcpy(out, texture.pixels.data(), count * sizeof(ImU32));
    else
        std::transform(texture.pixels.begin(), texture.pixels.end(), out, _map);
}

int RmlRender::TexturesInUse() const
{
    return static_cast<int>(
        std::count_if(_textures.begin(), _textures.end(), [](const auto& t) { return !t->retired; }));
}

void RmlRender::Begin(ImDrawList* list, ImVec2 origin, int mode, const MapColour& map)
{
    Start(mode, map);
    _list = list;
    _capture = nullptr;
    _origin = origin;
}

void RmlRender::BeginCapture(Capture& into, int mode, const MapColour& map)
{
    Start(mode, map);
    _list = nullptr;
    _capture = &into;
    _origin = {};
    _failedAtStart = _failedLoads;
    into.incomplete = false;
    into.vertices.clear();
    into.indices.clear();
    into.pieces.clear();
}

void RmlRender::Start(int mode, const MapColour& map)
{
    if (_context != ImGui::GetCurrentContext())
    {
        // Without OnImGuiContextLost the old context still lists our textures; it is only ever replaced after that call
        for (auto& texture : _textures)
            texture->registered = false;

        _context = ImGui::GetCurrentContext();
        _upkeepFrame = -1;
    }

    const bool remap = mode != _mode;
    _mode = mode;
    _map = map;
    _scissor = false;
    _transformed = false;

    // The textures are looked after once a frame, however many documents are drawn in it
    const int frame = ImGui::GetFrameCount();

    if (frame == _upkeepFrame)
        return;

    _upkeepFrame = frame;

    for (auto it = _textures.begin(); it != _textures.end();)
    {
        Texture& texture = **it;
        ImTextureData& data = texture.data;

        if (texture.retired)
        {
            // Never made by the renderer, or already freed by it: nothing on the GPU to wait for
            if (!texture.registered || data.Status == ImTextureStatus_Destroyed ||
                (data.Status == ImTextureStatus_WantCreate && data.BackendUserData == nullptr))
            {
                if (texture.registered)
                    ImGui::UnregisterUserTexture(&data);

                it = _textures.erase(it);
                continue;
            }

            if (++data.UnusedFrames > kFreeAfter)
                data.SetStatus(ImTextureStatus_WantDestroy);
        }
        else
        {
            if (!texture.registered)
            {
                ImGui::RegisterUserTexture(&data);
                texture.registered = true;
            }

            // A renderer that was shut down and started again (swapchain or API change)
            if (data.Status == ImTextureStatus_Destroyed)
                data.SetStatus(ImTextureStatus_WantCreate);

            if (remap && !texture.glyphs)
            {
                Upload(texture);

                if (data.Status == ImTextureStatus_OK)
                {
                    const ImTextureRect all { 0, 0, static_cast<unsigned short>(data.Width),
                                              static_cast<unsigned short>(data.Height) };
                    data.UpdateRect = data.UsedRect = all;
                    data.Updates.resize(0);
                    data.Updates.push_back(all);
                    data.SetStatus(ImTextureStatus_WantUpdates);
                }
            }
        }

        ++it;
    }
}

void RmlRender::End()
{
    if (_capture != nullptr)
    {
        _capture->incomplete = _failedLoads != _failedAtStart;
        _capture->frame = ImGui::GetCurrentContext() != nullptr ? ImGui::GetFrameCount() : 0;
    }

    _list = nullptr;
    _capture = nullptr;
}

void RmlRender::OnImGuiContextLost()
{
    for (auto& texture : _textures)
    {
        if (texture->registered && _context != nullptr && _context == ImGui::GetCurrentContext())
            ImGui::UnregisterUserTexture(&texture->data);

        texture->registered = false;
        texture->data.SetTexID(ImTextureID_Invalid);
        texture->data.BackendUserData = nullptr;
        texture->data.SetStatus(ImTextureStatus_WantCreate);
    }

    _context = nullptr;
    _upkeepFrame = -1;
}

Rml::CompiledGeometryHandle RmlRender::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                       Rml::Span<const int> indices)
{
    // RmlUi keeps both arrays alive and unchanged until ReleaseGeometry
    return reinterpret_cast<Rml::CompiledGeometryHandle>(new Geometry { vertices, indices });
}

void RmlRender::ReleaseGeometry(Rml::CompiledGeometryHandle geometry) { delete reinterpret_cast<Geometry*>(geometry); }

void RmlRender::RenderGeometry(Rml::CompiledGeometryHandle handle, Rml::Vector2f translation,
                               Rml::TextureHandle texture)
{
    const auto& geometry = *reinterpret_cast<Geometry*>(handle);
    const int vertexCount = static_cast<int>(geometry.vertices.size());
    const int indexCount = static_cast<int>(geometry.indices.size());

    // One 16 bit draw at most; ImGui starts a new vertex range by itself when a list fills up
    if ((_list == nullptr && _capture == nullptr) || vertexCount == 0 || indexCount == 0 || vertexCount >= 0xffff)
        return;

    auto* image = reinterpret_cast<Texture*>(texture);

    if (_capture != nullptr)
    {
        // Kept for later: no more than one 16 bit range for all the pieces together
        if (_capture->vertices.size() + vertexCount >= 0xffff)
            return;

        Capture::Piece piece;
        piece.textured = image != nullptr;

        if (image != nullptr)
        {
            piece.texture = image->data.GetTexRef();
            piece.serial = image->serial;
        }

        if (_scissor)
        {
            piece.clipped = true;
            piece.clip = { static_cast<float>(_region.Left()), static_cast<float>(_region.Top()),
                           static_cast<float>(_region.Right()), static_cast<float>(_region.Bottom()) };
        }

        piece.firstIndex = static_cast<int>(_capture->indices.size());
        piece.indexCount = indexCount;
        piece.firstVertex = static_cast<int>(_capture->vertices.size());
        piece.vertexCount = vertexCount;

        for (const int index : geometry.indices)
            _capture->indices.push_back(static_cast<ImDrawIdx>(index));

        const bool mapVertices = _map && (image == nullptr || image->glyphs);
        ImU32 lastIn = 0, lastOut = 0;

        for (const Rml::Vertex& v : geometry.vertices)
        {
            ImU32 in;
            std::memcpy(&in, &v.colour, sizeof(in));

            if (in != lastIn)
            {
                lastIn = in;
                lastOut = RmlColour::Straight(in);

                if (mapVertices)
                    lastOut = _map(lastOut);
            }

            Rml::Vector2f p = v.position + translation;

            if (_transformed)
            {
                const Rml::Vector4f t = _transform * Rml::Vector4f(p.x, p.y, 0.0f, 1.0f);
                p = t.w != 0.0f ? Rml::Vector2f(t.x / t.w, t.y / t.w) : p;
            }

            _capture->vertices.push_back(
                { { p.x, p.y }, image != nullptr ? ImVec2 { v.tex_coord.x, v.tex_coord.y } : ImVec2 {}, lastOut });
        }

        _capture->pieces.push_back(piece);
        return;
    }

    if (_scissor)
    {
        const ImVec2 min { _origin.x + _region.Left(), _origin.y + _region.Top() };
        _list->PushClipRect(min, { min.x + _region.Width(), min.y + _region.Height() }, true);
    }

    if (image != nullptr)
        _list->PushTexture(image->data.GetTexRef());

    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    const bool mapVertices = _map && (image == nullptr || image->glyphs);
    ImU32 lastIn = 0, lastOut = 0;

    _list->PrimReserve(indexCount, vertexCount);
    const unsigned base = _list->_VtxCurrentIdx;

    for (const int index : geometry.indices)
        _list->PrimWriteIdx(static_cast<ImDrawIdx>(base + index));

    for (const Rml::Vertex& v : geometry.vertices)
    {
        ImU32 in;
        std::memcpy(&in, &v.colour, sizeof(in));

        if (in != lastIn)
        {
            lastIn = in;
            lastOut = RmlColour::Straight(in);

            if (mapVertices)
                lastOut = _map(lastOut);
        }

        Rml::Vector2f p = v.position + translation;

        if (_transformed)
        {
            const Rml::Vector4f t = _transform * Rml::Vector4f(p.x, p.y, 0.0f, 1.0f);
            p = t.w != 0.0f ? Rml::Vector2f(t.x / t.w, t.y / t.w) : p;
        }

        _list->PrimWriteVtx({ _origin.x + p.x, _origin.y + p.y },
                            image != nullptr ? ImVec2 { v.tex_coord.x, v.tex_coord.y } : white, lastOut);
    }

    if (image != nullptr)
        _list->PopTexture();

    if (_scissor)
        _list->PopClipRect();
}

Rml::TextureHandle RmlRender::Add(std::vector<ImU32>&& straight, int width, int height)
{
    const auto used = std::count_if(_textures.begin(), _textures.end(), [](const auto& t) { return !t->retired; });

    if (used >= kMaxTextures || _textures.size() >= kMaxAllTextures)
    {
        Rml::Log::Message(Rml::Log::LT_WARNING, "Too many images, at most %d are drawn", kMaxTextures);
        _failedLoads++;
        return 0;
    }

    size_t bytes = straight.size() * sizeof(ImU32);

    for (const auto& other : _textures)
        bytes += other->glyphs || other->retired ? 0 : other->pixels.size() * sizeof(ImU32);

    if (bytes > kMaxImageBytes)
    {
        Rml::Log::Message(Rml::Log::LT_WARNING, "The images need over %zu MB together", kMaxImageBytes >> 20);
        _failedLoads++;
        return 0;
    }

    auto texture = std::make_unique<Texture>();
    texture->pixels = std::move(straight);
    texture->serial = ++_serial;
    _live.insert(texture->serial);
    texture->glyphs = RmlColour::WhitenGlyphs(texture->pixels.data(), static_cast<int>(texture->pixels.size()));
    texture->data.Create(ImTextureFormat_RGBA32, width, height);
    texture->data.RefCount = 1;
    texture->data.SetStatus(ImTextureStatus_WantCreate);
    texture->data.UseColors = !texture->glyphs;
    texture->data.UsedRect = { 0, 0, static_cast<unsigned short>(width), static_cast<unsigned short>(height) };
    Upload(*texture);

    if (_context != nullptr && _context == ImGui::GetCurrentContext())
    {
        ImGui::RegisterUserTexture(&texture->data);
        texture->registered = true;
    }

    _textures.push_back(std::move(texture));
    return reinterpret_cast<Rml::TextureHandle>(_textures.back().get());
}

Rml::TextureHandle RmlRender::LoadTexture(Rml::Vector2i& size, const Rml::String& source)
{
    std::string file;
    uint32_t width = 0, height = 0;

    if (!_readFile || !_readFile(source, file))
    {
        _failedLoads++;
        return 0;
    }

    // Only PNG reaches the decoder, and only after its size is known to be sane
    if (!RmlColour::PngSize(reinterpret_cast<const unsigned char*>(file.data()), file.size(), width, height))
    {
        Rml::Log::Message(Rml::Log::LT_WARNING, "%s is not a PNG image", source.c_str());
        _failedLoads++;
        return 0;
    }

    if (width > kMaxImageSide || height > kMaxImageSide)
    {
        Rml::Log::Message(Rml::Log::LT_WARNING, "%s is %ux%u, at most %ux%u is allowed", source.c_str(), width, height,
                          kMaxImageSide, kMaxImageSide);
        _failedLoads++;
        return 0;
    }

    // The decoder may not ask for more memory than this picture can need (16 bit RGBA, with the room zlib grows in): a
    // small file that claims to hold gigabytes is stopped where it asks
    optiscaler_stb_limit = static_cast<size_t>(width) * height * 8 * 2 + (1u << 20);
    plutovg_surface_t* surface = plutovg_surface_load_from_image_data(file.data(), static_cast<int>(file.size()));
    optiscaler_stb_limit = kStbLimitDefault;

    if (surface == nullptr)
    {
        Rml::Log::Message(Rml::Log::LT_WARNING, "%s could not be read", source.c_str());
        _failedLoads++;
        return 0;
    }

    size = { plutovg_surface_get_width(surface), plutovg_surface_get_height(surface) };
    std::vector<ImU32> pixels(static_cast<size_t>(size.x) * size.y);

    for (int y = 0; y < size.y; y++)
        std::memcpy(&pixels[static_cast<size_t>(y) * size.x],
                    plutovg_surface_get_data(surface) + static_cast<size_t>(y) * plutovg_surface_get_stride(surface),
                    static_cast<size_t>(size.x) * 4);

    plutovg_surface_destroy(surface);

    for (ImU32& pixel : pixels)
        pixel = RmlColour::Straight(RmlColour::SwapRedBlue(pixel));

    return Add(std::move(pixels), size.x, size.y);
}

Rml::TextureHandle RmlRender::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i size)
{
    if (size.x <= 0 || size.y <= 0 || size.x > 4096 || size.y > 4096)
        return 0;

    std::vector<ImU32> pixels(static_cast<size_t>(size.x) * size.y);
    std::memcpy(pixels.data(), source.data(), pixels.size() * sizeof(ImU32));
    std::transform(pixels.begin(), pixels.end(), pixels.begin(), RmlColour::Straight);
    return Add(std::move(pixels), size.x, size.y);
}

void RmlRender::ReleaseTexture(Rml::TextureHandle texture)
{
    // Freed in Begin, once the renderer is done with it; what was kept of its pictures is not drawn any more
    auto* image = reinterpret_cast<Texture*>(texture);
    image->retired = true;
    _live.erase(image->serial);
}

bool RmlRender::Valid(const Capture& capture) const
{
    if (capture.incomplete && ImGui::GetFrameCount() - capture.frame > 120)
        return false;

    return std::all_of(capture.pieces.begin(), capture.pieces.end(), [this](const Capture::Piece& piece)
                       { return !piece.textured || _live.count(piece.serial) != 0; });
}

void RmlRender::Replay(ImDrawList* list, const Capture& capture, ImVec2 at, float alpha)
{
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();

    for (const Capture::Piece& piece : capture.pieces)
    {
        if (piece.clipped)
            list->PushClipRect({ at.x + piece.clip.x, at.y + piece.clip.y },
                               { at.x + piece.clip.z, at.y + piece.clip.w }, true);

        if (piece.textured)
            list->PushTexture(piece.texture);

        list->PrimReserve(piece.indexCount, piece.vertexCount);
        const unsigned base = list->_VtxCurrentIdx;

        // Written straight into the list: this runs for every themed control of a page, every frame
        ImDrawIdx* index = list->_IdxWritePtr;
        const ImDrawIdx* from = capture.indices.data() + piece.firstIndex;

        for (int i = 0; i < piece.indexCount; i++)
            index[i] = static_cast<ImDrawIdx>(base + from[i]);

        list->_IdxWritePtr += piece.indexCount;

        ImDrawVert* vertex = list->_VtxWritePtr;
        const ImDrawVert* source = capture.vertices.data() + piece.firstVertex;
        const bool fade = alpha < 1.0f;

        for (int i = 0; i < piece.vertexCount; i++)
        {
            ImU32 colour = source[i].col;

            if (fade)
                colour = (colour & 0x00ffffffu) |
                         (static_cast<ImU32>(std::clamp(static_cast<float>(colour >> 24) * alpha, 0.0f, 255.0f) + 0.5f)
                          << 24);

            vertex[i].pos = { at.x + source[i].pos.x, at.y + source[i].pos.y };
            vertex[i].uv = piece.textured ? source[i].uv : white;
            vertex[i].col = colour;
        }

        list->_VtxWritePtr += piece.vertexCount;
        list->_VtxCurrentIdx += piece.vertexCount;

        if (piece.textured)
            list->PopTexture();

        if (piece.clipped)
            list->PopClipRect();
    }
}

void RmlRender::SetTransform(const Rml::Matrix4f* transform)
{
    _transformed = transform != nullptr;

    if (_transformed)
        _transform = *transform;
}
