-- main.lua — Egg Farm Simulator SDK Bundle (Place 1828509885)
-- Runs in lightweight headless SDK Mode: non-retained instances are pruned and
-- game LocalScripts are skipped. Pauses automatically whenever Turing check is visible.

local helpers = require("helpers")

local Players = api.service("Players")
local RS = api.service("ReplicatedStorage")
local Workspace = api.service("Workspace")
local LP = api.local_player() or Players.LocalPlayer

api.set_phase("init")
api.set_status("Loading game modules")
print("[egg-sdk] boot session=" .. tostring(api.session()) .. " place=" .. tostring(api.place_id()))

-- Settings from sdk.json (defaults)
local AUTO_HIT = api.setting("auto_hit")
if AUTO_HIT == nil then AUTO_HIT = true end
local AUTO_UPGRADE = api.setting("auto_upgrade")
if AUTO_UPGRADE == nil then AUTO_UPGRADE = true end
local MAX_HEROES = tonumber(api.setting("max_heroes")) or 54
local BUY_INTERVAL = tonumber(api.setting("buy_interval")) or 0.35
local HIT_KEY = tostring(api.setting("hit_key") or "219629d5067eddcdce55ed7968e9b53f")
local ATTACK_DIST = tonumber(api.setting("attack_distance")) or 4
local ATTACK_OFFSET_X = tonumber(api.setting("attack_offset_x")) or 3

-- Wait for retained ReplicatedStorage containers & require DataHandler early
-- so it subscribes to Events.Data.OnClientEvent before initial sync finishes.
local M = api.wait_for_child(RS, "Modules", 15)
local E = api.wait_for_child(RS, "Events", 15)
local SettingsFolder = api.wait_for_child(RS, "Settings", 15)
if not (M and E and SettingsFolder) then
    api.set_status("Error: missing ReplicatedStorage folders")
    error("[egg-sdk] missing ReplicatedStorage Modules/Events/Settings")
end

local GetOwnedFarm = require(api.wait_for_child(M, "GetOwnedFarm", 10))
local GetWingsTier = require(api.wait_for_child(M, "GetWingsTier", 10))
local GetFarmHeroPos = require(api.wait_for_child(M, "GetFarmHeroPos", 10))
local Data = require(api.wait_for_child(M, "DataHandler", 10))
local Big = require(api.wait_for_child(M, "BigNum", 10))
local HD = require(api.wait_for_child(SettingsFolder, "HeroesData", 10))

local WeaponRemote = api.wait_for_child(E, "Weapon", 10)
local HeroesRemote = api.wait_for_child(E, "Heroes", 10)
local DataRemote = E:FindFirstChild("Data")
local TuringRemote = E:FindFirstChild("Turing")

print("[egg-sdk] modules loaded (DataHandler=" .. type(Data) .. ", BigNum=" .. type(Big) .. ", HeroesData=" .. type(HD) .. ")")

-- Live state & telemetry counters
local state = {
    hits = 0,
    buys = 0,
    upgrades = 0,
    kills = 0,
    farm_name = "",
    last_action = "starting",
    turing_paused = false,
    turing_remote_active = false,
    data_events = 0,
    synced_data = nil,
    started_at = api.now(),
}

if TuringRemote and TuringRemote:IsA("RemoteEvent") then
    TuringRemote.OnClientEvent:Connect(function(a1, a2)
        -- If server sends a Turing challenge while game scripts are disabled, pause safely.
        if a1 == false or a1 == "Pass" or a1 == "Close" or a1 == "Hide" then
            state.turing_remote_active = false
        else
            state.turing_remote_active = true
            print("[egg-sdk] Events.Turing received -> pausing (" .. tostring(a1) .. ")")
        end
    end)
end

local function merge_table(dst, src)
    for k, v in pairs(src) do
        if type(v) == "table" and type(dst[k]) == "table" and not (v[1] ~= nil and v[2] ~= nil and type(v[1]) == "number") then
            merge_table(dst[k], v)
        else
            dst[k] = v
        end
    end
end

if DataRemote then
    DataRemote.OnClientEvent:Connect(function(a1, a2, a3)
        state.data_events += 1
        if type(a1) == "table" then
            if a1.eggs ~= nil and (a1.username ~= nil or state.synced_data == nil) then
                state.synced_data = a1
            elseif state.synced_data then
                merge_table(state.synced_data, a1)
            else
                state.synced_data = a1
            end
        end
        local eStr = state.synced_data and helpers.format_bignum(state.synced_data.eggs, Big) or "nil"
        if state.data_events == 1 then
            print("[egg-sdk] synced Events.Data (eggs=" .. tostring(eStr) .. ")")
        elseif state.last_eggs_str and eStr ~= state.last_eggs_str then
            print("[egg-sdk] eggs changed: " .. tostring(state.last_eggs_str) .. " -> " .. tostring(eStr))
        end
        state.last_eggs_str = eStr
    end)
