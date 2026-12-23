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
    void Decommit(void* ptr, usize size);
    void Release(void* ptr, usize size = 0);
    bool Protect(void* ptr, usize size, Access vm_access);
}