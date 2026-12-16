local BUILDING_PREFABS = { -- 100
    "researchlab", "researchlab2", "researchlab3", "researchlab4", "cartographydesk", "sculptingtable", "tacklestation", "turfcraftingstation",
    "bookstation", "seafaring_prototyper", "critterlab", "madscience_lab", "ancient_altar", "ancient_altar_broken", "moonbase", "carpentry_station",
    "cookpot", "portablecookpot", "portableblender", "portablespicer", "icebox", "saltbox", "treasurechest", "dragonflychest",
    "magician_chest", "fish_box", "mushroom_farm", "beebox", "meatrack", "compostingbin", "slow_farmplot", "fast_farmplot",
    "birdcage", "wintersfeastoven", "table_winters_feast", "trophyscale_fish", "trophyscale_oversizedveggies", "saltlick", "campfire", "firepit",
    "coldfire", "coldfirepit", "portablefirepit", "nightlight", "dragonflyfurnace", "mushroom_light", "mushroom_light2", "pigtorch",
    "winterometer", "rainometer", "tent", "siestahut", "portabletent", "lightning_rod", "firesuppressor", "moondial",
    "resurrectionstatue", "resurrectionstone", "townportal", "telebase", "sentryward", "wardrobe", "scarecrow", "sewing_mannequin",
    "endtable", "homesign", "arrowsign_post", "minisign", "pottedfern", "succulent_potted", "beefalo_groomer", "punchingbag",
    "sisturn", "mighty_gym", "pighouse", "rabbithouse", "mermhouse", "mermhouse_crafted", "mermwatchtower", "beehive",
    "wasphive", "houndmound", "spiderden", "spiderden_2", "spiderden_3", "catcoonden", "tallbirdnest", "slurtlehole",
    "monkeybarrel", "monkeyhut", "walrus_camp", "gravestone", "statueharp", "statuemaxwell", "statueglommer", "marblepillar",
    "pigshrine", "ruins_statue_head", "ruins_statue_mage", "perdshrine",
}

local ITEM_PREFABS = { -- 300
    "axe", "goldenaxe", "pickaxe", "goldenpickaxe", "shovel", "goldenshovel", "hammer", "pitchfork",
    "razor", "torch", "lantern", "minerhat", "spear", "hambat", "tentaclespike", "nightsword",
    "batbat", "ruins_bat", "glasscutter", "whip", "boomerang", "blowdart_pipe", "blowdart_fire", "blowdart_sleep",
    "blowdart_yellow", "firestaff", "icestaff", "telestaff", "orangestaff", "greenstaff", "yellowstaff", "opalstaff",
    "cane", "bugnet", "fishingrod", "umbrella", "grass_umbrella", "compass", "sewing_kit", "heatrock",
    "trap", "birdtrap", "trap_teeth", "beemine", "gunpowder", "panflute", "onemanband", "horn",
    "beef_bell", "featherfan", "perdfan", "minifan", "saddlehorn", "brush", "wateringcan", "premiumwateringcan",
    "farm_hoe", "golden_farm_hoe", "multitool_axe_pickaxe", "trident", "staff_tornado", "nightstick", "armorgrass", "armorwood",
    "armormarble", "armor_sanity", "armorruins", "armordragonfly", "armorslurper", "armorsnurtleshell", "armor_bramble", "backpack",
    "piggyback", "krampus_sack", "icepack", "candybag", "seedpouch", "spicepack", "amulet", "blueamulet",
    "purpleamulet", "orangeamulet", "greenamulet", "yellowamulet", "sweatervest", "trunkvest_summer", "trunkvest_winter", "reflectivevest",
    "hawaiianshirt", "raincoat", "beargervest", "armorskeleton", "bedroll_straw", "bedroll_furry", "healingsalve", "bandage",
    "lifeinjector", "reviver", "fertilizer", "compost", "cutgrass", "twigs", "log", "livinglog",
    "driftwood_log", "rocks", "flint", "nitre", "goldnugget", "marble", "moonrocknugget", "thulecite",
    "thulecite_pieces", "charcoal", "ash", "rope", "boards", "cutstone", "papyrus", "waxpaper",
    "beeswax", "nightmarefuel", "purplegem", "bluegem", "redgem", "orangegem", "yellowgem", "greengem",
    "opalpreciousgem", "gears", "silk", "spidergland", "spidereggsack", "houndstooth", "stinger", "honey",
    "honeycomb", "pigskin", "manrabbit_tail", "beefalowool", "poop", "guano", "rottenegg", "spoiled_food",
    "boneshard", "petals", "petals_evil", "foliage", "succulent_picked", "cutreeds", "lightbulb", "wormlight",
    "wormlight_lesser", "glommerfuel", "glommerwings", "feather_crow", "feather_robin", "feather_robin_winter", "feather_canary", "tentaclespots",
    "coontail", "slurtle_shellpieces", "slurtleslime", "slurper_pelt", "lightninggoathorn", "goose_feather", "dragon_scales", "bearger_fur",
    "deerclops_eyeball", "walrus_tusk", "shroom_skin", "royal_jelly", "steelwool", "phlegm", "trunk_summer", "trunk_winter",
    "meat", "cookedmeat", "meat_dried", "smallmeat", "cookedsmallmeat", "smallmeat_dried", "monstermeat", "cookedmonstermeat",
    "monstermeat_dried", "drumstick", "drumstick_cooked", "froglegs", "froglegs_cooked", "batwing", "batwing_cooked", "bird_egg",
    "bird_egg_cooked", "tallbirdegg", "tallbirdegg_cooked", "butter", "goatmilk", "ice", "transistor", "pinecone",
    "acorn", "twiggy_nut", "marblebean", "butterflywings", "red_cap", "green_cap", "blue_cap", "batnosehat",
    "beefalohat", "beehat", "blue_mushroomhat", "bushhat", "catcoonhat", "deserthat", "dragonbodyhat", "dragonheadhat",
    "dragontailhat", "earmuffshat", "eyebrellahat", "featherhat", "flowerhat", "footballhat", "green_mushroomhat", "hivehat",
    "icehat", "mask_ancient_architecthat", "mask_ancient_handmaidhat", "mask_ancient_masonhat", "mask_blacksmithhat", "mask_charlie_bosshat", "mask_dollbrokenhat", "mask_dollhat",
    "mask_dollrepairedhat", "mask_foolhat", "mask_halfwithat", "mask_kinghat", "mask_mirrorhat", "mask_princesshat", "mask_queenhat", "mask_sagehat",
    "mask_toadyhat", "mask_treehat", "molehat", "moon_mushroomhat", "nightcaphat", "pumpkinhat", "rabbithat", "rainhat",
    "red_mushroomhat", "ruinshat", "salty_doghat", "scrap_monoclehat", "scraphat", "shadow_thrall_parasitehat", "skeletonhat", "slurtlehat",
    "spiderhat", "strawhat", "tophat", "walrushat", "watermelonhat", "winterhat", "woodcarvedhat", "yoth_knighthat",
    "butterflymuffin", "frogglebunwich", "taffy", "pumpkincookie", "stuffedeggplant", "fishsticks", "honeynuggets", "honeyham",
    "dragonpie", "kabobs", "mandrakesoup", "baconeggs", "meatballs", "bonestew", "perogies", "turkeydinner",
    "ratatouille", "jammypreserves", "fruitmedley", "fishtacos", "waffles", "monsterlasagna", "powcake", "unagi",
    "wetgoop", "flowersalad", "icecream", "watermelonicle", "trailmix", "hotchili", "guacamole", "jellybean",
    "vegstinger", "potatotornado", "mashedpotatoes", "asparagussoup",
}

local CREATURE_PREFABS = { -- 100
    "pigman", "pigguard", "moonpig", "bunnyman", "cozy_bunnyman", "merm", "mermguard", "gingerbreadpig",
    "krampus", "walrus", "spider", "spider_warrior", "spider_hider", "spider_spitter", "spider_dropper", "spider_moon",
    "spider_healer", "spider_water", "hound", "firehound", "icehound", "mutatedhound", "clayhound", "hedgehound",
    "warglet", "little_walrus", "beefalo", "babybeefalo", "lightninggoat", "koalefant_summer", "koalefant_winter", "deer",
    "spat", "catcoon", "ticoon", "otter", "tallbird", "smallbird", "teenbird", "crow",
    "robin", "robin_winter", "canary", "bird_mutant", "bird_mutant_spitter", "perd", "penguin", "mutated_penguin",
    "buzzard", "frog", "lunarfrog", "rabbit", "carrat", "grassgekko", "grassgator", "birchnutdrake",
    "fruitdragon", "lightcrab", "bee", "killerbee", "beeguard", "butterfly", "moonbutterfly", "mosquito",
    "fruitfly", "friendlyfruitfly", "lordfruitfly", "lightflier", "bat", "dustmoth", "mushgnome", "molebat",
    "monkey", "powder_monkey", "prime_mate", "polly_rogers", "slurtle", "snurtle", "slurper", "rocky",
    "knight", "knight_nightmare", "bishop", "bishop_nightmare", "rook", "rook_nightmare", "lavae", "chester",
    "hutch", "glommer", "wobysmall", "critter_puppy", "critter_kitten", "critter_lamb", "critter_dragonling", "critter_glomling",
    "critter_perdling", "critter_lunarmothling", "kitcoon_forest", "kitcoon_savanna",
}

