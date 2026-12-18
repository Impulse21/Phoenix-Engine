#include "LevelFile.h"
#include "JsonRead.h"

#include <format>
#include <unordered_set>

using namespace phx;
using namespace phx::cook;

namespace
{
    // "geometry" is required but may be null when the level has no unique meshes.
    void ParseGeometry(const Json& root, JsonErrors& errors, LevelFile& out)
    {
        const auto it = root.find("geometry");
        if (it == root.end())
        {
            errors.Add("geometry", "missing (use null for a level with no unique geometry)");
            return;
        }

        if (it->is_null())
            return;

        if (!it->is_string())
        {
            errors.Add("geometry", std::format("expected a file name or null, got {}", it->type_name()));
            return;
        }

        out.geometry = it->get_ref<const std::string&>();
    }

    void ParseOriginBounds(const Json& root, JsonErrors& errors, LevelFile& out)
    {
        const Json* bounds = FindObject(root, "origin_bounds", "", errors);
        if (!bounds)
            return;

        ReadFloats(*bounds, "min", "origin_bounds", 3, errors, out.bounds_min);
        ReadFloats(*bounds, "max", "origin_bounds", 3, errors, out.bounds_max);
    }

    // "static_pieces": { "<piece>": [ {"t": [x, y, z], "q": [x, y, z, w]}, ... ], ... }
    // Same "t"/"q" transform shape as entities.
    void ParseStaticPieces(const Json& root, JsonErrors& errors, LevelFile& out)
    {
        const Json* pieces = FindObject(root, "static_pieces", "", errors);
        if (!pieces)
            return;

        out.static_pieces.reserve(pieces->size());

        for (const auto& item : pieces->items())
        {
            const std::string where = std::format("static_pieces '{}'", item.key());

            if (item.key().empty())
            {
                errors.Add("static_pieces", "has an empty piece name");
                continue;
            }

            const Json& placements = item.value();
            if (!placements.is_array())
            {
                errors.Add(where, std::format("expected an array of placements, got {}", placements.type_name()));
                continue;
            }

            StaticPieceGroup& group = out.static_pieces.emplace_back();
            group.piece = item.key();
            group.transforms.reserve(placements.size());

            for (size_t i = 0; i < placements.size(); ++i)
            {
                const Json& placement = placements[i];
                const std::string placement_where = std::format("{}[{}]", where, i);

                if (!placement.is_object())
                {
                    errors.Add(placement_where, std::format("expected an object with \"t\" and \"q\", got {}", placement.type_name()));
                    continue;
                }

                PieceTransform transform;
                const bool has_t = ReadFloats(placement, "t", placement_where, 3, errors, transform.t);
                const bool has_q = ReadFloats(placement, "q", placement_where, 4, errors, transform.q);
                if (has_t && has_q)
                    group.transforms.push_back(transform);
            }
        }
    }

    // Types a field by its JSON shape. See FieldValue in LevelFile.h.
    bool ReadFieldValue(const Json& value, std::string_view where, JsonErrors& errors, FieldValue& out)
    {
        if (value.is_boolean())
        {
            out.kind = FieldValue::Kind::Bool;
            out.b    = value.get<bool>();
            return true;
        }

        if (value.is_number_integer())
        {
            out.kind = FieldValue::Kind::Int;
            out.i    = value.get<i64>();
            return true;
        }

        if (value.is_number_float())
        {
            out.kind = FieldValue::Kind::Float;
            out.f    = value.get<float>();
            return true;
        }

        if (value.is_string())
        {
            out.kind = FieldValue::Kind::String;
            out.s    = value.get_ref<const std::string&>();
            return true;
        }

        if (value.is_array())
        {
            out.kind = FieldValue::Kind::Vec3;
            return ReadFloatArray(value, where, 3, errors, out.v);
        }

        errors.Add(where, std::format("expected a bool, number, string or array of 3 numbers, got {}", value.type_name()));
        return false;
    }

    // "components": { "PointLight": { "watts": 260.0, ... }, ... }
    void ParseComponents(const Json& entity, std::string_view where, JsonErrors& errors, EntityDesc& out)
    {
        const Json* components = FindObject(entity, "components", where, errors);
        if (!components)
            return;

        out.components.reserve(components->size());

        for (const auto& component_item : components->items())
        {
            const std::string component_where = std::format("{}.components.{}", where, component_item.key());

            const Json& fields = component_item.value();
            if (!fields.is_object())
            {
                errors.Add(component_where, std::format("expected an object of fields, got {}", fields.type_name()));
                continue;
            }

            ComponentDesc& component = out.components.emplace_back();
            component.name = component_item.key();
            component.fields.reserve(fields.size());

            for (const auto& field_item : fields.items())
            {
                FieldValue value;
                if (ReadFieldValue(field_item.value(), Join(component_where, field_item.key()), errors, value))
                    component.fields.push_back({ field_item.key(), std::move(value) });
            }
        }
    }

