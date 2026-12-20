#include "ThemeDecorators.h"
#include "ShapeMesh.h"

#include <RmlUi/Core.h>

#include <functional>
#include <memory>

namespace
{
using ShapeMesh::Vec;

// The part of a decorator that differs: draws into the mesh, given the painted area in pixels and a dp -> px function
using ToPx = std::function<float(const Rml::NumericValue&)>;

struct Part
{
    std::function<void(ShapeMesh::Mesh&, Vec min, Vec max, const ToPx&)> build;
    Rml::Colourb colour;
};

class ShapeDecorator final : public Rml::Decorator
{
  public:
    std::vector<Part> parts;

    Rml::DecoratorDataHandle GenerateElementData(Rml::Element* element, Rml::BoxArea area) const override
    {
        Rml::RenderManager* manager = element->GetRenderManager();

        if (manager == nullptr)
            return INVALID_DECORATORDATAHANDLE;

        const Rml::RenderBox box = element->GetRenderBox(area);
        const Rml::Vector2f offset = box.GetFillOffset();
        const Rml::Vector2f size = box.GetFillSize();
        const float opacity = element->GetComputedValues().opacity();
        const ToPx px = [element](const Rml::NumericValue& v)
        { return v.unit == Rml::Unit::NUMBER ? v.number : element->ResolveLength(v); };

        Rml::Mesh mesh;

        for (const Part& part : parts)
        {
            if (part.colour.alpha == 0)
                continue;

            ShapeMesh::Mesh shape;
            part.build(shape, { offset.x, offset.y }, { offset.x + size.x, offset.y + size.y }, px);

            const int base = static_cast<int>(mesh.vertices.size());

            for (const auto& v : shape.vertices)
                mesh.vertices.push_back(
                    { { v.pos.x, v.pos.y }, part.colour.ToPremultiplied(opacity * v.alpha), { 0.0f, 0.0f } });

            for (const int index : shape.indices)
                mesh.indices.push_back(base + index);
        }

        // Nothing to draw (a gauge at 0) is no error; an invalid handle would be logged as one
        if (mesh.indices.empty())
            return reinterpret_cast<Rml::DecoratorDataHandle>(new Rml::Geometry());

        return reinterpret_cast<Rml::DecoratorDataHandle>(new Rml::Geometry(manager->MakeGeometry(std::move(mesh))));
    }

    void ReleaseElementData(Rml::DecoratorDataHandle data) const override
    {
        delete reinterpret_cast<Rml::Geometry*>(data);
    }

    void RenderElement(Rml::Element* element, Rml::DecoratorDataHandle data) const override
    {
        reinterpret_cast<Rml::Geometry*>(data)->Render(element->GetAbsoluteOffset(Rml::BoxArea::Border));
    }
};

class Instancer : public Rml::DecoratorInstancer
{
  protected:
    Rml::PropertyId Length(const char* name, const char* fallback)
    {
        return RegisterProperty(name, fallback).AddParser("length").AddParser("number").GetId();
    }

    Rml::PropertyId Colour(const char* name)
    {
        return RegisterProperty(name, "transparent").AddParser("color").GetId();
    }

    static Rml::NumericValue Number(const Rml::PropertyDictionary& p, Rml::PropertyId id)
    {
        return p.GetProperty(id)->GetNumericValue();
    }