local CREATURE_FACING = {
    crow = 2,
    robin = 2,
    robin_winter = 2,
    canary = 2,
    butterfly = 2,
    moonbutterfly = 2,
    warglet = 6,
    beefalo = 6,
    babybeefalo = 6,
    koalefant_summer = 6,
    koalefant_winter = 6,
    deer = 6,
    spat = 6,
    otter = 6,
    buzzard = 6,
    carrat = 6,
    grassgator = 6,
    lightcrab = 6,
    beeguard = 6,
    bat = 6,
    dustmoth = 6,
    molebat = 6,
    monkey = 6,
    lavae = 6,
    wobysmall = 6,
    critter_puppy = 6,
    critter_kitten = 6,
    critter_lamb = 6,
    critter_dragonling = 6,
    critter_glomling = 6,
    critter_perdling = 6,
    critter_lunarmothling = 6,
    kitcoon_forest = 6,
    kitcoon_savanna = 6,
}

local CREATURE_BANK = {
    pigguard = "pigman",
    moonpig = "pigman",
    bunnyman = "manrabbit",
    cozy_bunnyman = "manrabbit",
    merm = "pigman",
    mermguard = "pigman",
    gingerbreadpig = "gingerbread_pigman",
    warglet = "warg",
    little_walrus = "walrus",
    spider_warrior = "spider",
    spider_dropper = "spider",
    spider_healer = "spider",
    firehound = "hound",
    icehound = "hound",
    mutatedhound = "hound",
    clayhound = "hound",
    hedgehound = "hound",
    babybeefalo = "beefalo",
    lightninggoat = "lightning_goat",
    koalefant_summer = "koalefant",
    koalefant_winter = "koalefant",
    ticoon = "catcoon",
    otter = "otter_basics",
    teenbird = "smallbird",
    robin = "crow",
    robin_winter = "crow",
    canary = "crow",
    bird_mutant = "mutated_crow",
    bird_mutant_spitter = "mutated_bird_spitter",
    mutated_penguin = "penguin",
    lunarfrog = "frog",
    grassgekko = "grassgecko",
    grassgator = "grass_gator",
    birchnutdrake = "treedrake",
    fruitdragon = "fruit_dragon",
    killerbee = "bee",
    beeguard = "bee_guard",
    moonbutterfly = "butterfly",
    friendlyfruitfly = "fruitfly",
    lordfruitfly = "fruitfly",
    mushgnome = "grotto_mushgnome",
    monkey = "kiki",
    powder_monkey = "monkey_small",
    prime_mate = "monkey_medium",
    snurtle = "slurtle",
    knight_nightmare = "knight",
    bishop_nightmare = "bishop",
    rook_nightmare = "rook",
    wobysmall = "pupington",
    critter_puppy = "pupington",
    critter_kitten = "kittington",
    critter_lamb = "sheepington",
    critter_dragonling = "dragonling",
    critter_glomling = "glomling",
    critter_perdling = "perdling",
    critter_lunarmothling = "lunarmoth",
    kitcoon_forest = "kitcoon",
    kitcoon_savanna = "kitcoon",
}

local CREATURE_IDLE_ANIM = {
    pigman = "idle_loop",
    pigguard = "idle_loop",
    moonpig = "idle_loop",
    bunnyman = "idle_loop",
    cozy_bunnyman = "idle_loop",
    merm = "idle_loop",
    mermguard = "idle_loop",
    beefalo = "idle_loop",
    babybeefalo = "idle_loop",
    lightninggoat = "idle_loop",
    koalefant_summer = "idle_loop",
    koalefant_winter = "idle_loop",
    deer = "idle_loop",
    spat = "idle_loop",
    catcoon = "idle_loop",
    ticoon = "idle_loop",
    grassgekko = "idle_loop",
    grassgator = "idle_loop",
    fruitdragon = "idle_loop",
    mushgnome = "idle_loop",
    monkey = "idle_loop",
    slurper = "idle_loop",
    rocky = "idle_loop",
    hutch = "idle_loop",
    glommer = "idle_loop",
    critter_puppy = "idle_loop",
    critter_kitten = "idle_loop",
    critter_lamb = "idle_loop",
    critter_dragonling = "idle_loop",
    critter_glomling = "idle_loop",
    critter_perdling = "idle_loop",
    critter_lunarmothling = "idle_loop",
    kitcoon_forest = "idle_loop",
    kitcoon_savanna = "idle_loop",
}

local BUILDING_SET = {}
for _, name in ipairs(BUILDING_PREFABS) do
    BUILDING_SET[name] = true
end

local ITEM_SET = {}
for _, name in ipairs(ITEM_PREFABS) do
    ITEM_SET[name] = true
end

local CREATURE_SET = {}
for _, name in ipairs(CREATURE_PREFABS) do
    CREATURE_SET[name] = true
end

local DISABLED_WORLD_COMPONENTS = {
    "birdspawner",
    "butterflyspawner",
    "hounded",
    "schoolspawner",
    "squidspawner",
    "piratespawner",
    "worlddeciduoustreeupdater",
    "kramped",
    "frograin",
    "penguinspawner",
    "deerherdspawner",
    "deerherding",
    "klaussackspawner",
    "deerclopsspawner",
    "beargerspawner",
    "moosespawner",
    "hunter",
    "lureplantspawner",
    "shadowcreaturespawner",
    "shadowhandspawner",
    "brightmarespawner",
    "wildfires",
    "worldwind",
    "forestresourcespawner",
    "regrowthmanager",
    "desolationspawner",
    "forestpetrification",
    "chessunlocks",
    "retrofitforestmap_anr",
    "specialeventsetup",
    "sandstorms",
    "worldmeteorshower",
    "mermkingmanager",
    "malbatrossspawner",
    "crabkingspawner",
    "rabbitkingmanager",
    "flotsamgenerator",
    "messagebottlemanager",
    "gingerbreadhunter",
    "wintersurprisespawner",
    "snowballmanager",
    "leafpilemanager",
    "feasts",
    "carnivalevent",
    "yotd_raceprizemanager",
    "yotc_raceprizemanager",
    "yotb_stagemanager",
    "yoth_knightmanager",
    "yoth_hecklermanager",
    "moonstormmanager",
    "sharklistener",
    "riftspawner",
    "lunarthrall_plantspawner",
    "oceanicemanager",
    "sharkboimanager",
    "lunarriftmutationsmanager",
    "wagpunk_manager",
    "hermitcrab_relocation_manager",
    "wagpunk_arena_manager",
    "forestdaywalkerspawner",
    "shadowthrall_mimics",
    "decoratedgrave_ghostmanager",
    "playingcardsmanager",
    "lunaralterguardianspawner",
    "wagboss_tracker",
    "wanderingtraderspawner",
    "migrationmanager",
    "mutatedbuzzardmanager",
}

local CREATURE_STRIP_COMPONENTS = {
    "locomotor",
    "combat",
    "sleeper",
    "periodicspawner",
    "herdmember",
    "follower",
    "homeseeker",
    "knownlocations",
    "eater",
    "hunger",
    "domesticatable",
    "saltlicker",
    "mood",
    "burnable",
    "propagator",
    "freezable",
    "sanityaura",
    "workable",
    "trader",
    "talker",
    "drownable",
    "amphibiouscreature",
    "embarker",
}

local BUILDING_STRIP_COMPONENTS = {
    "fueled",
    "burnable",
    "propagator",
    "workable",
}

-- Disable world retrofitting so DST never appends extra islands or entities.
local ok_retrofit, retrofit = GLOBAL.pcall(GLOBAL.require, "map/retrofit_savedata")
if ok_retrofit and retrofit ~= nil then
    retrofit.DoRetrofitting = function() end
end

local function NeutralizeComponent(inst, comp)
    if comp == nil then
        return
    end
    inst:StopUpdatingComponent(comp)
    inst:StopWallUpdatingComponent(comp)
    if comp.OnUpdate ~= nil then
        comp.OnUpdate = function() end
    end
    if comp.LongUpdate ~= nil then
        comp.LongUpdate = function() end
    end
    if comp.OnWallUpdate ~= nil then
        comp.OnWallUpdate = function() end
    end
end

local function ApplyFacing(ent, facing)
    if ent == nil or not ent:IsValid() or ent.Transform == nil then
        return
    end
    if facing == 2 then
        ent.Transform:SetTwoFaced()
    elseif facing == 6 then
        ent.Transform:SetSixFaced()
    elseif facing == 8 then
        ent.Transform:SetEightFaced()
    elseif facing == 0 then
        ent.Transform:SetNoFaced()
    else
        ent.Transform:SetFourFaced()
    end
end

local function PlaySafeIdleAnim(ent, preferred)
    if ent == nil or not ent:IsValid() or ent.AnimState == nil then
        return preferred or "idle"
    end
    local tried = {}
    local candidates = { preferred, "idle_loop", "idle", "idle_ground", "fly_loop", "hover", "walk_loop" }
    for _, anim in ipairs(candidates) do
        if anim ~= nil and anim ~= "" and not tried[anim] then
            tried[anim] = true
            ent.AnimState:PlayAnimation(anim, true)
            local ok, is_cur = GLOBAL.pcall(function() return ent.AnimState:IsCurrentAnimation(anim) end)
            if ok and is_cur then
                return anim
            end
        end
    end
    return preferred or "idle"
end

