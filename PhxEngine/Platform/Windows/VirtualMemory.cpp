#include <PhxEngine/Platform/VirtualMemory.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace phx::platform::VirtualMemory
{
    VmInfo GetInfo()
    {
        SYSTEM_INFO sys_info;
        GetSystemInfo(&sys_info);

        return VmInfo{
            .page_size = sys_info.dwPageSize,
            .granularity = sys_info.dwAllocationGranularity,
        };
    }

    void* Reserve(usize size)
    {
        return VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
    }

    void* ReserveAt(void* addr, size_t size)
    {
	    return VirtualAlloc(addr, size, MEM_RESERVE, PAGE_NOACCESS);   
    }

    bool Commit(void* ptr, usize size)
    {
        return VirtualAlloc(ptr, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
    }

    void Decommit(void* ptr, usize size)
    {
        VirtualFree(ptr, size, MEM_DECOMMIT);
    }

    void Release(void* ptr, usize size)
    {
        // MEM_RELEASE requires size 0 and frees the whole reservation.
        (void)size;
        VirtualFree(ptr, 0, MEM_RELEASE);
    }

    bool Protect(void *ptr, size_t size, Access vm_access) 
    {
	    DWORD protect = PAGE_NOACCESS, old_protect;
	    if (vm_access == Access::Read)       
        { 
            protect = PAGE_READONLY;  
        }

	    if (vm_access == Access::Read_Write) 
        { 
            protect = PAGE_READWRITE; 
        }

	    return VirtualProtect(ptr, size, protect, &old_protect) != 0;
    }
}