    static Rml::Colourb ColourOf(const Rml::PropertyDictionary& p, Rml::PropertyId id)
    {
        return p.GetProperty(id)->Get<Rml::Colourb>();
    }
};

// frame and glow share their first five values
class BoxInstancer final : public Instancer
{
  public:
    explicit BoxInstancer(bool glow) : _glow(glow)
    {
        _style = RegisterProperty("corner", "cut").AddParser("keyword", "cut, round").GetId();
        _size[0] = Length("top-left", "0");
        _size[1] = Length("top-right", "0");
        _size[2] = Length("bottom-right", "0");
        _size[3] = Length("bottom-left", "0");
        _fill = Colour("fill");

        if (!glow)
            _border = Colour("line");

        _width = Length("width", glow ? "8dp" : "1dp");
        RegisterShorthand("decorator",
                          glow ? "corner, top-left, top-right, bottom-right, bottom-left, fill, width"
                               : "corner, top-left, top-right, bottom-right, bottom-left, fill, line, width",
                          Rml::ShorthandType::FallThrough);
    }

    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary& p,
                                                     const Rml::DecoratorInstancerInterface&) override
    {
        const auto style = p.GetProperty(_style)->Get<int>() == 1 ? ShapeMesh::Corner::Round : ShapeMesh::Corner::Cut;
        const Rml::NumericValue size[4] = { Number(p, _size[0]), Number(p, _size[1]), Number(p, _size[2]),
                                            Number(p, _size[3]) };
        const Rml::NumericValue width = Number(p, _width);
        const auto outline = [=](Vec min, Vec max, const ToPx& px)
        {
            const float corner[4] = { px(size[0]), px(size[1]), px(size[2]), px(size[3]) };
            return ShapeMesh::Outline(min, max, style, corner);
        };

        auto decorator = Rml::MakeShared<ShapeDecorator>();

        if (_glow)
        {
            decorator->parts.push_back({ [=](ShapeMesh::Mesh& mesh, Vec min, Vec max, const ToPx& px)
                                         { ShapeMesh::Glow(mesh, outline(min, max, px), px(width)); },
                                         ColourOf(p, _fill) });
            return decorator;
        }

        decorator->parts.push_back({ [=](ShapeMesh::Mesh& mesh, Vec min, Vec max, const ToPx& px)
                                     { ShapeMesh::Fill(mesh, outline(min, max, px)); }, ColourOf(p, _fill) });
        decorator->parts.push_back({ [=](ShapeMesh::Mesh& mesh, Vec min, Vec max, const ToPx& px)
                                     { ShapeMesh::Border(mesh, outline(min, max, px), px(width)); },
                                     ColourOf(p, _border) });
        return decorator;
    }

  private:
    bool _glow;
    Rml::PropertyId _style {}, _size[4] {}, _fill {}, _border {}, _width {};
};

class BracketsInstancer final : public Instancer
{
  public:
    BracketsInstancer()
    {
        _where = RegisterProperty("where", "all").AddParser("keyword", "all, tl-br, tr-bl").GetId();
        _cut = Length("cut", "0");
        _length = Length("length", "16dp");
        _colour = Colour("colour");
        _width = Length("width", "2dp");
        RegisterShorthand("decorator", "where, cut, length, colour, width", Rml::ShorthandType::FallThrough);
    }

    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary& p,
                                                     const Rml::DecoratorInstancerInterface&) override
    {
        const int where = p.GetProperty(_where)->Get<int>();
        const auto cut = Number(p, _cut), length = Number(p, _length), width = Number(p, _width);
        auto decorator = Rml::MakeShared<ShapeDecorator>();
        decorator->parts.push_back({ [=](ShapeMesh::Mesh& mesh, Vec min, Vec max, const ToPx& px)
                                     {
                                         const float c = px(cut), l = px(length), w = px(width), in = w * 0.5f;
                                         // Corner, and the way into the box from it
                                         const struct
                                         {
                                             Vec at, way;
                                             bool diagonal;
                                         } corners[] = { { { min.x + in, min.y + in }, { 1, 1 }, true },
                                                         { { max.x - in, max.y - in }, { -1, -1 }, true },
                                                         { { max.x - in, min.y + in }, { -1, 1 }, false },
                                                         { { min.x + in, max.y - in }, { 1, -1 }, false } };

                                         for (const auto& k : corners)
                                         {
                                             if ((where == 1 && !k.diagonal) || (where == 2 && k.diagonal))
                                                 continue;

                                             std::vector<Vec> line { { k.at.x, k.at.y + k.way.y * (c + l) },
                                                                     { k.at.x, k.at.y + k.way.y * c } };

                                             if (c > 0.5f)
                                                 line.push_back({ k.at.x + k.way.x * c, k.at.y });

                                             line.push_back({ k.at.x + k.way.x * (c + l), k.at.y });
                                             ShapeMesh::Line(mesh, line, w);
                                         }
                                     },
                                     ColourOf(p, _colour) });
        return decorator;
    }

  private:
    Rml::PropertyId _where {}, _cut {}, _length {}, _colour {}, _width {};
};

