#pragma once

#include <PhxEngine/Core/StringHash.h>

#include <PhxEngine/Core/RefCountPtr.h>

namespace phx::resources
{
    struct Resource;

    struct FindResult
    {
        bool is_new;
        Resource* resource;
    };

    FindResult FindOrCreate(StringHash type_id, const char* path, Resource* (*create_fn)());
    void Forget(const char* path);

    template<typename T>
    RefCountPtr<T> Load(const char* virtual_path)
    {
        const FindResult find_resource = FindOrCreate(
            T::StaticTypeId(),
            virtual_path, 
            []() ->Resource* { return new T; });

        RefCountPtr<T> resource = RefCountPtr<T>::Create(static_cast<T*>(find_resource.resource));
        if (find_resource.is_new)
        {
            T::StartLoad(*resource.Get(), virtual_path);
        }

        return resource;
    }
}