#include "stdafx.h"
#include "studio_buffer.h"
#include "studio_cache.h"
#include "memory.h"

namespace Render
{

constexpr int MaxBaseVertexSpan = UINT16_MAX + 1;

// 8 mb first, 4 mb when that's full
constexpr int PrimaryVertexCapacity = (8 << 20) / sizeof(StudioVertex);
constexpr int OverflowVertexCapacity = (4 << 20) / sizeof(StudioVertex);

// roughly 768 kb, give it its own buffer if larger than this
constexpr int LargeVertexThreshold = 32768;

static_assert(LargeVertexThreshold <= MaxBaseVertexSpan, "bruh");
static_assert(LargeVertexThreshold <= OverflowVertexCapacity, "bruh");

// 2 mb first, 1 mb when that's full
constexpr int PrimaryIndexCapacity = (2 << 20) / sizeof(GLushort);
constexpr int OverflowIndexCapacity = (1 << 20) / sizeof(GLushort);

// roughly 256 kb, give it its own buffer if larger than this
constexpr int LargeIndexThreshold = 131072;

static_assert(LargeIndexThreshold <= OverflowIndexCapacity, "bruh");

struct BufferBlock
{
    GLuint handle;
    int capacity;
    int used;
    int baseVertex; // vertex buffers only
    BufferBlock *next;
};

struct BufferPool
{
    GLenum target;
    int elementSize;
    int primaryCapacity;
    int overflowCapacity;
    int largeThreshold;

    BufferBlock *head;
    BufferBlock *tail;
};

static BufferPool s_vertexPool{ GL_ARRAY_BUFFER, sizeof(StudioVertex), PrimaryVertexCapacity, OverflowVertexCapacity, LargeVertexThreshold };
static BufferPool s_indexPool{ GL_ELEMENT_ARRAY_BUFFER, sizeof(GLushort), PrimaryIndexCapacity, OverflowIndexCapacity, LargeIndexThreshold };

static GLuint CreateSingleBuffer(GLenum target, const void *data, int byteSize)
{
    GLuint handle;
    glGenBuffers(1, &handle);
    glBindBuffer(target, handle);
    glBufferData(target, byteSize, data, GL_STATIC_DRAW);
    return handle;
}

static BufferBlock *FindOrCreateBlock(BufferPool &pool, int count)
{
    // see if old blocks have space
    for (BufferBlock *block = pool.head; block; block = block->next)
    {
        if (block->capacity - block->used >= count)
        {
            return block;
        }
    }

    int capacity = pool.head ? pool.overflowCapacity : pool.primaryCapacity;
    GL3_ASSERT(count <= capacity);

    BufferBlock *block = memoryStaticAlloc<BufferBlock>(1);
    block->capacity = capacity;

    glGenBuffers(1, &block->handle);
    glBindBuffer(pool.target, block->handle);
    glBufferData(pool.target, capacity * pool.elementSize, nullptr, GL_STATIC_DRAW);

    if (pool.tail)
    {
        pool.tail->next = block;
        pool.tail = block;
    }
    else
    {
        pool.head = block;
        pool.tail = block;
    }

    return block;
}

StudioVertexAllocation studioVertexUpload(const StudioVertex *vertices, int vertexCount)
{
    GL3_ASSERT(vertexCount > 0);

    if (vertexCount > s_vertexPool.largeThreshold)
    {
        GLuint buffer = CreateSingleBuffer(GL_ARRAY_BUFFER, vertices, vertexCount * s_vertexPool.elementSize);
        return { buffer, 0, 0 };
    }

    BufferBlock *block = FindOrCreateBlock(s_vertexPool, vertexCount);

    // avoid incrementing the base vertex by any means necessary
    int firstVertex = block->used;
    if (firstVertex + vertexCount - block->baseVertex > MaxBaseVertexSpan)
    {
        block->baseVertex = firstVertex;
    }

    glBindBuffer(GL_ARRAY_BUFFER, block->handle);
    glBufferSubData(GL_ARRAY_BUFFER, firstVertex * s_vertexPool.elementSize, vertexCount * s_vertexPool.elementSize, vertices);

    block->used += vertexCount;

    return { block->handle, firstVertex, block->baseVertex };
}

StudioIndexAllocation studioIndexUpload(const GLushort *indices, int indexCount)
{
    GL3_ASSERT(vertexCount > 0);

    if (indexCount > s_indexPool.largeThreshold)
    {
        GLuint buffer = CreateSingleBuffer(GL_ELEMENT_ARRAY_BUFFER, indices, indexCount * s_indexPool.elementSize);
        return { buffer, 0 };
    }

    BufferBlock *block = FindOrCreateBlock(s_indexPool, indexCount);

    int firstIndex = block->used;
    int byteOffset = firstIndex * s_indexPool.elementSize;

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, block->handle);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, byteOffset, indexCount * s_indexPool.elementSize, indices);

    block->used += indexCount;

    return { block->handle, byteOffset };
}

}
