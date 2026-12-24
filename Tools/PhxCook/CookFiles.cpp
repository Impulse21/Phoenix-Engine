#include <PhxCook/CookFiles.h>

#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/Result.h>
#include <PhxEngine/Platform/IO.h>

#include <filesystem>
#include <fstream>
#include <string_view>

using namespace phx;
using namespace phx::cook;

MemoryBuffer phx::cook::ReadOsFile(const char* path)
{
    const Result<platform::PlatformFileAttributes> attributes = platform::GetFileAttr(path);
    if (attributes.HasError())
        return {};

    Result<platform::PlatformFileHandle> file = platform::OpenFile(path, platform::FileMode::Read | platform::FileMode::Binary);
    if (file.HasError())
        return {};

    MemoryBuffer buffer(attributes->size);
    const size_t bytes_read = platform::ReadFile(*file, buffer.Data(), buffer.Size());
    platform::CloseFile(*file);

    if (bytes_read != buffer.Size())
        return {};

    return buffer;
}

std::string phx::cook::ToOutputPath(const char* out_dir, const std::string& virtual_path)
{
    constexpr std::string_view kScheme = "resources://";
    PHX_ASSERT(virtual_path.starts_with(kScheme));
    return std::string(out_dir) + "/" + virtual_path.substr(kScheme.size());
}

bool phx::cook::WriteOsFile(const std::string& path, const MemoryBuffer& data)
{
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(data.Data()), static_cast<std::streamsize>(data.Size()));
    file.close();
    if (!file)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Could not write '{0}'", path);
        return false;
    }
    return true;
}

bool phx::cook::IsValidFileName(const std::string& name)
{
    if (!name.empty() && name.find_first_of("/\\:*?\"<>|") == std::string::npos)
        return true;

    PHX_LOG_ERROR(Log::Channels::App, "'{0}' cannot be used as a file name", name);
    return false;
}
