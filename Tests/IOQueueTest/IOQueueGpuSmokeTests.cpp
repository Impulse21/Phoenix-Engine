// Author: Claude Code
// IOQueueGpuSmokeTests.cpp
//
// Framework-free smoke tests for phx::IO's GPU destinations. Opens a small window,
// because the RHI needs one. Returns 0 on success, 1 if any CHECK failed. A lost
// callback or deadlock aborts the process via the watchdog.
//
// Usage:
//   PhxTest_IOQueueGpu           5 rounds
//   PhxTest_IOQueueGpu 50        50 rounds (soak run)
//
// Validation and sync validation are on. Their messages don't fail the run, so look
// for "validation layer" in the output too. The error test logs IO errors on purpose.

#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/CoreSystems.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/IO/IOQueue.h>
#include <PhxEngine/Platform/OSWindow.h>
#include <PhxEngine/RHI/RHI.h>
#include <PhxEngine/RHI/GpuMemory/TextureAllocator.h>
#include <PhxEngine/VFS/VFS.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace phx;
using namespace std::chrono_literals;

namespace
{
    std::atomic<int> g_failures = 0;
    bool g_quiet = false;   // only the first round prints RUN/OK lines
    int  g_round = 0;

    constexpr u64 kStagingSize = 2 * 1024 * 1024;          // Small, so batches fill up
    constexpr u64 kFileSize    = 7 * 1024 * 1024 + 123;    // Bigger than all of it
    constexpr u32 kTextureSize = 512;

