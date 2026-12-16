if GLOBAL.WORLDGEN_MAIN ~= 1 then
    return
end

local forest_map = GLOBAL.require("map/forest_map")
local orig_generate = forest_map.Generate

local PLAY_SIZE = 50

forest_map.Generate = function(prefab, map_width, map_height, tasks, level, level_type)
    if prefab ~= "forest" then
        return orig_generate(prefab, map_width, map_height, tasks, level, level_type)
    end

    local WorldSim = GLOBAL.WorldSim
    local WORLD_TILES = GLOBAL.WORLD_TILES

    local level_copy = GLOBAL.deepcopy(level)
    level_copy.overrides = level_copy.overrides or {}
    level_copy.overrides.world_size = "default"
    level_copy.overrides.roads = "never"

    local save = orig_generate(prefab, map_width, map_height, tasks, level_copy, level_type)
    if save == nil then
        return nil
    end

    local w, h = WorldSim:GetWorldSize()
    local x0 = math.floor((w - PLAY_SIZE) / 2)
    local y0 = math.floor((h - PLAY_SIZE) / 2)
    local x1 = x0 + PLAY_SIZE - 1
    local y1 = y0 + PLAY_SIZE - 1

    local turf_mode = GetModConfigData("turf_mode") or "single"
    local land_tiles = 0

    for x = 0, w - 1 do
        for y = 0, h - 1 do
            if x >= x0 and x <= x1 and y >= y0 and y <= y1 then
                local tile = WORLD_TILES.GRASS
                if turf_mode == "multi" then
                    local rx = x - x0
                    local ry = y - y0
                    if rx < 25 and ry < 25 then
                        tile = WORLD_TILES.GRASS
                    elseif rx >= 25 and ry < 25 then
                        tile = WORLD_TILES.SAVANNA
                    elseif rx < 25 and ry >= 25 then
                        tile = WORLD_TILES.ROCKY
                    else
                        tile = WORLD_TILES.WOODFLOOR
                    end
                end
                WorldSim:SetTile(x, y, tile)
                land_tiles = land_tiles + 1
            else
                WorldSim:SetTile(x, y, WORLD_TILES.IMPASSABLE)
            end
        end
    end

    save.map.tiles, save.map.tiledata, save.map.nav, save.map.adj, save.map.nodeidtilemap = WorldSim:GetEncodedMap(false)
    save.map.has_ocean = false
    save.map.roads = {}
    save.map.width = w
    save.map.height = h
    save.ents = {
        multiplayer_portal = { { x = 0, z = 0 } },
    }

    print(string.format(
        "[RenderBench] Generated 50x50 map (orig_generate post-overwrite): grid=%dx%d, play=%dx%d, land_tiles=%d, turf_mode=%s",
        w, h, PLAY_SIZE, PLAY_SIZE, land_tiles, turf_mode
    ))

    return save
end
