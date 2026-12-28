#pragma once

#include <PhxEngine/Resources/Resource.h>

#include <concepts>

namespace phx::resources
{
    class IResourceLoader
    {
    public:
        virtual void Load(const char* virtual_path) = 0;

        virtual ~IResourceLoader() = default;
    };

    template<typename T>
    concept ResourceLoaderType = std::derived_from<T, IResourceLoader> && !std::is_abstract_v<T>;

}