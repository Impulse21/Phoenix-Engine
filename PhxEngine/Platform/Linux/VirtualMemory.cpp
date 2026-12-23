#include <PhxEngine/Platform/VirtualMemory.h>


#include <sys/mman.h>    // mmap, munmap, mprotect      
#include <unistd.h>


namespace phx::platform::VirtualMemory
{
    VmInfo GetInfo()
    {
        const usize page_size = static_cast<usize>(sysconf(_SC_PAGESIZE));
        return VmInfo{
            .page_size = page_size,
            .granularity = page_size,
        };
    }

    void* Reserve(usize size)
    {

        void* ptr = mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (ptr == MAP_FAILED) 
        {
            return nullptr;
        }

        return ptr;
    }

    void* ReserveAt(void* addr, size_t size)
    {
        int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;

        #if defined(MAP_FIXED_NOREPLACE)
            flags |= MAP_FIXED_NOREPLACE;
        #endif

        void *p = mmap(addr, size, PROT_NONE, flags, -1, 0);

        if (p == MAP_FAILED) 
        {
            return NULL;
        }

        if (p != addr) 
        {
            munmap(p, size);
            return NULL;
        }
        
        return p;
    }


    bool Commit(void* ptr, usize size)
    {
        return mprotect(ptr, size, PROT_READ | PROT_WRITE) == 0;
    }

    void Decommit(void* ptr, usize size)
    {
        // Replace the range with a fresh PROT_NONE mapping. mprotect(PROT_NONE)
        // alone would keep the pages and the commit charge.
        mmap(ptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
    }

    void Release(void* ptr, usize size)
    {
        munmap(ptr, size);
    }

    bool Protect(void *ptr, size_t size, Access vm_access) 
    {
        int prot = PROT_NONE;

        if (vm_access == Access::Read)       
        { 
            prot = PROT_READ;
        }

        if (vm_access == Access::Read_Write) 
        { 
            prot = PROT_READ|PROT_WRITE; 
        }

        return mprotect(ptr, size, prot) == 0;
    }
}