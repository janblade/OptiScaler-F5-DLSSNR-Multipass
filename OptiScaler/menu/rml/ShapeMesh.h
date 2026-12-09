#pragma once

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

// Meshes for the theme shapes (menu/rml/ThemeDecorators.cpp). The menu has no multisampling, so every edge carries its
// own one pixel soft fringe. No ImGui, no RmlUi: unit tested on the host (tests/rml_shape_mesh_smoke.cpp).
namespace ShapeMesh
{
struct Vec
{
    float x = 0.0f;
    float y = 0.0f;
};

struct Vertex
{
    Vec pos;
    float alpha = 1.0f; // of the shape's colour
};

struct Mesh
{
    std::vector<Vertex> vertices;
    std::vector<int> indices;
};

enum class Corner
{
    Cut,
    Round
};

// A box with its four corners (top left, top right, bottom right, bottom left) cut or rounded by that many pixels.
// Clockwise on screen. Sizes are kept to half of the shorter side.
inline std::vector<Vec> Outline(Vec min, Vec max, Corner style, const float (&corner)[4])
{
    const float limit = std::max(0.0f, std::min(max.x - min.x, max.y - min.y) * 0.5f);
    const Vec at[4] = { min, { max.x, min.y }, max, { min.x, max.y } };
    // Directions along the edge that arrives at the corner and the one that leaves it
    const Vec in[4] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };
    const Vec out[4] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };

    std::vector<Vec> points;

    for (int i = 0; i < 4; i++)
    {
        const float size = std::clamp(corner[i], 0.0f, limit);

        if (size < 0.5f)
        {
            points.push_back(at[i]);
            continue;
        }

        const int steps = style == Corner::Cut ? 1 : std::clamp(static_cast<int>(size * 0.6f) + 3, 4, 24);
        const Vec centre { at[i].x + (out[i].x - in[i].x) * size, at[i].y + (out[i].y - in[i].y) * size };

        for (int s = 0; s <= steps; s++)
        {
            const float angle = 1.57079633f * static_cast<float>(s) / static_cast<float>(steps);
            const float c = std::cos(angle) * size;
            const float n = std::sin(angle) * size;
            points.push_back({ centre.x - out[i].x * c + in[i].x * n, centre.y - out[i].y * c + in[i].y * n });
        }
    }

    return points;
}

// The outline moved outwards (negative: inwards) by `distance`, corner for corner.
inline std::vector<Vec> Offset(const std::vector<Vec>& points, float distance)
{
    const size_t n = points.size();
    std::vector<Vec> moved(n);

    const auto normal = [](Vec a, Vec b)
    {
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        const float length = std::sqrt(dx * dx + dy * dy);
        return length > 1e-6f ? Vec { dy / length, -dx / length } : Vec {};
    };

    for (size_t i = 0; i < n; i++)
    {
        const Vec a = normal(points[(i + n - 1) % n], points[i]);
        const Vec b = normal(points[i], points[(i + 1) % n]);
        const Vec sum { a.x + b.x, a.y + b.y };
        // Exact mitre, kept to twice the distance on very sharp corners
        const float square = std::max(sum.x * sum.x + sum.y * sum.y, 0.5f);
        const float k = distance * 2.0f / square;
        moved[i] = { points[i].x + sum.x * k, points[i].y + sum.y * k };
    }

    return moved;
}

inline int Append(Mesh& mesh, const std::vector<Vec>& ring, float alpha)
{
    const int first = static_cast<int>(mesh.vertices.size());

    for (const Vec& p : ring)
        mesh.vertices.push_back({ p, alpha });

    return first;
}

// Quads between two rings of n points each; a closed ring joins its last point to its first
inline void Band(Mesh& mesh, int a, int b, int n, bool closed = true)
{
    for (int i = 0; i < (closed ? n : n - 1); i++)
    {
        const int j = (i + 1) % n;
        for (const int index : { a + i, a + j, b + j, a + i, b + j, b + i })
            mesh.indices.push_back(index);
    }
}

