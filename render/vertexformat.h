#ifndef VERTEXFORMAT_H
#define VERTEXFORMAT_H

namespace Render
{

// could be 6 or 7...
constexpr int MaxVertexAttribs = 4;

enum class VertexAttribType : uint8_t
{
    Float1,
    Float2,
    Float3,
    Float4,
    Byte4,
    Byte4Norm,
    UByte4,
    UByte4Norm,
    Short2,
    UShort2,
    UShort2Norm,
    Count
};

static_assert(static_cast<int>(VertexAttribType::Count) <= 16, "VertexAttribType must fit in 4 bits");

struct VertexAttribTypeInfo
{
    uint16_t type; // GLenum
    uint8_t size;
    uint8_t normalized;
};

inline const VertexAttribTypeInfo &GetVertexAttribTypeInfo(uint8_t type)
{
    static constexpr VertexAttribTypeInfo s_table[] = {
        { GL_FLOAT, 1, GL_FALSE },
        { GL_FLOAT, 2, GL_FALSE },
        { GL_FLOAT, 3, GL_FALSE },
        { GL_FLOAT, 4, GL_FALSE },
        { GL_BYTE, 4, GL_FALSE },
        { GL_BYTE, 4, GL_TRUE },
        { GL_UNSIGNED_BYTE, 4, GL_FALSE },
        { GL_UNSIGNED_BYTE, 4, GL_TRUE },
        { GL_SHORT, 2, GL_FALSE },
        { GL_UNSIGNED_SHORT, 2, GL_FALSE },
        { GL_UNSIGNED_SHORT, 2, GL_TRUE }
    };

    static_assert(Q_countof(s_table) == static_cast<int>(VertexAttribType::Count), "bruh");
    GL3_ASSERT(type < Q_countof(s_table));
    return s_table[type];
}

// try to infer the attribute type
inline VertexAttribType InferVertexAttribType(const float *, bool normalized) { GL3_ASSERT(!normalized); return VertexAttribType::Float1; }
inline VertexAttribType InferVertexAttribType(const Vector2 *, bool normalized) { GL3_ASSERT(!normalized); return VertexAttribType::Float2; }
inline VertexAttribType InferVertexAttribType(const Vector3 *, bool normalized) { GL3_ASSERT(!normalized); return VertexAttribType::Float3; }
inline VertexAttribType InferVertexAttribType(const Vector4 *, bool normalized) { GL3_ASSERT(!normalized); return VertexAttribType::Float4; }

inline VertexAttribType InferVertexAttribType(const int8_t (*)[4], bool normalized) { return normalized ? VertexAttribType::Byte4Norm : VertexAttribType::Byte4; }
inline VertexAttribType InferVertexAttribType(const uint8_t (*)[4], bool normalized) { return normalized ? VertexAttribType::UByte4Norm : VertexAttribType::UByte4; }
inline VertexAttribType InferVertexAttribType(const int16_t (*)[2], bool normalized) { GL3_ASSERT(!normalized); return VertexAttribType::Short2; }
inline VertexAttribType InferVertexAttribType(const uint16_t (*)[2], bool normalized) { return normalized ? VertexAttribType::UShort2Norm : VertexAttribType::UShort2; }

struct VertexAttrib
{
    uint8_t offset : 4; // offset in 4-byte units
    uint8_t type : 4; // VertexAttribType
};

struct alignas(4) VertexFormat
{
    uint8_t stride;
    uint8_t attribCount;
    VertexAttrib attribs[MaxVertexAttribs];
    uint8_t padding[2];

    bool operator==(const VertexFormat &other) const
    {
        return !memcmp(this, &other, sizeof(VertexFormat));
    }

    bool operator!=(const VertexFormat &other) const
    {
        return !(*this == other);
    }
};

static_assert(sizeof(VertexFormat) == 8, "bruh");

template<typename Vertex>
struct VertexAttribDesc
{
    template<typename Field>
    VertexAttribDesc(const Field Vertex::*ptr, bool normalized = false)
    {
        const Vertex *object = nullptr;
        const Field *field = &(object->*ptr);
        uintptr_t byteOffset = reinterpret_cast<uintptr_t>(field);

        GL3_ASSERT((byteOffset & 3) == 0);
        GL3_ASSERT((byteOffset >> 2) < 16);

        packed.offset = static_cast<uint8_t>(byteOffset >> 2);
        packed.type = static_cast<uint8_t>(InferVertexAttribType(field, normalized));
    }

    VertexAttrib packed;
};

template<typename Vertex, int N>
VertexFormat MakeVertexFormat(const VertexAttribDesc<Vertex> (&attribs)[N])
{
    static_assert(sizeof(Vertex) <= UINT8_MAX, "Bad vertex stride");
    static_assert(N > 0 && N <= MaxVertexAttribs, "Too many vertex attributes");

    VertexFormat format{};
    format.stride = static_cast<uint8_t>(sizeof(Vertex));
    format.attribCount = static_cast<uint8_t>(N);

    for (int i = 0; i < N; i++)
    {
        format.attribs[i] = attribs[i].packed;
    }

    return format;
}

}

#endif