local NOOP_FN = function() end
local FALSE_FN = function() return false end
local ZERO_FN = function() return 0 end
local DUMMY_SG = {
    currentstate = { name = "idle", tags = {} },
    statemem = {},
    mem = {},
    tags = {},
    HasStateTag = FALSE_FN,
    HasAnyStateTag = FALSE_FN,
    IsListeningForEvent = FALSE_FN,
    PushEvent = NOOP_FN,
    GoToState = NOOP_FN,
    HandleEvent = NOOP_FN,
    HandleEvents = NOOP_FN,
    ClearBufferedEvents = NOOP_FN,
    InNewState = FALSE_FN,
    HasState = FALSE_FN,
    PreviewAction = FALSE_FN,
    StartAction = FALSE_FN,
    PlayRandomAnim = NOOP_FN,
    Update = NOOP_FN,
    UpdateState = ZERO_FN,
    Start = NOOP_FN,
    Stop = NOOP_FN,
    Pause = NOOP_FN,
    Resume = NOOP_FN,
    SetTimeout = NOOP_FN,
    AddStateTag = NOOP_FN,
    RemoveStateTag = NOOP_FN,
    ClearBufferedAction = NOOP_FN,
    ServerStateMatches = FALSE_FN,
    FastForward = NOOP_FN,
    GetDebugTable = function() return {} end,
    GetTimeInState = ZERO_FN,
    IsState = function(_, name) return name == "idle" end,
}

local function StripEntityAI(ent, kind)
    if ent == nil or not ent:IsValid() then
        return
    end

    local entity_kind = (kind == true and "creature") or (kind == false and "building") or kind or "building"
    local is_creature = (entity_kind == "creature")

    ent:AddTag("render_bench_entity")
    ent:AddTag("render_bench_" .. entity_kind)

    if ent.StopBrain ~= nil then
        ent:StopBrain()
    end
    ent.SetBrain = function() end
    ent.RestartBrain = function() end
    ent.brain = nil

    ent.OnEntityWake = nil
    ent.OnEntitySleep = nil
    if ent._check_stuck_task ~= nil then
        ent._check_stuck_task:Cancel()
        ent._check_stuck_task = nil
    end
    if ent.StopAllWatchingWorldStates ~= nil then
        ent:StopAllWatchingWorldStates()
    end
    if ent.CancelAllPendingTasks ~= nil then
        ent:CancelAllPendingTasks()
    end

    if ent.components.playerprox ~= nil then
        ent.components.playerprox:SetOnPlayerNear(nil)
        ent.components.playerprox:SetOnPlayerFar(nil)
        ent:RemoveComponent("playerprox")
    end
    if ent.components.vanish_on_sleep ~= nil then
        ent:RemoveComponent("vanish_on_sleep")
    end
    if ent.components.timer ~= nil then
        if ent.components.timer.timers ~= nil then
            local timer_names = {}
            for k in pairs(ent.components.timer.timers) do
                table.insert(timer_names, k)
            end
            for _, k in ipairs(timer_names) do
                ent.components.timer:StopTimer(k)
            end
        end
        ent.components.timer.StartTimer = NOOP_FN
    end

    if ent.pendingtasks ~= nil then
        local to_cancel = {}
        for task in pairs(ent.pendingtasks) do
            table.insert(to_cancel, task)
        end
        for _, task in ipairs(to_cancel) do
            task:Cancel()
        end
    end

    for _, comp in pairs(ent.components) do
        NeutralizeComponent(ent, comp)
    end

    if ent.components.fueled ~= nil then
        ent.components.fueled:StopConsuming()
    end
    if ent.components.burnable ~= nil then
        ent.components.burnable.canlight = false
    end
    if ent.components.perishable ~= nil and ent.components.perishable.StopPerishing ~= nil then
        ent.components.perishable:StopPerishing()
    end
    if ent.components.childspawner ~= nil then
        if ent.components.childspawner.StopSpawning ~= nil then
            ent.components.childspawner:StopSpawning()
        end
        if ent.components.childspawner.StopRegen ~= nil then
            ent.components.childspawner:StopRegen()
        end
    end
    if ent.components.spawner ~= nil and ent.components.spawner.CancelSpawning ~= nil then
        ent.components.spawner:CancelSpawning()
    end
    if ent.components.growable ~= nil and ent.components.growable.StopGrowing ~= nil then
        ent.components.growable:StopGrowing()
    end

    if is_creature then
        if ent.ClearStateGraph ~= nil then
            ent:ClearStateGraph()
        end
        ent.sg = DUMMY_SG
        ent.SetStateGraph = function() end
        ent.UpdateDomestication = function() end

        if ent.components.locomotor ~= nil then
            local loco = ent.components.locomotor
            loco:Stop()
            loco.WalkInDirection = function() end
            loco.RunInDirection = function() end
            loco.GoToPoint = function() end
            loco.GoToEntity = function() end
        end
        if ent.components.combat ~= nil then
            local combat = ent.components.combat
            combat:SetTarget(nil)
            combat:SetRetargetFunction(nil, nil)
            combat:SetKeepTargetFunction(function() return false end)
        end
        if ent.components.sleeper ~= nil then
            ent.components.sleeper:SetSleepTest(function() return false end)
        end
        if ent.components.periodicspawner ~= nil and ent.components.periodicspawner.Stop ~= nil then
            ent.components.periodicspawner:Stop()
        end
        if ent.components.health ~= nil then
            ent.components.health:SetInvincible(true)
        end
        if ent.AnimState ~= nil then
            PlaySafeIdleAnim(ent, CREATURE_IDLE_ANIM[ent.prefab])
        end
    end

    if ent.Physics ~= nil then
        ent.Physics:Stop()
        ent.Physics:ClearCollisionMask()
        ent.Physics:SetActive(false)
    end

    ent:DoTaskInTime(0, function(inst)
        if not inst:IsValid() then
            return
        end
        if inst.components.playerprox ~= nil then
            inst.components.playerprox:SetOnPlayerNear(nil)
            inst.components.playerprox:SetOnPlayerFar(nil)
            inst:RemoveComponent("playerprox")
        end
        if is_creature and inst.sg == nil then
            inst.sg = DUMMY_SG
        end
        if inst.Physics ~= nil then
            inst.Physics:Stop()
            inst.Physics:ClearCollisionMask()
            inst.Physics:SetActive(false)
        end
        if is_creature and inst.AnimState ~= nil then
            local preferred = CREATURE_IDLE_ANIM[inst.prefab] or "idle"
            if inst.AnimState:AnimDone() or not inst.AnimState:IsCurrentAnimation(preferred) then
                PlaySafeIdleAnim(inst, preferred)
            end
        end
    end)
end

local function GetSlotCoordinate(index_0, cols, spacing, origin_x, origin_z)
    local col = index_0 % cols
    local row = math.floor(index_0 / cols)
    local x = origin_x + col * spacing
    local z = origin_z + row * spacing
    return x, z
end

local function BuildBuildingPositions(mode)
    local spacing = (mode == "spread") and 7.5 or 3.8
    local cols = 10
    local origin_x = -((cols - 1) * spacing) / 2
    local origin_z = (mode == "spread") and -86.0 or -52.0

    local positions = {}
    for i, prefab in ipairs(BUILDING_PREFABS) do
        local x, z = GetSlotCoordinate(i - 1, cols, spacing, origin_x, origin_z)
        table.insert(positions, { prefab = prefab, x = x, z = z })
    end
    return positions
end