// segments (slant 0, cut off at the right edge) and stripes
class BarsInstancer final : public Instancer
{
  public:
    explicit BarsInstancer(bool slanted)
    {
        _cell = Length("cell", "6dp");
        _gap = Length("gap", "2dp");

        if (slanted)
            _slant = Length("slant", "4dp");

        _slanted = slanted;
        _colour = Colour("colour");
        RegisterShorthand("decorator", slanted ? "cell, gap, slant, colour" : "cell, gap, colour",
                          Rml::ShorthandType::FallThrough);
    }

    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary& p,
                                                     const Rml::DecoratorInstancerInterface&) override
    {
        const auto cell = Number(p, _cell), gap = Number(p, _gap);
        const auto slant = _slanted ? Number(p, _slant) : Rml::NumericValue(0.0f, Rml::Unit::PX);
        auto decorator = Rml::MakeShared<ShapeDecorator>();
        decorator->parts.push_back(
            { [=](ShapeMesh::Mesh& mesh, Vec min, Vec max, const ToPx& px)
              {
                  const float w = std::max(px(cell), 1.0f), s = px(slant);
                  const float step = std::max(w + px(gap), 2.0f);
                  int left = 512; // a theme cannot ask for an endless mesh

                  const float lean = std::max(s, 0.0f);

                  for (float x = min.x + lean - s; x + lean < max.x - 0.25f && left-- > 0; x += step)
                  {
                      const float end = std::min(x + w, max.x - lean);
                      ShapeMesh::Fill(mesh, { { x + s, min.y }, { end + s, min.y }, { end, max.y }, { x, max.y } });
                  }
              },
              ColourOf(p, _colour) });
        return decorator;
    }

  private:
    bool _slanted = false;
    Rml::PropertyId _cell {}, _gap {}, _slant {}, _colour {};
};
// fold: the open / closed arrow of a card header or a page list group, drawn as two lines (no picture to keep)
class FoldInstancer final : public Instancer
{
  public:
    FoldInstancer()
    {
        _way = RegisterProperty("way", "down").AddParser("keyword", "down, right").GetId();
        _colour = Colour("colour");
        _width = Length("width", "1.6dp");
        RegisterShorthand("decorator", "way, colour, width", Rml::ShorthandType::FallThrough);
    }

    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary& p,
                                                     const Rml::DecoratorInstancerInterface&) override
    {
        const bool right = p.GetProperty(_way)->Get<int>() == 1;
        const auto width = Number(p, _width);
        auto decorator = Rml::MakeShared<ShapeDecorator>();
        decorator->parts.push_back(
            { [=](ShapeMesh::Mesh& mesh, Vec min, Vec max, const ToPx& px)
              {
                  const float w = max.x - min.x, h = max.y - min.y;
                  const auto at = [&](float x, float y) { return Vec { min.x + w * x, min.y + h * y }; };

                  if (right)
                      ShapeMesh::Line(mesh, { at(0.34f, 0.15f), at(0.68f, 0.5f), at(0.34f, 0.85f) }, px(width));
                  else
                      ShapeMesh::Line(mesh, { at(0.15f, 0.34f), at(0.5f, 0.68f), at(0.85f, 0.34f) }, px(width));
              },
              ColourOf(p, _colour) });
        return decorator;
    }

  private:
    Rml::PropertyId _way {}, _colour {}, _width {};
};
} // namespace

void ThemeDecorators::Register()
{
    // RmlUi keeps plain pointers; its factory is emptied by Rml::Shutdown, so the same objects serve every start
    static BoxInstancer frame(false);
    static BoxInstancer glow(true);
    static BracketsInstancer brackets;
    static BarsInstancer segments(false);
    static BarsInstancer stripes(true);
    static FoldInstancer fold;

    Rml::Factory::RegisterDecoratorInstancer("frame", &frame);
    Rml::Factory::RegisterDecoratorInstancer("glow", &glow);
    Rml::Factory::RegisterDecoratorInstancer("brackets", &brackets);
    Rml::Factory::RegisterDecoratorInstancer("segments", &segments);
    Rml::Factory::RegisterDecoratorInstancer("stripes", &stripes);
    Rml::Factory::RegisterDecoratorInstancer("fold", &fold);
}
