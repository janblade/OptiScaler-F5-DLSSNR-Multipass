// Host test of the theme shapes' meshes (menu/rml/ShapeMesh.h).
// cl /std:c++20 /EHsc /W4 /O2 /I. /IOptiScaler tests\rml_shape_mesh_smoke.cpp
#include "menu/rml/ShapeMesh.h"

#include <cstdio>

using namespace ShapeMesh;

static int failures = 0;

static void Check(bool ok, const char* what)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", what);
        failures++;
    }
}

// Coverage the mesh gives a point: alpha of the triangle over it, summed
static float At(const Mesh& mesh, Vec p)
{
    float total = 0.0f;

    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
    {
        const Vertex& a = mesh.vertices[mesh.indices[i]];
        const Vertex& b = mesh.vertices[mesh.indices[i + 1]];
        const Vertex& c = mesh.vertices[mesh.indices[i + 2]];
        const float d = (b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (c.pos.x - a.pos.x) * (b.pos.y - a.pos.y);

        if (std::fabs(d) < 1e-6f)
            continue;

        const float v = ((p.x - a.pos.x) * (c.pos.y - a.pos.y) - (c.pos.x - a.pos.x) * (p.y - a.pos.y)) / d;
        const float w = ((b.pos.x - a.pos.x) * (p.y - a.pos.y) - (p.x - a.pos.x) * (b.pos.y - a.pos.y)) / d;

        if (v >= 0.0f && w >= 0.0f && v + w <= 1.0f)
            total += a.alpha * (1.0f - v - w) + b.alpha * v + c.alpha * w;
    }

    return total;
}

static bool Near(float a, float b) { return std::fabs(a - b) < 0.02f; }

int main()
{
    const float cut[4] = { 10, 0, 10, 0 };
    const auto outline = Outline({ 0, 0 }, { 100, 50 }, Corner::Cut, cut);
    Check(outline.size() == 6, "two cut corners give six points");

    Mesh fill;
    Fill(fill, outline);
    Check(Near(At(fill, { 50.3f, 25.1f }), 1.0f), "the middle is solid");
    Check(Near(At(fill, { 2, 2 }), 0.0f), "the cut corner is empty");
    Check(At(fill, { 97, 3 }) > 0.98f, "the square corner is full");
    Check(Near(At(fill, { 30.3f, 0.0f }), 0.5f), "the edge is half covered");
    Check(Near(At(fill, { 5.1f, 5.1f }), 0.64f), "the slanted edge fades over one pixel");
    Check(Near(At(fill, { 30.3f, -1.0f }), 0.0f), "nothing a pixel outside");

    Mesh border;
    Border(border, outline, 2.0f);
    Check(Near(At(border, { 30.3f, 1.0f }), 1.0f), "the line is just inside the edge");
    Check(Near(At(border, { 30.3f, 25.0f }), 0.0f), "the border leaves the middle empty");

    const float round[4] = { 500, 500, 500, 500 };
    Mesh pill;
    Fill(pill, Outline({ 0, 0 }, { 100, 50 }, Corner::Round, round));
    Check(Near(At(pill, { 3, 3 }), 0.0f) && At(pill, { 50.3f, 2.1f }) > 0.98f, "an oversized radius becomes a pill");

    Mesh glow;
    Glow(glow, outline, 8.0f);
    Check(At(glow, { 30.3f, -2.0f }) > At(glow, { 30.3f, -6.0f }) && Near(At(glow, { 30.3f, -9.0f }), 0.0f),
          "the glow fades out");

    Mesh line;
    Line(line, { { 0, 20 }, { 0, 0 }, { 20, 0 } }, 2.0f);
    Check(At(line, { 10.1f, 0.1f }) > 0.98f && Near(At(line, { 10.1f, 5.0f }), 0.0f), "a bent line");

    Mesh empty;
    Fill(empty, {});
    Border(empty, outline, 0.0f);
    Check(empty.indices.empty(), "nothing in, nothing out");

    for (const Mesh* mesh : { &fill, &border, &pill, &glow, &line })
        for (const int index : mesh->indices)
            Check(index >= 0 && index < static_cast<int>(mesh->vertices.size()), "index in range");

    std::printf(failures == 0 ? "OK\n" : "%d failed\n", failures);
    return failures;
}