local function BuildItemPositions(mode, b_plan)
    local b_slots = b_plan or BuildBuildingPositions(mode)
    local offsets = {
        { -1.15, 1.05 },
        {  0.00, 1.25 },
        {  1.15, 1.05 },
    }
    local positions = {}
    for i, prefab in ipairs(ITEM_PREFABS) do
        local b_idx = math.floor((i - 1) / 3) + 1
        local sub_idx = ((i - 1) % 3) + 1
        local b = b_slots[b_idx] or b_slots[#b_slots]
        local off = offsets[sub_idx]
        table.insert(positions, {
            prefab = prefab,
            x = b.x + off[1],
            z = b.z + off[2],
        })
    end
    return positions
end

local function BuildCreaturePositions(mode)
    local items = {}
    if mode == "grouped" then
        for _, prefab in ipairs(CREATURE_PREFABS) do
            for _ = 1, 10 do
                table.insert(items, prefab)
            end
        end
    else
        for rep = 1, 10 do
            for _, prefab in ipairs(CREATURE_PREFABS) do
                table.insert(items, prefab)
            end
        end
    end

    local cols = 40
    local rows = 25
    local spacing_x = (mode == "spread") and 4.4 or 2.2
    local spacing_z = (mode == "spread") and 3.4 or 2.2
    local origin_x = -((cols - 1) * spacing_x) / 2
    local origin_z = (mode == "spread") and 6.0 or 10.0

    local positions = {}
    for i, prefab in ipairs(items) do
        local idx0 = i - 1
        local col = idx0 % cols
        local row = math.floor(idx0 / cols)
        if row >= rows then
            row = rows - 1
        end
        local x = origin_x + col * spacing_x
        local z = origin_z + row * spacing_z
        table.insert(positions, { prefab = prefab, x = x, z = z })
    end
    return positions
end

local function CollectBenchEntities()
    local buildings = {}
    local items = {}
    local creatures = {}
    local total_ents = 0

    for _, ent in pairs(GLOBAL.Ents) do
        if ent ~= nil and ent:IsValid() then
            total_ents = total_ents + 1
            if BUILDING_SET[ent.prefab] then
                table.insert(buildings, ent)
            elseif ITEM_SET[ent.prefab] then
                table.insert(items, ent)
            elseif CREATURE_SET[ent.prefab] then
                table.insert(creatures, ent)
            end
        end
    end

    return buildings, items, creatures, total_ents
end

local function CountPlayableTiles()
    local map = GLOBAL.TheWorld and GLOBAL.TheWorld.Map
    if map == nil then
        return 0
    end
    local w, h = map:GetSize()
    local count = 0
    for x = 0, w - 1 do
        for y = 0, h - 1 do
            local tile = map:GetTile(x, y)
            if tile ~= GLOBAL.WORLD_TILES.IMPASSABLE and tile ~= GLOBAL.WORLD_TILES.INVALID then
                count = count + 1
            end
        end
    end
    return count
end

local function RepositionBenchEntities(mode)
    local buildings, items, creatures = CollectBenchEntities()
    local by_prefab_b = {}
    for _, ent in ipairs(buildings) do
        by_prefab_b[ent.prefab] = by_prefab_b[ent.prefab] or {}
        table.insert(by_prefab_b[ent.prefab], ent)
    end
    local by_prefab_i = {}
    for _, ent in ipairs(items) do
        by_prefab_i[ent.prefab] = by_prefab_i[ent.prefab] or {}
        table.insert(by_prefab_i[ent.prefab], ent)
    end
    local by_prefab_c = {}
    for _, ent in ipairs(creatures) do
        by_prefab_c[ent.prefab] = by_prefab_c[ent.prefab] or {}
        table.insert(by_prefab_c[ent.prefab], ent)
    end

    local b_plan = BuildBuildingPositions(mode)
    for _, slot in ipairs(b_plan) do
        local list = by_prefab_b[slot.prefab]
        if list and #list > 0 then
            local ent = table.remove(list)
            ent.Transform:SetPosition(slot.x, 0, slot.z)
        end
    end

    local i_plan = BuildItemPositions(mode, b_plan)
    for _, slot in ipairs(i_plan) do
        local list = by_prefab_i[slot.prefab]
        if list and #list > 0 then
            local ent = table.remove(list)
            ent.Transform:SetPosition(slot.x, 0, slot.z)
        end
    end

    local c_plan = BuildCreaturePositions(mode)
    for _, slot in ipairs(c_plan) do
        local list = by_prefab_c[slot.prefab]
        if list and #list > 0 then
            local ent = table.remove(list)
            ent.Transform:SetPosition(slot.x, 0, slot.z)
        end
    end

    return #buildings, #items, #creatures
end

local function CountDistinctPrefabs(list)
    local seen = {}
    local n = 0
    for _, ent in ipairs(list) do
        if ent.prefab ~= nil and not seen[ent.prefab] then
            seen[ent.prefab] = true
            n = n + 1
        end
    end
    return n
end

local function SpawnOrReattachBench()
    if GLOBAL.TheWorld == nil or not GLOBAL.TheWorld.ismastersim then
        return
    end

    local mode = GetModConfigData("layout_mode") or "interleaved"
    local existing_buildings, existing_items, existing_creatures = CollectBenchEntities()
    local distinct_b = CountDistinctPrefabs(existing_buildings)
    local distinct_i = CountDistinctPrefabs(existing_items)
    local distinct_c = CountDistinctPrefabs(existing_creatures)

    if #existing_buildings == 100 and distinct_b == 100 and
       #existing_items == 300 and distinct_i == 300 and
       #existing_creatures == 1000 and distinct_c == 100 then
        for _, ent in ipairs(existing_buildings) do
            StripEntityAI(ent, "building")
        end
        for _, ent in ipairs(existing_items) do
            StripEntityAI(ent, "item")
        end
        for _, ent in ipairs(existing_creatures) do
            StripEntityAI(ent, "creature")
        end
        RepositionBenchEntities(mode)
        local _, _, _, total_ents = CollectBenchEntities()
        local land_tiles = CountPlayableTiles()
        print(string.format(
            "[RenderBench] Ready (reloaded & reset): buildings=%d, items=%d, creatures=%d, total_ents=%d, land_tiles=%d, mode=%s",
            #existing_buildings, #existing_items, #existing_creatures, total_ents, land_tiles, mode
        ))
        return
    end

    local to_remove = {}
    for _, ent in pairs(GLOBAL.Ents) do
        if ent ~= nil and ent:IsValid() then
            if ent:HasTag("render_bench_entity") or BUILDING_SET[ent.prefab] or ITEM_SET[ent.prefab] or CREATURE_SET[ent.prefab] then
                table.insert(to_remove, ent)
            end
        end
    end
    for _, ent in ipairs(to_remove) do
        if ent:IsValid() then
            ent:Remove()
        end
    end

    local b_plan = BuildBuildingPositions(mode)
    local i_plan = BuildItemPositions(mode, b_plan)
    local c_plan = BuildCreaturePositions(mode)

    local spawned_buildings = 0
    for _, slot in ipairs(b_plan) do
        local ok, ent = GLOBAL.pcall(GLOBAL.SpawnPrefab, slot.prefab)
        if ok and ent ~= nil then
            ent.Transform:SetPosition(slot.x, 0, slot.z)
            StripEntityAI(ent, "building")
            spawned_buildings = spawned_buildings + 1
        else
            print("[RenderBench] Failed to spawn building: " .. tostring(slot.prefab))
        end
    end

    local spawned_items = 0
    for _, slot in ipairs(i_plan) do
        local ok, ent = GLOBAL.pcall(GLOBAL.SpawnPrefab, slot.prefab)
        if ok and ent ~= nil then
            ent.Transform:SetPosition(slot.x, 0, slot.z)
            StripEntityAI(ent, "item")
            spawned_items = spawned_items + 1
        else
            print("[RenderBench] Failed to spawn item: " .. tostring(slot.prefab))
        end
    end

    local spawned_creatures = 0
    for _, slot in ipairs(c_plan) do
        local ok, ent = GLOBAL.pcall(GLOBAL.SpawnPrefab, slot.prefab)
        if ok and ent ~= nil then
            ent.Transform:SetPosition(slot.x, 0, slot.z)
            StripEntityAI(ent, "creature")
            spawned_creatures = spawned_creatures + 1
        else
            print("[RenderBench] Failed to spawn creature: " .. tostring(slot.prefab))
        end
    end

    local _, _, _, total_ents = CollectBenchEntities()
    local land_tiles = CountPlayableTiles()
    print(string.format(
        "[RenderBench] Ready: buildings=%d, items=%d, creatures=%d, total_ents=%d, land_tiles=%d, mode=%s",
        spawned_buildings, spawned_items, spawned_creatures, total_ents, land_tiles, mode
    ))
end

AddPrefabPostInit("forest_network", function(inst)
    if GLOBAL.TheWorld == nil or not GLOBAL.TheWorld.ismastersim then
        return
    end

    inst:DoTaskInTime(0, function()
        GLOBAL.TheWorld:PushEvent("ms_setseason", "autumn")
        GLOBAL.TheWorld:PushEvent("ms_setseasonlength", { season = "autumn", length = 20 })
        GLOBAL.TheWorld:PushEvent("ms_setseasonlength", { season = "winter", length = 0 })
        GLOBAL.TheWorld:PushEvent("ms_setseasonlength", { season = "spring", length = 0 })
        GLOBAL.TheWorld:PushEvent("ms_setseasonlength", { season = "summer", length = 0 })
        GLOBAL.TheWorld:PushEvent("ms_setclocksegs", { day = 16, dusk = 0, night = 0 })
        GLOBAL.TheWorld:PushEvent("ms_setphase", "day")
        GLOBAL.TheWorld:PushEvent("ms_setprecipitationmode", "never")
        GLOBAL.TheWorld:PushEvent("ms_setlightningmode", "never")
        GLOBAL.TheWorld:PushEvent("ms_forceprecipitation", false)

        if inst.components.clock ~= nil then
            inst.components.clock.OnUpdate = function() end
            inst.components.clock.LongUpdate = function() end
        end
        if inst.components.seasons ~= nil then
            inst.components.seasons.OnUpdate = function() end
            inst.components.seasons.LongUpdate = function() end
        end
        if inst.components.weather ~= nil then
            inst.components.weather.OnUpdate = function() end
            inst.components.weather.LongUpdate = function() end
        end
        if inst.components.worldtemperature ~= nil then
            inst.components.worldtemperature.OnUpdate = function() end
            inst.components.worldtemperature.LongUpdate = function() end
        end
    end)
end)

AddPrefabPostInit("forest", function(inst)
    if not GLOBAL.TheNet:IsDedicated() then
        if inst.Map ~= nil then
            inst.Map:DoOceanRender(false)
            inst.Map:AlwaysDrawWaves(false)
        end
        for _, comp_name in ipairs({ "hallucinations", "wavemanager", "moonstormlightningmanager" }) do
            NeutralizeComponent(inst, inst.components[comp_name])
        end

        local hint_shown = false
        inst:ListenForEvent("playeractivated", function()
            if hint_shown then
                return
            end
            hint_shown = true
            inst:DoTaskInTime(1, function()
                if GLOBAL.ThePlayer ~= nil then
                    print("[RenderBench] Ready: press F8 to start benchmark, F9 to stop immediately.")
                    if GLOBAL.TheNet ~= nil and GLOBAL.TheNet.Announce ~= nil then
                        GLOBAL.pcall(function()
                            GLOBAL.TheNet:Announce("[RenderBench] 测试场景已就绪：按 F8 启动采样，按 F9 立即终止。")
                        end)
                    end
                end
            end)
        end)
    end

    if not inst.ismastersim then
        return
    end

    if inst.components.birdspawner ~= nil and inst.components.birdspawner.SetSpawnTimes ~= nil then
        GLOBAL.pcall(function()
            inst.components.birdspawner:SetSpawnTimes({ min = 1e9, max = 1e9 })
        end)
    end
    if inst.components.butterflyspawner ~= nil and inst.components.butterflyspawner.SetSpawnTimes ~= nil then
        GLOBAL.pcall(function()
            inst.components.butterflyspawner:SetSpawnTimes({ min = 1e9, max = 1e9 })
        end)
    end

    if inst.components.forestresourcespawner ~= nil then
        inst:PushEvent("ms_enableresourcerenewal", false)
        inst:DoTaskInTime(0, function(w)
            w:PushEvent("ms_enableresourcerenewal", false)
        end)
    end

    for _, comp_name in ipairs(DISABLED_WORLD_COMPONENTS) do
        local comp = inst.components[comp_name]
        if comp ~= nil then
            NeutralizeComponent(inst, comp)
            if comp.Stop ~= nil then
                GLOBAL.pcall(function() comp:Stop() end)
            end
            if comp.Pause ~= nil then
                GLOBAL.pcall(function() comp:Pause() end)
            end
        end
    end

    inst:DoTaskInTime(0.1, SpawnOrReattachBench)
end)

-- Disable physics collisions on all benchmark prefabs (both client and server)
local function DisableBenchPhysics(inst)
    if inst.Physics ~= nil then
        inst.Physics:Stop()
        inst.Physics:ClearCollisionMask()
        inst.Physics:SetActive(false)
    end
    inst:DoTaskInTime(0, function(ent)
        if ent:IsValid() and ent.Physics ~= nil then
            ent.Physics:Stop()
            ent.Physics:ClearCollisionMask()
            ent.Physics:SetActive(false)
        end
    end)
end

for _, prefab in ipairs(BUILDING_PREFABS) do
    AddPrefabPostInit(prefab, DisableBenchPhysics)
end
for _, prefab in ipairs(CREATURE_PREFABS) do
    AddPrefabPostInit(prefab, DisableBenchPhysics)
end

-- Zero entity collision for controlled player (client & server) + godmode stats
local function ApplyPlayerNoCollision(player)
    if player == nil or not player:IsValid() then
        return
    end
    if player.Physics ~= nil then
        player.Physics:ClearCollisionMask()
        player.Physics:CollidesWith(GLOBAL.COLLISION.WORLD)
    end
    if GLOBAL.TheWorld ~= nil and GLOBAL.TheWorld.ismastersim then
        if player.components.health ~= nil then
            player.components.health:SetInvincible(true)
        end
        if player.components.hunger ~= nil then
            player.components.hunger:Pause(true)
        end
        if player.components.sanity ~= nil then
            player.components.sanity.dapperness = 0
            player.components.sanity:SetPercent(1)
            player.components.sanity.DoDelta = function() end
        end
    end
end

AddPlayerPostInit(function(player)
    ApplyPlayerNoCollision(player)
    player:DoTaskInTime(0, ApplyPlayerNoCollision)
    player:ListenForEvent("ms_respawnedfromghost", ApplyPlayerNoCollision)
    player:ListenForEvent("makeplayerghost", ApplyPlayerNoCollision)
end)

-- Console inspection & live benchmark commands
GLOBAL.c_bench_stats = function()
    local buildings, items, creatures, total_ents = CollectBenchEntities()
    local b_counts = {}
    local i_counts = {}
    local c_counts = {}
    local other_counts = {}
    local layer_counts = {}
    local sort_counts = {}
    local banks = {}
    local builds = {}

    local function inspect_ent(ent, bucket)
        bucket[ent.prefab] = (bucket[ent.prefab] or 0) + 1
        if ent.AnimState ~= nil then
            local layer = tostring(ent.AnimState:GetLayer())
            layer_counts[layer] = (layer_counts[layer] or 0) + 1
            local sort_order = tostring(ent.AnimState:GetSortOrder())
            sort_counts[sort_order] = (sort_counts[sort_order] or 0) + 1
            local ok_bank, bank = GLOBAL.pcall(function() return ent.AnimState:GetCurrentBankName() end)
            if ok_bank and bank ~= nil then
                banks[bank] = true
            end
            local ok_build, build = GLOBAL.pcall(function() return ent.AnimState:GetBuild() end)
            if ok_build and build ~= nil then
                builds[build] = true
            end
        end
    end

    for _, ent in ipairs(buildings) do inspect_ent(ent, b_counts) end
    for _, ent in ipairs(items) do inspect_ent(ent, i_counts) end
    for _, ent in ipairs(creatures) do inspect_ent(ent, c_counts) end

    for _, ent in pairs(GLOBAL.Ents) do
        if ent ~= nil and ent:IsValid() and not BUILDING_SET[ent.prefab] and not ITEM_SET[ent.prefab] and not CREATURE_SET[ent.prefab] then
            local key = ent.prefab or ent.name or "<unnamed>"
            other_counts[key] = (other_counts[key] or 0) + 1
        end
    end
    local other_list = {}
    for k, v in pairs(other_counts) do
        table.insert(other_list, { name = k, count = v })
    end
    table.sort(other_list, function(a, b) return a.count > b.count end)

    local unique_banks = 0
    for _ in pairs(banks) do unique_banks = unique_banks + 1 end
    local unique_builds = 0
    for _ in pairs(builds) do unique_builds = unique_builds + 1 end

    local fps = GLOBAL.TheSim and GLOBAL.TheSim:GetFPS() or -1
    local w, h = 0, 0
    if GLOBAL.TheWorld and GLOBAL.TheWorld.Map then
        w, h = GLOBAL.TheWorld.Map:GetSize()
    end
    local phase = GLOBAL.TheWorld and GLOBAL.TheWorld.state and GLOBAL.TheWorld.state.phase or "unknown"
    local season = GLOBAL.TheWorld and GLOBAL.TheWorld.state and GLOBAL.TheWorld.state.season or "unknown"

    print("=== [RenderBench Stats] ===")
    print(string.format("FPS: %.2f | Total Ents: %d | Buildings: %d | Items: %d | Creatures: %d | Non-Bench Ents: %d",
        fps, total_ents, #buildings, #items, #creatures, total_ents - #buildings - #items - #creatures))
    print(string.format("Map Grid: %dx%d | Playable Tiles: %d | Phase: %s | Season: %s", w, h, CountPlayableTiles(), tostring(phase), tostring(season)))
    print(string.format("Unique Anim Banks: %d | Unique Anim Builds: %d", unique_banks, unique_builds))

    print("Anim Layers:")
    for k, v in pairs(layer_counts) do
        print("  layer " .. k .. ": " .. v)
    end
    print("Sort Orders:")
    for k, v in pairs(sort_counts) do
        print("  sort " .. k .. ": " .. v)
    end
    print("Buildings breakdown:")
    for _, name in ipairs(BUILDING_PREFABS) do
        print(string.format("  %-15s : %d", name, b_counts[name] or 0))
    end
    print("Creatures breakdown:")
    for _, name in ipairs(CREATURE_PREFABS) do
        print(string.format("  %-15s : %d", name, c_counts[name] or 0))
    end
    print("Top non-bench entities:")
    for i = 1, math.min(8, #other_list) do
        print(string.format("  %-24s : %d", other_list[i].name, other_list[i].count))
    end
end

GLOBAL.c_bench_layout = function(mode)
    if mode ~= "interleaved" and mode ~= "grouped" and mode ~= "spread" then
        print("[RenderBench] Usage: c_bench_layout('interleaved' | 'grouped' | 'spread')")
        return
    end
    if GLOBAL.TheWorld == nil or not GLOBAL.TheWorld.ismastersim then
        print("[RenderBench] Must be run on host/server.")
        return
    end

    local b_count, c_count = RepositionBenchEntities(mode)
    print(string.format("[RenderBench] Repositioned %d buildings and %d creatures to layout '%s'", b_count, c_count, mode))
end

GLOBAL.c_bench_reset = function()
    if GLOBAL.TheWorld == nil or not GLOBAL.TheWorld.ismastersim then
        print("[RenderBench] Must be run on host/server.")
        return
    end
    local mode = GetModConfigData("layout_mode") or "interleaved"
    local b_count, c_count = RepositionBenchEntities(mode)
    print(string.format("[RenderBench] Reset %d buildings and %d creatures to layout '%s'", b_count, c_count, mode))
end

GLOBAL.c_bench_ghost = function()
    if GLOBAL.TheWorld == nil or not GLOBAL.TheWorld.ismastersim then
        print("[RenderBench] Must be run on host/server.")
        return
    end
    local player = GLOBAL.ConsoleCommandPlayer ~= nil and GLOBAL.ConsoleCommandPlayer() or GLOBAL.ThePlayer
    if player == nil or not player:IsValid() then
        print("[RenderBench] No player found.")
        return
    end
    if player:HasTag("playerghost") then
        player:PushEvent("respawnfromghost")
        print("[RenderBench] Player respawned from ghost (0-collision kept).")
    else
        if player.components.health ~= nil then
            player.components.health:SetInvincible(false)
        end
        player:PushEvent("death")
        player:DoTaskInTime(0.1, ApplyPlayerNoCollision)
        print("[RenderBench] Player switched to ghost state (0-collision kept).")
    end
end

GLOBAL.c_bench_fastanim = function(enabled)
    if GLOBAL.TheSim == nil or GLOBAL.TheSim.SetFastAnimsEnabled == nil then
        print("[RenderBench] SetFastAnimsEnabled unavailable")
        return
    end
    local ok, err = GLOBAL.pcall(function()
        GLOBAL.TheSim:SetFastAnimsEnabled(enabled ~= false)
    end)
    if ok then
        print("[RenderBench] SetFastAnimsEnabled(" .. tostring(enabled ~= false) .. ") applied")
    else
        print("[RenderBench] SetFastAnimsEnabled failed: " .. tostring(err))
    end
end

GLOBAL.c_bench_perf = function()
    if GLOBAL.TheSim ~= nil and GLOBAL.TheSim.TogglePerfGraph ~= nil then
        GLOBAL.TheSim:TogglePerfGraph()
    end
end

GLOBAL.c_bench_profile = function()
    if GLOBAL.TheSim ~= nil and GLOBAL.TheSim.ToggleFrameProfiler ~= nil then
        GLOBAL.TheSim:ToggleFrameProfiler()
    end
end

-- Automated 9-Scenario Rendering & Batching Benchmark Collector
local BenchRunner = {
    active = false,
    phase = "warmup",
    phase_elapsed = 0,
    samples_ms = {},
    sim_fps_sum = 0,
    scenario_idx = 0,
    results = {},
    saved_creatures = {},
    orig_maxdist = nil,
    orig_distance = nil,
    orig_pos = nil,
    profiler_on = false,
}

local function BenchAnnounce(msg)
    print(msg)
    if GLOBAL.TheNet ~= nil and GLOBAL.TheNet.Announce ~= nil then
        GLOBAL.pcall(function()
            GLOBAL.TheNet:Announce(msg)
        end)
    end
end

local function BenchSetFastAnims(enabled)
    if GLOBAL.TheSim ~= nil and GLOBAL.TheSim.SetFastAnimsEnabled ~= nil then
        GLOBAL.pcall(function()
            GLOBAL.TheSim:SetFastAnimsEnabled(enabled ~= false)
        end)
    end
end

local function BenchSetCamera(px, pz, dist, heading)
    local player = GLOBAL.ThePlayer
    if player ~= nil and player:IsValid() and player.Transform ~= nil then
        player.Transform:SetPosition(px, 0, pz)
    end
    local cam = GLOBAL.TheCamera
    if cam ~= nil then
        cam.maxdist = math.max(BenchRunner.orig_maxdist or 50, 120)
        cam:SetControllable(false)
        cam:SetHeadingTarget(heading or 45)
        cam:SetDistance(dist)
        cam:Snap()
    end
end

local function BenchCaptureOriginals()
    if #BenchRunner.saved_creatures == 0 then
        local _, _, creatures = CollectBenchEntities()
        for _, ent in ipairs(creatures) do
            local bank = CREATURE_BANK[ent.prefab] or ent.prefab
            local build = ent.prefab
            if ent.AnimState ~= nil then
                local ok_bank, b = GLOBAL.pcall(function() return ent.AnimState:GetCurrentBankName() end)
                if ok_bank and b ~= nil and b ~= "" and b ~= "FROMNUM" then
                    bank = b
                end
                local ok_build, bd = GLOBAL.pcall(function() return ent.AnimState:GetBuild() end)
                if ok_build and bd ~= nil and bd ~= "" then
                    build = bd
                end
            end
            local safe_anim = PlaySafeIdleAnim(ent, CREATURE_IDLE_ANIM[ent.prefab])
            table.insert(BenchRunner.saved_creatures, {
                ent = ent,
                bank = bank,
                build = build,
                anim = safe_anim,
                facing = CREATURE_FACING[ent.prefab] or 4,
                rot = (ent.Transform ~= nil) and ent.Transform:GetRotation() or 0,
            })
        end
    end

    local cam = GLOBAL.TheCamera
    if cam ~= nil then
        if BenchRunner.orig_maxdist == nil then
            BenchRunner.orig_maxdist = cam.maxdist or 50
        end
        BenchRunner.orig_distance = cam:GetDistance() or 30
    end

    local player = GLOBAL.ThePlayer
    if player ~= nil and player:IsValid() then
        local x, y, z = player.Transform:GetWorldPosition()
        BenchRunner.orig_pos = { x = x, y = y, z = z }
    end
end

local function BenchRestoreCreatures()
    for _, item in ipairs(BenchRunner.saved_creatures) do
        local ent = item.ent
        if ent ~= nil and ent:IsValid() then
            ent:Show()
            if ent.Transform ~= nil then
                ApplyFacing(ent, item.facing)
                if item.rot ~= nil then
                    ent.Transform:SetRotation(item.rot)
                end
            end
            if ent.AnimState ~= nil then
                ent.AnimState:Resume()
                if item.bank ~= nil then
                    ent.AnimState:SetBank(item.bank)
                end
                if item.build ~= nil then
                    ent.AnimState:SetBuild(item.build)
                end
                PlaySafeIdleAnim(ent, item.anim)
            end
        end
    end
end

local function BenchRestoreAll()
    if BenchRunner.profiler_on then
        if GLOBAL.TheSim ~= nil and GLOBAL.TheSim.ToggleFrameProfiler ~= nil then
            GLOBAL.pcall(function()
                GLOBAL.TheSim:ToggleFrameProfiler()
            end)
        end
        BenchRunner.profiler_on = false
    end

    BenchRestoreCreatures()
    BenchSetFastAnims(true)

    if GLOBAL.TheWorld ~= nil and GLOBAL.TheWorld.ismastersim then
        RepositionBenchEntities(GetModConfigData("layout_mode") or "interleaved")
    end

    local player = GLOBAL.ThePlayer
    if player ~= nil and player:IsValid() and player.Transform ~= nil then
        local pos = BenchRunner.orig_pos or { x = 0, y = 0, z = 0 }
        player.Transform:SetPosition(pos.x, pos.y, pos.z)
    end

    local cam = GLOBAL.TheCamera
    if cam ~= nil then
        cam:SetControllable(true)
        cam:SetDefault()
        if BenchRunner.orig_maxdist ~= nil then
            cam.maxdist = BenchRunner.orig_maxdist
        end
        if BenchRunner.orig_distance ~= nil then
            cam:SetDistance(BenchRunner.orig_distance)
        end
        cam:Snap()
    end
end

local function BenchCountEnts()
    local count = 0
    for _, ent in pairs(GLOBAL.Ents) do
        if ent ~= nil and ent:IsValid() then
            count = count + 1
        end
    end
    return count
end

local function BenchPercentile(sorted, p)
    local n = #sorted
    if n == 0 then
        return 0
    end
    local idx = math.ceil(p * n)
    if idx < 1 then idx = 1 end
    if idx > n then idx = n end
    return sorted[idx]
end

local function BenchSafeReposition(mode)
    if GLOBAL.TheWorld ~= nil and GLOBAL.TheWorld.ismastersim then
        RepositionBenchEntities(mode)
    end
end

local function BenchSetupMegabaseInterleaved()
    local templates = {}
    local seen_builds = {}
    for _, item in ipairs(BenchRunner.saved_creatures) do
        local bd = item.build or (item.ent ~= nil and item.ent.prefab) or nil
        if bd ~= nil and not seen_builds[bd] then
            seen_builds[bd] = true
            table.insert(templates, {
                bank = item.bank,
                build = bd,
                anim = item.anim,
                facing = item.facing or 4,
            })
            if #templates >= 59 then
                break
            end
        end
    end

    local primes = { 59, 53, 47, 43, 41, 37, 31, 29, 23, 19, 17, 13, 11, 7, 5, 3, 2, 1 }
    local M = #templates
    for _, p in ipairs(primes) do
        if p <= #templates then
            M = p
            break
        end
    end
    if M == 0 then
        return
    end
    local step = (M == 17) and 19 or 17

    local valid_creatures = {}
    for _, item in ipairs(BenchRunner.saved_creatures) do
        if item.ent ~= nil and item.ent:IsValid() then
            table.insert(valid_creatures, item)
        end
    end

    local buildings = CollectBenchEntities()
    local b_by_prefab = {}
    for _, b in ipairs(buildings) do
        if b ~= nil and b:IsValid() and b.Transform ~= nil and b_by_prefab[b.prefab] == nil then
            b_by_prefab[b.prefab] = b
        end
    end
    local picked_buildings = {}
    for i = 1, math.min(20, #BUILDING_PREFABS) do
        local b = b_by_prefab[BUILDING_PREFABS[i]]
        if b ~= nil then
            table.insert(picked_buildings, b)
        end
    end

    local building_at_slot = {}
    for k, b in ipairs(picked_buildings) do
        building_at_slot[(k - 1) * 48] = b
    end

    local cols = 40
    local rows = 25
    local spacing_x = 2.0
    local spacing_z = 2.0
    local origin_x = -39.0
    local origin_z = 11.0
    local total_needed = #valid_creatures + #picked_buildings
    local c_idx = 1

    for slot0 = 0, math.min(cols * rows - 1, total_needed + #picked_buildings) do
        local col = slot0 % cols
        local row = math.floor(slot0 / cols)
        local x = origin_x + col * spacing_x
        local z = origin_z + row * spacing_z

        local b = building_at_slot[slot0]
        if b ~= nil then
            b.Transform:SetPosition(x, 0, z)
        elseif c_idx <= #valid_creatures then
            local item = valid_creatures[c_idx]
            c_idx = c_idx + 1
            local ent = item.ent
            local tpl = templates[((row * step + col) % M) + 1]
            ent:Show()
            if ent.Transform ~= nil then
                ApplyFacing(ent, tpl.facing)
                if item.rot ~= nil then
                    ent.Transform:SetRotation(item.rot)
                end
                ent.Transform:SetPosition(x, 0, z)
            end
            if ent.AnimState ~= nil then
                ent.AnimState:Resume()
                if tpl.bank ~= nil then
                    ent.AnimState:SetBank(tpl.bank)
                end
                if tpl.build ~= nil then
                    ent.AnimState:SetBuild(tpl.build)
                end
                PlaySafeIdleAnim(ent, tpl.anim)
            end
        end
    end
end

local BENCH_SCENARIOS = {
    {
        name = "S0_empty_turf",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchRestoreCreatures()
            BenchSetFastAnims(true)
            BenchSetCamera(0, -85, 65, 45)
        end,
    },
    {
        name = "S1_buildings_100",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchSafeReposition("interleaved")
            BenchSetFastAnims(true)
            BenchSetCamera(0, -34, 58, 45)
        end,
    },
    {
        name = "S2_creatures_interleaved",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchRestoreCreatures()
            BenchSafeReposition("interleaved")
            BenchSetFastAnims(true)
            BenchSetCamera(0, 35, 65, 45)
        end,
    },
    {
        name = "S3_creatures_grouped",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchRestoreCreatures()
            BenchSafeReposition("grouped")
            BenchSetFastAnims(true)
            BenchSetCamera(0, 35, 65, 45)
        end,
    },
    {
        name = "S4_creatures_single_atlas",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchSetFastAnims(true)
            BenchSetCamera(0, 35, 65, 45)
            for _, item in ipairs(BenchRunner.saved_creatures) do
                local ent = item.ent
                if ent ~= nil and ent:IsValid() and ent.AnimState ~= nil then
                    ent:Show()
                    if ent.Transform ~= nil then
                        ent.Transform:SetFourFaced()
                        if item.rot ~= nil then
                            ent.Transform:SetRotation(item.rot)
                        end
                    end
                    ent.AnimState:Resume()
                    ent.AnimState:SetBank("pigman")
                    ent.AnimState:SetBuild("pig_build")
                    ent.AnimState:Hide("hat")
                    ent.AnimState:Hide("ARM_carry")
                    ent.AnimState:Hide("ARM_carry_up")
                    ent.AnimState:PlayAnimation("idle_loop", true)
                end
            end
        end,
    },
    {
        name = "S4_EX",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchSetFastAnims(true)
            BenchSetCamera(0, 35, 65, 45)
            local anims = { "idle_loop", "walk_loop", "run_loop", "atk" }
            local rots = { 45, 135, 225, 315 }
            for idx, item in ipairs(BenchRunner.saved_creatures) do
                local ent = item.ent
                if ent ~= nil and ent:IsValid() and ent.AnimState ~= nil then
                    ent:Show()
                    local anim_idx = ((idx - 1) % #anims) + 1
                    local rot_idx = ((idx - 1 + math.floor((idx - 1) / #anims)) % #rots) + 1
                    if ent.Transform ~= nil then
                        ent.Transform:SetFourFaced()
                        ent.Transform:SetRotation(rots[rot_idx])
                    end
                    ent.AnimState:Resume()
                    ent.AnimState:SetBank("pigman")
                    ent.AnimState:SetBuild("pig_build")
                    ent.AnimState:Hide("hat")
                    ent.AnimState:Hide("ARM_carry")
                    ent.AnimState:Hide("ARM_carry_up")
                    ent.AnimState:PlayAnimation(anims[anim_idx], true)
                    local ok_len, anim_len = GLOBAL.pcall(function()
                        return ent.AnimState:GetCurrentAnimationLength()
                    end)
                    if ok_len and anim_len ~= nil and anim_len > 0 then
                        local phase = (((idx - 1) * 7) % 32) / 32.0
                        ent.AnimState:SetTime(phase * anim_len)
                    end
                end
            end
        end,
    },
    {
        name = "S5_creatures_anim_paused",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchSetFastAnims(true)
            BenchSetCamera(0, 35, 65, 45)
            for _, item in ipairs(BenchRunner.saved_creatures) do
                local ent = item.ent
                if ent ~= nil and ent:IsValid() and ent.AnimState ~= nil then
                    ent:Show()
                    if ent.Transform ~= nil then
                        ent.Transform:SetFourFaced()
                        if item.rot ~= nil then
                            ent.Transform:SetRotation(item.rot)
                        end
                    end
                    ent.AnimState:SetBank("pigman")
                    ent.AnimState:SetBuild("pig_build")
                    ent.AnimState:Hide("hat")
                    ent.AnimState:Hide("ARM_carry")
                    ent.AnimState:Hide("ARM_carry_up")
                    ent.AnimState:PlayAnimation("idle_loop", true)
                    ent.AnimState:Pause()
                end
            end
        end,
    },
    {
        name = "S6_creatures_hidden",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchSetCamera(0, 35, 65, 45)
            for _, item in ipairs(BenchRunner.saved_creatures) do
                local ent = item.ent
                if ent ~= nil and ent:IsValid() then
                    ent:Hide()
                end
            end
        end,
    },
    {
        name = "S7_creatures_fastanim_off",
        warmup = 1.5,
        duration = 4.0,
        setup = function()
            BenchRestoreCreatures()
            BenchSafeReposition("interleaved")
            BenchSetFastAnims(false)
            BenchSetCamera(0, 35, 65, 45)
        end,
        on_end = function()
            BenchSetFastAnims(true)
        end,
    },
    {
        name = "S8_frame_profiler",
        warmup = 1.5,
        duration = 3.0,
        setup = function()
            BenchRestoreCreatures()
            BenchSafeReposition("interleaved")
            BenchSetFastAnims(true)
            BenchSetCamera(0, 35, 65, 45)
        end,
        on_sample_start = function()
            if not BenchRunner.profiler_on and GLOBAL.TheSim ~= nil and GLOBAL.TheSim.ToggleFrameProfiler ~= nil then
                GLOBAL.pcall(function()
                    GLOBAL.TheSim:ToggleFrameProfiler()
                    BenchRunner.profiler_on = true
                end)
            end
        end,
        on_end = function()
            if BenchRunner.profiler_on and GLOBAL.TheSim ~= nil and GLOBAL.TheSim.ToggleFrameProfiler ~= nil then
                GLOBAL.pcall(function()
                    GLOBAL.TheSim:ToggleFrameProfiler()
                end)
                BenchRunner.profiler_on = false
            end
        end,
    },
    {
        name = "S9_megabase_interleaved",
        warmup = 2.0,
        duration = 4.0,
        setup = function()
            BenchSetFastAnims(true)
            BenchSetupMegabaseInterleaved()
            BenchSetCamera(0, 35, 65, 45)
        end,
        on_end = function()
            BenchRestoreCreatures()
            BenchSafeReposition("interleaved")
        end,
    },
}

local function BenchStartScenario(idx)
    local sc = BENCH_SCENARIOS[idx]
    BenchRunner.scenario_idx = idx
    BenchRunner.phase = "warmup"
    BenchRunner.phase_elapsed = 0
    BenchRunner.samples_ms = {}
    BenchRunner.sim_fps_sum = 0

    local ok, err = GLOBAL.pcall(sc.setup)
    if not ok then
        print("[RenderBench] Scenario setup error (" .. sc.name .. "): " .. tostring(err))
    end

    BenchAnnounce(string.format("[RenderBench] [%d/%d] %s (热身 %.1fs -> 采样 %.1fs)",
        idx, #BENCH_SCENARIOS, sc.name, sc.warmup, sc.duration))
end

local function BenchEmitReport()
    local results = BenchRunner.results
    local by_name = {}
    for _, r in ipairs(results) do
        by_name[r.name] = r
    end

    local w, h = 0, 0
    if GLOBAL.TheWorld ~= nil and GLOBAL.TheWorld.Map ~= nil then
        w, h = GLOBAL.TheWorld.Map:GetSize()
    end
    local buildings, items, creatures, total_ents = CollectBenchEntities()

    local lines = {}
    local timestamp = (GLOBAL.os ~= nil and GLOBAL.os.date ~= nil) and GLOBAL.os.date("%Y-%m-%d %H:%M:%S") or tostring(GLOBAL.GetTimeReal())
    table.insert(lines, "[BENCH_REPORT_BEGIN]")
    table.insert(lines, string.format(
        "Platform: %s | Map: %dx%d (Playable=%d) | Buildings=%d | Items=%d | Creatures=%d | TotalEnts=%d | Time=%s",
        tostring(GLOBAL.PLATFORM), w, h, CountPlayableTiles(), #buildings, #items, #creatures, total_ents, timestamp
    ))
    table.insert(lines, "| Scenario | Avg FPS | Sim FPS | Avg ms | P50 ms | P95 ms | P99 ms | Max ms | Lua MB | Ents |")
    table.insert(lines, "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")

    for _, r in ipairs(results) do
        table.insert(lines, string.format(
            "| %s | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %d |",
            r.name, r.avg_fps, r.sim_fps, r.avg_ms, r.p50_ms, r.p95_ms, r.p99_ms, r.max_ms, r.lua_mem_mb, r.total_ents
        ))
    end

    local function fmt_delta(label, a_name, b_name)
        local a, b = by_name[a_name], by_name[b_name]
        if a ~= nil and b ~= nil and a.avg_ms > 0 and a.avg_fps > 0 then
            local fps_pct = ((b.avg_fps - a.avg_fps) / a.avg_fps) * 100
            local ms_diff = b.avg_ms - a.avg_ms
            table.insert(lines, string.format(
                "Delta %-28s : %s (%.2f FPS / %.2f ms) -> %s (%.2f FPS / %.2f ms) | FPS %+.1f%% | FrameTime %+.2f ms",
                label, a_name, a.avg_fps, a.avg_ms, b_name, b.avg_fps, b.avg_ms, fps_pct, ms_diff
            ))
        end
    end

    fmt_delta("S2->S3 grouped", "S2_creatures_interleaved", "S3_creatures_grouped")
    fmt_delta("S2->S4 single_atlas", "S2_creatures_interleaved", "S4_creatures_single_atlas")
    fmt_delta("S4->S4_EX anim_4way", "S4_creatures_single_atlas", "S4_EX")
    fmt_delta("S4->S5 anim_paused", "S4_creatures_single_atlas", "S5_creatures_anim_paused")
    fmt_delta("S5->S6 hidden (render)", "S5_creatures_anim_paused", "S6_creatures_hidden")
    fmt_delta("S2->S7 fastanim_off", "S2_creatures_interleaved", "S7_creatures_fastanim_off")
    fmt_delta("S2->S9 megabase_79tex", "S2_creatures_interleaved", "S9_megabase_interleaved")

    -- Print short lines individually to avoid DST console BitmapFontRenderer MAX_NUM_CHARS assertion
    for _, line in ipairs(lines) do
        print(line)
    end
    print("[BENCH_REPORT_END]")

    if GLOBAL.json ~= nil and GLOBAL.json.encode ~= nil then
        local ok_json, encoded = GLOBAL.pcall(function()
            return GLOBAL.json.encode({
                platform = GLOBAL.PLATFORM,
                map_width = w,
                map_height = h,
                playable_tiles = CountPlayableTiles(),
                buildings = #buildings,
                items = #items,
                creatures = #creatures,
                total_ents = total_ents,
                scenarios = results,
            })
        end)
        if ok_json and encoded ~= nil then
            table.insert(lines, "[BENCH_JSON] " .. encoded)
        end
    end

    table.insert(lines, "[BENCH_REPORT_END]")

    local report = table.concat(lines, "\n")

    if GLOBAL.TheSim ~= nil and GLOBAL.TheSim.SetPersistentString ~= nil then
        GLOBAL.pcall(function()
            GLOBAL.TheSim:SetPersistentString("render_bench_report.txt", report, false, function() end)
        end)
    end
end

local function BenchFinish()
    BenchRunner.active = false
    if GLOBAL.TheWorld ~= nil and GLOBAL.TheWorld:IsValid() then
        GLOBAL.TheWorld:StopWallUpdatingComponent(BenchRunner)
    end
    BenchRestoreAll()
    BenchEmitReport()
    BenchAnnounce("[RenderBench] 自动采集完成！报告已写入 client_log.txt 和 client_save/render_bench_report.txt")
end

function BenchRunner:OnWallUpdate(dt)
    if not self.active then
        return
    end
    if (GLOBAL.TheNet ~= nil and GLOBAL.TheNet:IsServerPaused()) or (GLOBAL.TheSim ~= nil and GLOBAL.TheSim:IsDebugPaused()) then
        return
    end
    if dt <= 0 or dt > 1.0 then
        return
    end

    local sc = BENCH_SCENARIOS[self.scenario_idx]
    if sc == nil then
        BenchFinish()
        return
    end

    self.phase_elapsed = self.phase_elapsed + dt

    if self.phase == "warmup" then
        if self.phase_elapsed >= sc.warmup then
            self.phase = "sample"
            self.phase_elapsed = 0
            self.samples_ms = {}
            self.sim_fps_sum = 0
            if sc.on_sample_start ~= nil then
                local ok, err = GLOBAL.pcall(sc.on_sample_start)
                if not ok then
                    print("[RenderBench] on_sample_start error (" .. sc.name .. "): " .. tostring(err))
                end
            end
        end
        return
    end

    table.insert(self.samples_ms, dt * 1000.0)
    local cur_fps = (GLOBAL.TheSim ~= nil and GLOBAL.TheSim.GetFPS ~= nil) and GLOBAL.TheSim:GetFPS() or 0
    self.sim_fps_sum = self.sim_fps_sum + cur_fps

    if self.phase_elapsed >= sc.duration then
        if sc.on_end ~= nil then
            local ok, err = GLOBAL.pcall(sc.on_end)
            if not ok then
                print("[RenderBench] on_end error (" .. sc.name .. "): " .. tostring(err))
            end
        end

        local n = #self.samples_ms
        local elapsed = self.phase_elapsed
        local sorted = {}
        for i = 1, n do
            sorted[i] = self.samples_ms[i]
        end
        table.sort(sorted)

        local avg_fps = (elapsed > 0) and (n / elapsed) or 0
        local avg_ms = (n > 0) and ((elapsed * 1000.0) / n) or 0
        local sim_fps = (n > 0) and (self.sim_fps_sum / n) or 0
        local min_ms = sorted[1] or 0
        local max_ms = sorted[n] or 0
        local p50_ms = BenchPercentile(sorted, 0.50)
        local p95_ms = BenchPercentile(sorted, 0.95)
        local p99_ms = BenchPercentile(sorted, 0.99)
        local lua_mem_mb = (GLOBAL.collectgarbage ~= nil) and (GLOBAL.collectgarbage("count") / 1024.0) or 0
        local total_ents = BenchCountEnts()

        table.insert(self.results, {
            name = sc.name,
            frames = n,
            elapsed = elapsed,
            avg_fps = avg_fps,
            sim_fps = sim_fps,
            avg_ms = avg_ms,
            min_ms = min_ms,
            p50_ms = p50_ms,
            p95_ms = p95_ms,
            p99_ms = p99_ms,
            max_ms = max_ms,
            lua_mem_mb = lua_mem_mb,
            total_ents = total_ents,
        })

        print(string.format("[RenderBench] Done %s: frames=%d, avg_fps=%.2f, avg_ms=%.2f, p95=%.2f, p99=%.2f",
            sc.name, n, avg_fps, avg_ms, p95_ms, p99_ms))

        if self.scenario_idx < #BENCH_SCENARIOS then
            BenchStartScenario(self.scenario_idx + 1)
        else
            BenchFinish()
        end
    end
end

GLOBAL.c_bench_auto = function()
    if GLOBAL.TheNet ~= nil and GLOBAL.TheNet:IsDedicated() then
        print("[RenderBench] c_bench_auto() requires a client/host with rendering.")
        return
    end
    if GLOBAL.TheWorld == nil or GLOBAL.ThePlayer == nil then
        print("[RenderBench] World or player not ready yet.")
        return
    end
    if BenchRunner.active then
        print("[RenderBench] Benchmark already running. Press F9 or use c_bench_stop() to stop.")
        return
    end

    BenchCaptureOriginals()
    BenchRunner.results = {}
    BenchRunner.active = true
    GLOBAL.TheWorld:StartWallUpdatingComponent(BenchRunner)
    BenchStartScenario(1)
end

GLOBAL.c_bench_stop = function()
    if not BenchRunner.active then
        print("[RenderBench] No active benchmark running.")
        return
    end
    BenchRunner.active = false
    BenchRunner.scenario_idx = 0
    BenchRunner.phase = "warmup"
    BenchRunner.phase_elapsed = 0
    BenchRunner.samples_ms = {}
    BenchRunner.sim_fps_sum = 0
    BenchRunner.results = {}
    if GLOBAL.TheWorld ~= nil and GLOBAL.TheWorld:IsValid() then
        GLOBAL.TheWorld:StopWallUpdatingComponent(BenchRunner)
    end
    BenchRestoreAll()
    BenchAnnounce("[RenderBench] 采样已立即终止并恢复场景状态。")
end

AddSimPostInit(function()
    if GLOBAL.TheNet ~= nil and GLOBAL.TheNet:IsDedicated() then
        return
    end
    if GLOBAL.TheInput ~= nil and GLOBAL.KEY_F8 ~= nil then
        GLOBAL.TheInput:AddKeyUpHandler(GLOBAL.KEY_F8, function()
            local screen = GLOBAL.TheFrontEnd ~= nil and GLOBAL.TheFrontEnd:GetActiveScreen() or nil
            if screen ~= nil and screen.name ~= "HUD" then
                return
            end
            if GLOBAL.TheWorld == nil or GLOBAL.ThePlayer == nil then
                return
            end
            if not BenchRunner.active then
                GLOBAL.c_bench_auto()
            else
                BenchAnnounce("[RenderBench] 采样已在运行中，按 F9 可立即终止。")
            end
        end)
    end
    if GLOBAL.TheInput ~= nil and GLOBAL.KEY_F9 ~= nil then
        GLOBAL.TheInput:AddKeyDownHandler(GLOBAL.KEY_F9, function()
            if BenchRunner.active then
                GLOBAL.c_bench_stop()
            end
        end)
    end
end)
