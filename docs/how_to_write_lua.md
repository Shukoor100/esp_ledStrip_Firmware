# Writing Lua Scripts for the LED Strip

Scripts are plain Lua 5.4 files stored on the board (LittleFS, mounted at `/lfs`). You upload them over HTTP and run one at a time. This guide covers the API, the rules, and ready-to-use examples.

## Quick start

Save this as `red.lua`:

```lua
led.fill(50, 0, 0)   -- every LED dim red
led.show()           -- nothing appears until you call show()
```

Upload and run it:

```
python led_client.py write red.lua
python led_client.py run red.lua
```

The script runs once, finishes, and the LEDs stay red. Scripts that animate use a loop (see [Examples](#examples)).

## How scripts run

- **One script at a time.** Running a new script stops the current one first.
- **The script is a normal Lua chunk.** It starts at the top, runs to the bottom, and ends. Use `while true do ... end` for animations that never finish.
- **LED changes are buffered.** `led.set`, `led.fill` and `led.clear` only change the buffer. Call `led.show()` to send it to the strip.
- **Stopping works at any time.** `/stop`, or running another script, interrupts your script even in a tight loop. You don't need to check for it yourself.
- **Output from `print()`** goes to the serial log (`idf.py monitor`), not to the HTTP client.

## LED API

All LED indexes are **0-based**: the first LED is `0`, the last is `led.count() - 1`.

| Function | Description |
|---|---|
| `led.count()` | Returns the number of LEDs. |
| `led.set(i, r, g, b)` | Sets LED `i` in the buffer. |
| `led.fill(r, g, b)` | Sets every LED in the buffer. |
| `led.clear()` | Same as `led.fill(0, 0, 0)`. |
| `led.show()` | Sends the buffer to the strip. |
| `led.hsv(h, s, v)` | Returns `r, g, b`. `h` is 0 to 359 (wraps around), `s` and `v` are 0 to 255. |

Notes:

- Colors are clamped to 0..255. Passing 300 gives 255, passing -5 gives 0.
- An index outside `0 .. led.count()-1` raises the error `LED index out of range`.
- `led.hsv` returns three values, so use it as `local r, g, b = led.hsv(...)` or pass it directly as the last argument: `led.set(i, led.hsv(h, 255, 50))`.

## Timing

| Function | Description |
|---|---|
| `delay(ms)` | Pauses the script for `ms` milliseconds (0 to 3,600,000). |
| `millis()` | Milliseconds since boot. |

- **Always include a `delay()` in an animation loop.** It controls the frame rate and gives Wi-Fi and the web server time to run.
- **Timing resolution is one FreeRTOS tick.** With the default 100 Hz tick, delays round down to a multiple of 10 ms (so `delay(5)` is really 10 ms). Set `CONFIG_FREERTOS_HZ=1000` in menuconfig for 1 ms resolution.
- **`millis()` wraps around** because Lua integers are 32-bit on this firmware (about every 24.8 days). Always compare by subtraction: `if millis() - last >= 500 then`, never `if millis() >= deadline`.

## What's available in Lua

| Available | Not available |
|---|---|
| `base` (`print`, `pairs`, `ipairs`, `pcall`, `error`, `tostring`, `tonumber`, `select`, `type`, `load`, `dofile`, ...) | `io` |
| `coroutine` | `os` |
| `table` | `package` / `require` |
| `string` (including patterns and `string.format`) | `debug` |
| `math` | |
| `utf8` | |

To share code between scripts, put helpers in a file and load it with `dofile`:

```lua
-- helpers.lua
function wheel(pos)
  return led.hsv(pos * 360 // 256, 255, 40)
end
```

```lua
-- main.lua
dofile("/lfs/helpers.lua")
led.set(0, wheel(128))
led.show()
```

## Lua 5.4 gotchas on this firmware

- **Integers are 32-bit and floats are single precision.** Integer values beyond about ±2.1 billion overflow (they wrap), and floats have around 7 digits of precision.
- **LED functions need whole numbers.** `led.set(0, 127.0, 0, 0)` works, but `led.set(0, 127.5, 0, 0)` raises `number has no integer representation`. Use `//` (floor division) or `math.floor`:
  ```lua
  local v = 200 * brightness // 100    -- good (integer result)
  local v = math.floor(200 * 0.75)     -- good
  ```
- **Division `/` always gives a float.** Use `//` when you want an integer.
- **Arrays in Lua start at 1**, but LED indexes start at 0. Mixing them up is the most common bug.

## Limits

| Limit | Value |
|---|---|
| Script file size (upload) | 16 KB |
| File name | letters, digits, `_` `-` `.`, up to 32 characters, must end in `.lua`, must not start with `.` |
| Memory per script | 64 KB of heap (exceeding it raises `not enough memory`) |
| Scripts running at once | 1 |
| Storage for all scripts | about 960 KB |

Memory tips: avoid building large tables, and don't create new strings every frame in a hot loop. Reuse variables, and call `collectgarbage()` occasionally in very long-running scripts if memory looks tight.

## Examples

### Blink

```lua
while true do
  led.fill(40, 0, 0)
  led.show()
  delay(500)
  led.clear()
  led.show()
  delay(500)
end
```

### Rainbow

```lua
local n = led.count()
local offset = 0

while true do
  for i = 0, n - 1 do
    led.set(i, led.hsv((offset + i * 360 // n) % 360, 255, 40))
  end
  led.show()
  offset = (offset + 5) % 360
  delay(30)
end
```

### Chase

```lua
local n = led.count()
local pos = 0

while true do
  led.clear()
  led.set(pos, 255, 0, 0)
  led.set((pos - 1) % n, 60, 0, 0)    -- dim tail (Lua's % never goes negative here)
  led.show()
  pos = (pos + 1) % n
  delay(50)
end
```

### Breathing

```lua
local level, step = 0, 4

while true do
  led.fill(0, 0, level)
  led.show()
  level = level + step
  if level >= 100 or level <= 0 then step = -step end
  delay(20)
end
```

### Run once, then stop

```lua
-- Fill the strip one LED at a time, then finish.
-- The LEDs stay lit after the script ends.
led.clear()
for i = 0, led.count() - 1 do
  led.set(i, 0, 40, 0)
  led.show()
  delay(40)
end
```

### Non-blocking style timing (two things at different speeds)

```lua
local last_blink, last_scan = millis(), millis()
local on, pos = false, 0
local n = led.count()

while true do
  local now = millis()

  if now - last_blink >= 500 then
    last_blink = now
    on = not on
  end
  if now - last_scan >= 80 then
    last_scan = now
    pos = (pos + 1) % n
  end

  led.clear()
  if on then led.set(0, 60, 0, 0) end
  led.set(pos, 0, 0, 60)
  led.show()
  delay(10)
end
```

### Random sparkle

```lua
math.randomseed(millis())
local n = led.count()

while true do
  led.clear()
  for _ = 1, 3 do
    led.set(math.random(0, n - 1), math.random(0, 80), math.random(0, 80), math.random(0, 80))
  end
  led.show()
  delay(80)
end
```

## Uploading and running

With the Python client (replace the IP once, it is remembered afterwards):

```
python led_client.py --host 192.168.1.50 list
python led_client.py write rainbow.lua
python led_client.py run rainbow.lua
python led_client.py status
python led_client.py stop --clear
python led_client.py read rainbow.lua
python led_client.py delete rainbow.lua
```

With `curl.exe` on Windows:

```
curl.exe -X PUT --data-binary "@rainbow.lua" http://<ip>/files/rainbow.lua
curl.exe -X POST http://<ip>/run/rainbow.lua
curl.exe http://<ip>/status
curl.exe -X POST "http://<ip>/stop?clear=1"
```

| Endpoint | Description |
|---|---|
| `GET /files` | List scripts |
| `GET /files/<name>.lua` | Read a script |
| `PUT /files/<name>.lua` | Upload or overwrite |
| `DELETE /files/<name>.lua` | Delete |
| `POST /run/<name>.lua` | Stop the current script and run this one |
| `POST /stop` | Stop the script (`?clear=1` also turns the LEDs off) |
| `GET /status` | What is running and how the last script ended |

While a script is running, `POST /led` and `POST /led/all` return `409 Conflict`. Stop the script first.

## Errors and troubleshooting

`run` waits about 0.3 seconds, so load and syntax errors are reported straight away as `HTTP 422` with the Lua message, including the file name and line number. Errors that happen later (for example, on line 40 after a few seconds) end the script and appear in `status`.

| Symptom or message | Cause and fix |
|---|---|
| Script runs, nothing lights up | You forgot `led.show()`, or the colors are too dim. |
| `422 ... unexpected symbol near ...` | Syntax error. The message gives the line number. |
| `LED index out of range` | Index is below 0 or at or above `led.count()`. Remember it is 0-based. |
| `number has no integer representation` | You passed a fractional number (like `127.5`) to an LED function. Use `//` or `math.floor`. |
| `attempt to call a nil value (global 'os')` or similar | That library isn't available (see the table above). |
| `not enough memory` | The script exceeded 64 KB. Use smaller tables, or reuse values. |
| `stopped` in `status` | You (or a new `run`) stopped it. This is normal. |
| `409` from `/led` | A script is running. Call `/stop` first. |
| `500 script did not stop in time` | The script is catching the stop signal with `pcall` in a loop. Don't wrap infinite loops in `pcall`. A reboot clears it. |
| Animation looks jerky or too fast | Add or increase `delay()`. Remember the 10 ms tick resolution. |

For debugging, use `print()` and watch the output in `idf.py monitor`:

```lua
print("pos =", pos)
```

## Power and brightness

A WS2812 LED draws up to about 60 mA at full white. A strip of 60 LEDs at full brightness can pull 3 to 4 A, which will brown out a USB port or cause resets. While testing, keep channel values low (for example 20 to 50) and power long strips from a proper 5 V supply.