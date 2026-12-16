#include "JsonRead.h"

#include <PhxEngine/Core/Log.h>

#include <cstring>
#include <format>
#include <fstream>
#include <limits>

using namespace phx;
using namespace phx::cook;

void JsonErrors::Add(std::string_view where, std::string_view message)
{
    ++m_count;

    if (where.empty())
        PHX_LOG_ERROR(Log::Channels::App, "{}: {}", m_file, message);
    else
        PHX_LOG_ERROR(Log::Channels::App, "{}: {}: {}", m_file, where, message);
}

std::string phx::cook::Join(std::string_view where, std::string_view key)
{
    if (where.empty())
        return std::string(key);

    return std::format("{}.{}", where, key);
}

bool phx::cook::LoadJsonFile(const char* path, JsonErrors& errors, Json& out)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        errors.Add("", "cannot open file");
        return false;
    }

    try
    {
        out = Json::parse(file);
    }
    catch (const Json::parse_error& e)
    {
        errors.Add("", e.what());
        return false;
    }

    if (!out.is_object())
    {
        errors.Add("", std::format("expected a JSON object at the top level, got {}", out.type_name()));
        return false;
    }

    return true;
}

bool phx::cook::CheckHeader(const Json& root, const char* expected_format, u32 expected_version, JsonErrors& errors)
{
    std::string format;
    if (!ReadString(root, "format", "", errors, format))
        return false;

    if (format != expected_format)
    {
        errors.Add("format", std::format("is '{}', expected '{}'. Wrong file type passed to the cook?", format, expected_format));
        return false;
    }

    u32 version = 0;
    if (!ReadU32(root, "version", "", errors, version))
        return false;

    if (version != expected_version)
    {
        errors.Add("version", std::format("{} is not supported (this cook reads version {})", version, expected_version));
        return false;
    }

    // The cook converts axes from exactly one source space. Anything else would come out wrong silently.
    bool ok = true;
    std::string space;
    std::string units;
    if (ReadString(root, "space", "", errors, space) && space != "blender_z_up")
    {
        errors.Add("space", std::format("is '{}', expected 'blender_z_up'", space));
        ok = false;
    }
    if (ReadString(root, "units", "", errors, units) && units != "m")
    {
        errors.Add("units", std::format("is '{}', expected 'm'", units));
        ok = false;
    }

    return ok && errors.Count() == 0;
}

namespace
{
    // Finds a required member, logging "missing" if it is absent.
    const Json* FindRequired(const Json& obj, const char* key, std::string_view where, JsonErrors& errors)
    {
        const auto it = obj.find(key);
        if (it == obj.end())
        {
            errors.Add(Join(where, key), "missing");
            return nullptr;
        }
        return &*it;
    }

    void AddWrongType(const Json& value, std::string_view where, const char* expected, JsonErrors& errors)
    {
        errors.Add(where, std::format("expected {}, got {}", expected, value.type_name()));
    }
}

bool phx::cook::ReadString(const Json& obj, const char* key, std::string_view where, JsonErrors& errors, std::string& out)
{
    const Json* value = FindRequired(obj, key, where, errors);
    if (!value)
        return false;

    if (!value->is_string())
    {
        AddWrongType(*value, Join(where, key), "a string", errors);
        return false;
    }

    out = value->get_ref<const std::string&>();
    return true;
}

bool phx::cook::ReadU32(const Json& obj, const char* key, std::string_view where, JsonErrors& errors, u32& out)
{
    const Json* value = FindRequired(obj, key, where, errors);
    if (!value)
        return false;

    // nlohmann stores every non-negative integer literal as unsigned.
    if (!value->is_number_unsigned() || value->get<u64>() > std::numeric_limits<u32>::max())
    {
        AddWrongType(*value, Join(where, key), "a non-negative 32-bit integer", errors);
        return false;
    }

    out = value->get<u32>();
    return true;
}

bool phx::cook::ReadBool(const Json& obj, const char* key, std::string_view where, JsonErrors& errors, bool& out)
{
    const Json* value = FindRequired(obj, key, where, errors);
    if (!value)
        return false;

    if (!value->is_boolean())
    {
        AddWrongType(*value, Join(where, key), "true or false", errors);
        return false;
    }

    out = value->get<bool>();
    return true;
}

bool phx::cook::ReadFloats(const Json& obj, const char* key, std::string_view where, u32 count, JsonErrors& errors, float* out)
{
    const Json* value = FindRequired(obj, key, where, errors);
    if (!value)
        return false;

    return ReadFloatArray(*value, Join(where, key), count, errors, out);
}

bool phx::cook::ReadStringArray(const Json& obj, const char* key, std::string_view where, JsonErrors& errors, std::vector<std::string>& out)
{
    const Json* array = FindArray(obj, key, where, errors);
    if (!array)
        return false;

    out.clear();
    out.reserve(array->size());

    bool ok = true;
    for (size_t i = 0; i < array->size(); ++i)
    {
        const Json& item = (*array)[i];
        if (!item.is_string())
        {
            AddWrongType(item, std::format("{}[{}]", Join(where, key), i), "a string", errors);
            ok = false;
            continue;
        }
        out.push_back(item.get_ref<const std::string&>());
    }

    return ok;
}

const Json* phx::cook::FindObject(const Json& obj, const char* key, std::string_view where, JsonErrors& errors)
{
    const Json* value = FindRequired(obj, key, where, errors);
    if (value && !value->is_object())
    {
        AddWrongType(*value, Join(where, key), "an object", errors);
        return nullptr;
    }
    return value;
}

const Json* phx::cook::FindArray(const Json& obj, const char* key, std::string_view where, JsonErrors& errors)
{
    const Json* value = FindRequired(obj, key, where, errors);
    if (value && !value->is_array())
    {
        AddWrongType(*value, Join(where, key), "an array", errors);
        return nullptr;
    }
    return value;
}

bool phx::cook::ReadFloatArray(const Json& value, std::string_view where, u32 count, JsonErrors& errors, float* out)
{
    if (!value.is_array() || value.size() != count)
    {
        errors.Add(where, std::format("expected an array of {} numbers, got {}",
            count, value.is_array() ? std::format("{} elements", value.size()) : std::string(value.type_name())));
        return false;
    }

    for (u32 i = 0; i < count; ++i)
    {
        if (!value[i].is_number())
        {
            AddWrongType(value[i], std::format("{}[{}]", where, i), "a number", errors);
            return false;
        }
        out[i] = value[i].get<float>();
    }

    return true;
}
