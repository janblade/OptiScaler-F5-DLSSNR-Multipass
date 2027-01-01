#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace native::fsr1
{
enum class Pass : uint8_t
{
    None,
    Easu,
    Rcas
};
enum class Stage : uint8_t
{
    Other,
    Pixel,
    Compute
};

struct ShaderInfo
{
    Pass pass = Pass::None;
    Stage stage = Stage::Other;
    bool uber = false;
    int textureRegister = -1, textureSpace = 0;
    int constantRegister = -1, constantSpace = 0;
    int outputRegister = -1, outputSpace = 0;
    uint32_t textures = 0, constantBuffers = 0, uavs = 0;
    uint32_t numthreads[3] {};
};

struct EasuConstants
{
    uint32_t inputWidth = 0, inputHeight = 0;    // texture size (1/con1.xy)
    float viewportWidth = 0, viewportHeight = 0; // input viewport in pixels (con0.xy * output size)
    uint32_t outputWidth = 0, outputHeight = 0;  // output size, only when the caller gives it (see below)
    float scaleX = 0, scaleY = 0;                // viewport / output (con0.xy)
    float offsetX = 0, offsetY = 0;              // input offset in pixels decoded from con0.zw
};

namespace detail
{
inline uint32_t Rd32(const uint8_t* p)
{
    uint32_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

constexpr uint32_t FourCC(char a, char b, char c, char d)
{
    return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24;
}

inline Stage StageOf(uint32_t programVersion)
{
    // DXBC version token and DXIL program version share the layout: shader kind in the high 16 bits.
    switch (programVersion >> 16)
    {
    case 0:
        return Stage::Pixel;
    case 5:
        return Stage::Compute;
    default:
        return Stage::Other;
    }
}

struct Blob
{
    const uint8_t* data = nullptr;
    size_t size = 0;
};

struct Container
{
    Blob dxil, shex, psv0;
};

inline bool ParseContainer(const uint8_t* p, size_t size, Container& c)
{
    if (!p || size < 32 || Rd32(p) != FourCC('D', 'X', 'B', 'C'))
        return false;
    const uint32_t total = Rd32(p + 24);
    if (total < 32 || total > size)
        return false;
    const uint32_t parts = Rd32(p + 28);
    if (parts > (total - 32) / 4)
        return false;
    for (uint32_t i = 0; i < parts; ++i)
    {
        const uint32_t offset = Rd32(p + 32 + 4 * size_t(i));
        if (offset > total || total - offset < 8)
            continue;
        const uint32_t fourcc = Rd32(p + offset), length = Rd32(p + offset + 4);
        if (length > total - offset - 8)
            continue;
        const Blob part { p + offset + 8, length };
        if (fourcc == FourCC('D', 'X', 'I', 'L') && !c.dxil.data)
            c.dxil = part;
        else if ((fourcc == FourCC('S', 'H', 'E', 'X') || fourcc == FourCC('S', 'H', 'D', 'R')) && !c.shex.data)
            c.shex = part;
        else if (fourcc == FourCC('P', 'S', 'V', '0') && !c.psv0.data)
            c.psv0 = part;
    }
    return true;
}

// Two low-precision approximations identify EASU. RCAS has the medium-precision reciprocal.
constexpr std::array<uint32_t, 6> constants { 0x7784, 0x59a3, 0x778d, 0x7ef07ebb, 0x5f347d74, 0x7ef19fff };
constexpr uint64_t SignedVbr8(uint32_t n)
{
    uint64_t bits = 0;
    uint64_t value = uint64_t(n) * 2;
    for (unsigned shift = 0; value; shift += 8)
    {
        bits |= ((value & 127) | (value > 127 ? 128 : 0)) << shift;
        value >>= 7;
    }
    return bits;
}

inline unsigned DxilConstants(Blob ir)
{
    // At every bit alignment, bytes 1 and 2 are entirely inside the encoded integer.
    static constexpr auto candidates = []
    {
        std::array<uint8_t, 65536> table {};
        for (auto v : constants)
            for (int i = 0; i < 8; ++i)
                table[uint16_t(SignedVbr8(v) >> (8 - i))] = 1;
        return table;
    }();
    unsigned found = 0;
    for (size_t i = 0; i + 3 <= ir.size; ++i)
    {
        uint16_t key;
        std::memcpy(&key, ir.data + i + 1, 2);
        if (!candidates[key])
            continue;
        uint64_t bits = 0;
        const auto bytes = std::min<size_t>(8, ir.size - i);
        std::memcpy(&bits, ir.data + i, bytes);
        for (unsigned shift = 0; shift < 8; ++shift, bits >>= 1)
            for (unsigned k = 0; k < constants.size(); ++k)
            {
                const unsigned length = k < 3 ? 24 : 40;
                if (shift + length <= bytes * 8 && (bits & ((1ull << length) - 1)) == SignedVbr8(constants[k]))
                    found |= 1u << k;
            }
    }
    return found;
}

// LLVM bitcode stores names in char6, ASCII7 or byte form, not necessarily byte-aligned.
inline bool HasGather(Blob ir)
{
    constexpr std::string_view name = "textureGather";
    for (unsigned width : { 6, 7, 8 })
    {
        uint8_t pattern[14] {};
        unsigned length = 0;
        for (char c : name)
        {
            const int v = width != 6 ? c : c >= 'a' ? c - 'a' : c - 'A' + 26;
            for (unsigned b = 0; b < width; ++b, ++length)
                pattern[length / 8] |= uint8_t(((v >> b) & 1) << (length % 8));
        }
        for (size_t i = 0; i + length <= ir.size * 8; ++i)
        {
            unsigned b = 0;
            for (; b < length; b += 8)
            {
                const size_t j = (i + b) / 8;
                const unsigned v = ir.data[j] | (j + 1 < ir.size ? unsigned(ir.data[j + 1]) << 8 : 0);
                const unsigned mask = (1u << std::min<unsigned>(8u, length - b)) - 1;
                if (((v >> (i % 8)) & mask) != pattern[b / 8])
                    break;
            }
            if (b >= length)
                return true;
        }
    }
    return false;
}

inline void Binding(ShaderInfo& s, unsigned kind, unsigned reg, unsigned space)
{
    if (kind == 2 && !s.constantBuffers++)
        s.constantRegister = int(reg), s.constantSpace = int(space);
    if (kind >= 3 && kind <= 5 && !s.textures++)
        s.textureRegister = int(reg), s.textureSpace = int(space);
    if (kind >= 6 && kind <= 9 && !s.uavs++)
        s.outputRegister = int(reg), s.outputSpace = int(space);
}

inline bool Psv(Blob p, ShaderInfo& s)
{
    if (p.size < 12)
        return false;
    size_t size = Rd32(p.data);
    if (size > p.size - 12)
        return false;
    if (s.stage == Stage::Compute)
    {
        if (size < 48)
            return false;
        std::memcpy(s.numthreads, p.data + 40, 12);
    }
    const unsigned count = Rd32(p.data + size + 4), stride = Rd32(p.data + size + 8);
    if (stride < 16 || count > (p.size - 12 - size) / stride)
        return false;
    for (size_t i = 0; i < count; ++i)
    {
        const auto* entry = p.data + 12 + size + i * stride;
        Binding(s, Rd32(entry), Rd32(entry + 8), Rd32(entry + 4));
        if (Rd32(entry + 8) != Rd32(entry + 12))
            return false;
    }
    return true;
}

inline bool Declarations(Blob b, ShaderInfo& s, bool& gather)
{
    auto word = [&](size_t i) { return Rd32(b.data + i * 4); };
    const size_t size = word(1);
    if (size < 2 || size > b.size / 4)
        return false;
    for (size_t i = 2; i < size;)
    {
        const auto token = word(i), op = token & 2047;
        size_t n = op == 53 ? (i + 1 < size ? word(i + 1) : 0) : (token >> 24) & 127;
        if (!n || n > size - i)
            return false;
        const auto end = i + n;
        size_t pos = i + 1;
        for (bool ext = token >> 31; ext && pos < end;)
            ext = word(pos++) >> 31;
        if (op == 155 && end - pos == 3)
            std::memcpy(s.numthreads, b.data + 4 * pos, 12);
        if (op == 109 || (op >= 126 && op <= 128) || (op >= 219 && op <= 222))
            gather = true;
        if (op == 88 || op == 89 || op == 161 || op == 162 || (op >= 156 && op <= 158))
        {
            if (end - pos < 2)
                return false;
            const bool range = ((word(pos) >> 20) & 3) == 3;
            if (range && (end - pos < 5 || word(pos + 2) != word(pos + 3)))
                return false;
            Binding(s, op == 89 ? 2 : op >= 156 && op <= 158 ? 6 : 3, word(pos + 1 + range), range ? word(end - 1) : 0);
        }
        i = end;
    }
    return true;
}

inline bool SizeFromReciprocal(uint32_t bits, uint32_t& size)
{
    const float r = std::bit_cast<float>(bits);
    if (!(r >= 1.0f / 16384.0f && r <= 1.0f / 16.0f))
        return false;
    size = uint32_t(std::floor(1.0 / double(r) + 0.5));
    const uint32_t back = std::bit_cast<uint32_t>(1.0f / float(size));
    return back + 1 >= bits && back <= bits + 1;
}
} // namespace detail

inline ShaderInfo Classify(const void* bytecode, size_t size)
{
    using namespace detail;
    Container c;
    if (!ParseContainer(static_cast<const uint8_t*>(bytecode), size, c))
        return {};
    const bool dxil = c.dxil.data != nullptr;
    const auto code = dxil ? c.dxil : c.shex;
    if (code.size < 8)
        return {};
    ShaderInfo s;
    bool gather = false;
    s.stage = StageOf(Rd32(code.data));
    if (s.stage == Stage::Other || !(dxil ? Psv(c.psv0, s) : Declarations(code, s, gather)))
        return {};
    if (s.textures != 1 || s.constantBuffers != 1 || s.uavs != unsigned(s.stage == Stage::Compute))
        return {};
    unsigned found = 0;
    Blob ir {};
    if (dxil)
    {
        if (code.size < 24 || Rd32(code.data + 8) != FourCC('D', 'X', 'I', 'L'))
            return {};
        const size_t start = 8ull + Rd32(code.data + 16), len = Rd32(code.data + 20);
        if (start > code.size || len > code.size - start)
            return {};
        ir = { code.data + start, len };
        found = DxilConstants(ir);
    }
    else
    {
        for (size_t i = 2; i < Rd32(code.data + 4); ++i)
            for (unsigned k = 0; k < constants.size(); ++k)
                if (Rd32(code.data + i * 4) == constants[k])
                    found |= 1u << k;
    }
    const bool easu = (found & 3) == 3 || (found & 24) == 24;
    const bool rcas = (found & (4 | 32)) != 0;
    if (easu && (dxil ? HasGather(ir) : gather))
    {
        s.pass = Pass::Easu;
        s.uber = rcas;
    }
    else if (rcas)
        s.pass = Pass::Rcas;
    return s;
}

inline bool DecodeEasu(const uint32_t con[16], uint32_t outputWidth, uint32_t outputHeight, EasuConstants* out)
{
    using namespace detail;
    if (!con)
        return false;
    const uint32_t* c0 = con;
    const uint32_t* c1 = con + 4;
    const uint32_t* c2 = con + 8;
    const uint32_t* c3 = con + 12;
    constexpr uint32_t kSign = 0x80000000u, kExponentOne = 1u << 23;

    // con1..con3 are +-1, 2 and 4 times 1/size: exact in float, so exact in the bits (sign flips, exponent steps).
    if (c1[2] != c1[0] || c2[2] != c1[0] || c2[0] != (c1[0] ^ kSign) || c1[3] != (c1[1] ^ kSign))
        return false;
    if (c2[1] != c1[1] + kExponentOne || c2[3] != c2[1] || c3[1] != c1[1] + 2 * kExponentOne)
        return false;
    if (c3[0] != 0 && c3[0] != kSign) // 0 * 1/width; con3.zw are padding and not looked at
        return false;

    EasuConstants r;
    if (!SizeFromReciprocal(c1[0], r.inputWidth) || !SizeFromReciprocal(c1[1], r.inputHeight))
        return false;
    r.scaleX = std::bit_cast<float>(c0[0]);
    r.scaleY = std::bit_cast<float>(c0[1]);
    if (!(r.scaleX >= 0.2f && r.scaleX <= 1.0001f && r.scaleY >= 0.2f && r.scaleY <= 1.0001f)) // 1x to 5x
        return false;
    // con0.zw = 0.5 * scale - 0.5 + offset (FsrEasuConOffset; plain FsrEasuCon has no offset).
    r.offsetX = std::bit_cast<float>(c0[2]) - (0.5f * r.scaleX - 0.5f);
    r.offsetY = std::bit_cast<float>(c0[3]) - (0.5f * r.scaleY - 0.5f);
    if (!(std::fabs(r.offsetX) < float(r.inputWidth) && std::fabs(r.offsetY) < float(r.inputHeight)))
        return false;
    if (outputWidth && outputHeight)
    {
        r.outputWidth = outputWidth;
        r.outputHeight = outputHeight;
        r.viewportWidth = r.scaleX * float(outputWidth);
        r.viewportHeight = r.scaleY * float(outputHeight);
        // The viewport has to fit in the input texture: an output size that does not belong to these constants
        // (a render target the pass does not draw to) gives a viewport larger than the texture.
        if (!(r.viewportWidth >= 1.0f && r.viewportHeight >= 1.0f &&
              r.offsetX + r.viewportWidth <= float(r.inputWidth) + 0.5f &&
              r.offsetY + r.viewportHeight <= float(r.inputHeight) + 0.5f))
            return false;
    }
    if (out)
        *out = r;
    return true;
}

} // namespace native::fsr1
