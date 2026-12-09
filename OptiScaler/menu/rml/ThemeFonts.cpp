#include "ThemeFonts.h"
#include "ThemeRules.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/FontEffectInstancer.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace
{
// Text bigger than this is never asked of the font code: it makes a bitmap font of that size. 256 px is far above what
// the panels draw (their largest text is about 20 dp, 6 times that at the largest Menu Scale is 120 px).
constexpr int kMostFontSize = 256;

uint64_t Hash(const unsigned char* data, size_t size)
{
    uint64_t hash = 14695981039346656037ull;

    for (size_t i = 0; i < size; i++)
        hash = (hash ^ data[i]) * 1099511628211ull;

    return hash ^ (static_cast<uint64_t>(size) << 40);
}

std::string Hex(uint64_t value)
{
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

class Engine final : public Rml::FontEngineInterface
{
  public:
    explicit Engine(Rml::FontEngineInterface* base) : _base(base) {}

    void BeginTrial()
    {
        _trial.clear();
        _trialOn = true;
    }

    void Commit()
    {
        if (_trialOn)
            _good = std::move(_trial);

        _trial.clear();
        _trialOn = false;
    }

    void Abandon()
    {
        _trial.clear();
        _trialOn = false;
    }

    size_t Kept() const { return _keptBytes; }

    // A font with no family name of its own would take one from the file: a theme must name its fonts
    bool LoadFontFace(const Rml::String&, int, bool, Rml::Style::FontWeight) override
    {
        Rml::Log::Message(Rml::Log::LT_WARNING, "A font face needs a font-family name");
        return false;
    }

    bool LoadFontFace(const Rml::String& file, int faceIndex, const Rml::String& family, Rml::Style::FontStyle style,
                      Rml::Style::FontWeight weight, bool fallback) override
    {
        const std::string name = ThemeRules::Lower(ThemeRules::Trim(family));

        if (name.empty() || name.size() > 64)
        {
            Rml::Log::Message(Rml::Log::LT_WARNING, "The font face %s needs a font-family name (up to 64 characters)",
                              file.c_str());
            return false;
        }

        // Read once; the same content under the same name is never loaded again
        std::string bytes;
        Rml::FileInterface* files = Rml::GetFileInterface();
        const Rml::FileHandle handle = files != nullptr ? files->Open(file) : 0;

        if (handle == 0)
        {
            Rml::Log::Message(Rml::Log::LT_WARNING, "The font face %s could not be opened", file.c_str());
            return false;
        }

        const size_t length = files->Length(handle);

        if (length == 0 || length > ThemeRules::kMaxFont)
        {
            files->Close(handle);
            Rml::Log::Message(Rml::Log::LT_WARNING, "The font face %s has a size that is not allowed", file.c_str());
            return false;
        }

        bytes.resize(length);
        bytes.resize(files->Read(bytes.data(), length, handle));
        files->Close(handle);

        const uint64_t hash = Hash(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
        const std::string own = name + "~" + Hex(hash); // lower case, as RmlUi wants
        const std::string key =
            own + "/" + std::to_string(static_cast<int>(style)) + "/" + std::to_string(static_cast<int>(weight));

        if (_failed.count(key) != 0)
            return false;

        if (_loaded.count(key) == 0)
        {
            const auto kept = _bytesOf.find(hash);
            const unsigned char* at = nullptr;

            if (kept != _bytesOf.end())
                at = kept->second.get();
            else
            {
                // The bytes stay as long as the process: a variable font is read from them again and again
                if (_keptBytes + bytes.size() > ThemeRules::kMaxKeptFonts)
                {
                    Rml::Log::Message(
                        Rml::Log::LT_WARNING,
                        "The font face %s is not loaded: the theme fonts of this session already take %d MB",
                        file.c_str(), static_cast<int>(_keptBytes >> 20));
                    return false;
                }

                auto copy = std::make_unique<unsigned char[]>(bytes.size());
                std::copy(bytes.begin(), bytes.end(), copy.get());
                at = copy.get();
                _bytesOf[hash] = std::move(copy);
                _keptBytes += bytes.size();
            }

            if (!_base->LoadFontFace(Rml::Span<const Rml::byte>(reinterpret_cast<const Rml::byte*>(at), bytes.size()),
                                     faceIndex, own, style, weight, fallback))
            {
                _failed.insert(key);
                return false;
            }

            _loaded.insert(key);
        }

        auto& list = (_trialOn ? _trial : _good)[name];

        if (std::none_of(list.begin(), list.end(),
                         [&](const Face& f) { return f.own == own && f.style == style && f.weight == weight; }))
            list.push_back({ own, style, weight });

        return true;
    }

    bool LoadFontFace(Rml::Span<const Rml::byte> data, int faceIndex, const Rml::String& family,
                      Rml::Style::FontStyle style, Rml::Style::FontWeight weight, bool fallback) override
    {
        return _base->LoadFontFace(data, faceIndex, family, style, weight, fallback); // OptiScaler's own two fonts
    }

    Rml::FontFaceHandle GetFontFaceHandle(const Rml::String& family, Rml::Style::FontStyle style,
                                          Rml::Style::FontWeight weight, int size) override
    {
        size = std::clamp(size, 1, kMostFontSize);

        // The look being tried, or the one shown, names its own fonts first; the built-in ones are the fallback
        const auto& map = _trialOn ? _trial : _good;

        if (const auto it = map.find(family); it != map.end())
        {
            const Face* best = nullptr;
            int bestScore = 1 << 30;

            for (const Face& face : it->second)
            {
                const int score = (face.style == style ? 0 : 100000) +
                                  std::abs(static_cast<int>(face.weight) - static_cast<int>(weight));

                if (score < bestScore)
                {
                    bestScore = score;
                    best = &face;
                }
            }

            if (best != nullptr)
                if (const Rml::FontFaceHandle handle = _base->GetFontFaceHandle(best->own, style, weight, size))
                    return handle;
        }

        return _base->GetFontFaceHandle(family, style, weight, size);
    }

    Rml::FontEffectsHandle PrepareFontEffects(Rml::FontFaceHandle handle, const Rml::FontEffectList& effects) override
    {
        return _base->PrepareFontEffects(handle, effects);
    }

    const Rml::FontMetrics& GetFontMetrics(Rml::FontFaceHandle handle) override
    {
        return _base->GetFontMetrics(handle);
    }

    int GetStringWidth(Rml::FontFaceHandle handle, Rml::StringView string, const Rml::TextShapingContext& context,
                       Rml::Character prior) override
    {
        return _base->GetStringWidth(handle, string, context, prior);
    }

    int GenerateString(Rml::RenderManager& manager, Rml::FontFaceHandle face, Rml::FontEffectsHandle effects,
                       Rml::StringView string, Rml::Vector2f position, Rml::ColourbPremultiplied colour, float opacity,
                       const Rml::TextShapingContext& context, Rml::TexturedMeshList& meshes) override
    {
        return _base->GenerateString(manager, face, effects, string, position, colour, opacity, context, meshes);
    }

    int GetVersion(Rml::FontFaceHandle handle) override { return _base->GetVersion(handle); }

    void ReleaseFontResources() override { _base->ReleaseFontResources(); }

  private:
    struct Face
    {
        std::string own; // the name RmlUi knows it by
        Rml::Style::FontStyle style;
        Rml::Style::FontWeight weight;
    };

    Rml::FontEngineInterface* _base;
    std::map<std::string, std::vector<Face>> _good, _trial; // by the family name the theme wrote
    bool _trialOn = false;
    std::set<std::string> _loaded, _failed;
    std::map<uint64_t, std::unique_ptr<unsigned char[]>> _bytesOf; // never freed
    size_t _keptBytes = 0;
};

Engine* engine = nullptr;

// A font effect's lengths are bounded before the effect is made: its filter is the square of the width, and the
// instancers of RmlUi allocate it at once. Every way a length can arrive (a value, var(), a rule that applies on hover)
// ends in an instancer, so this is the one place.
class ClampedEffect final : public Rml::FontEffectInstancer
{
  public:
    ClampedEffect(const char* kind, Rml::FontEffectInstancer* inner) : _inner(inner)
    {
        const std::string name = kind;
        const auto length = [this](const char* property, const char* fallback)
        { _lengths.push_back(RegisterProperty(property, fallback, true).AddParser("length").GetId()); };
        const auto colour = [this] { RegisterProperty("color", "white", false).AddParser("color"); };

        if (name == "outline" || name == "blur")
        {
            length("width", "1px");
            colour();
            RegisterShorthand("font-effect", "width, color", Rml::ShorthandType::FallThrough);
        }
        else if (name == "glow")
        {
            length("width-outline", "1px");
            length("width-blur", "-1px");
            length("offset-x", "0px");
            length("offset-y", "0px");
            colour();
            RegisterShorthand("font-effect", "width-outline, width-blur, offset-x, offset-y, color",
                              Rml::ShorthandType::FallThrough);
        }
        else
        {
            length("offset-x", "0px");
            length("offset-y", "0px");
            colour();
            RegisterShorthand("offset", "offset-x, offset-y", Rml::ShorthandType::FallThrough);
            RegisterShorthand("font-effect", "offset-x, offset-y, color", Rml::ShorthandType::FallThrough);
        }
    }

    Rml::SharedPtr<Rml::FontEffect> InstanceFontEffect(const Rml::String& name,
                                                       const Rml::PropertyDictionary& properties) override
    {
        Rml::PropertyDictionary clamped = properties;

        for (const Rml::PropertyId id : _lengths)
        {
            const Rml::Property* property = clamped.GetProperty(id);

            if (property == nullptr)
                continue;

            const float value = property->Get<float>();
            const float limited = ThemeRules::EffectLength(value);

            if (limited != value)
                clamped.SetProperty(id, Rml::Property(limited, Rml::Unit::PX));
        }

        return _inner->InstanceFontEffect(name, clamped);
    }

  private:
    Rml::FontEffectInstancer* _inner;
    std::vector<Rml::PropertyId> _lengths;
};
} // namespace

void ThemeFonts::Install()
{
    if (engine != nullptr)
        return;

    engine = new Engine(Rml::GetFontEngineInterface()); // RmlUi keeps plain pointers, as it does for the decorators
    Rml::SetFontEngineInterface(engine);

    // RmlUi's factory is emptied by Rml::Shutdown and the Compact view never shuts it down; the instancers stay
    static std::vector<std::unique_ptr<ClampedEffect>> instancers;

    for (const char* kind : { "outline", "blur", "glow", "shadow" })
    {
        Rml::FontEffectInstancer* inner = Rml::Factory::GetFontEffectInstancer(kind);

        if (inner == nullptr)
            continue;

        instancers.push_back(std::make_unique<ClampedEffect>(kind, inner));
        Rml::Factory::RegisterFontEffectInstancer(kind, instancers.back().get());
    }
}

void ThemeFonts::BeginTrial()
{
    if (engine != nullptr)
        engine->BeginTrial();
}

void ThemeFonts::Commit()
{
    if (engine != nullptr)
        engine->Commit();
}

void ThemeFonts::Abandon()
{
    if (engine != nullptr)
        engine->Abandon();
}

size_t ThemeFonts::KeptBytes() { return engine != nullptr ? engine->Kept() : 0; }