// A filled convex outline
inline void Fill(Mesh& mesh, const std::vector<Vec>& outline)
{
    const int n = static_cast<int>(outline.size());

    if (n < 3)
        return;

    const int inner = Append(mesh, Offset(outline, -0.5f), 1.0f);
    const int outer = Append(mesh, Offset(outline, 0.5f), 0.0f);

    for (int i = 2; i < n; i++)
        for (const int index : { inner, inner + i - 1, inner + i })
            mesh.indices.push_back(index);

    Band(mesh, inner, outer, n);
}

// A line of `width` pixels just inside the outline
inline void Border(Mesh& mesh, const std::vector<Vec>& outline, float width)
{
    const int n = static_cast<int>(outline.size());

    if (n < 3 || width <= 0.0f)
        return;

    // Lines under a pixel stay a pixel wide and get fainter instead
    const float alpha = std::min(width, 1.0f);
    const float solid = std::max(width, 1.0f);
    const int a = Append(mesh, Offset(outline, 0.5f), 0.0f);
    const int b = Append(mesh, Offset(outline, -0.5f), alpha);
    const int c = Append(mesh, Offset(outline, -solid + 0.5f), alpha);
    const int d = Append(mesh, Offset(outline, -solid - 0.5f), 0.0f);
    Band(mesh, a, b, n);
    Band(mesh, b, c, n);
    Band(mesh, c, d, n);
}

// A soft light around the outline that fades out over `size` pixels
inline void Glow(Mesh& mesh, const std::vector<Vec>& outline, float size)
{
    const int n = static_cast<int>(outline.size());

    if (n < 3 || size <= 0.0f)
        return;

    constexpr int kRings = 5;
    int last = Append(mesh, outline, 1.0f);

    for (int r = 1; r <= kRings; r++)
    {
        const float t = static_cast<float>(r) / kRings;
        const int ring = Append(mesh, Offset(outline, size * t), (1.0f - t) * (1.0f - t));
        Band(mesh, last, ring, n);
        last = ring;
    }
}

// An open line of `width` pixels through the points, with soft sides
inline void Line(Mesh& mesh, const std::vector<Vec>& points, float width)
{
    const int n = static_cast<int>(points.size());

    if (n < 2 || width <= 0.0f)
        return;

    const float half = std::max(width, 1.0f) * 0.5f;
    const float alpha = std::min(width, 1.0f);
    std::vector<Vec> side(n);

    for (int i = 0; i < n; i++)
    {
        const auto normal = [&](int a, int b)
        {
            const float dx = points[b].x - points[a].x;
            const float dy = points[b].y - points[a].y;
            const float length = std::max(std::sqrt(dx * dx + dy * dy), 1e-6f);
            return Vec { dy / length, -dx / length };
        };

        const Vec a = i > 0 ? normal(i - 1, i) : normal(i, i + 1);
        const Vec b = i + 1 < n ? normal(i, i + 1) : a;
        const Vec sum { a.x + b.x, a.y + b.y };
        const float k = 2.0f / std::max(sum.x * sum.x + sum.y * sum.y, 0.5f);
        side[i] = { sum.x * k, sum.y * k };
    }

    int last = -1;

    for (const auto& [distance, strength] :
         { std::pair { half + 0.5f, 0.0f }, { half - 0.5f, alpha }, { -half + 0.5f, alpha }, { -half - 0.5f, 0.0f } })
    {
        std::vector<Vec> ring(n);

        for (int i = 0; i < n; i++)
            ring[i] = { points[i].x + side[i].x * distance, points[i].y + side[i].y * distance };

        const int first = Append(mesh, ring, strength);

        if (last >= 0)
            Band(mesh, last, first, n, false);

        last = first;
    }
}
} // namespace ShapeMesh