    // GrassRegion entities also carry "z" and "polygons": [[[x, y], ...], ...]. Both optional.
    void ParsePolygons(const Json& entity, std::string_view where, JsonErrors& errors, EntityDesc& out)
    {
        if (const auto z = entity.find("z"); z != entity.end())
        {
            if (z->is_number())
                out.z = z->get<float>();
            else
                errors.Add(Join(where, "z"), std::format("expected a number, got {}", z->type_name()));
        }

        const auto polygons = entity.find("polygons");
        if (polygons == entity.end())
            return;

        const std::string polygons_where = Join(where, "polygons");
        if (!polygons->is_array())
        {
            errors.Add(polygons_where, std::format("expected an array of polygons, got {}", polygons->type_name()));
            return;
        }

        out.polygons.reserve(polygons->size());

        for (size_t p = 0; p < polygons->size(); ++p)
        {
            const Json& polygon = (*polygons)[p];
            const std::string polygon_where = std::format("{}[{}]", polygons_where, p);

            if (!polygon.is_array() || polygon.size() < 3)
            {
                errors.Add(polygon_where, "expected an array of at least 3 [x, y] points");
                continue;
            }

            std::vector<Point2>& points = out.polygons.emplace_back();
            points.reserve(polygon.size());

            for (size_t i = 0; i < polygon.size(); ++i)
            {
                float xy[2];
                if (ReadFloatArray(polygon[i], std::format("{}[{}]", polygon_where, i), 2, errors, xy))
                    points.push_back({ xy[0], xy[1] });
            }
        }
    }

    void ParseEntities(const Json& root, JsonErrors& errors, LevelFile& out)
    {
        const Json* entities = FindArray(root, "entities", "", errors);
        if (!entities)
            return;

        // Scripts find entities by name, so names must be unique.
        std::unordered_set<std::string> seen;
        out.entities.reserve(entities->size());

        for (size_t i = 0; i < entities->size(); ++i)
        {
            const Json& item = (*entities)[i];
            std::string where = std::format("entities[{}]", i);

            if (!item.is_object())
            {
                errors.Add(where, std::format("expected an object, got {}", item.type_name()));
                continue;
            }

            EntityDesc& entity = out.entities.emplace_back();
            if (ReadString(item, "name", where, errors, entity.name))
            {
                where = std::format("entities[{}] '{}'", i, entity.name);

                if (entity.name.empty())
                    errors.Add(where, "entity name is empty");
                else if (entity.name.size() > kMaxEntityNameLength)
                    errors.Add(where, std::format("name is longer than {} characters", kMaxEntityNameLength));
                else if (!seen.insert(entity.name).second)
                    errors.Add(where, "duplicate entity name");
            }

            ReadFloats(item, "t", where, 3, errors, entity.t);
            ReadFloats(item, "q", where, 4, errors, entity.q);

            ParseComponents(item, where, errors, entity);
            ParsePolygons(item, where, errors, entity);
        }
    }

    void ParseUniqueMeshes(const Json& root, JsonErrors& errors, LevelFile& out)
    {
        const Json* meshes = FindArray(root, "unique_meshes", "", errors);
        if (!meshes)
            return;

        out.unique_meshes.reserve(meshes->size());

        for (size_t i = 0; i < meshes->size(); ++i)
        {
            const Json& item = (*meshes)[i];
            std::string where = std::format("unique_meshes[{}]", i);

            if (!item.is_object())
            {
                errors.Add(where, std::format("expected an object, got {}", item.type_name()));
                continue;
            }

            UniqueMeshDesc& mesh = out.unique_meshes.emplace_back();
            if (ReadString(item, "name", where, errors, mesh.name))
                where = std::format("unique_meshes[{}] '{}'", i, mesh.name);

            ReadU32 (item, "tris",        where, errors, mesh.tris);
            ReadBool(item, "shadow_only", where, errors, mesh.shadow_only);
        }
    }
}

bool phx::cook::ParseLevelFile(const char* path, LevelFile& out)
{
    out = {};

    JsonErrors errors(path);
    Json root;
    if (!LoadJsonFile(path, errors, root))
        return false;

    if (!CheckHeader(root, "phx.level", kLevelFileVersion, errors))
        return false;

    ReadString     (root, "name",         "", errors, out.name);
    ReadString     (root, "content_hash", "", errors, out.content_hash);
    ReadStringArray(root, "kits",         "", errors, out.kits);

    ParseGeometry    (root, errors, out);
    ParseOriginBounds(root, errors, out);
    ParseStaticPieces(root, errors, out);
    ParseEntities    (root, errors, out);
    ParseUniqueMeshes(root, errors, out);

    // "source" and "stats" are for people reading the file, so they are not parsed.
    return errors.Count() == 0;
}
