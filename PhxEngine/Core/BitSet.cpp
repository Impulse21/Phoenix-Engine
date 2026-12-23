#include "BitSet.h"

#include <PhxEngine/Memory/LinearAllocator.h>

#include <cstring>

namespace
{
    constexpr u32 CalcNumWords(u32 num_bits)
    {
        return num_bits / 64 + 1;
    }
}

phx::BitSet phx::BitSet::Create(LinearAllocator& linear_allocator, u32 num_bits) noexcept
{
    const u32 num_words = CalcNumWords(num_bits);
    BitSet bitset;
    
    // Frame/scratch memory is recycled, so the words must start cleared.
    bitset.m_words = linear_allocator.Alloc<u64>(num_words);
    std::memset(bitset.m_words, 0, sizeof(u64) * num_words);

    bitset.num_bits = num_bits;

    return bitset;
}

phx::BitSet phx::BitSet::Create(u32 num_bits) noexcept
{
    const u32 num_words = CalcNumWords(num_bits);

    BitSet bitset;

    bitset.m_words = new u64[num_words];
    std::memset(bitset.m_words, 0, sizeof(u64) * num_words);

    bitset.num_bits = num_bits;
    bitset.m_free_memory = true;

    return bitset;
}
