-- helpers.lua — Egg Farm Simulator SDK helper module (loaded via bundle require("helpers"))
local M = {}

-- Find the cheapest next action: buy next hero, level an owned hero +1, or buy an unlocked upgrade.
function M.cheapest(data, Big, HD, maxHeroes)
    if type(data) ~= "table" or not HD or not HD.Stats then
        return nil
    end
    local best = nil
    local ee = data.eastereggs and data.eastereggs["4"]

    local function consider(kind, id, arg, cost)
        if not cost then return end
        if not best or Big.Compare(cost, best[4]) == "<" then
            best = { kind, id, arg, cost }
        end
    end

    for id, hero in pairs(data.heroes or {}) do
        local stats = HD.Stats[id]
        if stats and type(hero) == "table" and hero.level then
            consider("Train", id, nil, HD.Cost(stats.BaseCost, hero.level, hero.level + 1, ee))
            for i, upg in pairs(stats.Upgrades or {}) do
                local req = (type(upg) == "table" and upg.requiredLevel) or math.max(10, (i - 1) * 25)
                if hero.level >= req and not (hero.upgrades and hero.upgrades[tostring(i)]) then
                    consider("Upgrade", id, i, HD.UpgradeCost(stats.BaseCost, i))
                end
            end
        end
    end

    local limit = tonumber(maxHeroes) or 54
    for n = 1, limit do
        local id = tostring(n)
        if not (data.heroes and data.heroes[id]) then
            local stats = HD.Stats[id]
            if stats then
                consider("Train", id, nil, HD.Cost(stats.BaseCost, 0, 1, ee))
            end
            break
        end
    end

    return best
end

-- Count owned heroes and sum their levels for Dashboard telemetry.
function M.hero_summary(data)
    local count = 0
    local totalLevel = 0
    local totalUpgrades = 0
    if type(data) == "table" and type(data.heroes) == "table" then
        for _, h in pairs(data.heroes) do
            if type(h) == "table" then
                count += 1
                totalLevel += (tonumber(h.level) or 0)
                if type(h.upgrades) == "table" then
                    for _ in pairs(h.upgrades) do
                        totalUpgrades += 1
                    end
                end
            end
        end
    end
    return count, totalLevel, totalUpgrades
end

-- Format Egg Farm Simulator's BigNum (or number) into a readable string and optional finite number.
function M.format_bignum(val, Big)
    if val == nil then
        return "0", 0
    end
    if type(val) == "number" then
        return string.format("%.0f", val), val
    end
    if type(val) == "string" then
        return val, tonumber(val)
    end
    if type(val) == "table" then
        if Big then
            for _, fnName in ipairs({ "Short", "Format", "ToString", "Convert", "Abbreviate" }) do
                if type(Big[fnName]) == "function" then
                    local ok, s = pcall(Big[fnName], val)
                    if ok and type(s) == "string" and #s > 0 then
                        local num = nil
                        if type(val[1]) == "number" and type(val[2]) == "number" and val[2] < 300 then
                            num = val[1] * (10 ^ val[2])
                        end
                        return s, num
                    end
                end
            end
        end
        local mant = tonumber(val[1] or val.m or val.mantissa)
        local exp = tonumber(val[2] or val.e or val.exponent)
        if mant and exp then
            local num = (exp < 300) and (mant * (10 ^ exp)) or nil
            if exp < 6 and num then
                return string.format("%.0f", num), num
            end
            return string.format("%.2fe%d", mant, exp), num
        end
    end
    return tostring(val), nil
end

return M
