#pragma once

#include <PhxEngine/Core/EnumUtils.h>

namespace phx::platform::VirtualMemory
{
    enum class Access
    {
        None,
        Read,
        Read_Write,
    };
    PHX_ENUM_CLASS_FLAGS(Access);

    struct VmInfo
    {
        usize page_size;  // The unit of commit, decommit, and proect;
        usize granularity; // Where the reservation can start
    };

    [[nodiscard]] VmInfo GetInfo();

    [[nodiscard]] void* Reserve(usize size);
    [[nodiscard]] void*  ReserveAt(void* addr, size_t size);

    bool Commit(void* ptr, usize size);

    // Returns the physical pages and commit charge to the OS. The range stays
    // reserved (inaccessible) and can be committed again with Commit.
    void Decommit(void* ptr, usize size);

    // ptr must be the base returned by Reserve/ReserveAt and size the full
    // size that was reserved. Partial release is not supported.
    void Release(void* ptr, usize size);
    bool Protect(void* ptr, usize size, Access vm_access);
}