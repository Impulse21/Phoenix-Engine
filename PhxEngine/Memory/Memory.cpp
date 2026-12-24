#include "Memory.h"

#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/CVar.h>

PHX_CVAR_INT(mem_reserve_size,  16,  "Virtual address space reserved for the chunk pool (GB)");
PHX_CVAR_INT(mem_chunk_size,    256, "Chunk pool chunk size (KB); frame/scratch allocators grow one chunk at a time");

namespace
{
    phx::VirtualChunkPool g_chunk_pool;
    phx::FrameArena       g_frame_arena;

    // One per thread, initialized lazily on first use. Hot-path allocation
    // never locks; only acquiring a new chunk does (see VirtualChunkPool).
    //
    // Thread exit destroys them: scratch returns its chunks to the page
    // source, frame chunks stay with the FrameArena until the frame ends.
    thread_local phx::FrameAllocator   t_frame;
    thread_local phx::ScratchAllocator t_scratch;
}

namespace phx::Memory
{
    void Initialize()
    {
        const VirtualChunkPool::Descriptor desc = {
            .reserve_size = PhxGB(static_cast<usize>(CVar_mem_reserve_size.Get())),
            .chunk_size   = PhxKB(static_cast<usize>(CVar_mem_chunk_size.Get())),
        };

        if (!g_chunk_pool.Initialize(desc))
        {
            PHX_LOG_ERROR(Log::Channels::Memory, "Failed to initialize the chunk pool");
            PHX_ASSERT(false);
            return;
        }

        g_frame_arena.Initialize(g_chunk_pool);

        PHX_LOG_INFO(Log::Channels::Memory,
            "Initializing Memory System: reserved {0} GB, chunk size {1} KB, frame latency {2}",
            PhxBytesToGB(g_chunk_pool.ReservedBytes()),
            PhxBytesToKB(g_chunk_pool.ChunkSize()),
            FrameArena::kFrameLatency);
    }

    void Shutdown()
    {
        // Other threads' allocators are gone with their threads; this
        // thread's are shut down explicitly so a later Initialize() starts
        // clean.
        t_scratch.Shutdown();
        t_frame.Shutdown();

        g_frame_arena.Shutdown();
        g_chunk_pool.Shutdown();
    }

    void EndFrame()
    {
        g_frame_arena.EndFrame();
    }

    FrameAllocator& GetFrameAlloc()
    {
        PHX_ASSERT(g_frame_arena.IsInitialized() && "Memory::GetFrameAlloc() before Memory::Initialize()");
        if (!t_frame.IsInitialized())
        {
            t_frame.Initialize(g_frame_arena);
            t_frame.BindToCurrentThread();
        }
        return t_frame;
    }

    ScratchAllocator& GetScratchAlloc()
    {
        PHX_ASSERT(g_chunk_pool.IsInitialized() && "Memory::GetScratchAlloc() before Memory::Initialize()");
        if (!t_scratch.IsInitialized())
        {
            t_scratch.Initialize(g_chunk_pool);
            t_scratch.BindToCurrentThread();
        }
        return t_scratch;
    }

    VirtualChunkPool& GetChunkPool()
    {
        return g_chunk_pool;
    }
}  // namespace phx::Memory
