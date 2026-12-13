while true do
    -- RED
    led.clear()
    led.set(2, 255, 0, 0)
    led.show()
    delay(3000)

    -- YELLOW
    led.clear()
    led.set(1, 255, 150, 0)
    led.show()
    delay(1000)

    -- GREEN
    led.clear()
    led.set(0, 0, 255, 0)
    led.show()
    delay(3000)

    
end