    std::filesystem::path g_dir;
    std::vector<u8> g_pattern;          // Contents of test://pattern.bin
    rhi::GpuHeap g_staging  = {};
    rhi::GpuHeap g_gpu_heap = {};       // Not CPU visible, so only a copy can fill it
    rhi::GpuHeap g_readback = {};

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond))                                                                 \
        {                                                                            \
            std::printf("    CHECK FAILED %s:%d  %s\n", __FILE__, __LINE__, #cond);  \
            g_failures.fetch_add(1);                                                 \
        }                                                                            \
    } while (0)

    template<typename TFn>
    void Run(const char* name, std::chrono::seconds timeout, TFn&& body)
    {
        if (!g_quiet)
        {
            std::printf("[ RUN  ] %s\n", name);
            std::fflush(stdout);
        }

        std::atomic<bool> finished = false;
        std::thread watchdog([&]
        {
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            while (!finished.load())
            {
                if (std::chrono::steady_clock::now() > deadline)
                {
                    std::printf("[ HANG ] %s (round %d, > %llds) -- deadlock or lost callback\n",
                        name, g_round, static_cast<long long>(timeout.count()));
                    std::fflush(stdout);
                    std::abort();
                }
                std::this_thread::sleep_for(1ms);
            }
        });

        const int failures_before = g_failures.load();
        body();
        finished.store(true);
        watchdog.join();

        if (g_failures.load() != failures_before)
            std::printf("[ FAIL ] %s (round %d)\n", name, g_round);
        else if (!g_quiet)
            std::printf("[  OK  ] %s\n", name);
    }

    struct Results
    {
        std::atomic<int> success   = 0;
        std::atomic<int> failed    = 0;
        std::atomic<int> cancelled = 0;

        int Total() const { return success.load() + failed.load() + cancelled.load(); }

        void Add(IO::Status status)
        {
            switch (status)
            {
            case IO::Status::Success:   success.fetch_add(1);   break;
            case IO::Status::Failed:    failed.fetch_add(1);    break;
            case IO::Status::Cancelled: cancelled.fetch_add(1); break;
            }
        }

        void Wait(int count) const
        {
            while (Total() < count)
                std::this_thread::sleep_for(50us);
        }
    };

    void Read(IO::FileHandle file, u64 offset, u64 size, const IO::Destination& dest, Results& results)
    {
        IO::ReadRequest({
            .file = file, .offset = offset, .size = size, .dest = dest,
            .callback_fn = [&results](IO::Status status) { results.Add(status); } });
    }

    rhi::GpuRange GpuSlice(u64 offset, u64 size) { return g_gpu_heap.range.Slice(offset, size).ToGpuRange(); }

    // Runs `record` on the copy queue between the barriers a read back needs, and waits.
    template<typename TFn>
    void ReadBack(TFn&& record)
    {
        using enum rhi::BarrierStage;
        rhi::CommandBuffer cmd = rhi::BeginCommandRecording(rhi::CommandQueueType::Copy);
        rhi::CmdBarrier(cmd, Transfer, rhi::BarrierAccess::TransferWrite, Transfer, rhi::BarrierAccess::TransferRead);
        record(cmd);
        rhi::CmdBarrier(cmd, Transfer, rhi::BarrierAccess::TransferWrite, Host, rhi::BarrierAccess::HostRead);
        rhi::WaitForUpload(rhi::SubmitUpload(cmd));
    }

    bool GpuMatchesPattern(u64 gpu_offset, u64 file_offset, u64 size)
    {
        std::memset(g_readback.range.cpu, 0xCD, size);
        ReadBack([&](rhi::CommandBuffer cmd)
        {
            rhi::CmdCopyMemory(cmd, GpuSlice(gpu_offset, size), g_readback.range.Slice(0, size).ToGpuRange());
        });
        return std::memcmp(g_readback.range.cpu, g_pattern.data() + file_offset, size) == 0;
    }

    void ClearGpuHeap()
    {
        std::memset(g_readback.range.cpu, 0, g_readback.range.size);
        ReadBack([](rhi::CommandBuffer cmd) { rhi::CmdCopyMemory(cmd, g_readback.range.ToGpuRange(), g_gpu_heap.range.ToGpuRange()); });
    }

    // ------------------------------------------------------------------

    void TestBuffers()
    {
        ClearGpuHeap();
        IO::FileHandle file = IO::Open("test://pattern.bin");

        // Larger than the staging buffer, so it is split over several batches.
        Results results;
        Read(file, 0, kFileSize, IO::GpuBufferDest{ GpuSlice(0, kFileSize) }, results);
        results.Wait(1);
        CHECK(results.success.load() == 1);
        CHECK(GpuMatchesPattern(0, 0, kFileSize));

        // Exactly one batch, one byte more, a single byte, and nothing.
        const u64 sizes[] = { kStagingSize / 2, kStagingSize / 2 + 1, 1, 0 };
        for (const u64 size : sizes)
        {
            Results one;
            Read(file, 77, size, IO::GpuBufferDest{ GpuSlice(4096, size) }, one);
            one.Wait(1);
            CHECK(one.success.load() == 1);
            CHECK(size == 0 || GpuMatchesPattern(4096, 77, size));
        }
        IO::Close(file);
    }

    // Many small reads share batches, mixed with memory reads.
    void TestManyMixedReads()
    {
        constexpr int kReads = 3000;
        constexpr u64 kSize = 1500;
        constexpr u64 kStride = 2048;

        ClearGpuHeap();
        IO::FileHandle file = IO::Open("test://pattern.bin");
        std::vector<u8> memory(kReads * kSize);
        Results results;
        for (u64 i = 0; i < kReads; ++i)
        {
            Read(file, i * kStride, kSize, IO::GpuBufferDest{ GpuSlice(i * kStride, kSize) }, results);
            Read(file, i * kSize, kSize, IO::MemoryDest{ memory.data() + i * kSize }, results);
        }
        results.Wait(kReads * 2);
        CHECK(results.success.load() == kReads * 2);
        CHECK(std::memcmp(memory.data(), g_pattern.data(), memory.size()) == 0);

        ReadBack([](rhi::CommandBuffer cmd)
        {
            rhi::CmdCopyMemory(cmd, GpuSlice(0, kReads * kStride), g_readback.range.Slice(0, kReads * kStride).ToGpuRange());
        });
        int wrong = 0;
        for (u64 i = 0; i < kReads; ++i)
        {
            const u8* bytes = reinterpret_cast<const u8*>(g_readback.range.cpu) + i * kStride;
            wrong += std::memcmp(bytes, g_pattern.data() + i * kStride, kSize) != 0;
            wrong += bytes[kSize] != 0;     // The gap must stay untouched
        }
        CHECK(wrong == 0);
        IO::Close(file);
    }

    // One request per mip, the way a texture loader will do it.
    void TestTextureMips()
    {
        constexpr rhi::Format kFormat = rhi::Format::BC7_UNORM;
        constexpr u32 kMipCount = 10;
        static_assert((kTextureSize >> (kMipCount - 1)) == 1);

        const rhi::TextureDescriptor desc = {
            .format        = kFormat,
            .width         = kTextureSize,
            .height        = kTextureSize,
            .mip_levels    = kMipCount,
            .binding_flags = rhi::BindingFlags::ShaderResource,
        };
        const rhi::SizeAlign size_align = rhi::GetTextureSizeAlign(desc);
        rhi::TextureHeap heap = rhi::AllocateTextureHeap(size_align.size);
        rhi::TextureHandle texture = rhi::CreateTexture(desc, heap, 0);

        IO::FileHandle file = IO::Open("test://pattern.bin");
        Results results;
        u64 offsets[kMipCount + 1] = {};
        const auto region = [](u32 mip)
        {
            const u32 size = std::max(kTextureSize >> mip, 1u);
            return rhi::TexturCopyDesc{ .mip_level = mip, .extent = { size, size, 1 } };
        };
        for (u32 mip = 0; mip < kMipCount; ++mip)
        {
            const u32 size = region(mip).extent.width;
            offsets[mip + 1] = offsets[mip] + rhi::GetSurfaceSize(kFormat, size, size);
            Read(file, offsets[mip], offsets[mip + 1] - offsets[mip], IO::GpuTextureDest{ texture, region(mip) }, results);
        }
        results.Wait(kMipCount);
        CHECK(results.success.load() == kMipCount);

        std::memset(g_readback.range.cpu, 0, offsets[kMipCount]);
        ReadBack([&](rhi::CommandBuffer cmd)
        {
            for (u32 mip = 0; mip < kMipCount; ++mip)
                rhi::CmdCopyTextureToMemory(cmd, texture, g_readback.range.Slice(offsets[mip], offsets[mip + 1] - offsets[mip]).ToGpuRange(), region(mip));
        });
        CHECK(std::memcmp(g_readback.range.cpu, g_pattern.data(), offsets[kMipCount]) == 0);

        IO::Close(file);
        rhi::DestroyTexture(texture);
        rhi::DeferUntilGpuComplete([heap] { rhi::DestroyTextureHeap(heap); });
    }

    void TestErrors()
    {
        IO::FileHandle file = IO::Open("test://pattern.bin");
        Results results;
        Read(file, 0, 100, IO::GpuBufferDest{}, results);                               // No buffer
        Read(file, 0, 100, IO::GpuBufferDest{ GpuSlice(0, 99) }, results);              // Too small
        Read(file, kFileSize, 1, IO::GpuBufferDest{ GpuSlice(0, 1) }, results);         // Out of range
        Read(file, 0, 16, IO::GpuTextureDest{}, results);                               // No texture
        results.Wait(4);
        CHECK(results.failed.load() == 4);

        // Fails half way through a split read, after some pieces have gone to the GPU.
        {
            std::ofstream(g_dir / "short.bin", std::ios::binary).write(reinterpret_cast<const char*>(g_pattern.data()), kFileSize);
            IO::FileHandle short_file = IO::Open("test://short.bin");
            std::filesystem::resize_file(g_dir / "short.bin", kFileSize / 2);
            Read(short_file, 0, kFileSize, IO::GpuBufferDest{ GpuSlice(0, kFileSize) }, results);
            results.Wait(5);
            CHECK(results.failed.load() == 5);
            IO::Close(short_file);
        }

        Read(file, 5, 1000, IO::GpuBufferDest{ GpuSlice(0, 1000) }, results);
        results.Wait(6);
        CHECK(results.success.load() == 1);
        CHECK(GpuMatchesPattern(0, 5, 1000));
        IO::Close(file);
    }

    // The main thread uploads and draws frames while the IO thread uploads. Each frame
    // copies the newest finished data on the graphics queue, as a real frame would read it.
    void TestUploadsDuringFrames()
    {
        constexpr int kReads = 64;
        constexpr u64 kSize = 64 * 1024;

        IO::FileHandle file = IO::Open("test://pattern.bin");
        std::atomic<u32> ready[kReads] = {};
        for (u64 i = 0; i < kReads; ++i)
        {
            std::atomic<u32>* flag = &ready[i];
            IO::ReadRequest({
                .file = file, .offset = i * kSize, .size = kSize,
                .dest = IO::GpuBufferDest{ GpuSlice(i * kSize, kSize) },
                .callback_fn = [flag](IO::Status status) { flag->store(status == IO::Status::Success ? 1 : 2); } });
        }

        const u64 own_offset = kReads * kSize;     // Uploaded by this thread
        std::memset(g_readback.range.cpu, 0, g_readback.range.size);
        for (int copied = 0; copied < kReads;)
        {
            rhi::CommandBuffer upload = rhi::BeginCommandRecording(rhi::CommandQueueType::Copy);
            rhi::CmdCopyMemory(upload, g_readback.range.Slice(own_offset, kSize).ToGpuRange(), GpuSlice(own_offset, kSize));
            rhi::WaitForUpload(rhi::SubmitUpload(upload));

            platform::PollEvents();
            if (!rhi::BeginFrame())
            {
                CHECK(!"BeginFrame failed");
                break;
            }

            rhi::CommandBuffer cmd = rhi::BeginCommandRecording();
            for (; copied < kReads && ready[copied].load() != 0; ++copied)
            {
                CHECK(ready[copied].load() == 1);
                rhi::CmdCopyMemory(cmd, GpuSlice(copied * kSize, kSize), g_readback.range.Slice(copied * kSize, kSize).ToGpuRange());
            }
            rhi::CmdBarrier(cmd, rhi::BarrierStage::Transfer, rhi::BarrierAccess::TransferWrite, rhi::BarrierStage::Host, rhi::BarrierAccess::HostRead);
            rhi::CmdBeginRenderPass(cmd, {});
            rhi::CmdEndRenderPass(cmd);
            rhi::SubmitAndPresent(Span<rhi::CommandBuffer>(&cmd, 1));
        }

        // Empty frames until the last copy has left the GPU.
        for (u32 i = 0; i < rhi::MaxFramesInFlight; ++i)
        {
            if (!rhi::BeginFrame())
                break;
            rhi::CommandBuffer cmd = rhi::BeginCommandRecording();
            rhi::CmdBeginRenderPass(cmd, {});
            rhi::CmdEndRenderPass(cmd);
            rhi::SubmitAndPresent(Span<rhi::CommandBuffer>(&cmd, 1));
        }
        CHECK(std::memcmp(g_readback.range.cpu, g_pattern.data(), kReads * kSize) == 0);
        IO::Close(file);
    }

    void TestShutdownWithUploads()
    {
        constexpr int kReads = 100;
        IO::FileHandle file = IO::Open("test://pattern.bin");
        Results results;
        for (int i = 0; i < kReads; ++i)
            Read(file, 0, kFileSize, IO::GpuBufferDest{ GpuSlice(0, kFileSize) }, results);

        // Give the first few a chance to reach the GPU.
        std::this_thread::sleep_for(std::chrono::milliseconds(g_round % 5));
        IO::Shutdown();
        CHECK(results.Total() == kReads);
        CHECK(results.failed.load() == 0);
        CHECK(results.cancelled.load() > 0);
        if (results.success.load() > 0)
            CHECK(GpuMatchesPattern(0, 0, kFileSize));

        IO::Initialize({ .staging_buffer = g_staging.range });
    }

    void RunSuite()
    {
        Run("Buffers",             20s, TestBuffers);
        Run("ManyMixedReads",      20s, TestManyMixedReads);
        Run("TextureMips",         20s, TestTextureMips);
        Run("Errors",              20s, TestErrors);
        Run("UploadsDuringFrames", 40s, TestUploadsDuringFrames);
        Run("ShutdownWithUploads", 20s, TestShutdownWithUploads);
    }
}

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 5;

    CoreSystems::Initialize({});

    platform::OSWindowHandle window = platform::CreateOSWindow({ .width = 320, .height = 240, .title = "PhxTest_IOQueueGpu" });
    const bool has_rhi = rhi::Initialize({
        .app_name = "PhxTest_IOQueueGpu",
        .viewport = { .window_handle = window, .width = 320, .height = 240, .fullscreen = false, .v_sync = false, .enable_hdr = false },
        .enable_validation = true,
        .enable_best_practices = false,
        .enable_sync_validation = true });
    if (!has_rhi)
    {
        std::printf("Failed to initialize the RHI\n");
        return 1;
    }

    g_dir = std::filesystem::temp_directory_path() / ("phx_io_gpu_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(g_dir);
    VFS::Mount("test://", g_dir.string().c_str());

    g_pattern.resize(kFileSize);
    for (u64 i = 0; i < kFileSize; ++i)
        g_pattern[i] = static_cast<u8>((i * 2654435761u) >> 13);
    std::ofstream(g_dir / "pattern.bin", std::ios::binary).write(reinterpret_cast<const char*>(g_pattern.data()), kFileSize);

    g_staging  = rhi::AllocateGpuHeap(kStagingSize, rhi::GpuMemoryType::Upload);
    g_gpu_heap = rhi::AllocateGpuHeap(8 * 1024 * 1024, rhi::GpuMemoryType::GpuOnly);
    g_readback = rhi::AllocateGpuHeap(8 * 1024 * 1024, rhi::GpuMemoryType::ReadBack);
    IO::Initialize({ .staging_buffer = g_staging.range });

    for (g_round = 0; g_round < rounds && g_failures.load() == 0; ++g_round)
    {
        g_quiet = (g_round > 0);
        RunSuite();
    }

    IO::Shutdown();
    rhi::DeferUntilGpuComplete([] {
        rhi::DestroyGpuHeap(g_staging);
        rhi::DestroyGpuHeap(g_gpu_heap);
        rhi::DestroyGpuHeap(g_readback);
    });
    rhi::Shutdown();
    platform::DestroyOSWindow(window);
    std::filesystem::remove_all(g_dir);
    CoreSystems::Shutdown();

    const int failures = g_failures.load();
    std::printf("\n%s (%d failed checks)\n", failures == 0 ? "ALL PASSED" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