end

local function get_player_data()
    local okData, d = pcall(Data.Get, "data")
    if okData and type(d) == "table" and d.eggs ~= nil then
        return d
    end
    return state.synced_data
end

-- Resolve PlayerGui.Turing.Turing lazily (never block startup if GUI hasn't replicated yet).
local turingFrame = nil
local function is_turing_visible()
    if state.turing_remote_active then
        return true
    end
    if not turingFrame or not turingFrame.Parent then
        local pg = LP and LP:FindFirstChild("PlayerGui")
        local tg = pg and pg:FindFirstChild("Turing")
        turingFrame = tg and tg:FindFirstChild("Turing") or nil
    end
    if turingFrame then
        local ok, vis = pcall(function() return turingFrame.Visible end)
        if ok and vis == true then
            return true
        end
    end
    return false
end

local function get_root()
    local ch = api.character()
    if not ch then return nil, nil end
    local hrp = ch:FindFirstChild("HumanoidRootPart")
    local hum = ch:FindFirstChildOfClass("Humanoid")
    if hrp and hum then
        return ch, hrp
    end
    return nil, nil
end

-- Claim an empty farm by placing the character on Door and firing TouchInterest.
local function claim_farm()
    local _, hrp = get_root()
    if not hrp then return nil end
    local farms = Workspace:FindFirstChild("Farms")
    if not farms then return nil end

    for _, farm in ipairs(farms:GetChildren()) do
        local ownerVal = farm:FindFirstChild("Owner")
        local door = farm:FindFirstChild("Door")
        if ownerVal and ownerVal.Value == nil and door then
            api.set_phase("claiming")
            api.set_status("Claiming " .. farm.Name)
            api.place(door.CFrame)
            api.wait(0.15)
            api.touch(door)
            api.wait(0.15)
            api.touch_end(door)
            for _ = 1, 30 do
                local owned = GetOwnedFarm(LP)
                if owned then
                    state.farm_name = owned.Name
                    state.last_action = "claimed " .. owned.Name
                    print("[egg-sdk] claimed farm: " .. owned.Name)
                    return owned
                end
                api.wait(0.1)
            end
        end
    end
    return GetOwnedFarm(LP)
end

-- 1) Attack loop: claim farm if needed, position next to Chicken, fire Weapon remote.
api.spawn(function()
    while true do
        if is_turing_visible() then
            if not state.turing_paused then
                state.turing_paused = true
                api.set_phase("paused")
                api.set_status("Paused: Turing check")
                print("[egg-sdk] Turing check visible -> pausing farm")
            end
            api.wait(1)
            continue
        elseif state.turing_paused then
            state.turing_paused = false
            api.set_phase("farming")
            print("[egg-sdk] Turing cleared -> resuming farm")
        end

        local ch, hrp = get_root()
        if not hrp then
            api.set_status("Waiting for character")
            api.wait(0.5)
            continue
        end

        local farm = GetOwnedFarm(LP)
        if not farm then
            claim_farm()
            api.wait(0.5)
            continue
        end

        if state.farm_name ~= farm.Name then
            state.farm_name = farm.Name
        end

        local chicken = farm:FindFirstChild("Chicken")
        if not chicken then
            api.set_status("Waiting for Chicken (" .. farm.Name .. ")")
            api.wait(0.5)
            continue
        end

        api.set_phase("farming")
        if AUTO_HIT then
            -- Ensure Weapon tool is equipped (game LocalScripts are disabled in SDK mode)
            if not ch:FindFirstChild("Weapon") then
                local bp = LP and LP:FindFirstChild("Backpack")
                local wtool = bp and (bp:FindFirstChild("Weapon") or bp:FindFirstChildOfClass("Tool"))
                local hum = ch:FindFirstChildOfClass("Humanoid")
                if wtool and hum then
                    pcall(function() hum:EquipTool(wtool) end)
                    print("[egg-sdk] equipped tool: " .. wtool.Name)
                end
            end

            local cpos = chicken.Position
            local moved = (not state.last_chicken_pos) or ((cpos - state.last_chicken_pos).Magnitude > 1.0)
            if moved or (hrp.Position - cpos).Magnitude > ATTACK_DIST then
                api.place(api.look_at(cpos + Vector3.new(ATTACK_OFFSET_X, 0, 0), cpos))
                state.last_chicken_pos = cpos
            end
            local okTier, tier = pcall(GetWingsTier, ch)
            api.fire_server(WeaponRemote, "self", HIT_KEY)
            state.hits += 1
            local hpVal = chicken:FindFirstChild("Health")
            if hpVal then
                local newHp = tostring(hpVal.Value)
                if state.chicken_hp and state.chicken_hp ~= newHp then
                    if state.chicken_hp == "1,0" and newHp ~= "1,0" then
                        state.kills += 1
                    end
                    print("[egg-sdk] chicken hp: " .. state.chicken_hp .. " -> " .. newHp)
                end
                state.chicken_hp = newHp
            end
            local cooldown = 1 / (1 + (okTier and tonumber(tier) or 0))
            api.wait(cooldown)
        else
            api.wait(0.5)
        end
    end
end)

