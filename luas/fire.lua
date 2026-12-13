
-- Fireworks Animation
-- Random colored bursts with fading particles

local n = led.count()
local MAX_PARTICLES = 12

local particles = {}

math.randomseed(millis())

-- Create a new firework
local function launch()
    local center = math.random(0, n - 1)
    local hue = math.random(0, 359)

    for i = 1, MAX_PARTICLES do
        local direction = (i % 2 == 0) and 1 or -1

        particles[#particles + 1] = {
            pos = center,
            velocity = direction * math.random(1, 3) / 10,
            brightness = math.random(60, 100),
            hue = hue,
            life = math.random(15, 30)
        }
    end
end

while true do

    -- Occasionally launch a firework
    if math.random(1, 8) == 1 then
        launch()
    end

    led.clear()

    -- Update particles
    for i = #particles, 1, -1 do
        local p = particles[i]

        p.pos = p.pos + p.velocity
        p.life = p.life - 1
        p.brightness = p.brightness - 3

        local pos = math.floor(p.pos)

        if pos >= 0 and pos < n and p.brightness > 0 then
            local r, g, b = led.hsv(
                p.hue,
                255,
                math.floor(p.brightness)
            )

            led.set(pos, r, g, b)
        end

        if p.life <= 0 or p.brightness <= 0
           or p.pos < -1 or p.pos >= n then
            table.remove(particles, i)
        end
    end

    led.show()
    delay(30)
end
