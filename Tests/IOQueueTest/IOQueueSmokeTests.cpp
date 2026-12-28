// Author: Claude Code
// IOQueueSmokeTests.cpp
//
// Framework-free smoke tests for phx::IO, memory destinations only. No window or GPU.
// Returns 0 on success, 1 if any CHECK failed. A lost callback or deadlock aborts the
// process via the watchdog instead of freezing the run.
//
// Usage:
//   PhxTest_IOQueue              10 rounds on each of 1, 2, 4 and default workers
//   PhxTest_IOQueue 100          100 rounds each (soak run)
//   PhxTest_IOQueue 100 1        100 rounds on exactly 1 worker
//
// The error tests make the queue log errors on purpose.

#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/CoreSystems.h>
#include <PhxEngine/Core/CVar.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/IO/IOQueue.h>
#include <PhxEngine/Resources/ResourceFileFormat.h>
#include <PhxEngine/VFS/VFS.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace phx;
using namespace std::chrono_literals;

PHX_XCVAR_INT(io_max_open_files);

namespace
{
    std::atomic<int> g_failures = 0;
    bool g_quiet = false;   // only the first round prints RUN/OK lines
    int  g_round = 0;

    constexpr u64 kPatternSize = 1024 * 1024 + 13;
    std::filesystem::path g_dir;
    std::vector<u8> g_pattern;      // Contents of test://pattern.bin

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond))                                                                 \
        {                                                                            \
            std::printf("    CHECK FAILED %s:%d  %s\n", __FILE__, __LINE__, #cond);  \
            g_failures.fetch_add(1);                                                 \
        }                                                                            \
    } while (0)

    // Runs `body` on the calling thread. A watchdog thread aborts the process
    // if it doesn't finish in time (deadlock, lost callback).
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

    // Counts callbacks by result. Wait() only sleeps, so callbacks have to arrive
    // through the workers.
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

    void Read(IO::FileHandle file, u64 offset, u64 size, void* dest, Results& results)
    {
        IO::ReadRequest({
            .file = file, .offset = offset, .size = size,
            .dest = IO::MemoryDest{ dest },
            .callback_fn = [&results](IO::Status status) { results.Add(status); } });
    }

    void WriteTestFile(const char* name, const void* data, usize size)
    {
        std::ofstream(g_dir / name, std::ios::binary).write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    }

    bool MatchesPattern(const std::vector<u8>& bytes, u64 offset)
    {
        return std::memcmp(bytes.data(), g_pattern.data() + offset, bytes.size()) == 0;
    }

    // Close is queued, so a read behind it tells us when it has been processed.
    void CloseAndWait(IO::FileHandle file)
    {
        Results results;
        IO::Close(file);
        Read(file, 0, 0, nullptr, results);
        results.Wait(1);
        CHECK(results.failed.load() == 1);
    }

    // ------------------------------------------------------------------

    void TestReads()
    {
        IO::FileHandle file = IO::Open("test://pattern.bin");
        CHECK(file.IsValid());
        CHECK(IO::GetSize(file) == kPatternSize);

        std::vector<u8> whole(kPatternSize), middle(5000), last(1);
        Results results;
        Read(file, 0, kPatternSize, whole.data(), results);
        Read(file, 12345, middle.size(), middle.data(), results);
        Read(file, kPatternSize - 1, 1, last.data(), results);
        Read(file, kPatternSize, 0, nullptr, results);      // Nothing to read, still in range
        results.Wait(4);

        CHECK(results.success.load() == 4);
        CHECK(MatchesPattern(whole, 0));
        CHECK(MatchesPattern(middle, 12345));
        CHECK(MatchesPattern(last, kPatternSize - 1));

        CloseAndWait(file);
        CHECK(IO::GetSize(file) == 0);
    }

    // How a resource loader uses the queue: each callback queues the next section.
    struct ChunkLoader
    {
        IO::FileHandle file;
        resources::ResourceFileHeader header = {};
        std::vector<resources::ChunkEntry> entries;
        std::vector<std::vector<u8>> chunks;
        std::atomic<int> chunks_left = 0;
        std::atomic<int> outcome = -1;      // IO::Status once finished

        void ReadSection(u64 offset, u64 size, void* dest, void (ChunkLoader::*next)())
        {
            IO::ReadRequest({
                .file = file, .offset = offset, .size = size,
                .dest = IO::MemoryDest{ dest },
                .callback_fn = [this, next](IO::Status status)
                {
                    if (status == IO::Status::Success)
                        (this->*next)();
                    else
                        outcome.store(static_cast<int>(status));
                } });
        }

        void Start(const char* path)
        {
            file = IO::Open(path);
            ReadSection(0, sizeof(header), &header, &ChunkLoader::OnHeader);
        }

        void OnHeader()
        {
            entries.resize(header.chunk_count);
            ReadSection(sizeof(header), entries.size() * sizeof(resources::ChunkEntry), entries.data(), &ChunkLoader::OnTable);
        }

        void OnTable()
        {
            chunks.resize(entries.size());
            chunks_left.store(static_cast<int>(entries.size()));
            for (usize i = 0; i < entries.size(); ++i)
            {
                chunks[i].resize(entries[i].size);
                ReadSection(entries[i].offset, entries[i].size, chunks[i].data(), &ChunkLoader::OnChunk);
            }
        }

        void OnChunk()
        {
            if (chunks_left.fetch_sub(1) == 1)
            {
                IO::Close(file);
                outcome.store(static_cast<int>(IO::Status::Success));
            }
        }
    };

    constexpr u16 kChunkCount = 3;
    constexpr u32 kChunkSize  = 4096;

    void WriteChunkedFile()
    {
        std::vector<u8> bytes(256 + kChunkCount * kChunkSize);
        const resources::ResourceFileHeader header = { .magic = resources::MakeTag('T', 'E', 'S', 'T'), .version = 1, .chunk_count = kChunkCount, .source_content_hash = 0 };
        std::memcpy(bytes.data(), &header, sizeof(header));

        for (u32 i = 0; i < kChunkCount; ++i)
        {
            const resources::ChunkEntry entry = {
                .type = i, .compression = resources::ChunkCompression::None,
                .offset = 256 + i * kChunkSize, .size = kChunkSize, .uncompressed_size = kChunkSize };
            std::memcpy(bytes.data() + sizeof(header) + i * sizeof(entry), &entry, sizeof(entry));
            std::memset(bytes.data() + entry.offset, static_cast<int>(i + 1), kChunkSize);
        }
        WriteTestFile("chunked.bin", bytes.data(), bytes.size());
    }

    void TestChainedReads()
    {
        constexpr int kLoaders = 16;
        std::vector<std::unique_ptr<ChunkLoader>> loaders;
        for (int i = 0; i < kLoaders; ++i)
        {
            loaders.push_back(std::make_unique<ChunkLoader>());
            loaders.back()->Start("test://chunked.bin");
        }

        for (const auto& loader : loaders)
        {
            while (loader->outcome.load() == -1)
                std::this_thread::sleep_for(50us);

            CHECK(loader->outcome.load() == static_cast<int>(IO::Status::Success));
            CHECK(loader->chunks.size() == kChunkCount);
            for (usize i = 0; i < loader->chunks.size(); ++i)
                CHECK(loader->chunks[i] == std::vector<u8>(kChunkSize, static_cast<u8>(i + 1)));
        }

        // The last callback may still be on its way out of OnChunk.
        Jobs::Wait();
    }

    void TestErrors()
    {
        CHECK(!IO::Open("test://missing.bin").IsValid());
        CHECK(!IO::Open("not_mounted://file.bin").IsValid());
        CHECK(IO::GetSize({}) == 0);

        IO::FileHandle file = IO::Open("test://pattern.bin");
        std::vector<u8> bytes(kPatternSize + 1);
        Results results;
        Read({}, 0, 1, bytes.data(), results);                      // Invalid handle
        Read(file, 0, kPatternSize + 1, bytes.data(), results);     // Too long
        Read(file, kPatternSize, 1, bytes.data(), results);         // Starts at the end
        Read(file, kPatternSize + 1, 0, bytes.data(), results);     // Starts past the end
        Read(file, 16, ~0ull - 8, bytes.data(), results);           // offset + size overflows
        Read(file, ~0ull, 2, bytes.data(), results);

        // No staging buffer
        const auto on_done = [&results](IO::Status status) { results.Add(status); };
        IO::ReadRequest({ .file = file, .offset = 0, .size = 16, .dest = IO::GpuBufferDest{},  .callback_fn = on_done });
        IO::ReadRequest({ .file = file, .offset = 0, .size = 16, .dest = IO::GpuTextureDest{}, .callback_fn = on_done });

        results.Wait(8);
        CHECK(results.failed.load() == 8);

        // The queue still works after errors.
        std::vector<u8> good(100);
        Read(file, 7, good.size(), good.data(), results);
        results.Wait(9);
        CHECK(results.success.load() == 1);
        CHECK(MatchesPattern(good, 7));

        CloseAndWait(file);
    }

    void TestTruncatedFile()
    {
        WriteTestFile("truncated.bin", g_pattern.data(), 100000);
        IO::FileHandle file = IO::Open("test://truncated.bin");
        CHECK(IO::GetSize(file) == 100000);
        std::filesystem::resize_file(g_dir / "truncated.bin", 50000);

        std::vector<u8> bytes(100000);
        Results results;
        Read(file, 0, bytes.size(), bytes.data(), results);
        results.Wait(1);
        CHECK(results.failed.load() == 1);

        CloseAndWait(file);
    }

    void TestOpenFileLimit()
    {
        const int limit = CVar_io_max_open_files.Get();
        std::vector<IO::FileHandle> files;
        for (int i = 0; i < limit; ++i)
        {
            files.push_back(IO::Open("test://pattern.bin"));
            CHECK(files.back().IsValid());
        }

        CHECK(!IO::Open("test://pattern.bin").IsValid());

        // Closing one frees its slot, and the old handle must not reach the new file.
        const IO::FileHandle old_handle = files.back();
        CloseAndWait(old_handle);
        files.back() = IO::Open("test://pattern.bin");
        CHECK(files.back().IsValid());
        CHECK(IO::GetSize(old_handle) == 0);

        for (IO::FileHandle file : files)
            IO::Close(file);
        CloseAndWait(files.back());
    }

    void TestClose()
    {
        // Reads made before the close complete, reads made after it fail.
        IO::FileHandle file = IO::Open("test://pattern.bin");
        std::vector<std::vector<u8>> before(20, std::vector<u8>(50000));
        std::vector<u8> after(10);
        Results before_results, after_results;
        for (usize i = 0; i < before.size(); ++i)
            Read(file, i * 1000, before[i].size(), before[i].data(), before_results);
        IO::Close(file);
        IO::Close(file);    // Second close does nothing
        Read(file, 0, after.size(), after.data(), after_results);

        before_results.Wait(20);
        after_results.Wait(1);
        CHECK(before_results.success.load() == 20);
        CHECK(after_results.failed.load() == 1);
        for (usize i = 0; i < before.size(); ++i)
            CHECK(MatchesPattern(before[i], i * 1000));
    }

    void TestManyReads()
    {
        // Far more than Jobs can queue on one worker, so some callbacks run on the IO thread.
        constexpr int kThreads = 4;
        constexpr int kReadsPerThread = 2000;
        constexpr u64 kReadSize = 64;

        IO::FileHandle file = IO::Open("test://pattern.bin");
        std::vector<u8> bytes(kThreads * kReadsPerThread * kReadSize);
        Results results;

        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t)
        {
            threads.emplace_back([&, t]
            {
                for (int i = 0; i < kReadsPerThread; ++i)
                {
                    const u64 offset = static_cast<u64>(t * kReadsPerThread + i) * kReadSize;
                    Read(file, offset, kReadSize, bytes.data() + offset, results);
                }
            });
        }
        for (std::thread& thread : threads)
            thread.join();

        results.Wait(kThreads * kReadsPerThread);
        CHECK(results.success.load() == kThreads * kReadsPerThread);
        CHECK(MatchesPattern(bytes, 0));
        CloseAndWait(file);
    }

    void TestShutdownCancels()
    {
        constexpr int kReads = 200;
        IO::FileHandle file = IO::Open("test://pattern.bin");
        std::vector<std::vector<u8>> buffers(kReads, std::vector<u8>(kPatternSize));
        std::vector<std::atomic<int>> outcomes(kReads);
        for (auto& outcome : outcomes)
            outcome.store(-1);

        Results results;
        for (int i = 0; i < kReads; ++i)
        {
            std::atomic<int>* outcome = &outcomes[i];
            IO::ReadRequest({
                .file = file, .offset = 0, .size = kPatternSize,
                .dest = IO::MemoryDest{ buffers[i].data() },
                .callback_fn = [outcome, &results](IO::Status status)
                {
                    CHECK(outcome->exchange(static_cast<int>(status)) == -1);
                    results.Add(status);
                } });
        }

        IO::Shutdown();
        Jobs::Wait();

        // No sleeping: every callback must have run by now.
        CHECK(results.Total() == kReads);
        CHECK(results.failed.load() == 0);
        CHECK(results.cancelled.load() > 0);
        for (int i = 0; i < kReads; ++i)
        {
            if (outcomes[i].load() == static_cast<int>(IO::Status::Success))
                CHECK(MatchesPattern(buffers[i], 0));
        }

        // A stopped queue refuses work, but still answers.
        CHECK(!IO::Open("test://pattern.bin").IsValid());
        CHECK(IO::GetSize(file) == 0);
        IO::Close(file);
        const int cancelled_before = results.cancelled.load();
        Read(file, 0, 1, buffers[0].data(), results);
        Jobs::Wait();
        CHECK(results.cancelled.load() == cancelled_before + 1);

        IO::Initialize({});
    }

    // Reads forever until something goes wrong, like a chain of loads during shutdown.
    struct EndlessReader
    {
        IO::FileHandle file;
        u8 bytes[256] = {};
        std::atomic<int> cancelled = 0;
        std::atomic<int> failed = 0;

        void Next()
        {
            IO::ReadRequest({
                .file = file, .offset = 0, .size = sizeof(bytes),
                .dest = IO::MemoryDest{ bytes },
                .callback_fn = [this](IO::Status status)
                {
                    if (status == IO::Status::Success)
                        Next();
                    else if (status == IO::Status::Cancelled)
                        cancelled.fetch_add(1);
                    else
                        failed.fetch_add(1);
                } });
        }
    };

    void TestShutdownWhileChaining()
    {
        for (int cycle = 0; cycle < 10; ++cycle)
        {
            EndlessReader readers[8];
            for (EndlessReader& reader : readers)
            {
                reader.file = IO::Open("test://pattern.bin");
                reader.Next();
            }

            std::this_thread::sleep_for(std::chrono::microseconds(cycle * 100));
            IO::Shutdown();
            Jobs::Wait();

            for (EndlessReader& reader : readers)
            {
                CHECK(reader.cancelled.load() == 1);
                CHECK(reader.failed.load() == 0);
            }
            IO::Initialize({});
        }
    }

    void RunSuite()
    {
        Run("Reads",                 10s, TestReads);
        Run("ChainedReads",          10s, TestChainedReads);
        Run("Errors",                10s, TestErrors);
        Run("TruncatedFile",         10s, TestTruncatedFile);
        Run("OpenFileLimit",         10s, TestOpenFileLimit);
        Run("Close",                 10s, TestClose);
        Run("ManyReads",             30s, TestManyReads);
        Run("ShutdownCancels",       30s, TestShutdownCancels);
        Run("ShutdownWhileChaining", 30s, TestShutdownWhileChaining);
    }
}

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 10;

    std::vector<u32> worker_counts = { 1, 2, 4, 0 };   // 0 = Initialize's default
    if (argc > 2)
        worker_counts = { static_cast<u32>(std::atoi(argv[2])) };

    CoreSystems::Initialize({});
    Jobs::Shutdown();   // Restarted below with each worker count

    g_dir = std::filesystem::temp_directory_path() / ("phx_io_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(g_dir);
    VFS::Mount("test://", g_dir.string().c_str());

    g_pattern.resize(kPatternSize);
    for (u64 i = 0; i < kPatternSize; ++i)
        g_pattern[i] = static_cast<u8>((i * 2654435761u) >> 13);
    WriteTestFile("pattern.bin", g_pattern.data(), g_pattern.size());
    WriteChunkedFile();

    for (const u32 requested : worker_counts)
    {
        Jobs::Initialize(requested);
        IO::Initialize({});
        std::printf("=== %u workers, %d rounds ===\n", Jobs::GetWorkerCount(), rounds);

        for (g_round = 0; g_round < rounds && g_failures.load() == 0; ++g_round)
        {
            g_quiet = (g_round > 0);
            RunSuite();
        }

        IO::Shutdown();
        Jobs::Shutdown();
        if (g_failures.load() != 0)
            break;
    }

    std::filesystem::remove_all(g_dir);
    CoreSystems::Shutdown();

    const int failures = g_failures.load();
    std::printf("\n%s (%d failed checks)\n", failures == 0 ? "ALL PASSED" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