-- 2) Auto-buy / upgrade heroes loop
api.spawn(function()
    while true do
        if not AUTO_UPGRADE or is_turing_visible() then
            api.wait(1)
            continue
        end

        local farm = GetOwnedFarm(LP)
        local d = get_player_data()
        if farm and type(d) == "table" and d.eggs then
            local best = helpers.cheapest(d, Big, HD, MAX_HEROES)
            if best and Big.Compare(d.eggs, best[4]) ~= "<" then
                if best[1] == "Upgrade" then
                    api.fire_server(HeroesRemote, "Upgrade", best[2], best[3])
                    state.upgrades += 1
                    state.last_action = "upgrade #" .. tostring(best[2]) .. "." .. tostring(best[3])
                else
                    local okPos, pos = pcall(GetFarmHeroPos, farm, tonumber(best[2]))
                    if okPos and pos then
                        api.fire_server(HeroesRemote, "Train", best[2], { pos }, 1)
                        state.buys += 1
                        state.last_action = "train #" .. tostring(best[2])
                    end
                end
                api.wait(BUY_INTERVAL)
            else
                api.wait(1)
            end
        else
            api.wait(1)
        end
    end
end)

-- 3) Dashboard telemetry loop (emitted to RoFarm via @@STATUS JSON)
api.every(2, function()
    local d = get_player_data()
    local hasData = type(d) == "table"
    local eggsStr, eggsNum = "syncing", nil
    local goldStr, goldNum = "0", 0
    local diamonds = 0
    local prestige = 0
    local heroCount, heroLevels, heroUpgrades = 0, 0, 0

    if hasData then
        eggsStr, eggsNum = helpers.format_bignum(d.eggs, Big)
        goldStr, goldNum = helpers.format_bignum(d.goldeggs, Big)
        diamonds = tonumber(d.diamonds) or 0
        prestige = tonumber(d.prestige) or 0
        heroCount, heroLevels, heroUpgrades = helpers.hero_summary(d)
    end

    api.set_stat("hits", state.hits)
    api.set_stat("buys", state.buys)
    api.set_stat("upgrades", state.upgrades)
    api.set_stat("heroes", heroCount)
    api.set_stat("hero_levels", heroLevels)
    api.set_stat("eggs", eggsStr)
    if eggsNum then
        api.set_stat("eggs_num", eggsNum)
    end
    api.set_stat("gold_eggs", goldStr)
    api.set_stat("diamonds", diamonds)
    api.set_stat("prestige", prestige)
    api.set_stat("farm", state.farm_name ~= "" and state.farm_name or "none")
    api.set_stat("chicken_hp", state.chicken_hp or "-")
    api.set_stat("turing", state.turing_paused and 1 or 0)

    if state.turing_paused then
        api.set_status("Paused: Turing check")
    elseif state.farm_name ~= "" then
        api.set_status("Farming " .. state.farm_name)
    else
        api.set_status("Claiming farm")
    end

    api.set_info(string.format(
        "Eggs: %s | Heroes: %d (Lv %d) | Hits: %d | Buys: %d | Last: %s",
        eggsStr, heroCount, heroLevels, state.hits, state.buys + state.upgrades, state.last_action
    ))

    if hasData then
        local inv = {
            { id = "eggs", name = "Eggs (" .. eggsStr .. ")", count = math.max(1, math.floor(eggsNum or 1)), rarity = "Currency" },
            { id = "heroes", name = "Heroes (Lv " .. tostring(heroLevels) .. ")", count = math.max(1, heroCount), rarity = "Farm" },
        }
        if goldNum and goldNum > 0 then
            table.insert(inv, { id = "gold_eggs", name = "Gold Eggs (" .. goldStr .. ")", count = math.floor(goldNum), rarity = "Currency" })
        end
        if diamonds > 0 then
            table.insert(inv, { id = "diamonds", name = "Diamonds", count = math.floor(diamonds), rarity = "Currency" })
        end
        if heroUpgrades > 0 then
            table.insert(inv, { id = "upgrades", name = "Hero Upgrades", count = heroUpgrades, rarity = "Farm" })
        end
        api.set_inventory(inv)
    end
end)

print("[egg-sdk] initialized and running")
